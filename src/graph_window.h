#pragma once

#include "history_buffer.h"

#include <windows.h>
#include <functional>
#include <string>

class GraphWindow {
public:
    GraphWindow();
    ~GraphWindow();

    GraphWindow(const GraphWindow&) = delete;
    GraphWindow& operator=(const GraphWindow&) = delete;

    bool Initialize(HINSTANCE hInst, const HistoryBuffer* history,
                    std::function<void()> onQuickSpeedTest);
    void ToggleNear(RECT anchorScreenRect, bool lightTheme, UINT dpi);
    void ShowNear(RECT anchorScreenRect, bool lightTheme, UINT dpi);
    void Hide();
    bool IsVisible() const;

    void UpdateContext(const std::wstring& nicName, const std::wstring& proxyDesc,
                       bool speedTestRunning, bool lightTheme);
    void RequestRepaint();

private:
    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void PaintWindow(HDC hdc);
    int Scale(int dip) const;
    void PlaceNearAnchor(RECT anchorScreenRect);

    HINSTANCE hInst_ = nullptr;
    HWND hwnd_ = nullptr;
    const HistoryBuffer* history_ = nullptr;
    std::function<void()> onQuickSpeedTest_;

    UINT dpi_ = 96;
    bool lightTheme_ = false;
    int windowSec_ = 60; // 60 (1m), 180 (3m), or 600 (10m)

    std::wstring nicName_;
    std::wstring proxyDesc_;
    bool speedTestRunning_ = false;

    // Interactive regions & hover crosshair
    RECT rcTitleBar_ = {};
    RECT rcBtn1m_ = {};
    RECT rcBtn3m_ = {};
    RECT rcBtn10m_ = {};
    RECT rcBtnTest_ = {};
    RECT rcBtnClose_ = {};
    RECT rcSpeedPlot_ = {};
    RECT rcLatPlot_ = {};

    bool mouseInside_ = false;
    POINT mousePos_ = {-1, -1};
};
