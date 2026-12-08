/*
 * wrapper.h - declaracoes compartilhadas pelo ddraw.dll falso do Detective Barbie II.
 *
 * Ideia geral: o jogo acha que esta falando com o DirectDraw, mas quem responde
 * somos nos. Cada "surface" e so um bloco de memoria com pixels, e a imagem
 * vai para a janela com o GDI (StretchDIBits), escalada e com barras pretas.
 */
#ifndef WRAPPER_H
#define WRAPPER_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ddraw.h>

/* O jogo desenha sempre em 640x480. */
#define GAME_WIDTH  640
#define GAME_HEIGHT 480

/*
 * Descricao da imagem para o GDI: o cabecalho do bitmap seguido das 3 mascaras
 * de cor (vermelho, verde, azul). Precisamos das mascaras porque usamos
 * BI_BITFIELDS, o jeito do GDI entender pixels RGB565 de 16 bits.
 */
typedef struct BitmapInfoWithMasks {
    BITMAPINFOHEADER header;
    DWORD            colorMasks[3];
} BitmapInfoWithMasks;

/*
 * Uma surface falsa. O jogo so enxerga o primeiro campo (vtable), que aponta
 * para a tabela de metodos de IDirectDrawSurface. O resto e nosso.
 */
typedef struct FakeSurface {
    void**              vtable;          /* TEM que ser o primeiro campo */
    LONG                referenceCount;  /* contador do AddRef/Release */
    int                 width;
    int                 height;
    int                 bitsPerPixel;    /* 16 (RGB565) ou 32 (XRGB8888) */
    int                 bytesPerRow;     /* o "pitch" do DirectDraw */
    DWORD               caps;            /* flags DDSCAPS_* pedidas na criacao */
    BOOL                isPrimary;       /* TRUE = esta surface e a "tela" do jogo */
    DDPIXELFORMAT       pixelFormat;
    BitmapInfoWithMasks bitmapInfo;      /* descricao dos pixels para o GDI */
    HBITMAP             dibSection;      /* bitmap do GDI que guarda os pixels */
    void*               pixels;          /* memoria dos pixels (dentro do dibSection) */
    HDC                 memoryDC;        /* DC devolvido pelo GetDC (criado so quando pedem) */
    HGDIOBJ             previousBitmap;  /* o que estava selecionado no memoryDC antes */
} FakeSurface;

/* ---- main.c ---- */
void LogLine(const char* format, ...);   /* escreve uma linha em ddraw_log.txt */

/* ---- fake_directdraw.c ---- */
HRESULT      CreateFakeDirectDraw(void** result);
FakeSurface* CreateFakeSurface(int width, int height, int bitsPerPixel, DWORD caps);
void         DestroyFakeSurface(FakeSurface* surface);

/* ---- game_window.c ---- */
void GameWindow_Initialize(void);                       /* chamado no DllMain */
void GameWindow_Setup(HWND window, BOOL startFullscreen); /* chamado no SetCooperativeLevel */
void GameWindow_ShowCredits(void);                      /* tela "by cmad" */
void GameWindow_Present(FakeSurface* image);            /* desenha a imagem na janela */
void GameWindow_ForgetSurface(FakeSurface* surface);    /* a surface vai ser destruida */

#endif
