#include "overlay_window.h"

#include <winsock2.h>
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

#include <string>

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR lpCmdLine, int) {
    // Enable Per-Monitor-V2 DPI awareness programmatically in addition to manifest
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // If relaunching elevated, briefly wait for the previous non-elevated instance to release mutex
    const bool waitPrev = (lpCmdLine && wcsstr(lpCmdLine, L"--wait-prev") != nullptr);
    HANDLE hMutex = nullptr;
    for (int attempt = 0; attempt < (waitPrev ? 25 : 1); ++attempt) {
        hMutex = CreateMutexW(nullptr, TRUE, L"Local\\PingNeko_SingleInstance_Mutex");
        if (hMutex && GetLastError() != ERROR_ALREADY_EXISTS) {
            break;
        }
        if (hMutex) {
            CloseHandle(hMutex);
            hMutex = nullptr;
        }
        if (waitPrev) Sleep(150);
    }

    if (!hMutex) {
        return 0;
    }

    WSADATA wsa = {};
    WSAStartup(MAKEWORD(2, 2), &wsa);

    Gdiplus::GdiplusStartupInput gdipIn;
    ULONG_PTR gdipToken = 0;
    if (Gdiplus::GdiplusStartup(&gdipToken, &gdipIn, nullptr) != Gdiplus::Ok) {
        WSACleanup();
        CloseHandle(hMutex);
        return 1;
    }

    int exitCode = 0;
    {
        OverlayWindow app;
        if (app.Create(hInstance)) {
            exitCode = app.RunMessageLoop();
        } else {
            exitCode = 1;
        }
    }

    Gdiplus::GdiplusShutdown(gdipToken);
    WSACleanup();
    CloseHandle(hMutex);
    return exitCode;
}
