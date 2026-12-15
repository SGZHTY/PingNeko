#include "taskbar_dock.h"

#include <algorithm>
#include <iterator>

namespace {

bool ReadAdvDword(const wchar_t* valueName, DWORD& outVal) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced",
                      0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD sz = sizeof(outVal);
    LONG r = RegQueryValueExW(hKey, valueName, nullptr, nullptr, reinterpret_cast<LPBYTE>(&outVal), &sz);
    RegCloseKey(hKey);
    return (r == ERROR_SUCCESS);
}

bool IsWin11OrGreater() {
    // Win11 taskbar hosts Windows.UI.Composition.DesktopWindowContentBridge inside Shell_TrayWnd
    HWND tb = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tb) return false;
    return FindWindowExW(tb, nullptr, L"Windows.UI.Composition.DesktopWindowContentBridge", nullptr) != nullptr;
}

} // namespace

TaskbarInfo TaskbarDock::QueryTaskbar() {
    TaskbarInfo info;
    info.taskbarHwnd = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!info.taskbarHwnd || !IsWindow(info.taskbarHwnd)) {
        return info;
    }

    if (!GetWindowRect(info.taskbarHwnd, &info.taskbarRect)) {
        return info;
    }

    int tbW = info.taskbarRect.right - info.taskbarRect.left;
    int tbH = info.taskbarRect.bottom - info.taskbarRect.top;
    if (tbW <= 0 || tbH <= 0) {
        return info;
    }

    info.isHorizontal = (tbW >= tbH);
    info.dpi = GetDpiForWindow(info.taskbarHwnd);
    if (info.dpi == 0) info.dpi = 96;

    info.trayNotifyHwnd = FindWindowExW(info.taskbarHwnd, nullptr, L"TrayNotifyWnd", nullptr);
    if (info.trayNotifyHwnd) {
        GetWindowRect(info.trayNotifyHwnd, &info.trayNotifyRect);
    } else {
        info.trayNotifyRect = {info.taskbarRect.right, info.taskbarRect.top,
                               info.taskbarRect.right, info.taskbarRect.bottom};
    }

    info.taskListHwnd = FindWindowExW(info.taskbarHwnd, nullptr, L"ReBarWindow32", nullptr);
    if (info.taskListHwnd) {
        GetWindowRect(info.taskListHwnd, &info.taskListRect);
    }

    // Detect Windows 11 centered taskbar & Widgets (Weather) button visibility
    if (IsWin11OrGreater()) {
        DWORD al = 1;
        ReadAdvDword(L"TaskbarAl", al); // default 1 = centered on Win11
        info.isCentered = (al != 0);

        DWORD da = 1;
        ReadAdvDword(L"TaskbarDa", da); // default 1 = widgets button visible on left
        info.widgetsVisible = (da != 0);
    } else {
        info.isCentered = false;
        info.widgetsVisible = false;
    }

    info.valid = true;
    return info;
}

bool TaskbarDock::IsSystemLightTheme() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD val = 0;
    DWORD sz = sizeof(val);
    LONG res = RegQueryValueExW(hKey, L"SystemUsesLightTheme", nullptr, nullptr,
                                reinterpret_cast<LPBYTE>(&val), &sz);
    RegCloseKey(hKey);
    return (res == ERROR_SUCCESS && val != 0);
}

bool TaskbarDock::IsFullscreenAppCoveringTaskbar(const TaskbarInfo& tb, HWND selfHwnd) {
    if (!tb.valid) return false;
    HWND fg = GetForegroundWindow();
    if (!fg || fg == selfHwnd || fg == tb.taskbarHwnd) return false;

    wchar_t cls[64] = {};
    GetClassNameW(fg, cls, static_cast<int>(std::size(cls)));
    if (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0 ||
        wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0) {
        return false;
    }

    HMONITOR monTb = MonitorFromWindow(tb.taskbarHwnd, MONITOR_DEFAULTTOPRIMARY);
    HMONITOR monFg = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    if (monTb != monFg) return false;

    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(monTb, &mi)) return false;

    RECT fgRect = {};
    if (!GetWindowRect(fg, &fgRect)) return false;

    return (fgRect.left <= mi.rcMonitor.left &&
            fgRect.top <= mi.rcMonitor.top &&
            fgRect.right >= mi.rcMonitor.right &&
            fgRect.bottom >= mi.rcMonitor.bottom);
}

TaskbarAnchor TaskbarDock::ResolveAnchor(const TaskbarInfo& tb, TaskbarAnchor configured) {
    if (configured == TaskbarAnchor::Left || configured == TaskbarAnchor::Right) {
        return configured;
    }
    // On Win11 centered taskbar, left side has generous unobstructed space even with many open apps;
    // on left-aligned taskbar (Win10 or Win11 left), right side next to TrayNotifyWnd is open.
    return tb.isCentered ? TaskbarAnchor::Left : TaskbarAnchor::Right;
}

int TaskbarDock::DefaultOffsetDip(const TaskbarInfo& tb, TaskbarAnchor resolvedAnchor) {
    if (resolvedAnchor == TaskbarAnchor::Left) {
        // Leave clean space for Win11 Weather/Widgets chip on the far left when enabled
        return tb.widgetsVisible ? 128 : 10;
    }
    return 10;
}

int TaskbarDock::ComputeClampedOffset(const TaskbarInfo& tb, TaskbarAnchor resolvedAnchor, int widgetWidthPx, int desiredOffsetPx) {
    if (!tb.valid) return std::max(0, desiredOffsetPx);
    int trayLeft = (tb.trayNotifyRect.left > tb.taskbarRect.left &&
                    tb.trayNotifyRect.left <= tb.taskbarRect.right)
                       ? tb.trayNotifyRect.left
                       : tb.taskbarRect.right;

    int usableSpan = (trayLeft - tb.taskbarRect.left) - widgetWidthPx - 4;
    if (usableSpan < 4) usableSpan = 4;

    if (resolvedAnchor == TaskbarAnchor::Left) {
        return std::clamp(desiredOffsetPx, 4, usableSpan);
    }
    return std::clamp(desiredOffsetPx, 4, usableSpan);
}

POINT TaskbarDock::ComputeDockedScreenPos(const TaskbarInfo& tb, TaskbarAnchor resolvedAnchor,
                                          int widgetWidthPx, int widgetHeightPx, int offsetPx) {
    POINT pt = {0, 0};
    if (!tb.valid) return pt;

    int trayLeft = (tb.trayNotifyRect.left > tb.taskbarRect.left &&
                    tb.trayNotifyRect.left <= tb.taskbarRect.right)
                       ? tb.trayNotifyRect.left
                       : tb.taskbarRect.right;

    int clamped = ComputeClampedOffset(tb, resolvedAnchor, widgetWidthPx, offsetPx);
    if (resolvedAnchor == TaskbarAnchor::Left) {
        pt.x = tb.taskbarRect.left + clamped;
    } else {
        pt.x = trayLeft - clamped - widgetWidthPx;
        if (pt.x < tb.taskbarRect.left + 4) pt.x = tb.taskbarRect.left + 4;
    }

    int tbH = tb.taskbarRect.bottom - tb.taskbarRect.top;
    pt.y = tb.taskbarRect.top + std::max(0, (tbH - widgetHeightPx) / 2);
    return pt;
}

bool TaskbarDock::IsPointInTaskbar(const TaskbarInfo& tb, POINT screenPt, int padPx) {
    if (!tb.valid) return false;
    RECT r = tb.taskbarRect;
    r.left -= padPx;
    r.top -= padPx;
    r.right += padPx;
    r.bottom += padPx;
    return PtInRect(&r, screenPt) != FALSE;
}
