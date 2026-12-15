#pragma once

#include "config.h"
#include <windows.h>

struct TaskbarInfo {
    HWND taskbarHwnd = nullptr;
    HWND trayNotifyHwnd = nullptr;
    HWND taskListHwnd = nullptr;
    RECT taskbarRect = {};
    RECT trayNotifyRect = {};
    RECT taskListRect = {};
    UINT dpi = 96;
    bool valid = false;
    bool isHorizontal = true;
    bool isCentered = true;
    bool widgetsVisible = false;
};

class TaskbarDock {
public:
    static TaskbarInfo QueryTaskbar();
    static bool IsSystemLightTheme();
    static bool IsFullscreenAppCoveringTaskbar(const TaskbarInfo& tb, HWND selfHwnd);
    static TaskbarAnchor ResolveAnchor(const TaskbarInfo& tb, TaskbarAnchor configured);
    static int DefaultOffsetDip(const TaskbarInfo& tb, TaskbarAnchor resolvedAnchor);
    static int ComputeClampedOffset(const TaskbarInfo& tb, TaskbarAnchor resolvedAnchor, int widgetWidthPx, int desiredOffsetPx);
    static POINT ComputeDockedScreenPos(const TaskbarInfo& tb, TaskbarAnchor resolvedAnchor, int widgetWidthPx, int widgetHeightPx, int offsetPx);
    static bool IsPointInTaskbar(const TaskbarInfo& tb, POINT screenPt, int padPx = 0);
};
