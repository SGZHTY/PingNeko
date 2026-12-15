#pragma once

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

#include <cstdint>

enum class NekoMood {
    Idle = 0,    // Normal low traffic, blinks occasionally, 'ω' mouth
    Charging,    // Medium traffic, excited bright eyes, small charge orb
    Laser,       // High throughput or user-clicked poke -> BLASTING LASER!
    Dizzy,       // High latency / lag -> spiral eyes, droopy ears, sweat drop
    Dead         // Direct or proxy timeout / unreachable -> X_X face
};

struct NekoRenderState {
    NekoMood mood = NekoMood::Idle;
    bool proxyDominant = false; // true = purple+lime cyber laser, false = neon-lime laser
    float laserPower = 0.0f;    // 0.0 .. 1.0 intensity
    float animPhase = 0.0f;     // continuous radians for pulse/particles/spin
    float blinkAmount = 0.0f;   // 0.0 = eyes open, 1.0 = eyes closed
    bool lightTheme = false;
};

class NekoRenderer {
public:
    // Computes exact mouth anchor coordinates inside `box` so laser origin aligns 1:1 with the mouth
    static void GetMouthOrigin(const Gdiplus::RectF& box,
                               const NekoRenderState& st,
                               float& outMouthX, float& outMouthY);

    // Draws the laser beam layer behind the speed text so numbers stay 100% readable
    static void DrawLaserBeamLayer(Gdiplus::Graphics& g,
                                   float mouthX, float mouthY,
                                   float targetRightX, float scale,
                                   const NekoRenderState& st);

    // Draws the minimal chibi cat mascot inside `box` (recommended ~42x44 DIPs)
    // Outputs the screen-local mouth coordinates for laser beam alignment.
    static void DrawNekoFace(Gdiplus::Graphics& g,
                             const Gdiplus::RectF& box,
                             const NekoRenderState& st,
                             float& outMouthX, float& outMouthY);

    // Draws matching chibi neon-ear cat tray icon (32x32)
    static HICON CreateNekoTrayIcon();
};
