#include "neko_renderer.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr float kPi = 3.1415926535f;

void ComputeTransform(const Gdiplus::RectF& box, float& unit, float& ox, float& oy) {
    unit = std::min(box.Width / 42.0f, box.Height / 44.0f);
    ox = box.X + (box.Width - 42.0f * unit) * 0.5f;
    oy = box.Y + (box.Height - 44.0f * unit) * 0.5f;
}

void ComputeShake(const NekoRenderState& st, float& shakeX, float& shakeY) {
    if (st.mood == NekoMood::Laser) {
        shakeX = -0.8f + std::sin(st.animPhase * 14.0f) * 0.6f;
        shakeY = std::cos(st.animPhase * 12.0f) * 0.4f;
    } else {
        shakeX = 0.0f;
        shakeY = 0.0f;
    }
}

void DrawSpiralEye(Gdiplus::Graphics& g, float cx, float cy, float radius, float spinRad, Gdiplus::Color col, float strokeW) {
    Gdiplus::Pen pen(col, strokeW);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);

    constexpr int kSteps = 18;
    Gdiplus::PointF pts[kSteps];
    for (int i = 0; i < kSteps; ++i) {
        float t = static_cast<float>(i) / static_cast<float>(kSteps - 1);
        float angle = spinRad + t * 2.15f * 2.0f * kPi;
        float r = t * radius;
        pts[i] = Gdiplus::PointF(cx + std::cos(angle) * r, cy + std::sin(angle) * r);
    }
    g.DrawCurve(&pen, pts, kSteps);
}

} // namespace

void NekoRenderer::GetMouthOrigin(const Gdiplus::RectF& box,
                                  const NekoRenderState& st,
                                  float& outMouthX, float& outMouthY) {
    float unit = 1.0f, ox = 0.0f, oy = 0.0f;
    ComputeTransform(box, unit, ox, oy);
    float sx = 0.0f, sy = 0.0f;
    ComputeShake(st, sx, sy);

    const bool isLaser = (st.mood == NekoMood::Laser);
    // Exact center-right of the open mouth (raised to virtual y=28.5 so beam shoots straight out of mouth!)
    outMouthX = ox + ((isLaser ? 24.5f : 23.0f) + sx) * unit;
    outMouthY = oy + (28.5f + sy) * unit;
}

void NekoRenderer::DrawLaserBeamLayer(Gdiplus::Graphics& g,
                                      float mouthX, float mouthY,
                                      float targetRightX, float scale,
                                      const NekoRenderState& st) {
    const Gdiplus::Color neonCol = st.proxyDominant
                                       ? Gdiplus::Color(235, 198, 138, 255)
                                       : Gdiplus::Color(240, 146, 255, 64);

    if (st.mood == NekoMood::Charging) {
        float pulse = 0.78f + 0.22f * std::sin(st.animPhase * 4.0f);
        float r = (2.6f + 1.4f * st.laserPower) * scale * pulse;
        Gdiplus::Pen ringPen(neonCol, std::max(1.2f, 1.4f * scale));
        g.DrawEllipse(&ringPen, mouthX - r, mouthY - r, r * 2.0f, r * 2.0f);
        return;
    }

    if (st.mood != NekoMood::Laser || st.laserPower <= 0.02f) {
        return;
    }

    const float beamLen = std::max(24.0f, targetRightX - mouthX);
    const float p = std::clamp(st.laserPower, 0.35f, 1.0f);
    const float jitter = 0.93f + 0.07f * std::sin(st.animPhase * 11.0f);
    const float halfH = (10.0f + 4.5f * p) * scale * jitter;
    const float neckLen = std::min(beamLen * 0.24f, 22.0f * scale);
    const float cy = mouthY;

    // Subtle faint inner wash + crisp open-ended parabolic laser lines centered directly on the mouth!
    Gdiplus::GraphicsPath fillPath;
    fillPath.AddBezier(
        mouthX, cy - 1.2f * scale,
        mouthX + neckLen * 0.35f, cy - halfH * 0.88f,
        mouthX + neckLen * 0.85f, cy - halfH,
        mouthX + neckLen, cy - halfH);
    fillPath.AddLine(mouthX + neckLen, cy - halfH, mouthX + beamLen, cy - halfH * 1.03f);
    fillPath.AddLine(mouthX + beamLen, cy - halfH * 1.03f, mouthX + beamLen, cy + halfH * 1.03f);
    fillPath.AddLine(mouthX + beamLen, cy + halfH * 1.03f, mouthX + neckLen, cy + halfH);
    fillPath.AddBezier(
        mouthX + neckLen, cy + halfH,
        mouthX + neckLen * 0.85f, cy + halfH,
        mouthX + neckLen * 0.35f, cy + halfH * 0.88f,
        mouthX, cy + 1.2f * scale);
    fillPath.CloseFigure();

    Gdiplus::LinearGradientBrush faintFill(
        Gdiplus::PointF(mouthX, cy),
        Gdiplus::PointF(mouthX + beamLen, cy),
        Gdiplus::Color(static_cast<BYTE>(22 + 16 * p), neonCol.GetR(), neonCol.GetG(), neonCol.GetB()),
        Gdiplus::Color(0, neonCol.GetR(), neonCol.GetG(), neonCol.GetB()));
    g.FillPath(&faintFill, &fillPath);

    Gdiplus::GraphicsPath openRim;
    openRim.AddLine(mouthX + beamLen, cy - halfH * 1.03f, mouthX + neckLen, cy - halfH);
    openRim.AddBezier(
        mouthX + neckLen, cy - halfH,
        mouthX + neckLen * 0.85f, cy - halfH,
        mouthX + neckLen * 0.35f, cy - halfH * 0.88f,
        mouthX, cy);
    openRim.AddBezier(
        mouthX, cy,
        mouthX + neckLen * 0.35f, cy + halfH * 0.88f,
        mouthX + neckLen * 0.85f, cy + halfH,
        mouthX + neckLen, cy + halfH);
    openRim.AddLine(mouthX + neckLen, cy + halfH, mouthX + beamLen, cy + halfH * 1.03f);

    Gdiplus::LinearGradientBrush rimGrad(
        Gdiplus::PointF(mouthX, cy),
        Gdiplus::PointF(mouthX + beamLen, cy),
        neonCol,
        Gdiplus::Color(0, neonCol.GetR(), neonCol.GetG(), neonCol.GetB()));
    Gdiplus::Pen rimPen(&rimGrad, (2.1f + 0.9f * p) * scale);
    rimPen.SetLineJoin(Gdiplus::LineJoinRound);
    g.DrawPath(&rimPen, &openRim);

    // 2 moving shockwave ring arcs streaming strictly LEFT -> RIGHT from mouth
    for (int i = 0; i < 2; ++i) {
        float t = std::fmod(st.animPhase * 0.16f + i * 0.5f, 1.0f);
        if (t < 0.0f) t += 1.0f;
        float rx = mouthX + neckLen * 0.40f + t * (beamLen - neckLen * 0.40f);
        float rh = halfH * (0.94f + 0.14f * t);
        float rw = (4.0f + 1.8f * t) * scale;
        BYTE alpha = static_cast<BYTE>(std::clamp((1.0f - t) * 210.0f, 0.0f, 210.0f));
        Gdiplus::Pen shockPen(Gdiplus::Color(alpha, neonCol.GetR(), neonCol.GetG(), neonCol.GetB()),
                              (1.5f + 0.5f * p) * scale);
        shockPen.SetStartCap(Gdiplus::LineCapRound);
        shockPen.SetEndCap(Gdiplus::LineCapRound);
        g.DrawArc(&shockPen, rx - rw * 0.5f, cy - rh, rw, rh * 2.0f, 100.0f, 160.0f);
    }
}

void NekoRenderer::DrawNekoFace(Gdiplus::Graphics& g,
                                const Gdiplus::RectF& box,
                                const NekoRenderState& st,
                                float& outMouthX, float& outMouthY) {
    float unit = 1.0f, ox = 0.0f, oy = 0.0f;
    ComputeTransform(box, unit, ox, oy);
    float shakeX = 0.0f, shakeY = 0.0f;
    ComputeShake(st, shakeX, shakeY);

    auto X = [&](float vx) { return ox + vx * unit; };
    auto Y = [&](float vy) { return oy + vy * unit; };
    auto S = [&](float v) { return v * unit; };

    const bool isLaser = (st.mood == NekoMood::Laser);
    const bool isCharging = (st.mood == NekoMood::Charging);
    const bool isDizzy = (st.mood == NekoMood::Dizzy);
    const bool isDead = (st.mood == NekoMood::Dead);

    // Whole minimalist cat shifts line color by network state
    Gdiplus::Color lineCol;
    Gdiplus::Color accentCol;
    if (isLaser) {
        lineCol = st.proxyDominant ? Gdiplus::Color(255, 206, 154, 255) : Gdiplus::Color(255, 156, 255, 68);
        accentCol = Gdiplus::Color(235, 224, 255, 168);
    } else if (isCharging) {
        lineCol = st.proxyDominant ? Gdiplus::Color(245, 198, 152, 255) : Gdiplus::Color(245, 158, 248, 96);
        accentCol = Gdiplus::Color(220, 174, 252, 64);
    } else if (isDead) {
        lineCol = Gdiplus::Color(245, 248, 98, 98);
        accentCol = Gdiplus::Color(190, 248, 98, 98);
    } else if (isDizzy) {
        lineCol = Gdiplus::Color(245, 248, 198, 72);
        accentCol = Gdiplus::Color(200, 248, 198, 72);
    } else {
        lineCol = st.lightTheme ? Gdiplus::Color(245, 36, 42, 52) : Gdiplus::Color(245, 236, 240, 248);
        accentCol = Gdiplus::Color(235, 162, 250, 62);
    }

    const Gdiplus::Color redCol(240, 238, 78, 86);

    const float earDroop = isDizzy ? 3.2f : (isDead ? 4.8f : 0.0f);
    const float earBack = isLaser ? -1.8f : 0.0f;

    const float sw = std::max(1.6f, S(1.9f));
    Gdiplus::Pen pen(lineCol, sw);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);

    Gdiplus::Pen thinPen(lineCol, std::max(1.3f, S(1.55f)));
    thinPen.SetLineJoin(Gdiplus::LineJoinRound);
    thinPen.SetStartCap(Gdiplus::LineCapRound);
    thinPen.SetEndCap(Gdiplus::LineCapRound);

    // --------------------------------------------------------
    // 1. Simplified Compact Cat Ears (higher & cleaner so eyes+mouth sit higher)
    // --------------------------------------------------------
    const float lTipX = 9.0f + earBack - earDroop * 0.4f + shakeX;
    const float lTipY = 5.0f + earDroop + shakeY;
    const float rTipX = 33.0f + earBack + earDroop * 0.4f + shakeX;
    const float rTipY = 5.0f + earDroop + shakeY;

    // Clean simple open ear chevrons (no cluttered inner double-triangles!)
    Gdiplus::PointF lEar[3] = {
        {X(7.2f + shakeX), Y(14.5f + shakeY)},
        {X(lTipX), Y(lTipY)},
        {X(16.2f + shakeX), Y(12.2f + shakeY)}
    };
    Gdiplus::PointF rEar[3] = {
        {X(25.8f + shakeX), Y(12.2f + shakeY)},
        {X(rTipX), Y(rTipY)},
        {X(34.8f + shakeX), Y(14.5f + shakeY)}
    };
    g.DrawLines(&pen, lEar, 3);
    g.DrawLines(&pen, rEar, 3);

    // Just one tiny neon-lime dash inside each ear (ultra-clean accent)
    Gdiplus::Pen dashPen(accentCol, std::max(1.2f, S(1.4f)));
    dashPen.SetStartCap(Gdiplus::LineCapRound);
    dashPen.SetEndCap(Gdiplus::LineCapRound);
    g.DrawLine(&dashPen, X(lTipX + 1.5f), Y(lTipY + 4.0f), X(lTipX + 2.8f), Y(lTipY + 6.8f));
    g.DrawLine(&dashPen, X(rTipX - 1.5f), Y(rTipY + 4.0f), X(rTipX - 2.8f), Y(rTipY + 6.8f));

    // --------------------------------------------------------
    // 2. Raised Minimal Line-Art Eyes (y=21.2 — deadpan cute '| |', NO beans, NO arcs!)
    // --------------------------------------------------------
    const float lx = X(13.8f + shakeX);
    const float rx = X(28.2f + shakeX);
    const float ey = Y(21.2f + shakeY);

    if (isLaser) {
        // Bold squeezed '> <' eyes!
        Gdiplus::Pen sqPen(lineCol, std::max(1.9f, S(2.25f)));
        sqPen.SetStartCap(Gdiplus::LineCapRound);
        sqPen.SetEndCap(Gdiplus::LineCapRound);
        sqPen.SetLineJoin(Gdiplus::LineJoinRound);

        Gdiplus::PointF lEye[3] = {
            {lx - S(3.0f), ey - S(2.5f)},
            {lx + S(2.6f), ey},
            {lx - S(3.0f), ey + S(2.5f)}
        };
        Gdiplus::PointF rEye[3] = {
            {rx + S(3.0f), ey - S(2.5f)},
            {rx - S(2.6f), ey},
            {rx + S(3.0f), ey + S(2.5f)}
        };
        g.DrawLines(&sqPen, lEye, 3);
        g.DrawLines(&sqPen, rEye, 3);
    } else if (isDead) {
        float d = S(2.5f);
        for (float ex : {lx, rx}) {
            g.DrawLine(&pen, ex - d, ey - d, ex + d, ey + d);
            g.DrawLine(&pen, ex + d, ey - d, ex - d, ey + d);
        }
    } else if (isDizzy) {
        DrawSpiralEye(g, lx, ey, S(3.1f), st.animPhase * 2.5f, lineCol, std::max(1.2f, S(1.4f)));
        DrawSpiralEye(g, rx, ey, S(3.1f), -st.animPhase * 2.5f, lineCol, std::max(1.2f, S(1.4f)));

        Gdiplus::Pen dropPen(Gdiplus::Color(235, 86, 202, 255), std::max(1.2f, S(1.35f)));
        Gdiplus::PointF dp[4] = {
            {X(37.2f), Y(14.5f)}, {X(39.0f), Y(18.5f)}, {X(37.2f), Y(19.9f)}, {X(35.4f), Y(18.5f)}
        };
        g.DrawClosedCurve(&dropPen, dp, 4);
    } else if (st.blinkAmount > 0.55f) {
        // Quick flat blink '—  —'
        float hw = S(2.8f);
        for (float ex : {lx, rx}) {
            g.DrawLine(&pen, ex - hw, ey, ex + hw, ey);
        }
    } else if (isCharging) {
        // Sharp determined diagonal slits '\  /'
        float hw = S(2.9f);
        g.DrawLine(&pen, lx - hw, ey - S(1.2f), lx + hw, ey + S(0.9f));
        g.DrawLine(&pen, rx + hw, ey - S(1.2f), rx - hw, ey + S(0.9f));
    } else {
        // Crisp minimalist vertical line cat eyes '|  |' (cool & cute deadpan '| ω |')
        Gdiplus::Pen eyePen(lineCol, std::max(2.0f, S(2.3f)));
        eyePen.SetStartCap(Gdiplus::LineCapRound);
        eyePen.SetEndCap(Gdiplus::LineCapRound);
        float hh = S(2.5f);
        for (float ex : {lx, rx}) {
            g.DrawLine(&eyePen, ex, ey - hh, ex, ey + hh);
        }
    }

    // --------------------------------------------------------
    // 3. Raised Cat Mouth (y=28.5 — aligned directly with laser beam!)
    // --------------------------------------------------------
    const float mx = X((isLaser ? 22.0f : 21.0f) + shakeX);
    const float my = Y(28.5f + shakeY);
    GetMouthOrigin(box, st, outMouthX, outMouthY);

    if (isLaser) {
        // Open mouth shooting the laser straight out to the right + playful tongue line!
        Gdiplus::PointF mTri[3] = {
            {mx - S(3.2f), my - S(1.6f)},
            {mx + S(3.2f), my - S(1.6f)},
            {mx + S(0.3f), my + S(2.6f)}
        };
        g.DrawPolygon(&pen, mTri, 3);

        Gdiplus::Pen tonguePen(redCol, std::max(1.4f, S(1.6f)));
        tonguePen.SetStartCap(Gdiplus::LineCapRound);
        tonguePen.SetEndCap(Gdiplus::LineCapRound);
        g.DrawArc(&tonguePen, mx - S(1.4f), my - S(0.4f), S(3.0f), S(5.0f), 10.0f, 165.0f);
    } else if (isCharging) {
        float mr = S(2.0f);
        g.DrawEllipse(&thinPen, mx - mr, my - mr * 0.85f, mr * 2.0f, mr * 1.7f);
    } else if (isDizzy || isDead) {
        Gdiplus::PointF wpts[5] = {
            {mx - S(3.4f), my + S(0.4f)},
            {mx - S(1.7f), my - S(0.8f)},
            {mx, my + S(0.5f)},
            {mx + S(1.7f), my - S(0.8f)},
            {mx + S(3.4f), my + S(0.4f)}
        };
        g.DrawCurve(&thinPen, wpts, 5);
    } else {
        // Signature cute 'ω' mouth
        Gdiplus::PointF w1[3] = {
            {mx - S(3.4f), my - S(0.4f)},
            {mx - S(1.7f), my + S(1.3f)},
            {mx, my - S(0.4f)}
        };
        Gdiplus::PointF w2[3] = {
            {mx, my - S(0.4f)},
            {mx + S(1.7f), my + S(1.3f)},
            {mx + S(3.4f), my - S(0.4f)}
        };
        g.DrawCurve(&thinPen, w1, 3);
        g.DrawCurve(&thinPen, w2, 3);
    }
}

HICON NekoRenderer::CreateNekoTrayIcon() {
    const int sz = 32;
    Gdiplus::Bitmap bmp(sz, sz, PixelFormat32bppARGB);
    {
        Gdiplus::Graphics g(&bmp);
        g.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));

        NekoRenderState st;
        st.mood = NekoMood::Idle;
        st.lightTheme = false;
        float mx = 0.0f, my = 0.0f;
        DrawNekoFace(g, Gdiplus::RectF(0.0f, 0.0f, 32.0f, 32.0f), st, mx, my);
    }
    HICON hIcon = nullptr;
    bmp.GetHICON(&hIcon);
    return hIcon;
}
