#include "overlay_window.h"

#include <objidl.h>
#include <gdiplus.h>
#include <shlwapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <vector>

namespace {

constexpr wchar_t kWndClassName[] = L"PingNekoOverlayWindowClass";
constexpr UINT_PTR kTimerMetricsId = 1001;
constexpr UINT_PTR kTimerTaskbarWatchId = 1002;
constexpr UINT_PTR kTimerAnimId = 1003;
constexpr UINT kMsgTrayCallback = WM_APP + 101;
constexpr UINT kMsgSpeedTestDone = WM_APP + 102;

enum MenuCmd : UINT {
    IDM_TOGGLE_GRAPH = 2000,
    IDM_TOGGLE_MODE = 2001,
    IDM_ANCHOR_AUTO,
    IDM_ANCHOR_LEFT,
    IDM_ANCHOR_RIGHT,
    IDM_LOCK_POS,
    IDM_SHOW_LATENCY,
    IDM_SHOW_NEKO,
    IDM_TEST_LASER,
    IDM_FLOAT_TOPMOST,
    IDM_HIDE_FULLSCREEN,
    IDM_QUICK_SPEEDTEST,
    IDM_RELAUNCH_ADMIN,
    IDM_AUTOSTART,
    IDM_OPEN_CONFIG,
    IDM_RELOAD_CONFIG,
    IDM_RESET_TO_TASKBAR,
    IDM_EXIT,
    IDM_NIC_AUTO = 3000,
    IDM_NIC_BASE = 3001 // 3001..3050 reserved for physical NICs
};

std::wstring FormatRateCompact(double bytesPerSec) {
    if (bytesPerSec < 0.0) bytesPerSec = 0.0;
    wchar_t buf[32];
    if (bytesPerSec < 1024.0) {
        swprintf(buf, std::size(buf), L"%.0fB", bytesPerSec);
    } else if (bytesPerSec < 1024.0 * 1024.0) {
        double kb = bytesPerSec / 1024.0;
        if (kb < 10.0) swprintf(buf, std::size(buf), L"%.1fK", kb);
        else swprintf(buf, std::size(buf), L"%.0fK", kb);
    } else if (bytesPerSec < 1024.0 * 1024.0 * 1024.0) {
        double mb = bytesPerSec / (1024.0 * 1024.0);
        if (mb < 10.0) swprintf(buf, std::size(buf), L"%.2fM", mb);
        else swprintf(buf, std::size(buf), L"%.1fM", mb);
    } else {
        double gb = bytesPerSec / (1024.0 * 1024.0 * 1024.0);
        swprintf(buf, std::size(buf), L"%.2fG", gb);
    }
    return buf;
}

std::wstring FormatSpeedReportRate(double bytesPerSec) {
    double mbs = bytesPerSec / 1048576.0;
    double mbps = bytesPerSec * 8.0 / 1000000.0;
    wchar_t buf[64];
    if (mbs >= 1.0) {
        swprintf(buf, std::size(buf), L"%.2f MB/s (%.1f Mbps)", mbs, mbps);
    } else {
        swprintf(buf, std::size(buf), L"%.0f KB/s (%.2f Mbps)", bytesPerSec / 1024.0, mbps);
    }
    return buf;
}

void AddRoundedRectPath(Gdiplus::GraphicsPath& path, Gdiplus::RectF r, float radius) {
    float d = radius * 2.0f;
    if (d > r.Width) d = r.Width;
    if (d > r.Height) d = r.Height;
    path.AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y, d, d, 270.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0.0f, 90.0f);
    path.AddArc(r.X, r.Y + r.Height - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

Gdiplus::Color LatencyColor(int ms, bool isProxy, bool lightTheme) {
    if (ms == -2) return lightTheme ? Gdiplus::Color(150, 120, 125, 135) : Gdiplus::Color(150, 140, 148, 160);
    if (ms < 0) return Gdiplus::Color(255, 244, 88, 96);     // Red (timeout)
    const int greenMax = isProxy ? 150 : 80;
    const int amberMax = isProxy ? 350 : 200;
    if (ms < greenMax) return Gdiplus::Color(255, 56, 211, 132);   // Green
    if (ms < amberMax) return Gdiplus::Color(255, 245, 194, 66);   // Amber
    return Gdiplus::Color(255, 244, 108, 92);                      // Coral-red
}

} // namespace

OverlayWindow::OverlayWindow() = default;

OverlayWindow::~OverlayWindow() {
    prober_.Stop();
    proxyMon_.Stop();
    netMon_.Shutdown();
    RemoveTrayIcon();
    if (trayIcon_) {
        DestroyIcon(trayIcon_);
        trayIcon_ = nullptr;
    }
}

int OverlayWindow::Scale(int dip) const {
    return MulDiv(dip, static_cast<int>(dpi_), 96);
}

SIZE OverlayWindow::ComputeDesiredSizePx() const {
    const bool showLat = cfg_.showLatency;
    const int nekoDipW = cfg_.showNeko ? 44 : 0;

    // Tight, balanced Win11 Fluent proportions:
    // Pad + [Neko(44)] + Badge(28) + Gap(6) + Dn(48) + Gap(4) + Up(48) + [Gap(6) + Lat(44)] + Pad
    int dipW = 0;
    int dipH = 0;
    if (cfg_.mode == DisplayMode::Taskbar) {
        dipW = 14 + nekoDipW + 28 + 6 + 48 + 4 + 48 + (showLat ? 50 : 0);
        dipH = tbInfo_.valid ? MulDiv(tbInfo_.taskbarRect.bottom - tbInfo_.taskbarRect.top, 96, static_cast<int>(dpi_)) : 48;
        dipH = std::clamp(dipH, 36, 64);
    } else {
        dipW = 24 + nekoDipW + 28 + 6 + 48 + 4 + 48 + (showLat ? 50 : 0);
        dipH = 54;
    }
    return {Scale(dipW), Scale(dipH)};
}

bool OverlayWindow::Create(HINSTANCE hInstance) {
    hInst_ = hInstance;
    cfg_ = ConfigManager::Load();
    tbInfo_ = TaskbarDock::QueryTaskbar();
    dpi_ = tbInfo_.valid ? tbInfo_.dpi : 96;
    lightTheme_ = TaskbarDock::IsSystemLightTheme();

    taskbarCreatedMsg_ = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = StaticWndProc;
    wc.hInstance = hInst_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kWndClassName;
    if (!RegisterClassExW(&wc)) {
        return false;
    }

    SIZE sz = ComputeDesiredSizePx();
    winW_ = sz.cx;
    winH_ = sz.cy;

    // Start as layered topmost tool window; ApplyCurrentMode will place/dock properly.
    DWORD exStyle = WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE;
    DWORD style = WS_POPUP;

    hwnd_ = CreateWindowExW(exStyle, kWndClassName, L"PingNeko", style,
                            0, 0, winW_, winH_,
                            nullptr, nullptr, hInst_, this);
    if (!hwnd_) {
        return false;
    }

    // Start telemetry monitors
    netMon_.Initialize();
    proxyMon_.Configure(cfg_.clashApiUrl, cfg_.clashApiSecret,
                        ConfigManager::ParseProcessPatterns(cfg_.proxyProcesses));
    proxyMon_.Start();
    prober_.Configure(cfg_.directProbeHost, cfg_.directProbePort,
                      cfg_.proxyProbeUrl, cfg_.probeIntervalSec, cfg_.showLatency);
    prober_.Start();

    graphWnd_.Initialize(hInst_, &history_, [this]() { TriggerQuickSpeedTest(); });

    AddTrayIcon();
    ApplyCurrentMode(true);
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    RenderLayered();

    SetTimer(hwnd_, kTimerMetricsId, 1000, nullptr);
    SetTimer(hwnd_, kTimerTaskbarWatchId, 500, nullptr);
    nextBlinkTickMs_ = GetTickCount64() + 3500;
    return true;
}

int OverlayWindow::RunMessageLoop() {
    MSG msg = {};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

void OverlayWindow::ApplyCurrentMode(bool initialPlacement) {
    tbInfo_ = TaskbarDock::QueryTaskbar();
    if (tbInfo_.valid) dpi_ = tbInfo_.dpi;
    lightTheme_ = TaskbarDock::IsSystemLightTheme();

    if (cfg_.mode == DisplayMode::Taskbar && tbInfo_.valid) {
        SwitchToTaskbar(false);
    } else {
        int fx = cfg_.floatX;
        int fy = cfg_.floatY;
        if (fx < 0 || fy < 0) {
            RECT wa = {};
            SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
            SIZE sz = ComputeDesiredSizePx();
            fx = wa.right - sz.cx - Scale(24);
            fy = wa.bottom - sz.cy - Scale(24);
        }
        SwitchToFloating(fx, fy, initialPlacement);
    }
}

void OverlayWindow::SwitchToTaskbar(bool saveConfig, int customOffsetPx) {
    cfg_.mode = DisplayMode::Taskbar;
    hoverDockZone_ = false;
    tbInfo_ = TaskbarDock::QueryTaskbar();
    if (tbInfo_.valid) dpi_ = tbInfo_.dpi;

    SIZE sz = ComputeDesiredSizePx();
    winW_ = sz.cx;
    winH_ = sz.cy;

    // On Windows 11 24H2/25H2 (Build 26100+), Shell_TrayWnd hosts a full-size DirectComposition
    // XAML Island (DesktopWindowContentBridge) that can cover GDI/Layered WS_CHILD windows.
    // Anchoring as a topmost WS_POPUP pinned strictly to the taskbar rect (and auto-hiding
    // behind fullscreen apps) guarantees 100% visibility, native transparency over Mica/Acrylic,
    // and tear-free drag-out transitions on both Windows 10 and Windows 11 26200+.
    usingChildDock_ = false;
    if (GetParent(hwnd_) != nullptr) {
        SetParent(hwnd_, nullptr);
    }

    LONG_PTR style = GetWindowLongPtrW(hwnd_, GWL_STYLE);
    style = (style & ~WS_CHILD) | WS_POPUP;
    SetWindowLongPtrW(hwnd_, GWL_STYLE, style);

    LONG_PTR exStyle = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
    exStyle |= (WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE);
    SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, exStyle);

    TaskbarAnchor anchor = TaskbarDock::ResolveAnchor(tbInfo_, cfg_.taskbarAnchor);
    int offsetDip = (cfg_.taskbarOffsetX >= 0) ? cfg_.taskbarOffsetX : TaskbarDock::DefaultOffsetDip(tbInfo_, anchor);
    int offsetPx = (customOffsetPx >= 0) ? customOffsetPx : Scale(offsetDip);
    offsetPx = TaskbarDock::ComputeClampedOffset(tbInfo_, anchor, winW_, offsetPx);
    if (customOffsetPx >= 0 || cfg_.taskbarOffsetX >= 0) {
        cfg_.taskbarOffsetX = MulDiv(offsetPx, 96, static_cast<int>(dpi_));
    }

    POINT pos = TaskbarDock::ComputeDockedScreenPos(tbInfo_, anchor, winW_, winH_, offsetPx);
    winX_ = pos.x;
    winY_ = pos.y;

    SetWindowPos(hwnd_, HWND_TOPMOST, winX_, winY_, winW_, winH_,
                 SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    RenderLayered();

    if (saveConfig) {
        ConfigManager::Save(cfg_);
    }
}

void OverlayWindow::SwitchToFloating(int screenX, int screenY, bool saveConfig) {
    cfg_.mode = DisplayMode::Floating;
    usingChildDock_ = false;
    if (GetParent(hwnd_) != nullptr) {
        SetParent(hwnd_, nullptr);
    }

    SIZE sz = ComputeDesiredSizePx();
    winW_ = sz.cx;
    winH_ = sz.cy;

    ClampFloatingPosition(screenX, screenY);
    winX_ = screenX;
    winY_ = screenY;
    cfg_.floatX = winX_;
    cfg_.floatY = winY_;

    LONG_PTR style = GetWindowLongPtrW(hwnd_, GWL_STYLE);
    style = (style & ~WS_CHILD) | WS_POPUP;
    SetWindowLongPtrW(hwnd_, GWL_STYLE, style);

    LONG_PTR exStyle = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
    exStyle |= (WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
    if (cfg_.floatTopMost) exStyle |= WS_EX_TOPMOST;
    else exStyle &= ~WS_EX_TOPMOST;
    SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, exStyle);

    HWND zInsert = cfg_.floatTopMost ? HWND_TOPMOST : HWND_NOTOPMOST;
    SetWindowPos(hwnd_, zInsert, winX_, winY_, winW_, winH_,
                 SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    RenderLayered();

    if (saveConfig) {
        ConfigManager::Save(cfg_);
    }
}

void OverlayWindow::ClampFloatingPosition(int& x, int& y) {
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw <= 0 || vh <= 0) return;

    int margin = Scale(24);
    x = std::clamp(x, vx - winW_ + margin, vx + vw - margin);
    y = std::clamp(y, vy, vy + vh - margin);
}

void OverlayWindow::UpdateDockedGeometry() {
    if (cfg_.mode != DisplayMode::Taskbar || isDragging_) return;

    TaskbarInfo tb = TaskbarDock::QueryTaskbar();
    if (!tb.valid) return;
    tbInfo_ = tb;
    dpi_ = tb.dpi;

    bool shouldHide = cfg_.hideOnFullscreen && TaskbarDock::IsFullscreenAppCoveringTaskbar(tbInfo_, hwnd_);
    if (shouldHide) {
        if (!hiddenByFullscreen_) {
            hiddenByFullscreen_ = true;
            ShowWindow(hwnd_, SW_HIDE);
        }
        return;
    } else if (hiddenByFullscreen_) {
        hiddenByFullscreen_ = false;
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    }

    SIZE sz = ComputeDesiredSizePx();
    TaskbarAnchor anchor = TaskbarDock::ResolveAnchor(tbInfo_, cfg_.taskbarAnchor);
    int offsetDip = (cfg_.taskbarOffsetX >= 0) ? cfg_.taskbarOffsetX : TaskbarDock::DefaultOffsetDip(tbInfo_, anchor);
    int offsetPx = TaskbarDock::ComputeClampedOffset(tbInfo_, anchor, sz.cx, Scale(offsetDip));
    POINT pos = TaskbarDock::ComputeDockedScreenPos(tbInfo_, anchor, sz.cx, sz.cy, offsetPx);

    bool changed = (pos.x != winX_ || pos.y != winY_ || sz.cx != winW_ || sz.cy != winH_);
    winX_ = pos.x;
    winY_ = pos.y;
    winW_ = sz.cx;
    winH_ = sz.cy;

    // Keep above taskbar whenever taskbar itself is clicked or refreshed
    SetWindowPos(hwnd_, HWND_TOPMOST, winX_, winY_, winW_, winH_, SWP_NOACTIVATE);
    if (changed) {
        RenderLayered();
    }
}

NekoRenderState OverlayWindow::ComputeNekoState() const {
    NekoRenderState st;
    st.animPhase = nekoAnimPhase_;
    st.blinkAmount = nekoBlinkAmount_;
    st.lightTheme = lightTheme_;

    const uint64_t now = GetTickCount64();
    const double peakRate = std::max(lastNic_.rxBytesPerSec, lastProxy_.rxBytesPerSec);
    st.proxyDominant = (lastProxy_.mode != ProxyEngineMode::NotFound &&
                        lastProxy_.rxBytesPerSec > 80.0 * 1024.0 &&
                        lastProxy_.rxBytesPerSec >= lastNic_.rxBytesPerSec * 0.45);

    if (now < manualLaserUntilMs_) {
        st.mood = NekoMood::Laser;
        st.laserPower = 0.95f;
        return st;
    }

    // High throughput -> FULL LASER CANNON! (starts at 1.0 MB/s, scales up to 8 MB/s)
    if (peakRate >= 1024.0 * 1024.0) {
        st.mood = NekoMood::Laser;
        double norm = (peakRate - 1024.0 * 1024.0) / (7.0 * 1024.0 * 1024.0);
        st.laserPower = static_cast<float>(std::clamp(0.42 + norm * 0.58, 0.42, 1.0));
        return st;
    }

    // Medium throughput -> Charging up!
    if (peakRate >= 150.0 * 1024.0) {
        st.mood = NekoMood::Charging;
        st.laserPower = static_cast<float>(std::clamp(peakRate / (1024.0 * 1024.0), 0.15, 1.0));
        return st;
    }

    // Offline / timeout -> X_X knocked out face
    bool directDead = (lastLatency_.directMs == -1);
    bool proxyDead = (lastLatency_.systemProxyEnabled && lastLatency_.proxyMs == -1);
    if (directDead || proxyDead) {
        st.mood = NekoMood::Dead;
        return st;
    }

    // High latency / lag -> Dizzy spiral eyes + sweat drop
    bool highLat = (lastLatency_.directMs >= 150) ||
                   (lastLatency_.systemProxyEnabled && lastLatency_.proxyMs >= 350);
    if (highLat) {
        st.mood = NekoMood::Dizzy;
        return st;
    }

    st.mood = NekoMood::Idle;
    return st;
}

void OverlayWindow::OnAnimTimer() {
    if (!cfg_.showNeko || hiddenByFullscreen_) {
        if (animTimerRunning_) {
            KillTimer(hwnd_, kTimerAnimId);
            animTimerRunning_ = false;
        }
        return;
    }

    const uint64_t now = GetTickCount64();
    nekoAnimPhase_ += 0.34f;
    if (nekoAnimPhase_ > 6283.0f) nekoAnimPhase_ -= 6283.0f;

    // Natural occasional eye blink
    if (now >= nextBlinkTickMs_ && blinkEndTickMs_ == 0) {
        blinkEndTickMs_ = now + 220;
    }
    if (blinkEndTickMs_ > 0) {
        if (now < blinkEndTickMs_) {
            nekoBlinkAmount_ = 1.0f;
        } else {
            nekoBlinkAmount_ = 0.0f;
            blinkEndTickMs_ = 0;
            nextBlinkTickMs_ = now + 3600 + (now % 2400);
        }
    }

    NekoRenderState st = ComputeNekoState();
    bool needsActiveAnim = (st.mood == NekoMood::Laser ||
                            st.mood == NekoMood::Charging ||
                            st.mood == NekoMood::Dizzy ||
                            blinkEndTickMs_ > 0);
    RenderLayered();

    if (!needsActiveAnim && animTimerRunning_) {
        KillTimer(hwnd_, kTimerAnimId);
        animTimerRunning_ = false;
    }
}

void OverlayWindow::OnMetricsTimer() {
    lastNic_ = netMon_.Sample(cfg_.selectedNic);
    lastProxy_ = proxyMon_.Sample();
    lastLatency_ = prober_.GetSnapshot();

    // Trigger natural blink periodically & spin up 60ms animation timer only when active
    if (cfg_.showNeko) {
        const uint64_t now = GetTickCount64();
        if (now >= nextBlinkTickMs_ && blinkEndTickMs_ == 0) {
            blinkEndTickMs_ = now + 220;
        }
        NekoRenderState st = ComputeNekoState();
        bool wantAnim = (st.mood == NekoMood::Laser ||
                         st.mood == NekoMood::Charging ||
                         st.mood == NekoMood::Dizzy ||
                         blinkEndTickMs_ > 0);
        if (wantAnim && !animTimerRunning_) {
            SetTimer(hwnd_, kTimerAnimId, 60, nullptr);
            animTimerRunning_ = true;
        }
    }

    // Always append to continuous background ring buffer so opening the chart
    // immediately shows prior history (up to 10 minutes) without needing to stay open.
    HistoryPoint hp;
    hp.tickMs = GetTickCount64();
    hp.netRx = lastNic_.rxBytesPerSec;
    hp.netTx = lastNic_.txBytesPerSec;
    hp.vpnRx = lastProxy_.rxBytesPerSec;
    hp.vpnTx = lastProxy_.txBytesPerSec;
    hp.vpnSplit = lastProxy_.hasSplitUpDown;
    hp.directMs = lastLatency_.directMs;
    hp.proxyMs = lastLatency_.proxyMs;
    history_.Push(hp);

    // If mode size changed (e.g., latency toggle or DPI change), resize cleanly
    SIZE desired = ComputeDesiredSizePx();
    if (desired.cx != winW_ || desired.cy != winH_) {
        winW_ = desired.cx;
        winH_ = desired.cy;
        if (cfg_.mode == DisplayMode::Taskbar && !isDragging_) {
            UpdateDockedGeometry();
        }
    }

    RenderLayered();
    UpdateTrayTooltip();

    if (graphWnd_.IsVisible()) {
        std::wstring pDesc = lastProxy_.processName.empty() ? L"未检测到代理" : lastProxy_.processName;
        graphWnd_.UpdateContext(lastNic_.activeNicName, pDesc, prober_.IsSpeedTestRunning(), lightTheme_);
        graphWnd_.RequestRepaint();
    }
}

void OverlayWindow::RenderLayered() {
    if (!hwnd_ || winW_ <= 0 || winH_ <= 0) return;

    HDC hdcScreen = GetDC(nullptr);
    HDC hdcMem = CreateCompatibleDC(hdcScreen);

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = winW_;
    bmi.bmiHeader.biHeight = -winH_; // top-down DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP hBmp = CreateDIBSection(hdcMem, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hBmp) {
        DeleteDC(hdcMem);
        ReleaseDC(nullptr, hdcScreen);
        return;
    }

    HGDIOBJ oldBmp = SelectObject(hdcMem, hBmp);

    {
        Gdiplus::Graphics g(hdcMem);
        g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));

        const bool isTaskbar = (cfg_.mode == DisplayMode::Taskbar);
        const bool light = lightTheme_;

        // 1. Background surface
        if (isTaskbar) {
            // Alpha=1 invisible hit-test surface so the entire taskbar widget is easy to drag/click
            Gdiplus::RectF bgRect(1.0f, static_cast<float>(Scale(4)),
                                  static_cast<float>(winW_ - 2),
                                  static_cast<float>(winH_ - Scale(8)));
            Gdiplus::GraphicsPath p;
            AddRoundedRectPath(p, bgRect, static_cast<float>(Scale(6)));

            BYTE bgAlpha = isHovering_ ? (light ? 30 : 28) : 1;
            Gdiplus::Color fill = light
                                      ? Gdiplus::Color(bgAlpha, 255, 255, 255)
                                      : Gdiplus::Color(bgAlpha, 255, 255, 255);
            Gdiplus::SolidBrush br(fill);
            g.FillPath(&br, &p);

            if (isHovering_) {
                Gdiplus::Pen borderPen(light ? Gdiplus::Color(48, 0, 0, 0)
                                             : Gdiplus::Color(45, 255, 255, 255),
                                       1.0f);
                g.DrawPath(&borderPen, &p);
            }
        } else {
            // Floating frosted rounded card
            Gdiplus::RectF card(1.0f, 1.0f, static_cast<float>(winW_ - 2), static_cast<float>(winH_ - 2));
            Gdiplus::GraphicsPath p;
            AddRoundedRectPath(p, card, static_cast<float>(Scale(10)));

            BYTE alpha = static_cast<BYTE>(std::clamp(cfg_.opacityPercent * 255 / 100, 128, 252));
            Gdiplus::Color fill = light
                                      ? Gdiplus::Color(alpha, 246, 248, 252)
                                      : Gdiplus::Color(alpha, 22, 25, 32);
            Gdiplus::SolidBrush br(fill);
            g.FillPath(&br, &p);

            // Highlight border blue when hovering over taskbar dock snap zone
            Gdiplus::Color borderCol = hoverDockZone_
                                           ? Gdiplus::Color(245, 76, 194, 255)
                                           : (light ? Gdiplus::Color(90, 0, 0, 0)
                                                    : Gdiplus::Color(70, 255, 255, 255));
            Gdiplus::Pen borderPen(borderCol, hoverDockZone_ ? 2.0f : 1.0f);
            g.DrawPath(&borderPen, &p);

            // Subtle 6-dot drag grip on the left side of floating card
            Gdiplus::SolidBrush gripBr(light ? Gdiplus::Color(95, 60, 70, 85)
                                             : Gdiplus::Color(95, 195, 205, 220));
            float gx = static_cast<float>(Scale(7));
            float gyCenter = winH_ * 0.5f;
            float dotR = std::max(1.2f, Scale(1) * 1.1f);
            for (int r = -1; r <= 1; ++r) {
                for (int c = 0; c < 2; ++c) {
                    float dx = gx + c * static_cast<float>(Scale(4));
                    float dy = gyCenter + r * static_cast<float>(Scale(5));
                    g.FillEllipse(&gripBr, dx - dotR * 0.5f, dy - dotR * 0.5f, dotR, dotR);
                }
            }
        }

        // 2. Typography & colors
        Gdiplus::FontFamily uiFamily(L"Segoe UI");
        Gdiplus::FontFamily monoFamily(L"Consolas");

        float badgeFontSize = static_cast<float>(Scale(9));
        float numFontSize = static_cast<float>(Scale(10));
        Gdiplus::Font badgeFont(&uiFamily, badgeFontSize, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font numFont(&monoFamily, numFontSize, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font latFont(&monoFamily, static_cast<float>(Scale(9)), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);

        Gdiplus::Color textPrimary = light ? Gdiplus::Color(250, 24, 28, 36) : Gdiplus::Color(248, 240, 244, 250);
        Gdiplus::Color textMuted = light ? Gdiplus::Color(200, 95, 105, 120) : Gdiplus::Color(195, 155, 165, 180);
        Gdiplus::Color netBadgeBg = light ? Gdiplus::Color(35, 0, 120, 212) : Gdiplus::Color(55, 56, 178, 255);
        Gdiplus::Color netBadgeFg = light ? Gdiplus::Color(255, 0, 95, 184) : Gdiplus::Color(255, 118, 208, 255);

        bool proxyActive = (lastProxy_.mode != ProxyEngineMode::NotFound);
        Gdiplus::Color vpnBadgeBg = proxyActive
                                        ? (light ? Gdiplus::Color(35, 124, 58, 237) : Gdiplus::Color(58, 168, 116, 255))
                                        : (light ? Gdiplus::Color(25, 110, 118, 130) : Gdiplus::Color(38, 130, 138, 150));
        Gdiplus::Color vpnBadgeFg = proxyActive
                                        ? (light ? Gdiplus::Color(255, 109, 40, 217) : Gdiplus::Color(255, 198, 164, 255))
                                        : textMuted;

        Gdiplus::Color downArrowCol = light ? Gdiplus::Color(255, 14, 148, 86) : Gdiplus::Color(255, 84, 224, 154);
        Gdiplus::Color upArrowCol = light ? Gdiplus::Color(255, 202, 105, 16) : Gdiplus::Color(255, 255, 182, 92);

        Gdiplus::SolidBrush primaryBr(textPrimary);
        Gdiplus::SolidBrush mutedBr(textMuted);
        Gdiplus::SolidBrush downBr(downArrowCol);
        Gdiplus::SolidBrush upBr(upArrowCol);

        Gdiplus::StringFormat sfCenter;
        sfCenter.SetAlignment(Gdiplus::StringAlignmentCenter);
        sfCenter.SetLineAlignment(Gdiplus::StringAlignmentCenter);

        Gdiplus::StringFormat sfLeft;
        sfLeft.SetAlignment(Gdiplus::StringAlignmentNear);
        sfLeft.SetLineAlignment(Gdiplus::StringAlignmentCenter);

        Gdiplus::StringFormat sfRight;
        sfRight.SetAlignment(Gdiplus::StringAlignmentFar);
        sfRight.SetLineAlignment(Gdiplus::StringAlignmentCenter);

        const float baseLeftPad = static_cast<float>(isTaskbar ? Scale(6) : Scale(16));
        const float nekoW = cfg_.showNeko ? static_cast<float>(Scale(42)) : 0.0f;
        const float nekoGap = cfg_.showNeko ? static_cast<float>(Scale(2)) : 0.0f;
        const float leftPad = baseLeftPad + nekoW + nekoGap;
        const float rowH = static_cast<float>(Scale(18));
        const float rowGap = static_cast<float>(Scale(2));
        const float totalContentH = rowH * 2.0f + rowGap;
        const float yRow1 = (winH_ - totalContentH) * 0.5f;
        const float yRow2 = yRow1 + rowH + rowGap;

        // Compute Neko mascot box & draw laser beam layer FIRST (behind text for readability),
        // then draw the Neko mascot face on top of the cannon origin!
        NekoRenderState nekoSt = ComputeNekoState();
        if (cfg_.showNeko) {
            float nekoH = static_cast<float>(winH_ - Scale(4));
            Gdiplus::RectF nekoBox(baseLeftPad, static_cast<float>(Scale(2)), nekoW, nekoH);
            rcNekoLocal_ = {
                static_cast<LONG>(nekoBox.X), static_cast<LONG>(nekoBox.Y),
                static_cast<LONG>(nekoBox.X + nekoBox.Width), static_cast<LONG>(nekoBox.Y + nekoBox.Height)
            };

            // Exact mouth origin shared with DrawNekoFace so the laser shoots strictly from the mouth!
            float beamMouthX = 0.0f, beamMouthY = 0.0f;
            NekoRenderer::GetMouthOrigin(nekoBox, nekoSt, beamMouthX, beamMouthY);
            NekoRenderer::DrawLaserBeamLayer(g, beamMouthX, beamMouthY,
                                             static_cast<float>(winW_ - Scale(4)),
                                             static_cast<float>(dpi_) / 96.0f, nekoSt);

            float actualMx = 0.0f, actualMy = 0.0f;
            NekoRenderer::DrawNekoFace(g, nekoBox, nekoSt, actualMx, actualMy);
        } else {
            rcNekoLocal_ = {0, 0, 0, 0};
        }

        // Subtle dark text shadow when laser cannon is blasting so digits pop with 100% clarity
        const bool laserTextBoost = (cfg_.showNeko && nekoSt.mood == NekoMood::Laser && !light);
        Gdiplus::SolidBrush shadowBr(Gdiplus::Color(200, 10, 14, 18));
        auto drawSharpText = [&](const wchar_t* text, const Gdiplus::Font& f, const Gdiplus::RectF& r,
                                 const Gdiplus::StringFormat& sf, const Gdiplus::Brush& br) {
            if (laserTextBoost) {
                Gdiplus::RectF sr(r.X + 1.0f, r.Y + 1.0f, r.Width, r.Height);
                g.DrawString(text, -1, &f, sr, &sf, &shadowBr);
            }
            g.DrawString(text, -1, &f, r, &sf, &br);
        };

        const float badgeW = static_cast<float>(Scale(28));
        const float badgeH = static_cast<float>(Scale(14));
        const float xRateStart = leftPad + badgeW + static_cast<float>(Scale(6));
        const float rateColW = static_cast<float>(Scale(48));
        const float xUpStart = xRateStart + rateColW + static_cast<float>(Scale(4));
        const float xLatStart = xUpStart + rateColW + static_cast<float>(Scale(6));

        // ---- Row 1: Physical NIC / Hotspot Total ----
        {
            Gdiplus::RectF bRect(leftPad, yRow1 + (rowH - badgeH) * 0.5f, badgeW, badgeH);
            Gdiplus::GraphicsPath bp;
            AddRoundedRectPath(bp, bRect, static_cast<float>(Scale(4)));
            Gdiplus::SolidBrush bBg(laserTextBoost ? Gdiplus::Color(180, 16, 42, 62) : netBadgeBg);
            Gdiplus::SolidBrush bFg(netBadgeFg);
            g.FillPath(&bBg, &bp);
            g.DrawString(L"NET", -1, &badgeFont, bRect, &sfCenter, &bFg);

            std::wstring dn = FormatRateCompact(lastNic_.rxBytesPerSec);
            std::wstring up = FormatRateCompact(lastNic_.txBytesPerSec);

            Gdiplus::RectF dnArrowR(xRateStart, yRow1, static_cast<float>(Scale(9)), rowH);
            Gdiplus::RectF dnValR(xRateStart + Scale(8), yRow1, rateColW - Scale(8), rowH);
            drawSharpText(L"\x2193", numFont, dnArrowR, sfLeft, downBr);
            drawSharpText(dn.c_str(), numFont, dnValR, sfRight, primaryBr);

            Gdiplus::RectF upArrowR(xUpStart, yRow1, static_cast<float>(Scale(9)), rowH);
            Gdiplus::RectF upValR(xUpStart + Scale(8), yRow1, rateColW - Scale(8), rowH);
            drawSharpText(L"\x2191", numFont, upArrowR, sfLeft, upBr);
            drawSharpText(up.c_str(), numFont, upValR, sfRight, primaryBr);

            if (cfg_.showLatency) {
                float dotSz = static_cast<float>(Scale(5));
                Gdiplus::SolidBrush dotBr(LatencyColor(lastLatency_.directMs, false, light));
                g.FillEllipse(&dotBr, xLatStart, yRow1 + (rowH - dotSz) * 0.5f, dotSz, dotSz);

                std::wstring latStr = (lastLatency_.directMs >= 0)
                                          ? (std::to_wstring(lastLatency_.directMs) + L"ms")
                                          : L"--";
                Gdiplus::RectF latR(xLatStart + Scale(7), yRow1, static_cast<float>(Scale(37)), rowH);
                drawSharpText(latStr.c_str(), latFont, latR, sfRight,
                              lastLatency_.directMs >= 0 ? primaryBr : mutedBr);
            }
        }

        // ---- Row 2: Proxy / VPN Isolated Speed ----
        {
            Gdiplus::RectF bRect(leftPad, yRow2 + (rowH - badgeH) * 0.5f, badgeW, badgeH);
            Gdiplus::GraphicsPath bp;
            AddRoundedRectPath(bp, bRect, static_cast<float>(Scale(4)));
            Gdiplus::SolidBrush bBg(laserTextBoost ? Gdiplus::Color(180, 42, 26, 68) : vpnBadgeBg);
            Gdiplus::SolidBrush bFg(vpnBadgeFg);
            g.FillPath(&bBg, &bp);
            g.DrawString(L"VPN", -1, &badgeFont, bRect, &sfCenter, &bFg);

            if (!proxyActive) {
                Gdiplus::RectF offR(xRateStart, yRow2, rateColW * 2.0f + Scale(4), rowH);
                drawSharpText(L"未检测到代理", latFont, offR, sfLeft, mutedBr);
            } else if (lastProxy_.hasSplitUpDown) {
                std::wstring dn = FormatRateCompact(lastProxy_.rxBytesPerSec);
                std::wstring up = FormatRateCompact(lastProxy_.txBytesPerSec);

                Gdiplus::RectF dnArrowR(xRateStart, yRow2, static_cast<float>(Scale(9)), rowH);
                Gdiplus::RectF dnValR(xRateStart + Scale(8), yRow2, rateColW - Scale(8), rowH);
                drawSharpText(L"\x2193", numFont, dnArrowR, sfLeft, downBr);
                drawSharpText(dn.c_str(), numFont, dnValR, sfRight, primaryBr);

                Gdiplus::RectF upArrowR(xUpStart, yRow2, static_cast<float>(Scale(9)), rowH);
                Gdiplus::RectF upValR(xUpStart + Scale(8), yRow2, rateColW - Scale(8), rowH);
                drawSharpText(L"\x2191", numFont, upArrowR, sfLeft, upBr);
                drawSharpText(up.c_str(), numFont, upValR, sfRight, primaryBr);
            } else {
                // Zero-privilege ProcessIo mode: truthful bidirectional proxy throughput
                std::wstring rateStr = FormatRateCompact(lastProxy_.rxBytesPerSec) + L"/s";
                Gdiplus::RectF symR(xRateStart, yRow2, static_cast<float>(Scale(10)), rowH);
                Gdiplus::RectF valR(xRateStart + Scale(10), yRow2, rateColW + Scale(12), rowH);
                Gdiplus::SolidBrush vpnSymBr(vpnBadgeFg);
                drawSharpText(L"\x21C4", numFont, symR, sfLeft, vpnSymBr);
                drawSharpText(rateStr.c_str(), numFont, valR, sfLeft, primaryBr);

                Gdiplus::RectF tagR(xUpStart + Scale(14), yRow2, rateColW - Scale(14), rowH);
                drawSharpText(prober_.IsSpeedTestRunning() ? L"测速..." : L"代理", latFont, tagR, sfRight, mutedBr);
            }

            if (cfg_.showLatency) {
                float dotSz = static_cast<float>(Scale(5));
                Gdiplus::SolidBrush dotBr(LatencyColor(lastLatency_.proxyMs, true, light));
                g.FillEllipse(&dotBr, xLatStart, yRow2 + (rowH - dotSz) * 0.5f, dotSz, dotSz);

                std::wstring latStr;
                if (prober_.IsSpeedTestRunning()) {
                    latStr = L"...";
                } else if (lastLatency_.proxyMs == -2) {
                    latStr = L"OFF";
                } else if (lastLatency_.proxyMs >= 0) {
                    latStr = std::to_wstring(lastLatency_.proxyMs) + L"ms";
                } else {
                    latStr = L"ERR";
                }
                Gdiplus::RectF latR(xLatStart + Scale(7), yRow2, static_cast<float>(Scale(37)), rowH);
                drawSharpText(latStr.c_str(), latFont, latR, sfRight,
                              lastLatency_.proxyMs >= 0 ? primaryBr : mutedBr);
            }
        }
    }

    POINT ptSrc = {0, 0};
    POINT ptDst = {winX_, winY_};
    SIZE sz = {winW_, winH_};
    BLENDFUNCTION bf = {};
    bf.BlendOp = AC_SRC_OVER;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;

    UpdateLayeredWindow(hwnd_, hdcScreen, &ptDst, &sz, hdcMem, &ptSrc, 0, &bf, ULW_ALPHA);

    SelectObject(hdcMem, oldBmp);
    DeleteObject(hBmp);
    DeleteDC(hdcMem);
    ReleaseDC(nullptr, hdcScreen);
}

HICON OverlayWindow::CreateProgrammaticTrayIcon() {
    return NekoRenderer::CreateNekoTrayIcon();
}

void OverlayWindow::AddTrayIcon() {
    if (!trayIcon_) {
        trayIcon_ = CreateProgrammaticTrayIcon();
    }
    nid_ = {};
    nid_.cbSize = sizeof(nid_);
    nid_.hWnd = hwnd_;
    nid_.uID = 1;
    nid_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid_.uCallbackMessage = kMsgTrayCallback;
    nid_.hIcon = trayIcon_;
    wcscpy_s(nid_.szTip, L"PingNeko - 双通道网速监控");
    trayAdded_ = (Shell_NotifyIconW(NIM_ADD, &nid_) != FALSE);
}

void OverlayWindow::RemoveTrayIcon() {
    if (trayAdded_) {
        Shell_NotifyIconW(NIM_DELETE, &nid_);
        trayAdded_ = false;
    }
}

void OverlayWindow::UpdateTrayTooltip() {
    if (!trayAdded_) return;
    std::wstringstream ss;
    ss << L"PingNeko\nNET: \x2193" << FormatRateCompact(lastNic_.rxBytesPerSec)
       << L" \x2191" << FormatRateCompact(lastNic_.txBytesPerSec);
    if (lastLatency_.directMs >= 0) ss << L" (" << lastLatency_.directMs << L"ms)";
    ss << L"\nVPN: ";
    if (lastProxy_.mode == ProxyEngineMode::NotFound) {
        ss << L"未检测到代理";
    } else if (lastProxy_.hasSplitUpDown) {
        ss << L"\x2193" << FormatRateCompact(lastProxy_.rxBytesPerSec)
           << L" \x2191" << FormatRateCompact(lastProxy_.txBytesPerSec);
    } else {
        ss << L"\x21C4" << FormatRateCompact(lastProxy_.rxBytesPerSec) << L"/s";
    }
    if (lastLatency_.proxyMs >= 0) ss << L" (" << lastLatency_.proxyMs << L"ms)";

    std::wstring tip = ss.str();
    if (tip.size() >= std::size(nid_.szTip)) {
        tip.resize(std::size(nid_.szTip) - 1);
    }
    wcscpy_s(nid_.szTip, tip.c_str());
    nid_.uFlags = NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &nid_);
}

void OverlayWindow::ShowContextMenu(POINT screenPt) {
    HMENU hMenu = CreatePopupMenu();
    if (!hMenu) return;

    // Header info items (disabled/read-only)
    std::wstring nicInfo = L"物理网卡: " + (lastNic_.activeNicName.empty() ? L"自动检测中" : lastNic_.activeNicName);
    if (nicInfo.size() > 42) nicInfo = nicInfo.substr(0, 42) + L"...";
    AppendMenuW(hMenu, MF_STRING | MF_GRAYED, 0, nicInfo.c_str());

    std::wstring modeTag = L"未运行";
    switch (lastProxy_.mode) {
        case ProxyEngineMode::ClashApi: modeTag = L"Clash API 精准"; break;
        case ProxyEngineMode::EtwKernel: modeTag = L"ETW 内核精准"; break;
        case ProxyEngineMode::ProcessIo: modeTag = L"零权限 IO 模式"; break;
        case ProxyEngineMode::NotFound: modeTag = L"未检测到代理进程"; break;
    }
    std::wstring proxyInfo = L"代理核心: " + (lastProxy_.processName.empty() ? L"-" : lastProxy_.processName) + L" [" + modeTag + L"]";
    AppendMenuW(hMenu, MF_STRING | MF_GRAYED, 0, proxyInfo.c_str());
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(hMenu, MF_STRING, IDM_TOGGLE_GRAPH,
                graphWnd_.IsVisible() ? L"隐藏实时趋势折线图 (双击)" : L"打开实时趋势折线图 (双击)");
    AppendMenuW(hMenu, MF_STRING, IDM_TOGGLE_MODE,
                cfg_.mode == DisplayMode::Taskbar ? L"切换到桌面悬浮窗" : L"嵌回任务栏");

    HMENU hAnchorMenu = CreatePopupMenu();
    AppendMenuW(hAnchorMenu, MF_STRING | (cfg_.taskbarAnchor == TaskbarAnchor::Auto ? MF_CHECKED : 0),
                IDM_ANCHOR_AUTO, L"自动选择空档 (Win11 左侧 / Win10 右侧)");
    AppendMenuW(hAnchorMenu, MF_STRING | (cfg_.taskbarAnchor == TaskbarAnchor::Left ? MF_CHECKED : 0),
                IDM_ANCHOR_LEFT, L"停靠在任务栏左侧");
    AppendMenuW(hAnchorMenu, MF_STRING | (cfg_.taskbarAnchor == TaskbarAnchor::Right ? MF_CHECKED : 0),
                IDM_ANCHOR_RIGHT, L"停靠在托盘左侧");
    AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hAnchorMenu), L"任务栏停靠位置");

    AppendMenuW(hMenu, MF_STRING | (cfg_.lockPosition ? MF_CHECKED : 0), IDM_LOCK_POS, L"锁定位置 (防误拖)");
    AppendMenuW(hMenu, MF_STRING | (cfg_.showLatency ? MF_CHECKED : 0), IDM_SHOW_LATENCY, L"显示直连/梯子实时延迟");
    AppendMenuW(hMenu, MF_STRING | (cfg_.showNeko ? MF_CHECKED : 0), IDM_SHOW_NEKO, L"显示小猫与哈气特效");
    if (cfg_.showNeko) {
        AppendMenuW(hMenu, MF_STRING, IDM_TEST_LASER, L"戳猫哈气! (3秒)");
    }
    if (cfg_.mode == DisplayMode::Floating) {
        AppendMenuW(hMenu, MF_STRING | (cfg_.floatTopMost ? MF_CHECKED : 0), IDM_FLOAT_TOPMOST, L"悬浮窗总在最前");
    } else {
        AppendMenuW(hMenu, MF_STRING | (cfg_.hideOnFullscreen ? MF_CHECKED : 0), IDM_HIDE_FULLSCREEN, L"全屏应用时自动隐藏");
    }

    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING | (prober_.IsSpeedTestRunning() ? MF_GRAYED : 0),
                IDM_QUICK_SPEEDTEST,
                prober_.IsSpeedTestRunning() ? L"正在测速中..." : L"一键对比测速 (直连 vs 梯子)");

    // Physical NIC submenu
    HMENU hNicMenu = CreatePopupMenu();
    bool isAuto = (cfg_.selectedNic.empty() || cfg_.selectedNic == L"AUTO");
    AppendMenuW(hNicMenu, MF_STRING | (isAuto ? MF_CHECKED : 0), IDM_NIC_AUTO, L"自动追踪全部物理网卡 (推荐)");
    if (!lastNic_.availableNics.empty()) {
        AppendMenuW(hNicMenu, MF_SEPARATOR, 0, nullptr);
        for (size_t i = 0; i < lastNic_.availableNics.size() && i < 40; ++i) {
            bool checked = (!isAuto && cfg_.selectedNic == lastNic_.availableNics[i]);
            AppendMenuW(hNicMenu, MF_STRING | (checked ? MF_CHECKED : 0),
                        IDM_NIC_BASE + static_cast<UINT>(i), lastNic_.availableNics[i].c_str());
        }
    }
    AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hNicMenu), L"选择监控网卡");

    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    if (lastProxy_.isElevated) {
        AppendMenuW(hMenu, MF_STRING | MF_CHECKED | MF_GRAYED, 0, L"管理员 ETW 精准模式已启用");
    } else {
        AppendMenuW(hMenu, MF_STRING, IDM_RELAUNCH_ADMIN, L"以管理员重启 (启用代理精确上下行分离)");
    }
    AppendMenuW(hMenu, MF_STRING | (ConfigManager::IsAutoStartEnabled() ? MF_CHECKED : 0), IDM_AUTOSTART, L"开机自动启动");
    AppendMenuW(hMenu, MF_STRING, IDM_OPEN_CONFIG, L"打开配置文件 (config.ini)");
    AppendMenuW(hMenu, MF_STRING, IDM_RELOAD_CONFIG, L"重新加载配置");
    AppendMenuW(hMenu, MF_STRING, IDM_RESET_TO_TASKBAR, L"重置位置到任务栏");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, IDM_EXIT, L"退出 PingNeko");

    SetForegroundWindow(hwnd_);
    UINT cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
                              screenPt.x, screenPt.y, 0, hwnd_, nullptr);
    DestroyMenu(hMenu);
    if (cmd != 0) {
        OnMenuCommand(cmd);
    }
}

void OverlayWindow::OnMenuCommand(UINT cmdId) {
    if (cmdId == IDM_NIC_AUTO) {
        cfg_.selectedNic = L"AUTO";
        ConfigManager::Save(cfg_);
        return;
    }
    if (cmdId >= IDM_NIC_BASE && cmdId < IDM_NIC_BASE + 50) {
        size_t idx = cmdId - IDM_NIC_BASE;
        if (idx < lastNic_.availableNics.size()) {
            cfg_.selectedNic = lastNic_.availableNics[idx];
            ConfigManager::Save(cfg_);
        }
        return;
    }

    switch (cmdId) {
        case IDM_TOGGLE_GRAPH:
            ToggleGraphWindow();
            break;

        case IDM_TOGGLE_MODE:
            if (cfg_.mode == DisplayMode::Taskbar) {
                int fx = cfg_.floatX;
                int fy = cfg_.floatY;
                if (fx < 0 || fy < 0) {
                    fx = winX_;
                    fy = winY_ - Scale(72);
                }
                SwitchToFloating(fx, fy, true);
            } else {
                SwitchToTaskbar(true);
            }
            break;

        case IDM_ANCHOR_AUTO:
            cfg_.taskbarAnchor = TaskbarAnchor::Auto;
            cfg_.taskbarOffsetX = -1;
            SwitchToTaskbar(true);
            break;

        case IDM_ANCHOR_LEFT:
            cfg_.taskbarAnchor = TaskbarAnchor::Left;
            cfg_.taskbarOffsetX = -1;
            SwitchToTaskbar(true);
            break;

        case IDM_ANCHOR_RIGHT:
            cfg_.taskbarAnchor = TaskbarAnchor::Right;
            cfg_.taskbarOffsetX = -1;
            SwitchToTaskbar(true);
            break;

        case IDM_LOCK_POS:
            cfg_.lockPosition = !cfg_.lockPosition;
            ConfigManager::Save(cfg_);
            break;

        case IDM_SHOW_LATENCY:
            cfg_.showLatency = !cfg_.showLatency;
            prober_.Configure(cfg_.directProbeHost, cfg_.directProbePort,
                              cfg_.proxyProbeUrl, cfg_.probeIntervalSec, cfg_.showLatency);
            ConfigManager::Save(cfg_);
            ApplyCurrentMode(false);
            break;

        case IDM_SHOW_NEKO:
            cfg_.showNeko = !cfg_.showNeko;
            ConfigManager::Save(cfg_);
            ApplyCurrentMode(false);
            break;

        case IDM_TEST_LASER:
            manualLaserUntilMs_ = GetTickCount64() + 3000;
            if (!animTimerRunning_) {
                SetTimer(hwnd_, kTimerAnimId, 60, nullptr);
                animTimerRunning_ = true;
            }
            RenderLayered();
            break;

        case IDM_FLOAT_TOPMOST:
            cfg_.floatTopMost = !cfg_.floatTopMost;
            ConfigManager::Save(cfg_);
            if (cfg_.mode == DisplayMode::Floating) {
                SwitchToFloating(winX_, winY_, false);
            }
            break;

        case IDM_HIDE_FULLSCREEN:
            cfg_.hideOnFullscreen = !cfg_.hideOnFullscreen;
            ConfigManager::Save(cfg_);
            break;

        case IDM_QUICK_SPEEDTEST:
            TriggerQuickSpeedTest();
            break;

        case IDM_RELAUNCH_ADMIN:
            RelaunchAsAdmin();
            break;

        case IDM_AUTOSTART:
            ConfigManager::SetAutoStartEnabled(!ConfigManager::IsAutoStartEnabled());
            break;

        case IDM_OPEN_CONFIG: {
            std::wstring cfgPath = ConfigManager::GetConfigPath();
            ShellExecuteW(nullptr, L"open", cfgPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        }

        case IDM_RELOAD_CONFIG:
            cfg_ = ConfigManager::Load();
            proxyMon_.Configure(cfg_.clashApiUrl, cfg_.clashApiSecret,
                                ConfigManager::ParseProcessPatterns(cfg_.proxyProcesses));
            prober_.Configure(cfg_.directProbeHost, cfg_.directProbePort,
                              cfg_.proxyProbeUrl, cfg_.probeIntervalSec, cfg_.showLatency);
            ApplyCurrentMode(false);
            break;

        case IDM_RESET_TO_TASKBAR:
            cfg_.taskbarAnchor = TaskbarAnchor::Auto;
            cfg_.taskbarOffsetX = -1;
            cfg_.mode = DisplayMode::Taskbar;
            SwitchToTaskbar(true);
            break;

        case IDM_EXIT:
            DestroyWindow(hwnd_);
            break;
    }
}

void OverlayWindow::ToggleGraphWindow() {
    RECT anchor = {winX_, winY_, winX_ + winW_, winY_ + winH_};
    std::wstring pDesc = lastProxy_.processName.empty() ? L"未检测到代理" : lastProxy_.processName;
    graphWnd_.UpdateContext(lastNic_.activeNicName, pDesc, prober_.IsSpeedTestRunning(), lightTheme_);
    graphWnd_.ToggleNear(anchor, lightTheme_, dpi_);
}

void OverlayWindow::TriggerQuickSpeedTest() {
    if (prober_.IsSpeedTestRunning()) return;
    prober_.StartQuickSpeedTest([this](const SpeedTestReport& rep) {
        auto* heapRep = new SpeedTestReport(rep);
        PostMessageW(hwnd_, kMsgSpeedTestDone, 0, reinterpret_cast<LPARAM>(heapRep));
    });
    RenderLayered();
}

void OverlayWindow::RelaunchAsAdmin() {
    wchar_t exePath[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) == 0) return;

    // Release mutex only after exit; pass "--elevated-wait" so new instance waits briefly for exit
    HINSTANCE res = ShellExecuteW(nullptr, L"runas", exePath, L"--wait-prev", nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(res) > 32) {
        DestroyWindow(hwnd_);
    }
}

LRESULT CALLBACK OverlayWindow::StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    OverlayWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<OverlayWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<OverlayWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT OverlayWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == taskbarCreatedMsg_ && taskbarCreatedMsg_ != 0) {
        AddTrayIcon();
        ApplyCurrentMode(false);
        return 0;
    }

    switch (msg) {
        case WM_TIMER:
            if (wParam == kTimerMetricsId) {
                OnMetricsTimer();
            } else if (wParam == kTimerTaskbarWatchId) {
                UpdateDockedGeometry();
            } else if (wParam == kTimerAnimId) {
                OnAnimTimer();
            }
            return 0;

        case WM_SETTINGCHANGE:
            lightTheme_ = TaskbarDock::IsSystemLightTheme();
            RenderLayered();
            return 0;

        case WM_DISPLAYCHANGE:
            ApplyCurrentMode(false);
            return 0;

        case WM_DPICHANGED: {
            dpi_ = HIWORD(wParam);
            ApplyCurrentMode(false);
            return 0;
        }

        case WM_MOUSEMOVE: {
            if (!isHovering_) {
                isHovering_ = true;
                TRACKMOUSEEVENT tme = {};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd_;
                TrackMouseEvent(&tme);
                RenderLayered();
            }

            if (isDragging_) {
                POINT pt;
                GetCursorPos(&pt);
                tbInfo_ = TaskbarDock::QueryTaskbar();

                if (cfg_.mode == DisplayMode::Taskbar) {
                    // Tear out vertically from taskbar -> seamlessly convert into floating window
                    int tearThreshold = Scale(16);
                    bool outsideVert = tbInfo_.valid &&
                                       (pt.y < tbInfo_.taskbarRect.top - tearThreshold ||
                                        pt.y > tbInfo_.taskbarRect.bottom + tearThreshold);
                    if (outsideVert) {
                        int newX = pt.x - dragGrabOffset_.x;
                        int newY = pt.y - dragGrabOffset_.y;
                        SwitchToFloating(newX, newY, false);
                        // Keep dragGrabOffset valid relative to the newly resized floating card
                        dragGrabOffset_.x = std::clamp<LONG>(dragGrabOffset_.x, Scale(12), winW_ - Scale(12));
                        dragGrabOffset_.y = std::clamp<LONG>(dragGrabOffset_.y, Scale(8), winH_ - Scale(8));
                    } else if (tbInfo_.valid) {
                        // Slide horizontally inside the taskbar empty space
                        TaskbarAnchor anchor = TaskbarDock::ResolveAnchor(tbInfo_, cfg_.taskbarAnchor);
                        int targetLeft = pt.x - dragGrabOffset_.x;
                        int desiredOffset = 0;
                        if (anchor == TaskbarAnchor::Left) {
                            desiredOffset = targetLeft - tbInfo_.taskbarRect.left;
                        } else {
                            int trayLeft = (tbInfo_.trayNotifyRect.left > tbInfo_.taskbarRect.left)
                                               ? tbInfo_.trayNotifyRect.left
                                               : tbInfo_.taskbarRect.right;
                            desiredOffset = trayLeft - (targetLeft + winW_);
                        }
                        desiredOffset = TaskbarDock::ComputeClampedOffset(tbInfo_, anchor, winW_, desiredOffset);
                        cfg_.taskbarOffsetX = MulDiv(desiredOffset, 96, static_cast<int>(dpi_));
                        POINT pos = TaskbarDock::ComputeDockedScreenPos(tbInfo_, anchor, winW_, winH_, desiredOffset);
                        winX_ = pos.x;
                        winY_ = pos.y;
                        RenderLayered();
                    }
                } else {
                    int newX = pt.x - dragGrabOffset_.x;
                    int newY = pt.y - dragGrabOffset_.y;
                    ClampFloatingPosition(newX, newY);
                    winX_ = newX;
                    winY_ = newY;
                    bool nowInDock = TaskbarDock::IsPointInTaskbar(tbInfo_, pt, Scale(4));
                    hoverDockZone_ = nowInDock;
                    RenderLayered();
                }
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            isHovering_ = false;
            RenderLayered();
            return 0;

        case WM_LBUTTONDOWN: {
            POINT pt;
            GetCursorPos(&pt);
            dragDownScreenPt_ = pt;
            if (cfg_.lockPosition) {
                // Still allow poking the cat even when position is locked!
                POINT localPt = {pt.x - winX_, pt.y - winY_};
                if (cfg_.showNeko && PtInRect(&rcNekoLocal_, localPt)) {
                    manualLaserUntilMs_ = GetTickCount64() + 2200;
                    if (!animTimerRunning_) {
                        SetTimer(hwnd_, kTimerAnimId, 60, nullptr);
                        animTimerRunning_ = true;
                    }
                    RenderLayered();
                }
                return 0;
            }
            isDragging_ = true;
            dragGrabOffset_.x = pt.x - winX_;
            dragGrabOffset_.y = pt.y - winY_;
            SetCapture(hwnd_);
            return 0;
        }

        case WM_LBUTTONUP: {
            if (!isDragging_) return 0;
            isDragging_ = false;
            ReleaseCapture();

            POINT pt;
            GetCursorPos(&pt);

            // Short click on the cat mascot (without dragging) -> poke to fire laser!
            int dx = std::abs(pt.x - dragDownScreenPt_.x);
            int dy = std::abs(pt.y - dragDownScreenPt_.y);
            POINT localPt = {pt.x - winX_, pt.y - winY_};
            if (dx < 5 && dy < 5 && cfg_.showNeko && PtInRect(&rcNekoLocal_, localPt)) {
                manualLaserUntilMs_ = GetTickCount64() + 2200;
                if (!animTimerRunning_) {
                    SetTimer(hwnd_, kTimerAnimId, 60, nullptr);
                    animTimerRunning_ = true;
                }
                RenderLayered();
                return 0;
            }

            tbInfo_ = TaskbarDock::QueryTaskbar();

            if (cfg_.mode == DisplayMode::Floating && TaskbarDock::IsPointInTaskbar(tbInfo_, pt, Scale(4))) {
                // Snap back into taskbar at the exact dropped horizontal spot
                int tbMid = (tbInfo_.taskbarRect.left + tbInfo_.taskbarRect.right) / 2;
                int widgetCenter = winX_ + winW_ / 2;
                if (widgetCenter < tbMid) {
                    cfg_.taskbarAnchor = TaskbarAnchor::Left;
                    int dropOffset = winX_ - tbInfo_.taskbarRect.left;
                    SwitchToTaskbar(true, dropOffset);
                } else {
                    cfg_.taskbarAnchor = TaskbarAnchor::Right;
                    int trayLeft = (tbInfo_.trayNotifyRect.left > tbInfo_.taskbarRect.left)
                                       ? tbInfo_.trayNotifyRect.left
                                       : tbInfo_.taskbarRect.right;
                    int dropOffset = trayLeft - (winX_ + winW_);
                    SwitchToTaskbar(true, dropOffset);
                }
            } else {
                hoverDockZone_ = false;
                if (cfg_.mode == DisplayMode::Floating) {
                    cfg_.floatX = winX_;
                    cfg_.floatY = winY_;
                }
                ConfigManager::Save(cfg_);
                RenderLayered();
            }
            return 0;
        }

        case WM_CAPTURECHANGED:
            if (isDragging_) {
                isDragging_ = false;
                hoverDockZone_ = false;
                RenderLayered();
            }
            return 0;

        case WM_LBUTTONDBLCLK:
            ToggleGraphWindow();
            return 0;

        case WM_RBUTTONUP: {
            POINT pt;
            GetCursorPos(&pt);
            ShowContextMenu(pt);
            return 0;
        }

        case kMsgTrayCallback:
            if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
                POINT pt;
                GetCursorPos(&pt);
                ShowContextMenu(pt);
            } else if (lParam == WM_LBUTTONDBLCLK) {
                if (cfg_.mode == DisplayMode::Taskbar) {
                    SwitchToFloating(winX_, winY_ - Scale(72), true);
                } else {
                    SwitchToTaskbar(true);
                }
            }
            return 0;

        case kMsgSpeedTestDone: {
            std::unique_ptr<SpeedTestReport> rep(reinterpret_cast<SpeedTestReport*>(lParam));
            RenderLayered();
            if (rep) {
                std::wstringstream ss;
                ss << L"【物理网络直连 (绕过代理)】\n"
                   << L"  延迟: " << (rep->directPingMs >= 0 ? (std::to_wstring(rep->directPingMs) + L" ms") : L"超时") << L"\n"
                   << L"  下载: " << FormatSpeedReportRate(rep->directBytesPerSec) << L"\n\n";

                ss << L"【过梯子代理 (" << (rep->proxyEnabled ? rep->proxyServer : L"未开启") << L")】\n";
                if (rep->proxyEnabled) {
                    ss << L"  延迟: " << (rep->proxyPingMs >= 0 ? (std::to_wstring(rep->proxyPingMs) + L" ms") : L"超时") << L"\n"
                       << L"  下载: " << FormatSpeedReportRate(rep->proxyBytesPerSec) << L"\n\n";
                } else {
                    ss << L"  系统代理未启用\n\n";
                }
                ss << L"结论: " << rep->verdict;

                MessageBoxW(nullptr, ss.str().c_str(), L"PingNeko - 直连 vs 梯子对比测速",
                            MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
            }
            return 0;
        }

        case WM_DESTROY:
            KillTimer(hwnd_, kTimerMetricsId);
            KillTimer(hwnd_, kTimerTaskbarWatchId);
            if (animTimerRunning_) {
                KillTimer(hwnd_, kTimerAnimId);
                animTimerRunning_ = false;
            }
            graphWnd_.Hide();
            RemoveTrayIcon();
            PostQuitMessage(0);
            return 0;
    }

    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}
