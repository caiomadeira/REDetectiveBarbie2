#include <stdlib.h>
#include <string.h>
#include "wrapper.h"

/* Estado do objeto DirectDraw (so existe um no jogo). */
typedef struct FakeDirectDraw {
    void** vtable;               /* TEM que ser o primeiro campo */
    LONG   referenceCount;
    int    displayWidth;         /* o que o jogo pediu no SetDisplayMode */
    int    displayHeight;
    int    displayBitsPerPixel;
} FakeDirectDraw;

/* Usada pelo SetCooperativeLevel: vem do launcher (main.c). */
extern int hwnd_selectedMode;

/* Sem isso, o DDSURFACEDESC do jogo (v1, 108 bytes) nao bate com o nosso. */
#define DIRECTDRAW_SURFACE_DESC_SIZE sizeof(DDSURFACEDESC)

/* ------------------------------------------------------------------------- */
/* Stubs: metodos que o jogo nao usa.                                         */
/* No x86 (stdcall) quem limpa a pilha e a funcao chamada, entao cada stub    */
/* precisa ter exatamente o numero de argumentos do metodo original           */
/* (contando o "self"). Por isso existe um macro por quantidade.              */
/* NOT_IMPLEMENTED_n: escreve no log (so na 1a vez) e devolve erro.           */
/* IGNORED_n: devolve DD_OK sem fazer nada.                                   */
/* ------------------------------------------------------------------------- */
#define LOG_ONCE(name) { static int alreadyLogged = 0; if (!alreadyLogged) { alreadyLogged = 1; LogLine("metodo nao implementado chamado: %s", name); } }

#define NOT_IMPLEMENTED_1(name) static HRESULT WINAPI name(void* self) { LOG_ONCE(#name) return DDERR_UNSUPPORTED; }
#define NOT_IMPLEMENTED_2(name) static HRESULT WINAPI name(void* self, void* a) { LOG_ONCE(#name) return DDERR_UNSUPPORTED; }
#define NOT_IMPLEMENTED_3(name) static HRESULT WINAPI name(void* self, void* a, void* b) { LOG_ONCE(#name) return DDERR_UNSUPPORTED; }
#define NOT_IMPLEMENTED_4(name) static HRESULT WINAPI name(void* self, void* a, void* b, void* c) { LOG_ONCE(#name) return DDERR_UNSUPPORTED; }
#define NOT_IMPLEMENTED_5(name) static HRESULT WINAPI name(void* self, void* a, void* b, void* c, void* d) { LOG_ONCE(#name) return DDERR_UNSUPPORTED; }
#define NOT_IMPLEMENTED_6(name) static HRESULT WINAPI name(void* self, void* a, void* b, void* c, void* d, void* e) { LOG_ONCE(#name) return DDERR_UNSUPPORTED; }

#define IGNORED_1(name) static HRESULT WINAPI name(void* self) { return DD_OK; }
#define IGNORED_2(name) static HRESULT WINAPI name(void* self, void* a) { return DD_OK; }
#define IGNORED_3(name) static HRESULT WINAPI name(void* self, void* a, void* b) { return DD_OK; }

/* ========================================================================= */
/* Formato de cor                                                            */
/* ========================================================================= */

static void FillPixelFormat(DDPIXELFORMAT* format, int bitsPerPixel)
{
    ZeroMemory(format, sizeof(*format));
    format->dwSize = sizeof(DDPIXELFORMAT);
    format->dwFlags = DDPF_RGB;
    format->dwRGBBitCount = bitsPerPixel;
    if (bitsPerPixel == 16) {
        format->dwRBitMask = 0xF800;
        format->dwGBitMask = 0x07E0;
        format->dwBBitMask = 0x001F;
    } else {
        format->dwRBitMask = 0x00FF0000;
        format->dwGBitMask = 0x0000FF00;
        format->dwBBitMask = 0x000000FF;
    }
}

static void FillSurfaceDesc(FakeSurface* surface, DDSURFACEDESC* desc, void* firstPixel)
{
    desc->dwSize = DIRECTDRAW_SURFACE_DESC_SIZE;
    desc->dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT;
    desc->dwWidth = surface->width;
    desc->dwHeight = surface->height;
    desc->lPitch = surface->bytesPerRow;
    desc->lpSurface = firstPixel;
    desc->ddpfPixelFormat = surface->pixelFormat;
    desc->ddsCaps.dwCaps = surface->caps;
    if (firstPixel) desc->dwFlags |= DDSD_LPSURFACE;
}

/* ========================================================================= */
/* IDirectDrawSurface                                                        */
/* ========================================================================= */

static void* surfaceMethods[36];   /* preenchida mais abaixo */

FakeSurface* CreateFakeSurface(int width, int height, int bitsPerPixel, DWORD caps)
{
    FakeSurface* surface;
    BitmapInfoWithMasks* info;

    if (bitsPerPixel != 16 && bitsPerPixel != 32) {
        LogLine("CreateSurface: %d bits por pixel nao suportado", bitsPerPixel);
        return NULL;
    }

    surface = (FakeSurface*)calloc(1, sizeof(FakeSurface));
    if (!surface) return NULL;

    surface->vtable = surfaceMethods;
    surface->referenceCount = 1;
    surface->width = width;
    surface->height = height;
    surface->bitsPerPixel = bitsPerPixel;
    surface->caps = caps;
    surface->isPrimary = (caps & DDSCAPS_PRIMARYSURFACE) != 0;
    FillPixelFormat(&surface->pixelFormat, bitsPerPixel);

    surface->bytesPerRow = ((width * bitsPerPixel + 31) / 32) * 4;

    info = &surface->bitmapInfo;
    info->header.biSize = sizeof(BITMAPINFOHEADER);
    info->header.biWidth = width;
    info->header.biHeight = -height;
    info->header.biPlanes = 1;
    info->header.biBitCount = (WORD)bitsPerPixel;
    info->header.biCompression = BI_BITFIELDS;
    info->colorMasks[0] = surface->pixelFormat.dwRBitMask;
    info->colorMasks[1] = surface->pixelFormat.dwGBitMask;
    info->colorMasks[2] = surface->pixelFormat.dwBBitMask;

    surface->dibSection = CreateDIBSection(NULL, (BITMAPINFO*)info, DIB_RGB_COLORS, &surface->pixels, NULL, 0);
    if (!surface->dibSection) {
        LogLine("CreateDIBSection falhou (%dx%d, %d bits)", width, height, bitsPerPixel);
        free(surface);
        return NULL;
    }
    memset(surface->pixels, 0, (size_t)surface->bytesPerRow * height);
    return surface;
}

void DestroyFakeSurface(FakeSurface* surface)
{
    GameWindow_ForgetSurface(surface);
    if (surface->memoryDC) {
        SelectObject(surface->memoryDC, surface->previousBitmap);
        DeleteDC(surface->memoryDC);
    }
    DeleteObject(surface->dibSection);
    free(surface);
}

static BYTE* PixelAddress(FakeSurface* surface, int x, int y)
{
    return (BYTE*)surface->pixels + (size_t)y * surface->bytesPerRow + (size_t)x * (surface->bitsPerPixel / 8);
}

/* --- 0..2: IUnknown --- */

static HRESULT WINAPI Surface_QueryInterface(FakeSurface* self, REFIID interfaceId, void** result)
{
    LogLine("Surface_QueryInterface pedido (devolvendo E_NOINTERFACE)");
    if (result) *result = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI Surface_AddRef(FakeSurface* self)
{
    return InterlockedIncrement(&self->referenceCount);
}

static ULONG WINAPI Surface_Release(FakeSurface* self)
{
    LONG remaining = InterlockedDecrement(&self->referenceCount);
    if (remaining == 0) DestroyFakeSurface(self);
    return remaining;
}

/* --- 5: Blt (o jogo nao usa, mas e barato ter: copia com escala e preenchimento) --- */

static HRESULT WINAPI Surface_Blt(FakeSurface* self, RECT* destinationRect, FakeSurface* source,
                                  RECT* sourceRect, DWORD flags, DDBLTFX* effects)
{
    RECT destination = { 0, 0, self->width, self->height };
    int bytesPerPixel = self->bitsPerPixel / 8;
    int x, y;

    if (destinationRect) destination = *destinationRect;

    if (flags & DDBLT_COLORFILL) {
        DWORD color = effects ? effects->dwFillColor : 0;
        for (y = destination.top; y < destination.bottom; y++) {
            for (x = destination.left; x < destination.right; x++) {
                if (bytesPerPixel == 2) *(WORD*)PixelAddress(self, x, y) = (WORD)color;
                else                    *(DWORD*)PixelAddress(self, x, y) = color;
            }
        }
    } else if (source && source->bitsPerPixel == self->bitsPerPixel) {
        RECT from = { 0, 0, source->width, source->height };
        int destinationWidth = destination.right - destination.left;
        int destinationHeight = destination.bottom - destination.top;
        if (sourceRect) from = *sourceRect;
        if (destinationWidth <= 0 || destinationHeight <= 0) return DD_OK;
        for (y = 0; y < destinationHeight; y++) {
            /* escala "vizinho mais proximo": cada pixel de destino pega o pixel de origem correspondente */
            int sourceY = from.top + y * (from.bottom - from.top) / destinationHeight;
            for (x = 0; x < destinationWidth; x++) {
                int sourceX = from.left + x * (from.right - from.left) / destinationWidth;
                memcpy(PixelAddress(self, destination.left + x, destination.top + y),
                       PixelAddress(source, sourceX, sourceY), bytesPerPixel);
            }
        }
    } else {
        LOG_ONCE("Surface_Blt com flags/formato nao suportados")
        return DDERR_UNSUPPORTED;
    }

    if (self->isPrimary) GameWindow_Present(self);
    return DD_OK;
}

/* --- 7: BltFast - o jogo usa no fim de cada frame: sistema -> primary --- */

static HRESULT WINAPI Surface_BltFast(FakeSurface* self, DWORD x, DWORD y, FakeSurface* source,
                                      RECT* sourceRect, DWORD flags)
{
    RECT from;
    int width, height, row;
    int bytesPerPixel = self->bitsPerPixel / 8;

    if (!source) return DDERR_INVALIDPARAMS;
    if (source->bitsPerPixel != self->bitsPerPixel) {
        LOG_ONCE("Surface_BltFast entre formatos diferentes")
        return DDERR_UNSUPPORTED;
    }
    if (flags & (DDBLTFAST_SRCCOLORKEY | DDBLTFAST_DESTCOLORKEY)) {
        LOG_ONCE("Surface_BltFast com color key (ignorado, copiando normal)")
    }

    if (sourceRect) from = *sourceRect;
    else SetRect(&from, 0, 0, source->width, source->height);

    /* Corta o que passaria da borda do destino. */
    width = from.right - from.left;
    height = from.bottom - from.top;
    if ((int)x + width > self->width) width = self->width - (int)x;
    if ((int)y + height > self->height) height = self->height - (int)y;
    if (width <= 0 || height <= 0) return DD_OK;

    for (row = 0; row < height; row++) {
        memcpy(PixelAddress(self, x, y + row),
               PixelAddress(source, from.left, from.top + row),
               (size_t)width * bytesPerPixel);
    }

    if (self->isPrimary) GameWindow_Present(self);
    return DD_OK;
}

/* --- 11: Flip - so o modo "standalone" do Gus usa; mostramos a primary --- */

static HRESULT WINAPI Surface_Flip(FakeSurface* self, FakeSurface* target, DWORD flags)
{
    if (self->isPrimary) GameWindow_Present(self);
    return DD_OK;
}

/* --- 14: GetCaps --- */

static HRESULT WINAPI Surface_GetCaps(FakeSurface* self, DDSCAPS* caps)
{
    if (!caps) return DDERR_INVALIDPARAMS;
    caps->dwCaps = self->caps;
    return DD_OK;
}

/* --- 17: GetDC - o jogo escreve texto com GDI na surface de sistema --- */

static HRESULT WINAPI Surface_GetDC(FakeSurface* self, HDC* result)
{
    if (!result) return DDERR_INVALIDPARAMS;
    if (!self->memoryDC) {
        self->memoryDC = CreateCompatibleDC(NULL);
        self->previousBitmap = SelectObject(self->memoryDC, self->dibSection);
    }
    *result = self->memoryDC;
    return DD_OK;
}

/* --- 21: GetPixelFormat - o jogo e o Bink perguntam o formato de cor --- */

static HRESULT WINAPI Surface_GetPixelFormat(FakeSurface* self, DDPIXELFORMAT* format)
{
    if (!format) return DDERR_INVALIDPARAMS;
    *format = self->pixelFormat;
    return DD_OK;
}

/* --- 22: GetSurfaceDesc --- */

static HRESULT WINAPI Surface_GetSurfaceDesc(FakeSurface* self, DDSURFACEDESC* desc)
{
    if (!desc) return DDERR_INVALIDPARAMS;
    FillSurfaceDesc(self, desc, NULL);
    return DD_OK;
}

/* --- 25: Lock - devolve o endereco dos pixels para o jogo escrever direto --- */

static HRESULT WINAPI Surface_Lock(FakeSurface* self, RECT* area, DDSURFACEDESC* desc, DWORD flags, HANDLE unusedEvent)
{
    void* firstPixel = self->pixels;
    if (!desc) return DDERR_INVALIDPARAMS;
    if (area) firstPixel = PixelAddress(self, area->left, area->top);
    GdiFlush();  /* termina qualquer desenho do GDI pendente nesse bitmap */
    FillSurfaceDesc(self, desc, firstPixel);
    return DD_OK;
}

/* --- 26: ReleaseDC --- */

static HRESULT WINAPI Surface_ReleaseDC(FakeSurface* self, HDC dc)
{
    GdiFlush();
    if (self->isPrimary) GameWindow_Present(self);
    return DD_OK;
}

/* --- 32: Unlock - o Bink e a limpeza de tela escrevem direto na primary --- */

static HRESULT WINAPI Surface_Unlock(FakeSurface* self, void* unusedPointer)
{
    if (self->isPrimary) GameWindow_Present(self);
    return DD_OK;
}

/* --- stubs --- */
NOT_IMPLEMENTED_2(Surface_AddAttachedSurface)
NOT_IMPLEMENTED_2(Surface_AddOverlayDirtyRect)
NOT_IMPLEMENTED_4(Surface_BltBatch)
NOT_IMPLEMENTED_3(Surface_DeleteAttachedSurface)
NOT_IMPLEMENTED_3(Surface_EnumAttachedSurfaces)
NOT_IMPLEMENTED_4(Surface_EnumOverlayZOrders)
NOT_IMPLEMENTED_3(Surface_GetAttachedSurface)
IGNORED_2(Surface_GetBltStatus)
NOT_IMPLEMENTED_2(Surface_GetClipper)
NOT_IMPLEMENTED_3(Surface_GetColorKey)
IGNORED_2(Surface_GetFlipStatus)
NOT_IMPLEMENTED_3(Surface_GetOverlayPosition)
NOT_IMPLEMENTED_2(Surface_GetPalette)
NOT_IMPLEMENTED_3(Surface_Initialize)
IGNORED_1(Surface_IsLost)      /* nossas surfaces nunca se perdem */
IGNORED_1(Surface_Restore)
IGNORED_2(Surface_SetClipper)
NOT_IMPLEMENTED_3(Surface_SetColorKey)
NOT_IMPLEMENTED_3(Surface_SetOverlayPosition)
IGNORED_2(Surface_SetPalette)  /* so usado no modo de 8 bits, que o jogo nao usa */
NOT_IMPLEMENTED_6(Surface_UpdateOverlay)
NOT_IMPLEMENTED_2(Surface_UpdateOverlayDisplay)
NOT_IMPLEMENTED_3(Surface_UpdateOverlayZOrder)

/* A ordem aqui e a ordem do IDirectDrawSurface no ddraw.h. Nao mexer. */
static void* surfaceMethods[36] = {
    /*  0 */ Surface_QueryInterface,
    /*  1 */ Surface_AddRef,
    /*  2 */ Surface_Release,
    /*  3 */ Surface_AddAttachedSurface,
    /*  4 */ Surface_AddOverlayDirtyRect,
    /*  5 */ Surface_Blt,
    /*  6 */ Surface_BltBatch,
    /*  7 */ Surface_BltFast,
    /*  8 */ Surface_DeleteAttachedSurface,
    /*  9 */ Surface_EnumAttachedSurfaces,
    /* 10 */ Surface_EnumOverlayZOrders,
    /* 11 */ Surface_Flip,
    /* 12 */ Surface_GetAttachedSurface,
    /* 13 */ Surface_GetBltStatus,
    /* 14 */ Surface_GetCaps,
    /* 15 */ Surface_GetClipper,
    /* 16 */ Surface_GetColorKey,
    /* 17 */ Surface_GetDC,
    /* 18 */ Surface_GetFlipStatus,
    /* 19 */ Surface_GetOverlayPosition,
    /* 20 */ Surface_GetPalette,
    /* 21 */ Surface_GetPixelFormat,
    /* 22 */ Surface_GetSurfaceDesc,
    /* 23 */ Surface_Initialize,
    /* 24 */ Surface_IsLost,
    /* 25 */ Surface_Lock,
    /* 26 */ Surface_ReleaseDC,
    /* 27 */ Surface_Restore,
    /* 28 */ Surface_SetClipper,
    /* 29 */ Surface_SetColorKey,
    /* 30 */ Surface_SetOverlayPosition,
    /* 31 */ Surface_SetPalette,
    /* 32 */ Surface_Unlock,
    /* 33 */ Surface_UpdateOverlay,
    /* 34 */ Surface_UpdateOverlayDisplay,
    /* 35 */ Surface_UpdateOverlayZOrder,
};

/* ========================================================================= */
/* IDirectDraw                                                               */
/* ========================================================================= */

static HRESULT WINAPI DirectDraw_QueryInterface(FakeDirectDraw* self, REFIID interfaceId, void** result)
{
    LogLine("DirectDraw_QueryInterface pedido (devolvendo E_NOINTERFACE)");
    if (result) *result = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI DirectDraw_AddRef(FakeDirectDraw* self)
{
    return InterlockedIncrement(&self->referenceCount);
}

static ULONG WINAPI DirectDraw_Release(FakeDirectDraw* self)
{
    LONG remaining = InterlockedDecrement(&self->referenceCount);
    if (remaining == 0) free(self);
    return remaining;
}

/* --- 6: CreateSurface --- */

static HRESULT WINAPI DirectDraw_CreateSurface(FakeDirectDraw* self, DDSURFACEDESC* desc,
                                               FakeSurface** result, IUnknown* unusedOuter)
{
    DWORD caps = 0;
    int width, height, bitsPerPixel;
    FakeSurface* surface;

    if (!desc || !result) return DDERR_INVALIDPARAMS;
    if (desc->dwFlags & DDSD_CAPS) caps = desc->ddsCaps.dwCaps;

    if (caps & DDSCAPS_PRIMARYSURFACE) {
        /* A primary e a "tela": tem o tamanho do modo de video pedido. */
        width = self->displayWidth;
        height = self->displayHeight;
        bitsPerPixel = self->displayBitsPerPixel;
        if (desc->dwFlags & DDSD_BACKBUFFERCOUNT)
            LogLine("CreateSurface: primary com back buffer pedida (ignorando o back buffer)");
    } else {
        if ((desc->dwFlags & (DDSD_WIDTH | DDSD_HEIGHT)) != (DDSD_WIDTH | DDSD_HEIGHT)) {
            LogLine("CreateSurface: surface sem largura/altura");
            return DDERR_INVALIDPARAMS;
        }
        width = desc->dwWidth;
        height = desc->dwHeight;
        bitsPerPixel = self->displayBitsPerPixel;
        /* O Gus cria uma surface de 32 bits com formato explicito. */
        if (desc->dwFlags & DDSD_PIXELFORMAT) bitsPerPixel = desc->ddpfPixelFormat.dwRGBBitCount;
    }

    surface = CreateFakeSurface(width, height, bitsPerPixel, caps);
    if (!surface) return DDERR_OUTOFMEMORY;

    LogLine("CreateSurface: %dx%d, %d bits, caps 0x%08X%s", width, height, bitsPerPixel,
            (unsigned)caps, surface->isPrimary ? " (primary)" : "");
    *result = surface;
    return DD_OK;
}

/* --- 12: GetDisplayMode --- */

static HRESULT WINAPI DirectDraw_GetDisplayMode(FakeDirectDraw* self, DDSURFACEDESC* desc)
{
    if (!desc) return DDERR_INVALIDPARAMS;
    desc->dwSize = DIRECTDRAW_SURFACE_DESC_SIZE;
    desc->dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT | DDSD_PITCH;
    desc->dwWidth = self->displayWidth;
    desc->dwHeight = self->displayHeight;
    desc->lPitch = self->displayWidth * self->displayBitsPerPixel / 8;
    FillPixelFormat(&desc->ddpfPixelFormat, self->displayBitsPerPixel);
    return DD_OK;
}

/* --- 20: SetCooperativeLevel - aqui a janela do jogo vira janela moderna --- */

static HRESULT WINAPI DirectDraw_SetCooperativeLevel(FakeDirectDraw* self, HWND window, DWORD flags)
{
    static BOOL alreadyShowedCredits = FALSE;

    LogLine("SetCooperativeLevel: janela %p, flags 0x%X", (void*)window, (unsigned)flags);
    if (!window) return DD_OK;

    GameWindow_Setup(window, hwnd_selectedMode == 1);
    if (!alreadyShowedCredits) {
        alreadyShowedCredits = TRUE;
        GameWindow_ShowCredits();
    }
    return DD_OK;
}

/* --- 21: SetDisplayMode - so guardamos; o monitor nao muda de resolucao --- */

static HRESULT WINAPI DirectDraw_SetDisplayMode(FakeDirectDraw* self, DWORD width, DWORD height, DWORD bitsPerPixel)
{
    LogLine("SetDisplayMode: %ux%u, %u bits", (unsigned)width, (unsigned)height, (unsigned)bitsPerPixel);
    if (bitsPerPixel != 16 && bitsPerPixel != 32) {
        LogLine("SetDisplayMode: so 16 e 32 bits sao suportados");
        return DDERR_INVALIDMODE;
    }
    self->displayWidth = width;
    self->displayHeight = height;
    self->displayBitsPerPixel = bitsPerPixel;
    return DD_OK;
}

/* --- stubs --- */
IGNORED_1(DirectDraw_Compact)
NOT_IMPLEMENTED_4(DirectDraw_CreateClipper)
NOT_IMPLEMENTED_5(DirectDraw_CreatePalette)   /* so no modo de 8 bits */
NOT_IMPLEMENTED_3(DirectDraw_DuplicateSurface)
NOT_IMPLEMENTED_5(DirectDraw_EnumDisplayModes)
NOT_IMPLEMENTED_5(DirectDraw_EnumSurfaces)
IGNORED_1(DirectDraw_FlipToGDISurface)
NOT_IMPLEMENTED_3(DirectDraw_GetCaps)
NOT_IMPLEMENTED_3(DirectDraw_GetFourCCCodes)
NOT_IMPLEMENTED_2(DirectDraw_GetGDISurface)
NOT_IMPLEMENTED_2(DirectDraw_GetMonitorFrequency)
NOT_IMPLEMENTED_2(DirectDraw_GetScanLine)
NOT_IMPLEMENTED_2(DirectDraw_GetVerticalBlankStatus)
IGNORED_2(DirectDraw_Initialize)
IGNORED_1(DirectDraw_RestoreDisplayMode)
IGNORED_3(DirectDraw_WaitForVerticalBlank)

/* A ordem aqui e a ordem do IDirectDraw no ddraw.h. Nao mexer. */
static void* directDrawMethods[23] = {
    /*  0 */ DirectDraw_QueryInterface,
    /*  1 */ DirectDraw_AddRef,
    /*  2 */ DirectDraw_Release,
    /*  3 */ DirectDraw_Compact,
    /*  4 */ DirectDraw_CreateClipper,
    /*  5 */ DirectDraw_CreatePalette,
    /*  6 */ DirectDraw_CreateSurface,
    /*  7 */ DirectDraw_DuplicateSurface,
    /*  8 */ DirectDraw_EnumDisplayModes,
    /*  9 */ DirectDraw_EnumSurfaces,
    /* 10 */ DirectDraw_FlipToGDISurface,
    /* 11 */ DirectDraw_GetCaps,
    /* 12 */ DirectDraw_GetDisplayMode,
    /* 13 */ DirectDraw_GetFourCCCodes,
    /* 14 */ DirectDraw_GetGDISurface,
    /* 15 */ DirectDraw_GetMonitorFrequency,
    /* 16 */ DirectDraw_GetScanLine,
    /* 17 */ DirectDraw_GetVerticalBlankStatus,
    /* 18 */ DirectDraw_Initialize,
    /* 19 */ DirectDraw_RestoreDisplayMode,
    /* 20 */ DirectDraw_SetCooperativeLevel,
    /* 21 */ DirectDraw_SetDisplayMode,
    /* 22 */ DirectDraw_WaitForVerticalBlank,
};

HRESULT CreateFakeDirectDraw(void** result)
{
    FakeDirectDraw* directDraw = (FakeDirectDraw*)calloc(1, sizeof(FakeDirectDraw));
    if (!directDraw) return DDERR_OUTOFMEMORY;

    directDraw->vtable = directDrawMethods;
    directDraw->referenceCount = 1;
    /* Valores padrao, caso alguem crie surface antes do SetDisplayMode. */
    directDraw->displayWidth = GAME_WIDTH;
    directDraw->displayHeight = GAME_HEIGHT;
    directDraw->displayBitsPerPixel = 16;

    *result = directDraw;
    return DD_OK;
}
