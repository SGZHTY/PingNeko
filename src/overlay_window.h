#pragma once

#include "config.h"
#include "graph_window.h"
#include "history_buffer.h"
#include "latency_probe.h"
#include "neko_renderer.h"
#include "net_monitor.h"
#include "proxy_monitor.h"
#include "taskbar_dock.h"

#include <windows.h>
#include <shellapi.h>

#include <memory>
#include <string>

class OverlayWindow {
public:
    OverlayWindow();
    ~OverlayWindow();

    bool Create(HINSTANCE hInstance);
    int RunMessageLoop();

private:
    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    // Lifecycle & mode transitions
    void ApplyCurrentMode(bool initialPlacement);
    void SwitchToTaskbar(bool saveConfig, int customOffsetPx = -1);
    void SwitchToFloating(int screenX, int screenY, bool saveConfig);
    void UpdateDockedGeometry();
    void ClampFloatingPosition(int& x, int& y);
    SIZE ComputeDesiredSizePx() const;
    int Scale(int dip) const;

    // Telemetry & rendering
    void OnMetricsTimer();
    void OnAnimTimer();
    NekoRenderState ComputeNekoState() const;
    void RenderLayered();
    void UpdateTrayTooltip();

    // Tray & menus
    void AddTrayIcon();
    void RemoveTrayIcon();
    HICON CreateProgrammaticTrayIcon();
    void ShowContextMenu(POINT screenPt);
    void OnMenuCommand(UINT cmdId);
    void ToggleGraphWindow();
    void TriggerQuickSpeedTest();
    void RelaunchAsAdmin();

    HINSTANCE hInst_ = nullptr;
    HWND hwnd_ = nullptr;
    UINT taskbarCreatedMsg_ = 0;

    AppConfig cfg_;
    TaskbarInfo tbInfo_;
    UINT dpi_ = 96;
    bool lightTheme_ = false;
    bool usingChildDock_ = false; // Uses native SetParent if visible; falls back to anchored overlay if needed

    // Current window screen geometry
    int winX_ = 100;
    int winY_ = 100;
    int winW_ = 240;
    int winH_ = 48;

    // Dragging & hover state
    bool isDragging_ = false;
    bool isHovering_ = false;
    bool hoverDockZone_ = false; // Floating window dragged over taskbar -> highlight dock snap
    bool hiddenByFullscreen_ = false;
    POINT dragGrabOffset_ = {0, 0};
    POINT dragDownScreenPt_ = {0, 0};
    RECT rcNekoLocal_ = {};

    // Neko mascot animation & poke easter egg
    float nekoAnimPhase_ = 0.0f;
    float nekoBlinkAmount_ = 0.0f;
    uint64_t nextBlinkTickMs_ = 0;
    uint64_t blinkEndTickMs_ = 0;
    uint64_t manualLaserUntilMs_ = 0;
    bool animTimerRunning_ = false;

    // Telemetry engines & latest snapshots
    PhysicalNetMonitor netMon_;
    ProxyNetMonitor proxyMon_;
    LatencyProber prober_;
    HistoryBuffer history_{600}; // Continuous 10-minute 1Hz history from startup
    GraphWindow graphWnd_;

    NicSample lastNic_;
    ProxySample lastProxy_;
    LatencySnapshot lastLatency_;
    std::unique_ptr<SpeedTestReport> pendingReport_;

    // Tray icon
    NOTIFYICONDATAW nid_ = {};
    HICON trayIcon_ = nullptr;
    bool trayAdded_ = false;
};
