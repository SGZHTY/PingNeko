#include "graph_window.h"

#include <dwmapi.h>
#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <vector>

namespace {

constexpr wchar_t kGraphWndClass[] = L"PingNekoGraphWindowClass";

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
#endif
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

std::wstring FormatRateLabel(double bytesPerSec) {
    if (bytesPerSec < 0.0) bytesPerSec = 0.0;
    wchar_t buf[32];
    if (bytesPerSec < 1024.0) {
        swprintf(buf, std::size(buf), L"%.0f B/s", bytesPerSec);
    } else if (bytesPerSec < 1024.0 * 1024.0) {
        double kb = bytesPerSec / 1024.0;
        if (kb < 10.0) swprintf(buf, std::size(buf), L"%.1f KB/s", kb);
        else swprintf(buf, std::size(buf), L"%.0f KB/s", kb);
    } else if (bytesPerSec < 1024.0 * 1024.0 * 1024.0) {
        double mb = bytesPerSec / (1024.0 * 1024.0);
        if (mb < 10.0) swprintf(buf, std::size(buf), L"%.2f MB/s", mb);
        else swprintf(buf, std::size(buf), L"%.1f MB/s", mb);
    } else {
        swprintf(buf, std::size(buf), L"%.2f GB/s", bytesPerSec / (1024.0 * 1024.0 * 1024.0));
    }
    return buf;
}

std::wstring FormatAxisRate(double bytesPerSec) {
    if (bytesPerSec <= 0.0) return L"0";
    wchar_t buf[32];
    if (bytesPerSec < 1024.0) {
        swprintf(buf, std::size(buf), L"%.0fB", bytesPerSec);
    } else if (bytesPerSec < 1024.0 * 1024.0) {
        swprintf(buf, std::size(buf), L"%.0fK", bytesPerSec / 1024.0);
    } else {
        double mb = bytesPerSec / (1024.0 * 1024.0);
        if (mb < 10.0 && std::fabs(mb - std::round(mb)) > 0.05) {
            swprintf(buf, std::size(buf), L"%.1fM", mb);
        } else {
            swprintf(buf, std::size(buf), L"%.0fM", mb);
        }
    }
    return buf;
}

double NiceSpeedCeiling(double maxVal) {
    // Clean human-friendly upper bounds in bytes/sec
    static const double kSteps[] = {
        64.0 * 1024, 128.0 * 1024, 256.0 * 1024, 512.0 * 1024,
        1.0 * 1048576, 2.0 * 1048576, 4.0 * 1048576, 8.0 * 1048576,
        12.0 * 1048576, 20.0 * 1048576, 40.0 * 1048576, 80.0 * 1048576,
        128.0 * 1048576, 256.0 * 1048576, 512.0 * 1048576, 1024.0 * 1048576
    };
    double target = maxVal * 1.18;
    for (double s : kSteps) {
        if (target <= s) return s;
    }
    return target;
}

double NiceLatencyCeiling(int maxMs) {
    static const double kSteps[] = {100.0, 200.0, 300.0, 500.0, 800.0, 1000.0, 1500.0, 2000.0, 3000.0};
    double target = std::max(80.0, maxMs * 1.2);
    for (double s : kSteps) {
        if (target <= s) return s;
    }
    return std::ceil(target / 500.0) * 500.0;
}

void AddRoundRect(Gdiplus::GraphicsPath& path, Gdiplus::RectF r, float radius) {
    float d = radius * 2.0f;
    if (d > r.Width) d = r.Width;
    if (d > r.Height) d = r.Height;
    path.AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y, d, d, 270.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0.0f, 90.0f);
    path.AddArc(r.X, r.Y + r.Height - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

} // namespace

GraphWindow::GraphWindow() = default;

GraphWindow::~GraphWindow() {
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

int GraphWindow::Scale(int dip) const {
    return MulDiv(dip, static_cast<int>(dpi_), 96);
}

bool GraphWindow::Initialize(HINSTANCE hInst, const HistoryBuffer* history,
                             std::function<void()> onQuickSpeedTest) {
    hInst_ = hInst;
    history_ = history;
    onQuickSpeedTest_ = std::move(onQuickSpeedTest);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = StaticWndProc;
    wc.hInstance = hInst_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kGraphWndClass;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kGraphWndClass,
        L"PingNeko 实时趋势图",
        WS_POPUP,
        0, 0, 560, 340,
        nullptr, nullptr, hInst_, this);
    if (!hwnd_) return false;

    DWORD cornerPref = DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd_, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));
    return true;
}

bool GraphWindow::IsVisible() const {
    return hwnd_ && IsWindowVisible(hwnd_);
}

void GraphWindow::ToggleNear(RECT anchorScreenRect, bool lightTheme, UINT dpi) {
    if (IsVisible()) {
        Hide();
    } else {
        ShowNear(anchorScreenRect, lightTheme, dpi);
    }
}

void GraphWindow::ShowNear(RECT anchorScreenRect, bool lightTheme, UINT dpi) {
    if (!hwnd_) return;
    lightTheme_ = lightTheme;
    dpi_ = dpi > 0 ? dpi : 96;

    BOOL darkMode = lightTheme_ ? FALSE : TRUE;
    DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode));

    PlaceNearAnchor(anchorScreenRect);
    ShowWindow(hwnd_, SW_SHOW);
    SetForegroundWindow(hwnd_);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void GraphWindow::Hide() {
    if (hwnd_) {
        ShowWindow(hwnd_, SW_HIDE);
    }
}

void GraphWindow::UpdateContext(const std::wstring& nicName, const std::wstring& proxyDesc,
                                bool speedTestRunning, bool lightTheme) {
    nicName_ = nicName;
    proxyDesc_ = proxyDesc;
    speedTestRunning_ = speedTestRunning;
    lightTheme_ = lightTheme;
}

void GraphWindow::RequestRepaint() {
    if (IsVisible()) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void GraphWindow::PlaceNearAnchor(RECT anchor) {
    int w = Scale(520);
    int h = Scale(346);

    POINT center = {(anchor.left + anchor.right) / 2, (anchor.top + anchor.bottom) / 2};
    HMONITOR mon = MonitorFromPoint(center, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    RECT wa = mi.rcWork;

    int x = anchor.left;
    if (x + w > wa.right - Scale(10)) x = wa.right - w - Scale(10);
    if (x < wa.left + Scale(10)) x = wa.left + Scale(10);

    int y = anchor.top - h - Scale(10);
    if (y < wa.top + Scale(10)) {
        y = anchor.bottom + Scale(10);
    }
    if (y + h > wa.bottom - Scale(10)) {
        y = wa.bottom - h - Scale(10);
    }

    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE);
}

LRESULT CALLBACK GraphWindow::StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    GraphWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<GraphWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<GraphWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT GraphWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps = {};
            HDC hdc = BeginPaint(hwnd_, &ps);
            PaintWindow(hdc);
            EndPaint(hwnd_, &ps);
            return 0;
        }

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                Hide();
                return 0;
            }
            break;

        case WM_NCHITTEST: {
            POINT pt = {static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
            ScreenToClient(hwnd_, &pt);
            // Allow dragging by empty title bar region, except on clickable buttons
            if (PtInRect(&rcTitleBar_, pt) &&
                !PtInRect(&rcBtn1m_, pt) && !PtInRect(&rcBtn3m_, pt) &&
                !PtInRect(&rcBtn10m_, pt) && !PtInRect(&rcBtnTest_, pt) &&
                !PtInRect(&rcBtnClose_, pt)) {
                return HTCAPTION;
            }
            return HTCLIENT;
        }

        case WM_LBUTTONUP: {
            POINT pt = {static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
            if (PtInRect(&rcBtnClose_, pt)) {
                Hide();
            } else if (PtInRect(&rcBtn1m_, pt)) {
                windowSec_ = 60;
                InvalidateRect(hwnd_, nullptr, FALSE);
            } else if (PtInRect(&rcBtn3m_, pt)) {
                windowSec_ = 180;
                InvalidateRect(hwnd_, nullptr, FALSE);
            } else if (PtInRect(&rcBtn10m_, pt)) {
                windowSec_ = 600;
                InvalidateRect(hwnd_, nullptr, FALSE);
            } else if (PtInRect(&rcBtnTest_, pt)) {
                if (onQuickSpeedTest_ && !speedTestRunning_) {
                    onQuickSpeedTest_();
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
            }
            return 0;
        }

        case WM_MOUSEMOVE: {
            mousePos_.x = static_cast<short>(LOWORD(lParam));
            mousePos_.y = static_cast<short>(HIWORD(lParam));
            if (!mouseInside_) {
                mouseInside_ = true;
                TRACKMOUSEEVENT tme = {};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd_;
                TrackMouseEvent(&tme);
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }

        case WM_MOUSELEAVE:
            mouseInside_ = false;
            mousePos_ = {-1, -1};
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
    }

    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

void GraphWindow::PaintWindow(HDC hdc) {
    RECT rc = {};
    GetClientRect(hwnd_, &rc);
    const int W = rc.right - rc.left;
    const int H = rc.bottom - rc.top;
    if (W <= 0 || H <= 0) return;

    HDC hdcMem = CreateCompatibleDC(hdc);
    HBITMAP hBmp = CreateCompatibleBitmap(hdc, W, H);
    HGDIOBJ oldBmp = SelectObject(hdcMem, hBmp);

    {
        Gdiplus::Graphics g(hdcMem);
        g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

        const bool light = lightTheme_;
        Gdiplus::Color bgCol = light ? Gdiplus::Color(255, 246, 248, 252) : Gdiplus::Color(255, 20, 23, 30);
        Gdiplus::Color panelCol = light ? Gdiplus::Color(255, 255, 255, 255) : Gdiplus::Color(255, 28, 32, 42);
        Gdiplus::Color borderCol = light ? Gdiplus::Color(255, 214, 220, 230) : Gdiplus::Color(255, 48, 55, 70);
        Gdiplus::Color gridCol = light ? Gdiplus::Color(110, 195, 205, 218) : Gdiplus::Color(90, 72, 82, 102);
        Gdiplus::Color textMain = light ? Gdiplus::Color(255, 24, 28, 38) : Gdiplus::Color(255, 238, 242, 250);
        Gdiplus::Color textSub = light ? Gdiplus::Color(255, 98, 108, 124) : Gdiplus::Color(255, 148, 158, 178);

        Gdiplus::Color colNetRx = light ? Gdiplus::Color(255, 14, 132, 224) : Gdiplus::Color(255, 66, 188, 255);
        Gdiplus::Color colVpn = light ? Gdiplus::Color(255, 132, 58, 235) : Gdiplus::Color(255, 188, 136, 255);
        Gdiplus::Color colNetTx = light ? Gdiplus::Color(200, 218, 118, 22) : Gdiplus::Color(190, 255, 182, 92);
        Gdiplus::Color colDirLat = light ? Gdiplus::Color(255, 18, 162, 96) : Gdiplus::Color(255, 64, 216, 142);
        Gdiplus::Color colPrxLat = light ? Gdiplus::Color(255, 224, 86, 68) : Gdiplus::Color(255, 255, 126, 104);

        g.Clear(bgCol);

        // Outer subtle frame
        Gdiplus::Pen outerPen(borderCol, 1.0f);
        g.DrawRectangle(&outerPen, 0.5f, 0.5f, W - 1.0f, H - 1.0f);

        Gdiplus::FontFamily uiFam(L"Segoe UI");
        Gdiplus::FontFamily monoFam(L"Consolas");
        Gdiplus::Font titleFont(&uiFam, static_cast<float>(Scale(13)), Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font subFont(&uiFam, static_cast<float>(Scale(10)), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font btnFont(&uiFam, static_cast<float>(Scale(10)), Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font monoFont(&monoFam, static_cast<float>(Scale(10)), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font axisFont(&monoFam, static_cast<float>(Scale(9)), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);

        Gdiplus::SolidBrush mainBr(textMain);
        Gdiplus::SolidBrush subBr(textSub);

        Gdiplus::StringFormat sfLeft;
        sfLeft.SetAlignment(Gdiplus::StringAlignmentNear);
        sfLeft.SetLineAlignment(Gdiplus::StringAlignmentCenter);

        Gdiplus::StringFormat sfCenter;
        sfCenter.SetAlignment(Gdiplus::StringAlignmentCenter);
        sfCenter.SetLineAlignment(Gdiplus::StringAlignmentCenter);

        Gdiplus::StringFormat sfRight;
        sfRight.SetAlignment(Gdiplus::StringAlignmentFar);
        sfRight.SetLineAlignment(Gdiplus::StringAlignmentCenter);

        // ======================================================
        // 1. Header Bar (Title + Range Pills + SpeedTest + Close)
        // ======================================================
        const int pad = Scale(12);
        const int headerH = Scale(40);
        rcTitleBar_ = {0, 0, W, headerH};

        Gdiplus::RectF titleR(static_cast<float>(pad), static_cast<float>(Scale(4)),
                              static_cast<float>(Scale(220)), static_cast<float>(Scale(18)));
        g.DrawString(L"PingNeko 实时趋势", -1, &titleFont, titleR, &sfLeft, &mainBr);

        std::wstring nicLabel = nicName_.empty() ? L"自动识别中" : nicName_;
        if (nicLabel.size() > 28) nicLabel = nicLabel.substr(0, 28) + L"...";
        std::wstring subLine = L"网卡: " + nicLabel;
        if (!proxyDesc_.empty()) subLine += L"  ·  代理: " + proxyDesc_;
        Gdiplus::RectF subR(static_cast<float>(pad), static_cast<float>(Scale(22)),
                            static_cast<float>(Scale(300)), static_cast<float>(Scale(14)));
        g.DrawString(subLine.c_str(), -1, &subFont, subR, &sfLeft, &subBr);

        // Header Buttons (from right to left)
        const int btnH = Scale(22);
        const int btnY = Scale(9);
        int curRight = W - pad;

        auto drawPillBtn = [&](RECT& outRc, int btnW, const wchar_t* label, bool active, bool accent) {
            outRc = {curRight - btnW, btnY, curRight, btnY + btnH};
            curRight -= (btnW + Scale(5));

            bool hov = mouseInside_ && PtInRect(&outRc, mousePos_);
            Gdiplus::RectF rf(static_cast<float>(outRc.left), static_cast<float>(outRc.top),
                              static_cast<float>(btnW), static_cast<float>(btnH));
            Gdiplus::GraphicsPath gp;
            AddRoundRect(gp, rf, static_cast<float>(Scale(5)));

            Gdiplus::Color fill;
            if (active) fill = light ? Gdiplus::Color(255, 0, 120, 212) : Gdiplus::Color(255, 48, 138, 224);
            else if (accent) fill = hov ? Gdiplus::Color(255, 86, 62, 168) : Gdiplus::Color(255, 68, 48, 138);
            else fill = hov ? (light ? Gdiplus::Color(255, 226, 232, 242) : Gdiplus::Color(255, 52, 58, 74))
                            : (light ? Gdiplus::Color(255, 236, 240, 248) : Gdiplus::Color(255, 36, 41, 54));

            Gdiplus::SolidBrush bBr(fill);
            g.FillPath(&bBr, &gp);

            Gdiplus::Color fg = (active || accent) ? Gdiplus::Color(255, 255, 255, 255) : textMain;
            Gdiplus::SolidBrush fBr(fg);
            g.DrawString(label, -1, &btnFont, rf, &sfCenter, &fBr);
        };

        drawPillBtn(rcBtnClose_, Scale(24), L"\x00D7", false, false);
        drawPillBtn(rcBtnTest_, Scale(58), speedTestRunning_ ? L"测速中" : L"对比测速", false, true);
        drawPillBtn(rcBtn10m_, Scale(32), L"10分", windowSec_ == 600, false);
        drawPillBtn(rcBtn3m_, Scale(28), L"3分", windowSec_ == 180, false);
        drawPillBtn(rcBtn1m_, Scale(28), L"1分", windowSec_ == 60, false);

        // Fetch continuous history points (recorded since startup!)
        std::vector<HistoryPoint> pts = history_ ? history_->GetRecent(static_cast<size_t>(windowSec_))
                                                 : std::vector<HistoryPoint>{};
        const int slots = std::max(2, windowSec_);
        const int nPts = static_cast<int>(pts.size());
        const int xOffsetSlots = std::max(0, slots - nPts); // Right-align newest point to current time

        // Compute plot cards layout
        const int cardGap = Scale(10);
        const int availH = H - headerH - pad - cardGap;
        const int speedCardH = static_cast<int>(availH * 0.56f);
        const int latCardH = availH - speedCardH;

        const int speedCardTop = headerH + Scale(2);
        const int latCardTop = speedCardTop + speedCardH + cardGap;

        // Helper to draw a chart card container
        auto drawCardBg = [&](int top, int height) {
            Gdiplus::RectF rf(static_cast<float>(pad), static_cast<float>(top),
                              static_cast<float>(W - pad * 2), static_cast<float>(height));
            Gdiplus::GraphicsPath gp;
            AddRoundRect(gp, rf, static_cast<float>(Scale(8)));
            Gdiplus::SolidBrush pBr(panelCol);
            Gdiplus::Pen pPen(borderCol, 1.0f);
            g.FillPath(&pBr, &gp);
            g.DrawPath(&pPen, &gp);
        };

        // ======================================================
        // 2. Top Chart: Real-Time Throughput (NET ↓/↑ vs VPN)
        // ======================================================
        drawCardBg(speedCardTop, speedCardH);
        {
            double maxRate = 0.0;
            double curNetRx = 0.0, curNetTx = 0.0, curVpn = 0.0;
            double peakNetRx = 0.0, peakVpn = 0.0;
            for (const auto& p : pts) {
                double vpnTot = p.vpnSplit ? p.vpnRx : p.vpnRx;
                maxRate = std::max({maxRate, p.netRx, p.netTx, vpnTot});
                peakNetRx = std::max(peakNetRx, p.netRx);
                peakVpn = std::max(peakVpn, vpnTot);
            }
            if (!pts.empty()) {
                curNetRx = pts.back().netRx;
                curNetTx = pts.back().netTx;
                curVpn = pts.back().vpnRx;
            }
            double yCeil = NiceSpeedCeiling(maxRate);

            // Legend header row inside speed card
            const float legY = static_cast<float>(speedCardTop + Scale(6));
            const float legH = static_cast<float>(Scale(16));
            float lx = static_cast<float>(pad + Scale(10));

            auto drawLegendChip = [&](Gdiplus::Color col, const std::wstring& txt, float wDip) {
                float dot = static_cast<float>(Scale(7));
                Gdiplus::SolidBrush db(col);
                g.FillEllipse(&db, lx, legY + (legH - dot) * 0.5f, dot, dot);
                Gdiplus::RectF tr(lx + dot + Scale(4), legY, static_cast<float>(Scale(static_cast<int>(wDip))), legH);
                g.DrawString(txt.c_str(), -1, &monoFont, tr, &sfLeft, &mainBr);
                lx += dot + Scale(4) + Scale(static_cast<int>(wDip));
            };

            drawLegendChip(colNetRx, L"NET\x2193 " + FormatRateLabel(curNetRx), 96);
            drawLegendChip(colVpn, L"VPN " + FormatRateLabel(curVpn), 92);
            drawLegendChip(colNetTx, L"NET\x2191 " + FormatRateLabel(curNetTx), 86);

            std::wstring peakStr = L"峰值 " + FormatRateLabel(peakNetRx);
            Gdiplus::RectF pkR(static_cast<float>(W - pad - Scale(138)), legY,
                               static_cast<float>(Scale(128)), legH);
            g.DrawString(peakStr.c_str(), -1, &axisFont, pkR, &sfRight, &subBr);

            // Plot rectangle
            const int plotL = pad + Scale(42);
            const int plotT = speedCardTop + Scale(26);
            const int plotR = W - pad - Scale(10);
            const int plotB = speedCardTop + speedCardH - Scale(18);
            rcSpeedPlot_ = {plotL, plotT, plotR, plotB};
            const float plotW = static_cast<float>(std::max(1, plotR - plotL));
            const float plotH = static_cast<float>(std::max(1, plotB - plotT));

            // Horizontal dashed grid + Y axis labels
            Gdiplus::Pen gridPen(gridCol, 1.0f);
            gridPen.SetDashStyle(Gdiplus::DashStyleDot);
            for (int i = 0; i <= 3; ++i) {
                float frac = i / 3.0f;
                float y = plotB - frac * plotH;
                g.DrawLine(&gridPen, static_cast<float>(plotL), y, static_cast<float>(plotR), y);
                std::wstring lbl = FormatAxisRate(yCeil * frac);
                Gdiplus::RectF lr(static_cast<float>(pad + Scale(2)), y - Scale(7),
                                  static_cast<float>(Scale(36)), static_cast<float>(Scale(14)));
                g.DrawString(lbl.c_str(), -1, &axisFont, lr, &sfRight, &subBr);
            }

            // X-axis time hints
            std::wstring leftTimeLbl = L"-" + std::to_wstring(windowSec_ / 60) + L"m";
            Gdiplus::RectF xlR(static_cast<float>(plotL), static_cast<float>(plotB + Scale(2)),
                               static_cast<float>(Scale(50)), static_cast<float>(Scale(13)));
            Gdiplus::RectF xrR(static_cast<float>(plotR - Scale(50)), static_cast<float>(plotB + Scale(2)),
                               static_cast<float>(Scale(50)), static_cast<float>(Scale(13)));
            Gdiplus::RectF xmR(static_cast<float>(plotL + plotW * 0.5f - Scale(40)), static_cast<float>(plotB + Scale(2)),
                               static_cast<float>(Scale(80)), static_cast<float>(Scale(13)));
            g.DrawString(leftTimeLbl.c_str(), -1, &axisFont, xlR, &sfLeft, &subBr);
            std::wstring recInfo = L"已记录 " + std::to_wstring(nPts) + L"s";
            g.DrawString(recInfo.c_str(), -1, &axisFont, xmR, &sfCenter, &subBr);
            g.DrawString(L"现在", -1, &axisFont, xrR, &sfRight, &subBr);

            // Plot helper for throughput series
            auto drawAreaSeries = [&](auto valueGetter, Gdiplus::Color lineCol, bool fillArea, bool dashed) {
                if (nPts < 2) return;
                std::vector<Gdiplus::PointF> linePts;
                linePts.reserve(static_cast<size_t>(nPts));
                for (int i = 0; i < nPts; ++i) {
                    float sx = plotL + (static_cast<float>(xOffsetSlots + i) / static_cast<float>(slots - 1)) * plotW;
                    double v = std::clamp(valueGetter(pts[i]), 0.0, yCeil);
                    float sy = plotB - static_cast<float>(v / yCeil) * plotH;
                    linePts.push_back(Gdiplus::PointF(sx, sy));
                }

                if (fillArea) {
                    std::vector<Gdiplus::PointF> poly = linePts;
                    poly.push_back(Gdiplus::PointF(linePts.back().X, static_cast<float>(plotB)));
                    poly.push_back(Gdiplus::PointF(linePts.front().X, static_cast<float>(plotB)));
                    Gdiplus::LinearGradientBrush grad(
                        Gdiplus::PointF(0, static_cast<float>(plotT)),
                        Gdiplus::PointF(0, static_cast<float>(plotB)),
                        Gdiplus::Color(light ? 55 : 68, lineCol.GetR(), lineCol.GetG(), lineCol.GetB()),
                        Gdiplus::Color(4, lineCol.GetR(), lineCol.GetG(), lineCol.GetB()));
                    g.FillPolygon(&grad, poly.data(), static_cast<INT>(poly.size()));
                }

                Gdiplus::Pen pen(lineCol, dashed ? 1.25f : 1.85f);
                if (dashed) pen.SetDashStyle(Gdiplus::DashStyleDash);
                pen.SetLineJoin(Gdiplus::LineJoinRound);
                g.DrawLines(&pen, linePts.data(), static_cast<INT>(linePts.size()));
            };

            drawAreaSeries([](const HistoryPoint& p) { return p.netRx; }, colNetRx, true, false);
            drawAreaSeries([](const HistoryPoint& p) { return p.vpnRx; }, colVpn, true, false);
            drawAreaSeries([](const HistoryPoint& p) { return p.netTx; }, colNetTx, false, true);
        }

        // ======================================================
        // 3. Bottom Chart: Dual Latency (Direct vs Proxy RTT)
        // ======================================================
        drawCardBg(latCardTop, latCardH);
        {
            int maxMs = 0;
            int curDir = -1, curPrx = -1;
            int64_t sumDir = 0, cntDir = 0, sumPrx = 0, cntPrx = 0;
            for (const auto& p : pts) {
                if (p.directMs >= 0) {
                    maxMs = std::max(maxMs, p.directMs);
                    sumDir += p.directMs;
                    ++cntDir;
                }
                if (p.proxyMs >= 0) {
                    maxMs = std::max(maxMs, p.proxyMs);
                    sumPrx += p.proxyMs;
                    ++cntPrx;
                }
            }
            if (!pts.empty()) {
                curDir = pts.back().directMs;
                curPrx = pts.back().proxyMs;
            }
            double yCeil = NiceLatencyCeiling(maxMs);

            const float legY = static_cast<float>(latCardTop + Scale(6));
            const float legH = static_cast<float>(Scale(16));
            float lx = static_cast<float>(pad + Scale(10));

            auto drawLatLegend = [&](Gdiplus::Color col, const std::wstring& txt, float wDip) {
                float dot = static_cast<float>(Scale(7));
                Gdiplus::SolidBrush db(col);
                g.FillEllipse(&db, lx, legY + (legH - dot) * 0.5f, dot, dot);
                Gdiplus::RectF tr(lx + dot + Scale(4), legY, static_cast<float>(Scale(static_cast<int>(wDip))), legH);
                g.DrawString(txt.c_str(), -1, &monoFont, tr, &sfLeft, &mainBr);
                lx += dot + Scale(4) + Scale(static_cast<int>(wDip));
            };

            std::wstring dirTxt = L"直连 " + (curDir >= 0 ? (std::to_wstring(curDir) + L"ms") : L"--");
            if (cntDir > 0) dirTxt += L" (均" + std::to_wstring(sumDir / cntDir) + L")";
            std::wstring prxTxt = L"梯子 " + (curPrx >= 0 ? (std::to_wstring(curPrx) + L"ms")
                                                          : (curPrx == -2 ? L"OFF" : L"ERR"));
            if (cntPrx > 0) prxTxt += L" (均" + std::to_wstring(sumPrx / cntPrx) + L")";

            drawLatLegend(colDirLat, dirTxt, 138);
            drawLatLegend(colPrxLat, prxTxt, 145);

            const int plotL = pad + Scale(42);
            const int plotT = latCardTop + Scale(25);
            const int plotR = W - pad - Scale(10);
            const int plotB = latCardTop + latCardH - Scale(10);
            rcLatPlot_ = {plotL, plotT, plotR, plotB};
            const float plotW = static_cast<float>(std::max(1, plotR - plotL));
            const float plotH = static_cast<float>(std::max(1, plotB - plotT));

            Gdiplus::Pen gridPen(gridCol, 1.0f);
            gridPen.SetDashStyle(Gdiplus::DashStyleDot);
            for (int i = 0; i <= 2; ++i) {
                float frac = i / 2.0f;
                float y = plotB - frac * plotH;
                g.DrawLine(&gridPen, static_cast<float>(plotL), y, static_cast<float>(plotR), y);
                std::wstring lbl = std::to_wstring(static_cast<int>(std::round(yCeil * frac))) + L"ms";
                Gdiplus::RectF lr(static_cast<float>(pad + Scale(2)), y - Scale(7),
                                  static_cast<float>(Scale(36)), static_cast<float>(Scale(14)));
                g.DrawString(lbl.c_str(), -1, &axisFont, lr, &sfRight, &subBr);
            }

            // Draw segmented latency series (skips gaps where timeout/off)
            auto drawLatencySeries = [&](auto msGetter, Gdiplus::Color lineCol) {
                if (nPts < 2) return;
                Gdiplus::Pen pen(lineCol, 1.8f);
                pen.SetLineJoin(Gdiplus::LineJoinRound);
                std::vector<Gdiplus::PointF> seg;

                auto flushSeg = [&]() {
                    if (seg.size() >= 2) {
                        g.DrawLines(&pen, seg.data(), static_cast<INT>(seg.size()));
                    } else if (seg.size() == 1) {
                        Gdiplus::SolidBrush db(lineCol);
                        g.FillEllipse(&db, seg[0].X - 2.0f, seg[0].Y - 2.0f, 4.0f, 4.0f);
                    }
                    seg.clear();
                };

                for (int i = 0; i < nPts; ++i) {
                    int ms = msGetter(pts[i]);
                    if (ms < 0) {
                        flushSeg();
                        continue;
                    }
                    float sx = plotL + (static_cast<float>(xOffsetSlots + i) / static_cast<float>(slots - 1)) * plotW;
                    double clamped = std::clamp(static_cast<double>(ms), 0.0, yCeil);
                    float sy = plotB - static_cast<float>(clamped / yCeil) * plotH;
                    seg.push_back(Gdiplus::PointF(sx, sy));
                }
                flushSeg();
            };

            drawLatencySeries([](const HistoryPoint& p) { return p.directMs; }, colDirLat);
            drawLatencySeries([](const HistoryPoint& p) { return p.proxyMs; }, colPrxLat);
        }

        // ======================================================
        // 4. Interactive Hover Crosshair & Historical Inspection
        // ======================================================
        if (mouseInside_ && nPts >= 1 &&
            (PtInRect(&rcSpeedPlot_, mousePos_) || PtInRect(&rcLatPlot_, mousePos_))) {
            int plotL = rcSpeedPlot_.left;
            int plotR = rcSpeedPlot_.right;
            float plotW = static_cast<float>(std::max(1, plotR - plotL));
            float rel = std::clamp((mousePos_.x - plotL) / plotW, 0.0f, 1.0f);
            int slotIdx = static_cast<int>(std::round(rel * (slots - 1)));
            int dataIdx = slotIdx - xOffsetSlots;

            if (dataIdx >= 0 && dataIdx < nPts) {
                const HistoryPoint& hp = pts[static_cast<size_t>(dataIdx)];
                float cx = plotL + (static_cast<float>(slotIdx) / static_cast<float>(slots - 1)) * plotW;

                Gdiplus::Pen crossPen(light ? Gdiplus::Color(150, 70, 80, 100)
                                            : Gdiplus::Color(150, 200, 212, 232),
                                      1.0f);
                crossPen.SetDashStyle(Gdiplus::DashStyleDash);
                g.DrawLine(&crossPen, cx, static_cast<float>(rcSpeedPlot_.top),
                           cx, static_cast<float>(rcSpeedPlot_.bottom));
                g.DrawLine(&crossPen, cx, static_cast<float>(rcLatPlot_.top),
                           cx, static_cast<float>(rcLatPlot_.bottom));

                int agoSec = (nPts - 1) - dataIdx;
                std::wstringstream tip;
                tip << (agoSec == 0 ? L"现在" : (std::to_wstring(agoSec) + L"秒前")) << L"\n"
                    << L"NET \x2193 " << FormatRateLabel(hp.netRx) << L"  \x2191 " << FormatRateLabel(hp.netTx) << L"\n"
                    << L"VPN   " << FormatRateLabel(hp.vpnRx) << L"\n"
                    << L"延迟  直连 " << (hp.directMs >= 0 ? (std::to_wstring(hp.directMs) + L"ms") : L"--")
                    << L" | 梯子 " << (hp.proxyMs >= 0 ? (std::to_wstring(hp.proxyMs) + L"ms")
                                                       : (hp.proxyMs == -2 ? L"OFF" : L"ERR"));

                std::wstring tipStr = tip.str();
                float boxW = static_cast<float>(Scale(178));
                float boxH = static_cast<float>(Scale(62));
                float bx = (cx + Scale(10) + boxW < plotR) ? (cx + Scale(10)) : (cx - Scale(10) - boxW);
                float by = static_cast<float>(rcSpeedPlot_.top + Scale(4));

                Gdiplus::RectF tipRect(bx, by, boxW, boxH);
                Gdiplus::GraphicsPath tp;
                AddRoundRect(tp, tipRect, static_cast<float>(Scale(6)));
                Gdiplus::SolidBrush tBg(light ? Gdiplus::Color(242, 255, 255, 255)
                                              : Gdiplus::Color(238, 18, 22, 30));
                Gdiplus::Pen tPen(borderCol, 1.0f);
                g.FillPath(&tBg, &tp);
                g.DrawPath(&tPen, &tp);

                Gdiplus::RectF textR(bx + Scale(7), by + Scale(5), boxW - Scale(14), boxH - Scale(10));
                Gdiplus::StringFormat sfMulti;
                sfMulti.SetAlignment(Gdiplus::StringAlignmentNear);
                sfMulti.SetLineAlignment(Gdiplus::StringAlignmentNear);
                g.DrawString(tipStr.c_str(), -1, &axisFont, textR, &sfMulti, &mainBr);
            }
        }
    }

    BitBlt(hdc, 0, 0, W, H, hdcMem, 0, 0, SRCCOPY);
    SelectObject(hdcMem, oldBmp);
    DeleteObject(hBmp);
    DeleteDC(hdcMem);
}
