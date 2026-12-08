#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

/* O ddraw.h declara DirectDrawCreate com outros tipos; renomeamos a declaracao
   dele para poder definir a nossa (mesmo truque do main.cpp antigo). */
#define DirectDrawCreate DirectDrawCreate_Original
#include "wrapper.h"
#undef DirectDrawCreate

int hwnd_selectedMode = 0;   /* 0 = janela, 1 = tela cheia sem borda (escolhido no launcher) */
HMODULE g_hModule = NULL;

#define ID_COMBOBOX 101
#define ID_BUTTON 102

/* ------------------------------------------------------------------------- */
/* Log: ddraw_log.txt na pasta do jogo                                        */
/* ------------------------------------------------------------------------- */
void LogLine(const char* format, ...)
{
    FILE* file = fopen("ddraw_log.txt", "a");
    va_list arguments;
    if (!file) return;
    va_start(arguments, format);
    vfprintf(file, format, arguments);
    va_end(arguments);
    fputc('\n', file);
    fclose(file);
}

/* ------------------------------------------------------------------------- */
/* Launcher (a janelinha antes do jogo)                                       */
/* ------------------------------------------------------------------------- */
LRESULT CALLBACK launcherWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    static HWND hComboBox, hBtn;
    HFONT hFont;
    switch (msg) {
    case WM_CREATE:
    {
        HWND hLabel, hHint, hCredits;
        HANDLE hIcon;
        hFont = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        hLabel = CreateWindowA("STATIC", "Select display mode.", WS_VISIBLE | WS_CHILD,
            20, 20, 240, 20, hWnd, NULL, g_hModule, NULL);
        SendMessageA(hLabel, WM_SETFONT, (WPARAM)hFont, TRUE);

        hComboBox = CreateWindowA("COMBOBOX", NULL,
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            20, 50, 240, 200, hWnd, (HMENU)ID_COMBOBOX, g_hModule, NULL);

        SendMessageA(hComboBox, WM_SETFONT, (WPARAM)hFont, TRUE);
        hIcon = LoadImageA(NULL, "BD32.ico", IMAGE_ICON, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE | LR_SHARED);
        if (hIcon) {
            SendMessageA(hWnd, WM_SETICON, ICON_BIG, (LPARAM)hIcon);
            SendMessageA(hWnd, WM_SETICON, ICON_SMALL, (LPARAM)hIcon);
        }
        SendMessageA(hComboBox, CB_ADDSTRING, 0, (LPARAM)"Window (resizable)");
        SendMessageA(hComboBox, CB_ADDSTRING, 0, (LPARAM)"Fullscreen (borderless)");
        SendMessageA(hComboBox, CB_SETCURSEL, 0, 0);

        hHint = CreateWindowA("STATIC", "Alt+Enter switches during the game.", WS_VISIBLE | WS_CHILD,
            20, 78, 240, 20, hWnd, NULL, g_hModule, NULL);
        SendMessageA(hHint, WM_SETFONT, (WPARAM)hFont, TRUE);

        hBtn = CreateWindowA("BUTTON", "Play",
            WS_TABSTOP | WS_VISIBLE | WS_CHILD | BS_DEFPUSHBUTTON,
            80, 104, 120, 30, hWnd, (HMENU)ID_BUTTON, g_hModule, NULL);
        SendMessageA(hBtn, WM_SETFONT, (WPARAM)hFont, TRUE);
        hCredits = CreateWindowA("STATIC", "by caio madeira: github.com/caiomadeira",
            WS_VISIBLE | WS_CHILD | SS_CENTER,
            10, 142, 260, 20,
            hWnd, NULL, g_hModule, NULL);
        SendMessageA(hCredits, WM_SETFONT, (WPARAM)hFont, TRUE);
        break;
    }
    case WM_COMMAND:
    {
        if (LOWORD(wParam) == ID_BUTTON) {
            hwnd_selectedMode = (int)SendMessageA(hComboBox, CB_GETCURSEL, 0, 0);
            PostQuitMessage(0);
        }
        break;
    }
    case WM_CLOSE:
    {
        ExitProcess(0);
        break;
    }
    default:
        return DefWindowProcA(hWnd, msg, wParam, lParam);
    }
    return 0;
}

void SelectResultionMode(void) {
    WNDCLASSA wc = { 0 };
    int scrW, srcH, w, h, x, y;
    HWND hLauncher;
    MSG msg;

    wc.lpfnWndProc = launcherWndProc;
    wc.hInstance = g_hModule;
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = "D2Launcher";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassA(&wc);

    scrW = GetSystemMetrics(SM_CXSCREEN);
    srcH = GetSystemMetrics(SM_CYSCREEN);
    w = 300; h = 210;
    x = (scrW - w) / 2;
    y = (srcH - h) / 2;

    hLauncher = CreateWindowA("D2Launcher", "Display Config - Detective Barbie II",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        x, y, w, h, NULL, NULL, g_hModule, NULL);

    while (GetMessageA(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }

    if (IsWindow(hLauncher)) DestroyWindow(hLauncher);
}

/* ------------------------------------------------------------------------- */
/* A funcao que o d2.exe importa. Antes repassava para o ddraw.dll do         */
/* Windows; agora devolve o nosso DirectDraw falso.                           */
/* ------------------------------------------------------------------------- */
HRESULT WINAPI DirectDrawCreate(GUID* lpGUID, void** lplpDD, void* pUnkOuter) {
    static BOOL launcherAlreadyShown = FALSE;

    if (!lplpDD) return DDERR_INVALIDPARAMS;
    if (!launcherAlreadyShown) {
        launcherAlreadyShown = TRUE;
        SelectResultionMode();
        LogLine("---- jogo iniciado, modo %s ----", hwnd_selectedMode == 1 ? "tela cheia" : "janela");
    }
    return CreateFakeDirectDraw(lplpDD);
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH)
    {
        g_hModule = hModule;
        DisableThreadLibraryCalls(hModule);
        GameWindow_Initialize();
        /* Sem isso, com escala do Windows em 125%/150% a imagem fica borrada.
           Precisa ser aqui: o jogo cria a janela antes de chamar DirectDrawCreate. */
        SetProcessDPIAware();
    }
    return TRUE;
}
