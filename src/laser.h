#pragma once

#include "canvas2d.h"
#include <windows.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace cat {

enum class CursorStyle : int {
    CatnipWand   = 0, // 绿色逗猫棒（支持随鼠标移动 2D 弹性弯曲晃动）
    SystemNative = 1, // 保留系统原指针
    ToyMouse     = 2  // 玩具小灰鼠（支持随鼠标移动粉色尾巴弹性摆动）
};

// Pure Win32 + software AA green wire cat teaser wand cursor with 2D elastic spring-bend cache.
// Zero GDI+, zero VRAM, zero registry writes, zero per-frame bitmap re-rasterization once cached.
// Click hotspot stays pixel-locked at the upper-left fluffy tip across all bend states!
class LaserCursor {
public:
    static constexpr std::array<DWORD, 9> MAIN_CURSOR_IDS = {
        32512, 32513, 32514, 32515, 32516,
        32648, 32649, 32650, 32651
    };
    // 5 resize/move cursor slots: NWSE, NESW, WE, NS, SIZEALL
    static constexpr std::array<DWORD, 5> RESIZE_CURSOR_IDS = {
        32642, 32643, 32644, 32645, 32646
    };

    // Quantized 2D bend grid: qx in [-4..+4] (9 levels), qy in [-2..+2] (5 levels) -> 45 states max (~400 KB)
    static constexpr int QX_HALF = 4;
    static constexpr int QY_HALF = 2;
    static constexpr int QX_CNT  = QX_HALF * 2 + 1;
    static constexpr int QY_CNT  = QY_HALF * 2 + 1;

    // Fixed anchor inside the 32x32 logical cursor canvas leaving generous sway room on all sides
    static constexpr double ANCHOR_X = 10.5;
    static constexpr double ANCHOR_Y = 6.0;
    // Fixed click hotspot at the leading upper-left edge of the fluffy pom (relative to canvas origin)
    static constexpr double HOT_X = ANCHOR_X - 1.4; // 9.1
    static constexpr double HOT_Y = ANCHOR_Y - 1.3; // 4.7
    // Fixed click hotspot at the tip of the toy mouse's dark nose (lying flat on the desktop)
    static constexpr double MOUSE_HOT_X = 3.4;
    static constexpr double MOUSE_HOT_Y = 16.5;

    // SPI_SETCURSORS reloads the user's cursor scheme cleanly without touching registry.
    static bool restore() {
        cache().resizeApplied = false;
        return SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, 0) != FALSE;
    }

    // Renders the green wire cat teaser wand with 2D bend (bx, by) in [-1, +1] x [-1, +1].
    // bx < 0 bends left, bx > 0 bends right; by < 0 bends up, by > 0 bends down.
    // The fluffy top-left tip stays anchored at (ox + ANCHOR_X*s, oy + ANCHOR_Y*s) so clicking never drifts.
    static void drawCatnipWand(Canvas2D& c, double ox, double oy, double unitScale,
                               double bx = 0.0, double by = 0.0) {
        bx = std::clamp(bx, -1.0, 1.0);
        by = std::clamp(by, -1.0, 1.0);

        c.save();
        c.translate(ox, oy);
        c.scale(unitScale, unitScale);

        constexpr double p0x = ANCHOR_X;
        constexpr double p0y = ANCHOR_Y;

        // Smooth constant-arc-length cantilever beam from fixed fluffy tip P0 to handle.
        // Because the handle continues at the exact ending tangent angle theta(1),
        // a kink or sharp elbow is mathematically impossible in ANY direction!
        //
        // Neutral rest: straighter sleek diagonal (~64 deg down-right) with a subtle gentle bow.
        // Moving left  (bx < 0): arches smoothly LEFT  '(' with tip/belly curving leftward.
        // Moving right (bx > 0): arches smoothly RIGHT ')' with tip/belly curving rightward.
        // Moving up    (by < 0): tilts/bows smoothly upward; moving down (by > 0): bows downward.
        constexpr double wireLen   = 9.6;
        constexpr double handleLen = 4.35;
        constexpr int    NSEG      = 24;

        // Base angle (radians, 0=+X right, PI/2=+Y down)
        const double baseTheta = 64.0 * DEG;
        // Total smooth curvature along the wire (positive = curves clockwise/leftward-belly '(',
        // negative = curves counter-clockwise/rightward-belly ')').
        // Wait: in screen coords (+X right, +Y down):
        //   increasing theta rotates from +X toward +Y toward -X (clockwise = bends LEFT/DOWN).
        //   decreasing theta rotates from +Y toward +X (counter-clockwise = bends RIGHT/UP).
        // Start angle shifts opposite to curvature so the tip aims smoothly into the bend,
        // and the wire sweeps one clean, monotonic C-arc into the trailing handle!
        const double sway = std::clamp(bx * 0.85 - by * 0.35, -1.1, 1.1);
        const double tilt = std::clamp(by * 0.28 + bx * 0.12, -0.45, 0.45);

        // When moving LEFT  (bx=-1 => sway=-0.85): starts steeply down-left (thetaStart larger),
        // curves smoothly counter-clockwise -> belly bulges LEFT '(' cleanly!
        // When moving RIGHT (bx=+1 => sway=+0.85): starts flatter right (thetaStart smaller),
        // curves smoothly clockwise -> belly bulges RIGHT ')' cleanly!
        const double thetaStart = baseTheta - sway * 0.56 + tilt * 0.35;
        const double totalBend  = 0.14 + sway * 0.88 + tilt * 0.25; // subtle +8 deg rest bow, smooth +/-50 deg flex

        double ptsX[NSEG + 1], ptsY[NSEG + 1];
        ptsX[0] = p0x;
        ptsY[0] = p0y;
        const double ds = wireLen / NSEG;
        double curTheta = thetaStart;
        for (int i = 0; i < NSEG; ++i) {
            double uMid = (static_cast<double>(i) + 0.5) / NSEG;
            // Smooth cantilever curvature profile (concentrated gracefully in the flexible wire section)
            double th = thetaStart + totalBend * std::pow(uMid, 1.15);
            ptsX[i + 1] = ptsX[i] + std::cos(th) * ds;
            ptsY[i + 1] = ptsY[i] + std::sin(th) * ds;
            curTheta = th;
        }

        // Rigid cylindrical handle continues along the exact ending wire angle (100% seamless!)
        const double endTheta = thetaStart + totalBend;
        const double ux = std::cos(endTheta);
        const double uy = std::sin(endTheta);
        const double nx = -uy, ny = ux;
        const double h0x = ptsX[NSEG], h0y = ptsY[NSEG];
        const double h1x = h0x + ux * handleLen;
        const double h1y = h0y + uy * handleLen;
        (void)curTheta;

        auto traceIdxRange = [&](int i0, int i1) {
            c.beginPath();
            for (int i = i0; i <= i1; ++i) {
                if (i == i0) c.moveTo(ptsX[i], ptsY[i]);
                else c.lineTo(ptsX[i], ptsY[i]);
            }
        };

        auto traceSleeve = [&]() { traceIdxRange(3, 8); };
        auto traceWire   = [&]() { traceIdxRange(7, NSEG); };
        auto traceHandle = [&]() {
            c.beginPath();
            c.moveTo(h0x, h0y);
            c.lineTo(h1x, h1y);
        };

        // Prominent scalloped plush pom silhouette anchored at (p0x, p0y)
        struct Puff { double dx, dy, r; };
        static constexpr std::array<Puff, 8> puffs = {{
            { 0.00,  0.00, 1.48},
            {-1.12, -1.02, 0.72}, // leading upper-left fluff tip (hotspot!)
            {-0.18, -1.32, 0.74},
            { 0.88, -0.96, 0.72},
            { 1.18,  0.02, 0.66},
            {-1.25,  0.08, 0.72},
            {-0.76,  0.98, 0.68},
            { 0.35,  0.96, 0.62},
        }};

        auto fillFluff = [&](double expand) {
            c.beginPath();
            for (const auto& pf : puffs) {
                double r = pf.r + expand;
                c.moveTo(p0x + pf.dx + r, p0y + pf.dy);
                c.arc(p0x + pf.dx, p0y + pf.dy, r, 0.0, TAU);
            }
            c.fill();
        };

        // 1. Soft subtle drop shadow
        c.save();
        c.translate(0.45, 0.65);
        c.setFillStyle(RGBA{0, 0, 0, 36});
        c.setStrokeStyle(RGBA{0, 0, 0, 36});
        fillFluff(0.95);
        c.setLineWidth(2.65); traceSleeve(); c.stroke();
        c.setLineWidth(1.90); traceWire();   c.stroke();
        c.setLineWidth(3.55); traceHandle(); c.stroke();
        c.restore();

        // 2. Warm off-white sticker outline (#F6F6F3 — matches CatRig & YarnBall!)
        const RGBA sticker = RGBA::fromHex(0xF6F6F3);
        c.setFillStyle(sticker);
        c.setStrokeStyle(sticker);
        fillFluff(0.88);
        c.setLineWidth(2.55); traceSleeve(); c.stroke();
        c.setLineWidth(1.80); traceWire();   c.stroke();
        c.setLineWidth(3.40); traceHandle(); c.stroke();

        // 3. Slender flexible green steel wire
        c.setStrokeStyle(RGBA::fromHex(0x1AA245));
        c.setLineWidth(0.72);
        traceWire();
        c.stroke();

        // 4. Short upper green sleeve
        c.setStrokeStyle(RGBA::fromHex(0x169A40));
        c.setLineWidth(1.38);
        traceSleeve();
        c.stroke();

        c.setStrokeStyle(RGBA::fromHex(0x47CE6D, 185));
        c.setLineWidth(0.36);
        c.beginPath();
        for (int i = 3; i <= 8; ++i) {
            double x = ptsX[i] + 0.22, y = ptsY[i] - 0.18;
            if (i == 3) c.moveTo(x, y);
            else c.lineTo(x, y);
        }
        c.stroke();

        // 5. Plush pale-green fluffy pom tip
        c.setFillStyle(RGBA::fromHex(0x6CC744));
        fillFluff(0.0);

        c.setFillStyle(RGBA::fromHex(0xA4E660));
        c.beginPath();
        for (const auto& pf : puffs) {
            double r = pf.r * 0.86;
            double px = p0x + pf.dx - 0.16;
            double py = p0y + pf.dy - 0.18;
            c.moveTo(px + r, py);
            c.arc(px, py, r, 0.0, TAU);
        }
        c.fill();

        c.setFillStyle(RGBA::fromHex(0xD8FA9E));
        c.beginPath();
        c.arc(p0x - 0.52, p0y - 0.58, 0.72, 0.0, TAU);
        c.moveTo(p0x + 0.45 + 0.42, p0y - 0.52);
        c.arc(p0x + 0.45, p0y - 0.52, 0.42, 0.0, TAU);
        c.fill();

        c.setStrokeStyle(RGBA::fromHex(0x4EA634, 190));
        c.setLineWidth(0.34);
        c.beginPath();
        c.moveTo(p0x + 0.35, p0y + 0.95); c.lineTo(p0x + 0.85, p0y + 0.55);
        c.moveTo(p0x - 0.45, p0y + 0.55); c.lineTo(p0x - 0.15, p0y + 0.15);
        c.moveTo(p0x + 0.20, p0y - 0.15); c.lineTo(p0x + 0.65, p0y - 0.45);
        c.stroke();

        // 6. Ribbed green cylindrical handle
        c.setStrokeStyle(RGBA::fromHex(0x189E43));
        c.setLineWidth(2.15);
        traceHandle();
        c.stroke();

        c.setStrokeStyle(RGBA::fromHex(0x0E6F2D, 195));
        c.setLineWidth(0.46);
        c.beginPath();
        c.moveTo(h0x - nx * 0.72 + ux * 0.12, h0y - ny * 0.72 + uy * 0.12);
        c.lineTo(h1x - nx * 0.72 - ux * 0.12, h1y - ny * 0.72 - uy * 0.12);
        c.stroke();

        c.setStrokeStyle(RGBA::fromHex(0x4AD16F, 195));
        c.setLineWidth(0.42);
        c.beginPath();
        c.moveTo(h0x + nx * 0.46 + ux * 0.18, h0y + ny * 0.46 + uy * 0.18);
        c.lineTo(h1x + nx * 0.46 - ux * 0.18, h1y + ny * 0.46 - uy * 0.18);
        c.stroke();

        c.setStrokeStyle(RGBA::fromHex(0x0C6228, 210));
        c.setLineWidth(0.32);
        static constexpr double ribTs[6] = {0.07, 0.18, 0.29, 0.73, 0.84, 0.95};
        c.beginPath();
        for (double rt : ribTs) {
            double rx = h0x + ux * (handleLen * rt);
            double ry = h0y + uy * (handleLen * rt);
            c.moveTo(rx - nx * 0.88, ry - ny * 0.88);
            c.lineTo(rx + nx * 0.88, ry + ny * 0.88);
        }
        c.stroke();

        c.restore();
    }

    // Renders the minimalist cartoon grey toy mouse cursor
    // lying flat horizontally (0 deg) on the desktop with its dark nose tip at (MOUSE_HOT_X, MOUSE_HOT_Y)
    // while the curly coral-pink tail sways elastically with (bx, by) in [-1, +1]^2.
    static void drawToyMouse(Canvas2D& c, double ox, double oy, double unitScale,
                             double bx = 0.0, double by = 0.0) {
        bx = std::clamp(bx, -1.0, 1.0);
        by = std::clamp(by, -1.0, 1.0);

        c.save();
        c.translate(ox, oy);
        c.scale(unitScale, unitScale);
        // Anchor nose tip at (MOUSE_HOT_X, MOUSE_HOT_Y), horizontal 0 deg resting flat on desktop
        c.translate(MOUSE_HOT_X, MOUSE_HOT_Y);
        c.scale(0.94, 0.94);

        // Local coordinates: nose tip at (0, 0), flat belly along y=+3.0, body extends along +X to ~19.2, tail curls to ~26
        // Elastic 2D tail sway in local mouse frame (nose stays 100% locked!)
        const double swayX = std::clamp(bx * 0.95, -1.0, 1.0);
        const double swayY = std::clamp(by * 1.9 - bx * 0.65, -2.2, 2.2);

        const RGBA colOutline  = RGBA::fromHex(0x463E3A);
        const RGBA colSticker  = RGBA::fromHex(0xF6F6F3);
        const RGBA colBody     = RGBA::fromHex(0xC5BEB6);
        const RGBA colHigh     = RGBA::fromHex(0xE8E4DF);
        const RGBA colShadow   = RGBA::fromHex(0x9A928A);
        const RGBA colEarOut   = RGBA::fromHex(0xD8D3CD);
        const RGBA colEarIn    = RGBA::fromHex(0xEA9D91);
        const RGBA colEarDeep  = RGBA::fromHex(0xDF897C);
        const RGBA colNose     = RGBA::fromHex(0x544D49);
        const RGBA colNoseHi   = RGBA::fromHex(0x78706B);
        const RGBA colEye      = RGBA::fromHex(0x3D3532);
        const RGBA colTail     = RGBA::fromHex(0xEA9F94);
        const RGBA colTailHi   = RGBA::fromHex(0xF2B4AA);

        auto traceBody = [&]() {
            c.beginPath();
            c.moveTo(0.8, 0.3);
            // Straight-slightly-convex snout slope up to ears, then full round back dome down to rump
            c.bezierCurveTo(4.2, -2.2, 8.2, -5.0, 12.6, -5.2);
            c.bezierCurveTo(16.4, -5.4, 19.2, -2.8, 19.2, 0.8);
            c.bezierCurveTo(19.2, 2.4, 17.8, 3.0, 15.6, 3.0);
            // Gently curved flat belly back to snout bottom
            c.bezierCurveTo(11.0, 3.1, 4.6, 2.5, 0.8, 0.9);
            c.closePath();
        };

        auto traceFarEar = [&]() {
            c.beginPath();
            c.ellipse(6.5, -4.3, 1.55, 2.75, 12.0 * DEG, 0.0, TAU);
            c.closePath();
        };

        auto traceNearEar = [&]() {
            c.beginPath();
            c.ellipse(9.4, -4.6, 2.25, 3.15, 28.0 * DEG, 0.0, TAU);
            c.closePath();
        };

        auto traceTail = [&]() {
            c.beginPath();
            c.moveTo(18.5, 1.3);
            // Extends out from rump, arches slightly up, curls smoothly into classic C-hook back down-left
            c.bezierCurveTo(
                21.8 + swayX * 0.4, 0.4 + swayY * 0.4,
                26.4 + swayX * 0.9, 0.9 + swayY * 0.8,
                25.8 + swayX * 1.1, 3.3 + swayY * 1.1
            );
            c.bezierCurveTo(
                25.3 + swayX * 1.2, 5.0 + swayY * 1.3,
                22.7 + swayX * 0.9, 5.4 + swayY * 1.1,
                21.5 + swayX * 0.8, 4.3 + swayY * 0.9
            );
        };

        // 1. Soft flat ground contact shadow directly under the belly so the mouse rests on the desktop
        c.setFillStyle(RGBA{0, 0, 0, 32});
        c.beginPath();
        c.ellipse(10.8, 3.65, 9.6, 1.65, 0.0, 0.0, TAU);
        c.closePath();
        c.fill();
        c.setFillStyle(RGBA{0, 0, 0, 26});
        c.beginPath();
        c.ellipse(10.4, 3.45, 7.6, 1.05, 0.0, 0.0, TAU);
        c.closePath();
        c.fill();

        // 2. Warm off-white sticker outline (#F6F6F3 — crisp on both dark and light desktops!)
        c.setFillStyle(colSticker);
        c.setStrokeStyle(colSticker);
        c.setLineWidth(2.35);
        traceFarEar(); c.stroke(); c.fill();
        traceBody(); c.stroke(); c.fill();
        traceNearEar(); c.stroke(); c.fill();
        c.setLineWidth(3.3);
        traceTail(); c.stroke();

        // 3. Far ear (behind head silhouette)
        c.setFillStyle(colEarOut);
        traceFarEar(); c.fill();
        c.setFillStyle(colEarIn);
        c.beginPath();
        c.ellipse(6.55, -4.2, 0.72, 1.75, 12.0 * DEG, 0.0, TAU);
        c.closePath();
        c.fill();
        c.setStrokeStyle(colOutline);
        c.setLineWidth(0.92);
        traceFarEar(); c.stroke();

        // 4. Curly coral-pink tail (outline + fill + subtle top sheen)
        c.setStrokeStyle(colOutline);
        c.setLineWidth(2.1);
        traceTail(); c.stroke();
        c.setStrokeStyle(colTail);
        c.setLineWidth(1.15);
        traceTail(); c.stroke();
        c.setStrokeStyle(colTailHi);
        c.setLineWidth(0.42);
        c.beginPath();
        c.moveTo(19.0, 1.0);
        c.quadraticCurveTo(22.6 + swayX * 0.5, 0.25 + swayY * 0.45, 25.2 + swayX * 0.9, 1.45 + swayY * 0.8);
        c.stroke();

        // 5. Streamlined teardrop body with dorsal highlight & belly shadow
        c.setFillStyle(colBody);
        traceBody(); c.fill();

        c.save();
        traceBody();
        c.clip();
        // Dorsal highlight crescent along arched back
        c.setStrokeStyle(colHigh);
        c.setLineWidth(1.25);
        c.beginPath();
        c.moveTo(3.2, -0.8);
        c.bezierCurveTo(7.4, -3.5, 12.2, -4.4, 16.8, -3.1);
        c.stroke();
        // Belly shadow band along bottom edge
        c.setStrokeStyle(colShadow);
        c.setLineWidth(1.65);
        c.beginPath();
        c.moveTo(1.2, 1.1);
        c.bezierCurveTo(6.2, 2.6, 13.0, 2.9, 18.6, 2.1);
        c.stroke();
        c.restore();

        c.setStrokeStyle(colOutline);
        c.setLineWidth(1.0);
        traceBody(); c.stroke();

        // 6. Near ear (front, overlapping head)
        c.setFillStyle(colEarOut);
        traceNearEar(); c.fill();
        c.setFillStyle(colEarIn);
        c.beginPath();
        c.ellipse(9.55, -4.45, 1.42, 2.12, 28.0 * DEG, 0.0, TAU);
        c.closePath();
        c.fill();
        c.setFillStyle(colEarDeep);
        c.beginPath();
        c.ellipse(9.15, -3.55, 0.78, 0.95, 28.0 * DEG, 0.0, TAU);
        c.closePath();
        c.fill();
        c.setStrokeStyle(colOutline);
        c.setLineWidth(0.95);
        traceNearEar(); c.stroke();

        // 7. Dark charcoal nose tip at (0, 0) hotspot
        c.setFillStyle(colNose);
        c.beginPath();
        c.ellipse(0.85, 0.35, 1.25, 0.78, -10.0 * DEG, 0.0, TAU);
        c.closePath();
        c.fill();
        c.setFillStyle(colNoseHi);
        c.beginPath();
        c.ellipse(0.65, 0.05, 0.52, 0.28, -10.0 * DEG, 0.0, TAU);
        c.closePath();
        c.fill();
        c.setStrokeStyle(colOutline);
        c.setLineWidth(0.75);
        c.beginPath();
        c.ellipse(0.85, 0.35, 1.25, 0.78, -10.0 * DEG, 0.0, TAU);
        c.closePath();
        c.stroke();

        // 8. Glossy dark eye + tiny pure white catchlight
        c.setFillStyle(colEye);
        c.beginPath();
        c.arc(5.15, -1.25, 0.95, 0.0, TAU);
        c.fill();
        c.setFillStyle(RGBA::fromHex(0xFFFFFF));
        c.beginPath();
        c.arc(4.85, -1.55, 0.32, 0.0, TAU);
        c.fill();

        c.restore();
    }

    // Renders a matching CatnipWand-themed resize cursor centered at (16, 16) with hotspot at center.
    // kind: 0 = NWSE (\), 1 = NESW (/), 2 = WE (-), 3 = NS (|), 4 = ALL (+)
    static void drawResizeCursor(Canvas2D& c, int kind, double unitScale) {
        c.save();
        c.scale(unitScale, unitScale);
        c.translate(16.0, 16.0);

        auto drawAxisArrows = [&](double angleRad, double halfLen, double headLen, double headHalfW) {
            c.save();
            c.rotate(angleRad);

            auto traceShaft = [&]() {
                c.beginPath();
                c.moveTo(-(halfLen - headLen * 0.65), 0.0);
                c.lineTo( (halfLen - headLen * 0.65), 0.0);
            };
            auto traceHead = [&](double dir) {
                double tipX = dir * halfLen;
                double baseX = dir * (halfLen - headLen);
                c.beginPath();
                c.moveTo(tipX, 0.0);
                c.lineTo(baseX, -headHalfW);
                c.lineTo(baseX + dir * 0.85, 0.0);
                c.lineTo(baseX,  headHalfW);
                c.closePath();
            };

            // 1. Soft drop shadow
            c.save();
            c.translate(0.45, 0.65);
            c.setStrokeStyle(RGBA{0, 0, 0, 36});
            c.setFillStyle(RGBA{0, 0, 0, 36});
            c.setLineWidth(4.0); traceShaft(); c.stroke();
            c.setLineWidth(3.0);
            traceHead(-1.0); c.stroke(); c.fill();
            traceHead(+1.0); c.stroke(); c.fill();
            c.restore();

            // 2. Warm off-white sticker outline (#F6F6F3)
            const RGBA sticker = RGBA::fromHex(0xF6F6F3);
            c.setStrokeStyle(sticker);
            c.setFillStyle(sticker);
            c.setLineWidth(3.8); traceShaft(); c.stroke();
            c.setLineWidth(2.8);
            traceHead(-1.0); c.stroke(); c.fill();
            traceHead(+1.0); c.stroke(); c.fill();

            // 3. Deep green crisp border (#0E6F2D)
            const RGBA deepGreen = RGBA::fromHex(0x0E6F2D);
            c.setStrokeStyle(deepGreen);
            c.setFillStyle(deepGreen);
            c.setLineWidth(2.15); traceShaft(); c.stroke();
            c.setLineWidth(1.35);
            traceHead(-1.0); c.stroke(); c.fill();
            traceHead(+1.0); c.stroke(); c.fill();

            // 4. Catnip wand emerald shaft + lime-green arrowheads
            c.setStrokeStyle(RGBA::fromHex(0x1AA245));
            c.setLineWidth(1.15);
            traceShaft();
            c.stroke();

            c.setFillStyle(RGBA::fromHex(0x8AE054));
            traceHead(-1.0); c.fill();
            traceHead(+1.0); c.fill();

            // Subtle bright highlight along upper edge of shaft
            c.setStrokeStyle(RGBA::fromHex(0xC9F78C, 210));
            c.setLineWidth(0.38);
            c.beginPath();
            c.moveTo(-(halfLen - headLen * 0.8), -0.32);
            c.lineTo( (halfLen - headLen * 0.8), -0.32);
            c.stroke();

            c.restore();
        };

        if (kind == 0) {
            drawAxisArrows(45.0 * DEG, 9.6, 4.1, 3.3);
        } else if (kind == 1) {
            drawAxisArrows(-45.0 * DEG, 9.6, 4.1, 3.3);
        } else if (kind == 2) {
            drawAxisArrows(0.0, 10.2, 4.2, 3.4);
        } else if (kind == 3) {
            drawAxisArrows(90.0 * DEG, 10.2, 4.2, 3.4);
        } else {
            drawAxisArrows(0.0, 9.8, 3.9, 3.1);
            drawAxisArrows(90.0 * DEG, 9.8, 3.9, 3.1);
        }

        // Cute mini catnip fluff center knot so it unmistakably belongs to the wand theme
        c.beginPath();
        c.arc(0.0, 0.0, 2.35, 0.0, TAU);
        c.setFillStyle(RGBA::fromHex(0x0E6F2D));
        c.fill();
        c.beginPath();
        c.arc(0.0, 0.0, 1.75, 0.0, TAU);
        c.setFillStyle(RGBA::fromHex(0x9BE65E));
        c.fill();
        c.beginPath();
        c.arc(-0.45, -0.45, 0.65, 0.0, TAU);
        c.setFillStyle(RGBA::fromHex(0xE0FCAA));
        c.fill();

        c.restore();
    }

    // Lazily cached hardware cursor bank so repeated bend states cost ZERO re-rasterization
    static bool apply(bool hidden, CursorStyle style = CursorStyle::CatnipWand, int qx = 0, int qy = 0) {
        if (style == CursorStyle::SystemNative) {
            cache().resizeApplied = false;
            return restore();
        }
        int size = std::max(32, GetSystemMetrics(SM_CXCURSOR));
        if (size != cache().size) {
            cleanupCache();
            cache().size = size;
            cache().style = style;
        } else if (!hidden && style != cache().style) {
            for (auto& h : cache().bendTmpl) {
                if (h) { DestroyIcon(h); h = nullptr; }
            }
            cache().style = style;
            cache().resizeApplied = false;
        }

        HICON tmpl = nullptr;
        if (hidden) {
            if (!cache().hiddenTmpl) {
                cache().hiddenTmpl = createTemplate(size, true, style, 0.0, 0.0);
            }
            tmpl = cache().hiddenTmpl;
        } else {
            qx = std::clamp(qx, -QX_HALF, QX_HALF);
            qy = std::clamp(qy, -QY_HALF, QY_HALF);
            int idx = (qy + QY_HALF) * QX_CNT + (qx + QX_HALF);
            if (!cache().bendTmpl[idx]) {
                double bx = static_cast<double>(qx) / QX_HALF;
                double by = static_cast<double>(qy) / QY_HALF;
                cache().bendTmpl[idx] = createTemplate(size, false, style, bx, by);
            }
            tmpl = cache().bendTmpl[idx];
        }
        if (!tmpl) return false;

        bool ok = true;
        for (DWORD id : MAIN_CURSOR_IDS) {
            HICON copy = CopyIcon(tmpl);
            if (!copy || !SetSystemCursor(static_cast<HCURSOR>(copy), id)) {
                if (copy) DestroyIcon(copy);
                ok = false;
                break;
            }
        }
        if (ok) {
            if (hidden) {
                cache().resizeApplied = false;
                for (DWORD id : RESIZE_CURSOR_IDS) {
                    HICON copy = CopyIcon(tmpl);
                    if (!copy || !SetSystemCursor(static_cast<HCURSOR>(copy), id)) {
                        if (copy) DestroyIcon(copy);
                        ok = false;
                        break;
                    }
                }
            } else if (!cache().resizeApplied) {
                for (int i = 0; i < 5; ++i) {
                    if (!cache().resizeTmpl[i]) {
                        cache().resizeTmpl[i] = createResizeTemplate(size, i);
                    }
                    HICON rtmpl = cache().resizeTmpl[i];
                    HICON copy = rtmpl ? CopyIcon(rtmpl) : nullptr;
                    if (!copy || !SetSystemCursor(static_cast<HCURSOR>(copy), RESIZE_CURSOR_IDS[i])) {
                        if (copy) DestroyIcon(copy);
                        ok = false;
                        break;
                    }
                }
                if (ok) cache().resizeApplied = true;
            }
        }
        if (!ok) {
            cache().resizeApplied = false;
            restore();
        }
        return ok;
    }

    static void cleanupCache() {
        auto& ca = cache();
        if (ca.hiddenTmpl) { DestroyIcon(ca.hiddenTmpl); ca.hiddenTmpl = nullptr; }
        for (auto& h : ca.bendTmpl) {
            if (h) { DestroyIcon(h); h = nullptr; }
        }
        for (auto& h : ca.resizeTmpl) {
            if (h) { DestroyIcon(h); h = nullptr; }
        }
        ca.resizeApplied = false;
        ca.size = 0;
    }

private:
    struct CursorBank {
        int size = 0;
        CursorStyle style = CursorStyle::CatnipWand;
        bool resizeApplied = false;
        HICON hiddenTmpl = nullptr;
        std::array<HICON, QX_CNT * QY_CNT> bendTmpl{};
        std::array<HICON, 5> resizeTmpl{};
    };

    static CursorBank& cache() {
        static CursorBank bank;
        return bank;
    }

    static HICON createResizeTemplate(int size, int kind) {
        double unitScale = static_cast<double>(size) / 32.0;

        BITMAPV5HEADER bi{};
        bi.bV5Size = sizeof(BITMAPV5HEADER);
        bi.bV5Width = size;
        bi.bV5Height = -size;
        bi.bV5Planes = 1;
        bi.bV5BitCount = 32;
        bi.bV5Compression = BI_BITFIELDS;
        bi.bV5RedMask   = 0x00FF0000;
        bi.bV5GreenMask = 0x0000FF00;
        bi.bV5BlueMask  = 0x000000FF;
        bi.bV5AlphaMask = 0xFF000000;

        void* bits = nullptr;
        HDC hdc = GetDC(nullptr);
        HBITMAP hColor = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
        ReleaseDC(nullptr, hdc);
        if (!hColor || !bits) {
            if (hColor) DeleteObject(hColor);
            return nullptr;
        }

        std::memset(bits, 0, static_cast<size_t>(size) * size * 4);
        Canvas2D canvas;
        canvas.resize(size, size, static_cast<uint32_t*>(bits));
        drawResizeCursor(canvas, kind, unitScale);

        auto* px = static_cast<uint32_t*>(bits);
        for (int i = 0; i < size * size; ++i) {
            uint32_t p = px[i];
            uint32_t a = (p >> 24) & 0xFFu;
            if (a > 0 && a < 255) {
                uint32_t r = std::min(255u, (((p >> 16) & 0xFFu) * 255u + a / 2) / a);
                uint32_t g = std::min(255u, (((p >> 8) & 0xFFu) * 255u + a / 2) / a);
                uint32_t b = std::min(255u, ((p & 0xFFu) * 255u + a / 2) / a);
                px[i] = (a << 24) | (r << 16) | (g << 8) | b;
            }
        }

        int maskStride = ((size + 15) / 16) * 2;
        std::vector<uint8_t> maskBits(static_cast<size_t>(maskStride) * size, 0x00);
        HBITMAP hMask = CreateBitmap(size, size, 1, 1, maskBits.data());
        if (!hMask) {
            DeleteObject(hColor);
            return nullptr;
        }

        DWORD hot = static_cast<DWORD>(size / 2);
        ICONINFO info{};
        info.fIcon = FALSE;
        info.xHotspot = hot;
        info.yHotspot = hot;
        info.hbmMask = hMask;
        info.hbmColor = hColor;

        HICON tmpl = CreateIconIndirect(&info);
        DeleteObject(hMask);
        DeleteObject(hColor);
        return tmpl;
    }

    static HICON createTemplate(int size, bool hidden, CursorStyle style, double bx, double by) {
        double unitScale = static_cast<double>(size) / 32.0;

        BITMAPV5HEADER bi{};
        bi.bV5Size = sizeof(BITMAPV5HEADER);
        bi.bV5Width = size;
        bi.bV5Height = -size;
        bi.bV5Planes = 1;
        bi.bV5BitCount = 32;
        bi.bV5Compression = BI_BITFIELDS;
        bi.bV5RedMask   = 0x00FF0000;
        bi.bV5GreenMask = 0x0000FF00;
        bi.bV5BlueMask  = 0x000000FF;
        bi.bV5AlphaMask = 0xFF000000;

        void* bits = nullptr;
        HDC hdc = GetDC(nullptr);
        HBITMAP hColor = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
        ReleaseDC(nullptr, hdc);
        if (!hColor || !bits) {
            if (hColor) DeleteObject(hColor);
            return nullptr;
        }

        std::memset(bits, 0, static_cast<size_t>(size) * size * 4);
        if (!hidden) {
            Canvas2D canvas;
            canvas.resize(size, size, static_cast<uint32_t*>(bits));
            if (style == CursorStyle::ToyMouse) {
                drawToyMouse(canvas, 0.0, 0.0, unitScale, bx, by);
            } else {
                drawCatnipWand(canvas, 0.0, 0.0, unitScale, bx, by);
            }

            // Convert premultiplied BGRA to straight BGRA expected by Windows cursor alpha channel
            auto* px = static_cast<uint32_t*>(bits);
            for (int i = 0; i < size * size; ++i) {
                uint32_t p = px[i];
                uint32_t a = (p >> 24) & 0xFFu;
                if (a > 0 && a < 255) {
                    uint32_t r = std::min(255u, (((p >> 16) & 0xFFu) * 255u + a / 2) / a);
                    uint32_t g = std::min(255u, (((p >> 8) & 0xFFu) * 255u + a / 2) / a);
                    uint32_t b = std::min(255u, ((p & 0xFFu) * 255u + a / 2) / a);
                    px[i] = (a << 24) | (r << 16) | (g << 8) | b;
                }
            }
        }

        int maskStride = ((size + 15) / 16) * 2;
        std::vector<uint8_t> maskBits(static_cast<size_t>(maskStride) * size, hidden ? 0xFF : 0x00);
        HBITMAP hMask = CreateBitmap(size, size, 1, 1, maskBits.data());
        if (!hMask) {
            DeleteObject(hColor);
            return nullptr;
        }

        double hx = (style == CursorStyle::ToyMouse) ? MOUSE_HOT_X : HOT_X;
        double hy = (style == CursorStyle::ToyMouse) ? MOUSE_HOT_Y : HOT_Y;
        DWORD hotX = static_cast<DWORD>(std::clamp(static_cast<int>(std::lround(hx * unitScale)), 0, size - 1));
        DWORD hotY = static_cast<DWORD>(std::clamp(static_cast<int>(std::lround(hy * unitScale)), 0, size - 1));
        ICONINFO info{};
        info.fIcon = FALSE;
        info.xHotspot = hotX;
        info.yHotspot = hotY;
        info.hbmMask = hMask;
        info.hbmColor = hColor;

        HICON tmpl = CreateIconIndirect(&info);
        DeleteObject(hMask);
        DeleteObject(hColor);
        return tmpl;
    }
};

} // namespace cat
