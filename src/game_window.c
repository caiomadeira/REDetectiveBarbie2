/*
 * game_window.c - a janela do jogo: estilo, tamanho, desenho escalado,
 * tela cheia (Alt+Enter), correcao do mouse e a tela de creditos.
 */
#include <stdlib.h>
#include <string.h>
#include "wrapper.h"

/* ---- Tela de creditos (mude os textos aqui) ---- */
#define CREDITS_TOP_TEXT     "Detective Barbie II"
#define CREDITS_MAIN_TEXT    "by cmad"
#define CREDITS_BOTTOM_TEXT  "For Marte. My love."
#define CREDITS_DURATION_MS  3000   /* tempo total na tela, em milissegundos */
#define CREDITS_FADE_MS      700    /* tempo do fade de entrada e de saida */

/* 1 = escala suave (HALFTONE), 0 = pixels duros (COLORONCOLOR). */
#define SMOOTH_SCALING 1

static HWND         gameWindow = NULL;
static WNDPROC      previousWindowProc = NULL;  /* WndProc que estava na janela antes do nosso */
static BOOL         isFullscreen = FALSE;
static RECT         windowedRect;               /* posicao da janela antes de ir pra tela cheia */
static BOOL         hasWindowedRect = FALSE;
static RECT         imageArea;                  /* onde a imagem 640x480 aparece dentro da janela */
static FakeSurface* lastShownImage = NULL;      /* usada para redesenhar no WM_PAINT */
static HHOOK        mouseMessageHook = NULL;
static CRITICAL_SECTION presentLock;            /* o Gus pode desenhar de outra thread */

/* Ponteiros para as funcoes verdadeiras da user32 (os ganchos chamam estas). */
static BOOL (WINAPI* RealGetCursorPos)(POINT*) = GetCursorPos;
static BOOL (WINAPI* RealSetCursorPos)(int, int) = SetCursorPos;

void GameWindow_Initialize(void)
{
    InitializeCriticalSection(&presentLock);
}

/* ========================================================================= */
/* Area da imagem: o maior retangulo 4:3 que cabe na janela, centralizado    */
/* ========================================================================= */

static void UpdateImageArea(void)
{
    RECT client;
    int clientWidth, clientHeight, imageWidth, imageHeight;

    GetClientRect(gameWindow, &client);
    clientWidth = client.right;
    clientHeight = client.bottom;

    /* Se a janela e mais "larga" que 4:3, a altura manda; senao, a largura manda.
       (comparar clientWidth/clientHeight com 640/480 sem usar divisao) */
    if (clientWidth * GAME_HEIGHT > clientHeight * GAME_WIDTH) {
        imageHeight = clientHeight;
        imageWidth = clientHeight * GAME_WIDTH / GAME_HEIGHT;
    } else {
        imageWidth = clientWidth;
        imageHeight = clientWidth * GAME_HEIGHT / GAME_WIDTH;
    }
    imageArea.left = (clientWidth - imageWidth) / 2;
    imageArea.top = (clientHeight - imageHeight) / 2;
    imageArea.right = imageArea.left + imageWidth;
    imageArea.bottom = imageArea.top + imageHeight;
}

/* ========================================================================= */
/* Desenho                                                                   */
/* ========================================================================= */

void GameWindow_Present(FakeSurface* image)
{
    HDC windowDC;
    RECT client;
    int imageWidth, imageHeight;

    if (!gameWindow || !image) return;

    EnterCriticalSection(&presentLock);
    lastShownImage = image;
    UpdateImageArea();
    GetClientRect(gameWindow, &client);
    imageWidth = imageArea.right - imageArea.left;
    imageHeight = imageArea.bottom - imageArea.top;

    windowDC = GetDC(gameWindow);

    /* Barras pretas: em cima, embaixo, na esquerda e na direita da imagem. */
    PatBlt(windowDC, 0, 0, client.right, imageArea.top, BLACKNESS);
    PatBlt(windowDC, 0, imageArea.bottom, client.right, client.bottom - imageArea.bottom, BLACKNESS);
    PatBlt(windowDC, 0, imageArea.top, imageArea.left, imageHeight, BLACKNESS);
    PatBlt(windowDC, imageArea.right, imageArea.top, client.right - imageArea.right, imageHeight, BLACKNESS);

    SetStretchBltMode(windowDC, SMOOTH_SCALING ? HALFTONE : COLORONCOLOR);
    SetBrushOrgEx(windowDC, 0, 0, NULL);  /* a documentacao pede isso depois de HALFTONE */

    GdiFlush();
    StretchDIBits(windowDC,
                  imageArea.left, imageArea.top, imageWidth, imageHeight,   /* destino na janela */
                  0, 0, image->width, image->height,                        /* origem: a imagem inteira */
                  image->pixels, (BITMAPINFO*)&image->bitmapInfo, DIB_RGB_COLORS, SRCCOPY);

    ReleaseDC(gameWindow, windowDC);
    LeaveCriticalSection(&presentLock);
}

void GameWindow_ForgetSurface(FakeSurface* surface)
{
    EnterCriticalSection(&presentLock);
    if (lastShownImage == surface) lastShownImage = NULL;
    LeaveCriticalSection(&presentLock);
}

static void RedrawLastImage(void)
{
    if (lastShownImage) {
        GameWindow_Present(lastShownImage);
    } else {
        HDC windowDC = GetDC(gameWindow);
        RECT client;
        GetClientRect(gameWindow, &client);
        PatBlt(windowDC, 0, 0, client.right, client.bottom, BLACKNESS);
        ReleaseDC(gameWindow, windowDC);
    }
}

/* ========================================================================= */
/* Janela e tela cheia                                                       */
/* ========================================================================= */

static void GetMonitorAreas(RECT* wholeMonitor, RECT* workArea)
{
    MONITORINFO monitor;
    monitor.cbSize = sizeof(monitor);
    GetMonitorInfoA(MonitorFromWindow(gameWindow, MONITOR_DEFAULTTOPRIMARY), &monitor);
    if (wholeMonitor) *wholeMonitor = monitor.rcMonitor;
    if (workArea) *workArea = monitor.rcWork;  /* monitor sem a barra de tarefas */
}

static void MakeWindowed(void)
{
    LONG style = WS_OVERLAPPEDWINDOW | WS_VISIBLE;
    SetWindowLongA(gameWindow, GWL_STYLE, style);

    if (hasWindowedRect) {
        /* Voltando da tela cheia: volta para onde estava. */
        SetWindowPos(gameWindow, HWND_NOTOPMOST, windowedRect.left, windowedRect.top,
                     windowedRect.right - windowedRect.left, windowedRect.bottom - windowedRect.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    } else {
        /* Primeira vez: o maior multiplo inteiro de 640x480 que cabe no monitor (2x, 3x...). */
        RECT workArea, frame;
        int workWidth, workHeight, scale = 1, windowWidth, windowHeight;

        GetMonitorAreas(NULL, &workArea);
        workWidth = workArea.right - workArea.left;
        workHeight = workArea.bottom - workArea.top;
        for (;;) {
            SetRect(&frame, 0, 0, GAME_WIDTH * (scale + 1), GAME_HEIGHT * (scale + 1));
            AdjustWindowRect(&frame, style, FALSE);  /* soma borda e barra de titulo */
            if (frame.right - frame.left > workWidth || frame.bottom - frame.top > workHeight) break;
            scale++;
        }
        SetRect(&frame, 0, 0, GAME_WIDTH * scale, GAME_HEIGHT * scale);
        AdjustWindowRect(&frame, style, FALSE);
        windowWidth = frame.right - frame.left;
        windowHeight = frame.bottom - frame.top;
        SetWindowPos(gameWindow, HWND_NOTOPMOST,
                     workArea.left + (workWidth - windowWidth) / 2,
                     workArea.top + (workHeight - windowHeight) / 2,
                     windowWidth, windowHeight, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    }
    isFullscreen = FALSE;
}

static void MakeFullscreen(void)
{
    RECT wholeMonitor;

    if (!isFullscreen && (GetWindowLongA(gameWindow, GWL_STYLE) & WS_CAPTION)) {
        GetWindowRect(gameWindow, &windowedRect);
        hasWindowedRect = TRUE;
    }
    /* "Tela cheia" moderna: janela sem borda do tamanho do monitor. A resolucao nao muda. */
    SetWindowLongA(gameWindow, GWL_STYLE, WS_POPUP | WS_VISIBLE);
    GetMonitorAreas(&wholeMonitor, NULL);
    SetWindowPos(gameWindow, HWND_TOP, wholeMonitor.left, wholeMonitor.top,
                 wholeMonitor.right - wholeMonitor.left, wholeMonitor.bottom - wholeMonitor.top,
                 SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    isFullscreen = TRUE;
}

/* ========================================================================= */
/* Mouse                                                                      */
/* O jogo le o mouse com GetCursorPos (coordenada do monitor) e acha que o    */
/* monitor tem 640x480. O Gus le as mensagens WM_MOUSEMOVE etc. Os dois       */
/* precisam receber coordenadas do jogo (0..639, 0..479).                     */
/* ========================================================================= */

/* Ponto dentro da janela (client) -> ponto do jogo.
   Formula: x_jogo = (x_janela - inicio_da_imagem) * 640 / largura_da_imagem */
static void ClientToGame(POINT* point)
{
    int imageWidth, imageHeight;
    UpdateImageArea();
    imageWidth = imageArea.right - imageArea.left;
    imageHeight = imageArea.bottom - imageArea.top;
    if (imageWidth <= 0 || imageHeight <= 0) return;

    point->x = (point->x - imageArea.left) * GAME_WIDTH / imageWidth;
    point->y = (point->y - imageArea.top) * GAME_HEIGHT / imageHeight;

    /* Mouse em cima das barras pretas: prende na borda da imagem. */
    if (point->x < 0) point->x = 0;
    if (point->y < 0) point->y = 0;
    if (point->x > GAME_WIDTH - 1) point->x = GAME_WIDTH - 1;
    if (point->y > GAME_HEIGHT - 1) point->y = GAME_HEIGHT - 1;
}

/* O caminho inverso: ponto do jogo -> centro do pixel correspondente na janela. */
static void GameToClient(POINT* point)
{
    int imageWidth, imageHeight;
    UpdateImageArea();
    imageWidth = imageArea.right - imageArea.left;
    imageHeight = imageArea.bottom - imageArea.top;
    point->x = imageArea.left + (point->x * imageWidth + imageWidth / 2) / GAME_WIDTH;
    point->y = imageArea.top + (point->y * imageHeight + imageHeight / 2) / GAME_HEIGHT;
}

static BOOL WINAPI GetCursorPos_Hook(POINT* point)
{
    BOOL ok = RealGetCursorPos(point);
    if (ok && gameWindow) {
        ScreenToClient(gameWindow, point);
        ClientToGame(point);
    }
    return ok;
}

static BOOL WINAPI SetCursorPos_Hook(int x, int y)
{
    POINT point;
    if (!gameWindow) return RealSetCursorPos(x, y);

    /* Nao rouba o mouse se voce estiver usando outro programa. */
    if (GetForegroundWindow() != gameWindow) return TRUE;

    point.x = x;
    point.y = y;
    GameToClient(&point);
    ClientToScreen(gameWindow, &point);
    return RealSetCursorPos(point.x, point.y);
}

/* Gancho de mensagens: roda antes de qualquer WndProc (do jogo ou do Gus)
   e troca a posicao das mensagens de mouse para coordenadas do jogo. */
static LRESULT CALLBACK MouseMessageHook(int code, WPARAM removeFlag, LPARAM messagePointer)
{
    if (code >= 0 && removeFlag == PM_REMOVE) {
        MSG* message = (MSG*)messagePointer;
        if (message->hwnd == gameWindow &&
            message->message >= WM_MOUSEFIRST && message->message <= WM_MOUSELAST &&
            message->message != WM_MOUSEWHEEL && message->message != 0x020E /* WM_MOUSEHWHEEL */) {
            POINT point;
            point.x = (short)LOWORD(message->lParam);
            point.y = (short)HIWORD(message->lParam);
            ClientToGame(&point);
            message->lParam = MAKELPARAM(point.x, point.y);
        }
    }
    return CallNextHookEx(mouseMessageHook, code, removeFlag, messagePointer);
}

/*
 * Troca uma funcao da user32 na tabela de imports (IAT) de um modulo.
 * E o mesmo que voce viu no Ghidra: o "call [0x48b228]" do d2.exe le o
 * endereco da GetCursorPos nessa tabela. Trocando o endereco, a chamada cai aqui.
 */
static void ReplaceUser32Import(HMODULE module, const char* functionName, void* newFunction)
{
    BYTE* base = (BYTE*)module;
    IMAGE_DOS_HEADER* dosHeader;
    IMAGE_NT_HEADERS* ntHeaders;
    IMAGE_IMPORT_DESCRIPTOR* importedDll;

    if (!module) return;
    dosHeader = (IMAGE_DOS_HEADER*)base;
    ntHeaders = (IMAGE_NT_HEADERS*)(base + dosHeader->e_lfanew);
    importedDll = (IMAGE_IMPORT_DESCRIPTOR*)(base +
        ntHeaders->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);

    for (; importedDll->Name; importedDll++) {
        IMAGE_THUNK_DATA* names;      /* lista de nomes das funcoes importadas */
        IMAGE_THUNK_DATA* addresses;  /* lista de enderecos (a IAT de verdade) */

        if (_stricmp((char*)(base + importedDll->Name), "user32.dll") != 0) continue;
        if (!importedDll->OriginalFirstThunk) continue;

        names = (IMAGE_THUNK_DATA*)(base + importedDll->OriginalFirstThunk);
        addresses = (IMAGE_THUNK_DATA*)(base + importedDll->FirstThunk);
        for (; names->u1.AddressOfData; names++, addresses++) {
            IMAGE_IMPORT_BY_NAME* import;
            DWORD oldProtection;

            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;  /* importada por numero */
            import = (IMAGE_IMPORT_BY_NAME*)(base + names->u1.AddressOfData);
            if (strcmp((char*)import->Name, functionName) != 0) continue;

            VirtualProtect(&addresses->u1.Function, sizeof(void*), PAGE_READWRITE, &oldProtection);
            addresses->u1.Function = (ULONG_PTR)newFunction;
            VirtualProtect(&addresses->u1.Function, sizeof(void*), oldProtection, &oldProtection);
            LogLine("gancho instalado: %s no modulo %p", functionName, (void*)module);
        }
    }
}

/*
 * O jogo chama ShowCursor(FALSE) porque desenha o proprio cursor. Em tela cheia
 * antiga isso nao atrapalhava, mas numa janela o cursor sumiria tambem na barra
 * de titulo e nas bordas. Entao guardamos o contador aqui e escondemos o cursor
 * so dentro da area do jogo (no WM_SETCURSOR).
 */
static int gameCursorCounter = 0;   /* imita o contador do ShowCursor: < 0 = escondido */

static int WINAPI ShowCursor_Hook(BOOL show)
{
    gameCursorCounter += show ? 1 : -1;
    return gameCursorCounter;
}

static void HookMouseFunctions(HMODULE module)
{
    ReplaceUser32Import(module, "GetCursorPos", (void*)GetCursorPos_Hook);
    ReplaceUser32Import(module, "SetCursorPos", (void*)SetCursorPos_Hook);
    ReplaceUser32Import(module, "ShowCursor", (void*)ShowCursor_Hook);
}

/* ========================================================================= */
/* WndProc nossa (fica na frente da WndProc do jogo)                          */
/* ========================================================================= */

static LRESULT CALLBACK GameWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_SYSKEYDOWN:
        /* Alt+Enter: o bit 29 do lParam diz que o Alt esta apertado. */
        if (wParam == VK_RETURN && (lParam & (1 << 29))) {
            if (isFullscreen) MakeWindowed();
            else MakeFullscreen();
            return 0;
        }
        break;
    case WM_SYSCHAR:
        if (wParam == VK_RETURN) return 0;  /* evita o "beep" do Alt+Enter */
        break;
    case WM_SETCURSOR:
        /* Dentro da imagem: segue o ShowCursor do jogo. Na borda e no titulo: cursor normal. */
        if (LOWORD(lParam) == HTCLIENT) {
            SetCursor(gameCursorCounter >= 0 ? LoadCursor(NULL, IDC_ARROW) : NULL);
            return TRUE;
        }
        return DefWindowProcA(window, message, wParam, lParam);
    case WM_ERASEBKGND:
        return 1;  /* nos mesmos pintamos tudo; evita piscar */
    case WM_PAINT: {
        PAINTSTRUCT paint;
        BeginPaint(window, &paint);
        EndPaint(window, &paint);
        RedrawLastImage();
        return 0;
    }
    case WM_SIZE:
        RedrawLastImage();
        break;
    }
    return CallWindowProcA(previousWindowProc, window, message, wParam, lParam);
}

void GameWindow_Setup(HWND window, BOOL startFullscreen)
{
    if (gameWindow == window) return;
    gameWindow = window;

    previousWindowProc = (WNDPROC)SetWindowLongPtrA(window, GWLP_WNDPROC, (LONG_PTR)GameWindowProc);
    mouseMessageHook = SetWindowsHookExA(WH_GETMESSAGE, MouseMessageHook, NULL, GetCurrentThreadId());

    /* d2.exe e as DLLs do Gus leem o mouse por GetCursorPos/SetCursorPos. */
    HookMouseFunctions(GetModuleHandleA(NULL));
    HookMouseFunctions(GetModuleHandleA("Gusd.dll"));
    HookMouseFunctions(GetModuleHandleA("Gus.dll"));

    if (startFullscreen) MakeFullscreen();
    else MakeWindowed();
}

/* ========================================================================= */
/* Tela de creditos                                                          */
/* ========================================================================= */

/* Escurece uma cor: brightness vai de 0 (preto) a 255 (cor cheia). */
static COLORREF FadeColor(int red, int green, int blue, int brightness)
{
    return RGB(red * brightness / 255, green * brightness / 255, blue * brightness / 255);
}

static BOOL IsInputMessage(UINT message)
{
    return (message >= WM_KEYFIRST && message <= WM_KEYLAST) ||
           (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST);
}

void GameWindow_ShowCredits(void)
{
    FakeSurface* image;
    HDC dc;
    HGDIOBJ previousBitmap, previousFont;
    HFONT bigFont, smallFont;
    DWORD startTime = GetTickCount();
    BOOL skip = FALSE;

    /* Desenhamos numa imagem 640x480, como se fosse um frame do jogo,
       e usamos o mesmo GameWindow_Present (escala e barras pretas iguais). */
    image = CreateFakeSurface(GAME_WIDTH, GAME_HEIGHT, 32, 0);
    if (!image) return;

    dc = CreateCompatibleDC(NULL);
    previousBitmap = SelectObject(dc, image->dibSection);
    bigFont = CreateFontA(96, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                          CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
    smallFont = CreateFontA(26, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                            CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
    previousFont = SelectObject(dc, smallFont);
    SetBkMode(dc, TRANSPARENT);

    while (!skip) {
        DWORD elapsed = GetTickCount() - startTime;
        int brightness = 255;
        RECT topLine = { 0, 120, GAME_WIDTH, 170 };
        RECT mainLine = { 0, 170, GAME_WIDTH, 300 };
        RECT bottomLine = { 0, 300, GAME_WIDTH, 350 };
        MSG message;

        if (elapsed >= CREDITS_DURATION_MS) break;

        /* Fade: sobe no comeco, fica, desce no final. */
        if (elapsed < CREDITS_FADE_MS)
            brightness = elapsed * 255 / CREDITS_FADE_MS;
        else if (elapsed > CREDITS_DURATION_MS - CREDITS_FADE_MS)
            brightness = (CREDITS_DURATION_MS - elapsed) * 255 / CREDITS_FADE_MS;

        PatBlt(dc, 0, 0, GAME_WIDTH, GAME_HEIGHT, BLACKNESS);

        SelectObject(dc, smallFont);
        SetTextColor(dc, FadeColor(255, 255, 255, brightness));
        DrawTextA(dc, CREDITS_TOP_TEXT, -1, &topLine, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        SelectObject(dc, bigFont);
        SetTextColor(dc, FadeColor(255, 105, 180, brightness));   /* rosa Barbie */
        DrawTextA(dc, CREDITS_MAIN_TEXT, -1, &mainLine, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        SelectObject(dc, smallFont);
        SetTextColor(dc, FadeColor(170, 170, 170, brightness));
        DrawTextA(dc, CREDITS_BOTTOM_TEXT, -1, &bottomLine, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        GdiFlush();
        GameWindow_Present(image);

        /* Mantem a janela respondendo. Tecla ou clique pula os creditos.
           Teclado e mouse nao vao para o jogo enquanto os creditos estao na tela. */
        while (PeekMessageA(&message, NULL, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) {
                PostQuitMessage((int)message.wParam);  /* devolve para o loop do jogo */
                skip = TRUE;
                break;
            }
            if (message.message == WM_KEYDOWN || message.message == WM_LBUTTONDOWN) skip = TRUE;
            if (IsInputMessage(message.message)) continue;
            TranslateMessage(&message);
            DispatchMessageA(&message);
        }
        Sleep(15);
    }

    SelectObject(dc, previousFont);
    SelectObject(dc, previousBitmap);
    DeleteObject(bigFont);
    DeleteObject(smallFont);
    DeleteDC(dc);
    DestroyFakeSurface(image);
    RedrawLastImage();  /* deixa a janela preta ate o jogo mandar o primeiro frame */
}
