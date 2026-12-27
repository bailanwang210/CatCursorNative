#pragma once

#include "canvas2d.h"
#include "cat_pose.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace cat {

// Procedural bipedal Palico (Monster Hunter Felyne in blue cat-ear hoodie) renderer.
// Drives directly off CatController's 71-channel CatPose so every motion (idle, walk,
// run, sit, sleep, paw, arch-puff, spin, roll, yarn chase) plays in bipedal form with
// 360-degree depth-sorted front/side/back views and optional back-mounted great sword.
class PalicoRig {
public:
    static constexpr double ELEV = 22.0 * DEG;
    static constexpr double SE = 0.3746065934159120; // sin(22 deg)
    static constexpr double CE = 0.9271838545667874; // cos(22 deg)

    struct DrawOpts {
        double x = 0;
        double y = 0;
        double scale = 1.0;
        bool withSword = true;
        bool hasView = false;
        double view[4] = {0, 0, 0, 0};
        bool shadow = true;
        bool outline = true;
        bool fx = true;
        // Real-time locomotion & paw-strike hints from CatController (optional; offline samples leave hasMotion=false)
        bool hasMotion = false;
        double dt = 0.0;
        double moveSpeed = 0.0;
        double away = 0.0;
        bool isRunning = false;
        bool isWalking = false;
        bool isRolling = false;
        int pawMask = 0;      // 1=Left, 2=Right, 3=Both
        double pawT = 0.0;
        double hotX = 0.0;    // Exact pointer hotspot screen X
        double hotY = 0.0;    // Exact pointer hotspot screen Y
        // Offline sample overrides when hasMotion == false
        double sampleWalkW = 0.0;
        double sampleRunW = 0.0;
        double samplePhase = 0.0;
        double sampleRollAngle = 0.0;
    };

    void draw(Canvas2D& ctx, const CatPose& Q, const DrawOpts& opts) {
        double J = opts.scale;
        ctx.save();
        ctx.translate(opts.x, opts.y);
        ctx.scale(J, J);

        BipedState st = solveBiped(Q, opts);

        if (opts.shadow) {
            drawShadow(ctx, Q, st);
        }

        // Curled-ball roll form when wheel-rolling
        if (rollBlend_ >= 0.32) {
            drawRollBall(ctx, Q, st, opts);
            ctx.restore();
            return;
        }

        // Collect depth-sorted draw items (painter's algorithm by camera depth)
        struct DrawItem {
            double depth;
            int id;
        };
        std::array<DrawItem, 16> items{};
        int itemCount = 0;
        auto pushItem = [&](int id, double depth) {
            if (itemCount < 16) items[itemCount++] = {depth, id};
        };

        // Part IDs
        enum PartId {
            P_SWORD = 0,
            P_RIBBON,
            P_TAIL,
            P_LEG_L,
            P_LEG_R,
            P_TORSO,
            P_ARM_L,
            P_ARM_R,
            P_HEAD,
            P_EAR_L,
            P_EAR_R
        };

        if (opts.withSword) {
            pushItem(P_SWORD, st.swordDepth);
            pushItem(P_RIBBON, st.ribbonDepth);
        }
        pushItem(P_LEG_L, st.legLDepth);
        pushItem(P_LEG_R, st.legRDepth);
        pushItem(P_TORSO, st.torsoDepth);
        pushItem(P_ARM_L, st.armLDepth);
        pushItem(P_ARM_R, st.armRDepth);
        pushItem(P_HEAD, st.headDepth);
        pushItem(P_EAR_L, st.earLDepth);
        pushItem(P_EAR_R, st.earRDepth);

        std::sort(items.begin(), items.begin() + itemCount,
                  [](const DrawItem& a, const DrawItem& b) { return a.depth < b.depth; });

        // Pass 1: Soft off-white sticker outer halo so bold dark ink lines read cleanly on dark wallpapers
        if (opts.outline) {
            for (int i = 0; i < itemCount; ++i) {
                drawPart(ctx, items[i].id, st, Q, opts, true);
            }
        }

        // Pass 2: Bold comic ink outlines + fills + details in back-to-front depth order
        for (int i = 0; i < itemCount; ++i) {
            drawPart(ctx, items[i].id, st, Q, opts, false);
        }

        // Pass 3: Front FX (puff bristles, Zzz, hearts, stars, purr, meow, spinner)
        if (opts.fx) {
            drawFx(ctx, Q, st);
        }

        ctx.restore();
    }

private:
    struct Vec3 {
        double x = 0, y = 0, z = 0;
    };
    struct Proj2 {
        double x = 0, y = 0, d = 0;
    };

    // Chibi blue-hoodie Palico color palette
    static constexpr RGBA COL_STICKER     = RGBA::fromHex(0xF6F6F3);
    static constexpr RGBA COL_INK         = RGBA::fromHex(0x1E1B18);
    static constexpr RGBA COL_HOODIE      = RGBA::fromHex(0x5063AC);
    static constexpr RGBA COL_HOODIE_SHAD = RGBA::fromHex(0x3D4E8C);
    static constexpr RGBA COL_HOODIE_HI   = RGBA::fromHex(0x667AC4);
    static constexpr RGBA COL_FUR         = RGBA::fromHex(0xE8D6B5);
    static constexpr RGBA COL_FUR_SHAD    = RGBA::fromHex(0xD3BC95);
    static constexpr RGBA COL_MUZZLE      = RGBA::fromHex(0x9A805D);
    static constexpr RGBA COL_TAIL        = RGBA::fromHex(0x3B4966);
    static constexpr RGBA COL_TAIL_SHAD   = RGBA::fromHex(0x2B364E);
    static constexpr RGBA COL_SWORD_BLADE = RGBA::fromHex(0xB8BCC2);
    static constexpr RGBA COL_SWORD_EDGE  = RGBA::fromHex(0xE6E9EE);
    static constexpr RGBA COL_SWORD_GRIP  = RGBA::fromHex(0x7B7F86);
    static constexpr RGBA COL_RIBBON      = RGBA::fromHex(0x9A9EA6);
    static constexpr RGBA COL_MOUTH_IN    = RGBA::fromHex(0xB84B5B);
    static constexpr RGBA COL_WHITE       = RGBA::fromHex(0xFFFFFF);

    static inline double clamp(double v, double lo, double hi) {
        return v < lo ? lo : (v > hi ? hi : v);
    }
    static inline double smooth(double v, double lo, double hi) {
        double t = clamp((v - lo) / (hi - lo), 0.0, 1.0);
        return t * t * (3.0 - 2.0 * t);
    }
    static inline double mix(double a, double b, double t) { return a + (b - a) * t; }

    struct RootXform {
        double rx, ry, rz;
        double cy, sy; // yaw
        double cp, sp; // pitch
        double cr, sr; // roll
        double pivotY;
        double sqX, sqY;

        Vec3 toWorld(Vec3 p) const {
            // Squash around pivot
            double y0 = (p.y - pivotY) * sqY + pivotY;
            double x0 = p.x * sqX;
            double z0 = p.z * sqX;
            // Roll (around Z)
            double x1 = x0 * cr - (y0 - pivotY) * sr;
            double y1 = x0 * sr + (y0 - pivotY) * cr + pivotY;
            double z1 = z0;
            // Pitch (around X, positive pitch leans forward +Z)
            double y2 = (y1 - pivotY) * cp - z1 * sp + pivotY;
            double z2 = (y1 - pivotY) * sp + z1 * cp;
            double x2 = x1;
            // Yaw (around Y, yaw=0 faces +Z toward camera)
            double x3 = x2 * cy + z2 * sy;
            double z3 = -x2 * sy + z2 * cy;
            return {rx + x3, ry + y2, rz + z3};
        }

        Vec3 dirToWorld(Vec3 d) const {
            double x1 = d.x * cr - d.y * sr;
            double y1 = d.x * sr + d.y * cr;
            double z1 = d.z;
            double y2 = y1 * cp - z1 * sp;
            double z2 = y1 * sp + z1 * cp;
            double x2 = x1;
            return {x2 * cy + z2 * sy, y2, -x2 * sy + z2 * cy};
        }
    };

    static inline Proj2 proj(Vec3 w) {
        return {w.x, w.z * SE - w.y * CE, w.z * CE + w.y * SE};
    }

    struct BipedState {
        RootXform xf{};
        double yaw = 0;
        double faceDot = 1.0;   // >0 facing camera, <0 facing away
        double sideSign = 0.0;  // sin(yaw), >0 facing right, <0 facing left
        double puff = 0.0;
        double sitW = 0.0;
        double sleepW = 0.0;
        double walkW = 0.0;
        double runW = 0.0;
        double fallW = 0.0;
        double walkPhase = 0.0;

        // Key 3D points (in world space)
        Vec3 torsoBot{}, torsoTop{}, torsoMid{};
        Vec3 headCenter{};
        Vec3 headFwd{}, headRight{}, headUp{};
        Vec3 earLBase{}, earLTip{}, earRBase{}, earRTip{};
        Vec3 hipL{}, footL{}, hipR{}, footR{};
        Vec3 shL{}, elbowL{}, handL{}, shR{}, elbowR{}, handR{};
        std::array<Vec3, 6> tailPts{};
        Vec3 swordGrip{}, swordGuard{}, swordMid{}, swordTip{};
        Vec3 ribbonBase{}, ribbonL{}, ribbonR{};

        // Depths for painter's sort
        double swordDepth = 0, ribbonDepth = 0, tailDepth = 0;
        double legLDepth = 0, legRDepth = 0, torsoDepth = 0;
        double armLDepth = 0, armRDepth = 0, headDepth = 0;
        double earLDepth = 0, earRDepth = 0;
    };

    // Persistent smooth bipedal locomotion & deliberate 0.62s paw-strike state
    double bipedPhase_ = 0.0;
    double walkBlend_ = 0.0;
    double runBlend_ = 0.0;
    int pawAnimMask_ = 0;
    double pawAnimT_ = 0.0;
    int prevCtrlPawMask_ = 0;
    double prevCtrlPawT_ = 0.0;
    double pawTargetRelX_ = 0.0; // world-space offset from cat anchor to clicked pointer hotspot
    double pawTargetRelZ_ = 34.0;
    double pawImpactL_ = 0.0;
    double pawImpactR_ = 0.0;
    // Curled-ball wheel-roll state
    double rollBlend_ = 0.0;
    double rollSpin_ = 0.0;
    double rollVel_ = 0.0;
    double prevRollPitch_ = 0.0;
    bool hasPrevRollPitch_ = false;

    BipedState solveBiped(const CatPose& Q, const DrawOpts& opts) {
        BipedState s{};
        s.puff = clamp(Q.fx.puff, 0.0, 1.0);

        // Update curled-ball wheel-roll blend & continuous 3D pitch-spin angle
        if (opts.hasMotion) {
            double dt = clamp(opts.dt, 0.0, 0.05);
            if (opts.isRolling) {
                if (!hasPrevRollPitch_) {
                    prevRollPitch_ = Q.root.pitch;
                    hasPrevRollPitch_ = true;
                }
                double dp = std::remainder(Q.root.pitch - prevRollPitch_, TAU);
                prevRollPitch_ = Q.root.pitch;
                rollSpin_ += dp;
                double instVel = dp / std::max(dt, 0.004);
                rollVel_ += (instVel - rollVel_) * (1.0 - std::exp(-dt / 0.08));
                rollBlend_ += (1.0 - rollBlend_) * (1.0 - std::exp(-dt / 0.065));
            } else {
                hasPrevRollPitch_ = false;
                if (rollBlend_ > 0.005) {
                    rollSpin_ += rollVel_ * dt * 0.45;
                    rollVel_ *= std::exp(-dt / 0.07);
                    rollBlend_ += (0.0 - rollBlend_) * (1.0 - std::exp(-dt / 0.085));
                    if (rollBlend_ < 0.005) {
                        rollBlend_ = 0.0;
                        rollVel_ = 0.0;
                    }
                } else {
                    rollBlend_ = 0.0;
                    rollVel_ = 0.0;
                }
            }
        } else {
            rollBlend_ = opts.isRolling ? 1.0 : 0.0;
            rollSpin_ = opts.sampleRollAngle;
            rollVel_ = opts.isRolling ? 12.0 : 0.0;
        }

        // Update deliberate 0.62s bipedal paw-strike timeline targeting exact clicked pointer hotspot
        pawImpactL_ = 0.0;
        pawImpactR_ = 0.0;
        if (opts.hasMotion) {
            double dt = clamp(opts.dt, 0.0, 0.05);
            bool newTrigger = (opts.pawMask != 0) &&
                              (prevCtrlPawMask_ == 0 || opts.pawMask != prevCtrlPawMask_ || opts.pawT < prevCtrlPawT_ - 0.15);
            if (newTrigger) {
                pawAnimMask_ = opts.pawMask;
                pawAnimT_ = 0.0;
                double sc = std::max(0.1, opts.scale);
                pawTargetRelX_ = (opts.hotX - opts.x) / sc;
                pawTargetRelZ_ = (opts.hotY - opts.y) / (sc * SE);
            }
            prevCtrlPawMask_ = opts.pawMask;
            prevCtrlPawT_ = opts.pawT;

            if (pawAnimMask_ != 0) {
                constexpr double PAW_DURATION = 0.62; // Clear, readable wind-up -> strike -> hold -> recover
                pawAnimT_ += dt / PAW_DURATION;
                if (pawAnimT_ >= 1.0) {
                    pawAnimMask_ = 0;
                    pawAnimT_ = 0.0;
                }
            }
        }

        // Infer behavioral weights from CatPose channels
        double rawSleep = clamp(Q.fx.zzz + smooth(16.0 - Q.chest.y, 0.0, 6.0) * (1.0 - Q.eyes.open), 0.0, 1.0);
        s.sleepW = rawSleep;
        s.sitW = smooth(21.5 - Q.pelvis.y, 0.0, 7.0) * (1.0 - s.sleepW) * (1.0 - s.puff);

        // Smooth bipedal Walk / Run state (no jitter from quadruped applyFootPinning)
        double activeMask = (1.0 - s.sitW) * (1.0 - s.sleepW) * (1.0 - s.puff);
        if (opts.hasMotion) {
            double dt = clamp(opts.dt, 0.0, 0.05);
            // Switch to Run whenever controller says run, speed is high, or falling behind pointer
            bool wantRun = (opts.isRunning || opts.moveSpeed > 130.0 || (opts.away > 62.0 && opts.moveSpeed > 32.0)) && (activeMask > 0.5);
            bool wantWalk = (!wantRun) && (opts.isWalking || opts.moveSpeed > 18.0) && (activeMask > 0.5);
            double tRun  = wantRun  ? 1.0 : 0.0;
            double tWalk = wantWalk ? 1.0 : 0.0;
            double kBlend = 1.0 - std::exp(-dt / 0.11);
            runBlend_  += (tRun  - runBlend_)  * kBlend;
            walkBlend_ += (tWalk - walkBlend_) * kBlend;
            if (runBlend_  < 0.005) runBlend_  = 0.0;
            if (walkBlend_ < 0.005) walkBlend_ = 0.0;

            // Smooth, steady step frequency (gentle walk ~2.1 cycles/s, energetic run ~3.6 cycles/s)
            double speedNorm = clamp(opts.moveSpeed / 140.0, 0.35, 1.35);
            double freq = mix(2.05 * clamp(speedNorm, 0.55, 1.05), 3.65, runBlend_);
            double moveAmt = clamp(walkBlend_ + runBlend_, 0.0, 1.0);
            if (moveAmt > 0.01) {
                bipedPhase_ = std::fmod(bipedPhase_ + dt * freq * TAU, TAU);
            }
            s.walkW = walkBlend_ * activeMask;
            s.runW  = runBlend_  * activeMask;
            s.walkPhase = bipedPhase_;
        } else {
            s.walkW = opts.sampleWalkW * activeMask;
            s.runW  = opts.sampleRunW  * activeMask;
            s.walkPhase = opts.samplePhase;
        }

        double strideW = clamp(s.walkW + s.runW, 0.0, 1.0);
        double sL = std::sin(s.walkPhase);
        double sR = std::sin(s.walkPhase + PI);
        double cL = std::max(0.0, std::cos(s.walkPhase));
        double cR = std::max(0.0, std::cos(s.walkPhase + PI));

        // Walk: gentle, natural chibi steps; Run: energetic wider strides & higher knee lift
        double zAmp = s.walkW * 7.2 + s.runW * 14.5;
        double yAmp = s.walkW * 3.6 + s.runW * 8.5;
        double stepL_z = sL * zAmp;
        double stepR_z = sR * zAmp;
        double stepL_y = cL * yAmp;
        double stepR_y = cR * yAmp;

        // Body motion: NO side-to-side waddle/sway while walking; clean forward lean on run; seated doze on sleep
        double breath = (Q.chest.y - 27.0) * 0.45;
        double walkBounce = std::fabs(sL) * 1.1 * s.walkW;
        double runBounce  = std::fabs(sL) * 4.2 * s.runW;
        double seatW = clamp(s.sitW + s.sleepW, 0.0, 1.0);
        double absRoll = std::fabs(Q.root.roll);
        s.fallW = smooth(absRoll, 45.0 * DEG, 120.0 * DEG) * (1.0 - s.sleepW);
        double rollTuck = smooth(rollBlend_, 0.0, 0.32);
        double crouchY = -seatW * 8.5 - s.puff * 4.5 - s.fallW * 13.5 - rollTuck * 13.0 + walkBounce + runBounce;

        // Suppress raw 360-deg Q.root.pitch during wheel-roll so bipedal torso never flips awkwardly.
        // For SpinFall dizzy collapse, pitch backward -82 deg so Palico lies flat on its back (supine) facing up!
        double pitchSuppress = 1.0 - smooth(rollBlend_, 0.0, 0.12);
        double totalPitch = Q.root.pitch * 0.45 * (1.0 - s.sleepW) * (1.0 - s.fallW) * pitchSuppress
                          - s.fallW * 82.0 * DEG
                          + s.runW * 18.0 * DEG
                          + s.walkW * 2.5 * DEG
                          + s.sleepW * 11.0 * DEG
                          + s.puff * 10.0 * DEG
                          + rollTuck * 26.0 * DEG;
        // Subtle wind-up lean back & strike lean forward during bipedal paw-strike
        if (pawAnimMask_ != 0 && s.sleepW < 0.2) {
            double windUp = smooth(pawAnimT_, 0.0, 0.24) * (1.0 - smooth(pawAnimT_, 0.26, 0.40));
            double strike = smooth(pawAnimT_, 0.28, 0.43) * (1.0 - smooth(pawAnimT_, 0.66, 0.96));
            totalPitch += (-7.0 * windUp + 13.0 * strike) * DEG;
        }
        // Walk stays upright; SpinFall fades roll out as Palico collapses supine (flat on back, not side-lying or headstand)
        double clampedRoll = clamp(Q.root.roll, -38.0 * DEG, 38.0 * DEG);
        double totalRoll = clampedRoll * (1.0 - clamp(strideW + s.sleepW + s.fallW, 0.0, 1.0));
        double sqY = clamp(Q.root.squash, 0.78, 1.25);
        double sqX = 1.0 / std::sqrt(sqY);

        s.yaw = Q.root.yaw;
        s.xf.rx = Q.root.x;
        s.xf.ry = Q.root.y * (1.0 - 0.70 * s.fallW) + crouchY;
        s.xf.rz = Q.root.z;
        s.xf.cy = std::cos(Q.root.yaw);
        s.xf.sy = std::sin(Q.root.yaw);
        s.xf.cp = std::cos(totalPitch);
        s.xf.sp = std::sin(totalPitch);
        s.xf.cr = std::cos(totalRoll);
        s.xf.sr = std::sin(totalRoll);
        s.xf.pivotY = Q.root.pivotY;
        s.xf.sqX = sqX;
        s.xf.sqY = sqY;

        // Torso (chubby, slightly shorter chibi hoodie body)
        Vec3 lTorsoBot{0.0, 14.5, 0.0};
        Vec3 lTorsoMid{0.0, 27.0 + breath * 0.35, 1.2};
        Vec3 lTorsoTop{0.0, 40.5 + breath * 0.55, 0.5};
        s.torsoBot = s.xf.toWorld(lTorsoBot);
        s.torsoMid = s.xf.toWorld(lTorsoMid);
        s.torsoTop = s.xf.toWorld(lTorsoTop);

        // Legs (short cream legs clearly visible beneath hem)
        double hipSpread = 7.8 + s.puff * 3.5 + seatW * 1.5;
        Vec3 lHipL{hipSpread, 15.5, 0.4};
        Vec3 lHipR{-hipSpread, 15.5, -0.4};

        Vec3 lFootL{hipSpread + 1.0, 2.5 + stepL_y, 0.8 + stepL_z};
        Vec3 lFootR{-(hipSpread + 1.0), 2.5 + stepR_y, -0.8 + stepR_z};
        if (seatW > 0.01) {
            // Sit on ground with both stubby legs kicked forward (both Sit and seated Sleep)
            lFootL.y = mix(lFootL.y, 11.5, seatW);
            lFootL.z = mix(lFootL.z, 13.5, seatW);
            lFootR.y = mix(lFootR.y, 11.5, seatW);
            lFootR.z = mix(lFootR.z, 13.5, seatW);
        }
        if (s.fallW > 0.01) {
            // Relaxed slightly splayed legs when lying flat dizzy
            lFootL.x = mix(lFootL.x,  12.0, s.fallW);
            lFootR.x = mix(lFootR.x, -12.0, s.fallW);
            lFootL.z = mix(lFootL.z,  1.5, s.fallW);
            lFootR.z = mix(lFootR.z, -1.5, s.fallW);
        }
        s.hipL = s.xf.toWorld(lHipL);
        s.footL = s.xf.toWorld(lFootL);
        s.hipR = s.xf.toWorld(lHipR);
        s.footR = s.xf.toWorld(lFootR);

        // Arms (gentle counter-swing on walk; pumped bent-elbow swing on run; accurate 4-stage strike on click)
        double armSwingL = -stepL_z * (0.65 * s.walkW + 1.25 * s.runW);
        double armSwingR = -stepR_z * (0.65 * s.walkW + 1.25 * s.runW);

        Vec3 lShL{14.0, 36.0 + breath * 0.5, 0.8};
        Vec3 lShR{-14.0, 36.0 + breath * 0.5, 0.8};

        Vec3 lHandL{18.2 + s.puff * 4.5 + s.runW * 2.2,
                    21.5 + std::max(0.0, armSwingL) * (0.18 + 0.42 * s.runW) + s.runW * 3.5 + s.puff * 5.0,
                    2.8 + armSwingL};
        Vec3 lHandR{-(18.2 + s.puff * 4.5 + s.runW * 2.2),
                    21.5 + std::max(0.0, armSwingR) * (0.18 + 0.42 * s.runW) + s.runW * 3.5 + s.puff * 5.0,
                    2.8 + armSwingR};

        if (pawAnimMask_ != 0 && s.sleepW < 0.2) {
            // Convert locked pointer hotspot world offset into Palico's local body frame (undo root yaw)
            double cy = s.xf.cy, sy = s.xf.sy;
            double locX =  pawTargetRelX_ * cy - pawTargetRelZ_ * sy;
            double locZ =  pawTargetRelX_ * sy + pawTargetRelZ_ * cy;
            // Clamp reach to natural chibi arm length while preserving exact direction to clicked point
            double dist = std::hypot(locX, locZ);
            if (dist > 38.0) {
                locX *= 38.0 / dist;
                locZ *= 38.0 / dist;
            }
            // Ensure minimum forward extension so paw clearly strikes in front of body
            if (locZ < 12.0 && dist < 12.0) locZ = 24.0;

            double t = pawAnimT_;
            auto applyStrikeArm = [&](Vec3& hand, double sideSign, double& outImpact) {
                Vec3 windPos{sideSign * 21.0, 49.0, 6.0};
                Vec3 hitPos{(pawAnimMask_ == 3) ? (locX + sideSign * 6.5) : locX, 3.0, locZ};
                if (t < 0.28) {
                    // Stage 1: Wind-up raise
                    double u = smooth(t, 0.0, 0.28);
                    hand.x = mix(hand.x, windPos.x, u);
                    hand.y = mix(hand.y, windPos.y, u);
                    hand.z = mix(hand.z, windPos.z, u);
                } else if (t < 0.44) {
                    // Stage 2: Crisp downward strike onto exact clicked pointer hotspot
                    double u = smooth(t, 0.28, 0.44);
                    double arc = std::sin(u * PI) * 8.0;
                    hand.x = mix(windPos.x, hitPos.x, u);
                    hand.y = mix(windPos.y, hitPos.y, u) + arc;
                    hand.z = mix(windPos.z, hitPos.z, u);
                } else if (t < 0.68) {
                    // Stage 3: Deliberate hold on clicked point + impact spark
                    hand = hitPos;
                    outImpact = 1.0 - smooth(t, 0.48, 0.68);
                } else {
                    // Stage 4: Smooth recovery back to side
                    double u = smooth(t, 0.68, 1.0);
                    double lift = std::sin(u * PI) * 5.0;
                    hand.x = mix(hitPos.x, hand.x, u);
                    hand.y = mix(hitPos.y, hand.y, u) + lift;
                    hand.z = mix(hitPos.z, hand.z, u);
                }
            };
            if (pawAnimMask_ & 1) applyStrikeArm(lHandL, +1.0, pawImpactL_);
            if (pawAnimMask_ & 2) applyStrikeArm(lHandR, -1.0, pawImpactR_);
        }
        if (s.sleepW > 0.01) {
            // Tuck hands gently together in front of chest so they read clearly above forward-stretched legs
            lHandL.x = mix(lHandL.x, 7.5, s.sleepW);
            lHandL.y = mix(lHandL.y, 24.5, s.sleepW);
            lHandL.z = mix(lHandL.z, 12.5, s.sleepW);
            lHandR.x = mix(lHandR.x, -7.5, s.sleepW);
            lHandR.y = mix(lHandR.y, 24.5, s.sleepW);
            lHandR.z = mix(lHandR.z, 12.5, s.sleepW);
        }
        if (s.fallW > 0.01) {
            // Sprawled dizzy arms when lying flat on desktop
            lHandL.x = mix(lHandL.x,  25.5, s.fallW);
            lHandL.y = mix(lHandL.y,  29.0, s.fallW);
            lHandL.z = mix(lHandL.z,   3.5, s.fallW);
            lHandR.x = mix(lHandR.x, -25.5, s.fallW);
            lHandR.y = mix(lHandR.y,  29.0, s.fallW);
            lHandR.z = mix(lHandR.z,   3.5, s.fallW);
        }

        Vec3 lElbL{mix(lShL.x, lHandL.x, 0.55) + 1.8, mix(lShL.y, lHandL.y, 0.52) - s.runW * 2.5, mix(lShL.z, lHandL.z, 0.5) - s.runW * 3.0};
        Vec3 lElbR{mix(lShR.x, lHandR.x, 0.55) - 1.8, mix(lShR.y, lHandR.y, 0.52) - s.runW * 2.5, mix(lShR.z, lHandR.z, 0.5) - s.runW * 3.0};

        s.shL = s.xf.toWorld(lShL);
        s.elbowL = s.xf.toWorld(lElbL);
        s.handL = s.xf.toWorld(lHandL);
        s.shR = s.xf.toWorld(lShR);
        s.elbowR = s.xf.toWorld(lElbR);
        s.handR = s.xf.toWorld(lHandR);

        // Head (nods gently downward when dozing seated without excessive tilt)
        Vec3 lHead{Q.head.x * 0.18 * (1.0 - s.sleepW), 57.5 + breath * 0.7 - s.sleepW * 1.8 - s.puff * 2.0, 1.2 + s.sleepW * 2.2};
        s.headCenter = s.xf.toWorld(lHead);

        double hy = clamp(Q.head.yaw, -55.0 * DEG, 55.0 * DEG) * (1.0 - 0.6 * s.sleepW) * (1.0 - 0.75 * s.fallW);
        double hp = clamp(Q.head.pitch * 0.45, -22.0 * DEG, 26.0 * DEG) * (1.0 - s.fallW) + s.sleepW * 10.0 * DEG + s.fallW * 14.0 * DEG;
        double hr = clamp(Q.head.roll * 0.5, -20.0 * DEG, 20.0 * DEG) * (1.0 - clamp(strideW + 0.75 * s.sleepW + 0.85 * s.fallW, 0.0, 1.0));
        double chy = std::cos(hy), shy = std::sin(hy);
        double chp = std::cos(hp), shp = std::sin(hp);
        double chr = std::cos(hr), shr = std::sin(hr);

        auto headLocalToBody = [&](Vec3 v) -> Vec3 {
            // roll -> pitch -> yaw
            double x1 = v.x * chr - v.y * shr;
            double y1 = v.x * shr + v.y * chr;
            double z1 = v.z;
            double y2 = y1 * chp - z1 * shp;
            double z2 = y1 * shp + z1 * chp;
            double x2 = x1;
            return {x2 * chy + z2 * shy, y2, -x2 * shy + z2 * chy};
        };

        s.headFwd   = s.xf.dirToWorld(headLocalToBody({0, 0, 1}));
        s.headRight = s.xf.dirToWorld(headLocalToBody({1, 0, 0}));
        s.headUp    = s.xf.dirToWorld(headLocalToBody({0, 1, 0}));

        // Camera forward direction in world space is (0, SE, CE)
        s.faceDot = s.headFwd.z * CE + s.headFwd.y * SE;
        s.sideSign = s.headFwd.x;

        // Hoodie ears (broader, rounder cat-hood ears with subtle front/back offset for side-view depth)
        auto makeEar = [&](double side, const CatPose::Ear& ear, Vec3& outBase, Vec3& outTip) {
            double splay = ear.splay - s.puff * 26.0 * DEG;
            double pitch = ear.pitch + s.puff * 14.0 * DEG;
            double zOff = (side > 0 ? 1.8 : -1.8); // slight stagger so both ears read cleanly in side profile
            Vec3 baseL{side * 12.6, 13.8, -0.8 + zOff};
            double tipX = side * (18.8 - splay * 11.5);
            double tipY = 27.6 - std::max(0.0, -splay) * 14.0 - std::fabs(pitch) * 3.0;
            double tipZ = -1.2 + zOff * 1.4 - pitch * 8.0;
            Vec3 b = headLocalToBody(baseL);
            Vec3 t = headLocalToBody({tipX, tipY, tipZ});
            outBase = s.xf.toWorld({lHead.x + b.x, lHead.y + b.y, lHead.z + b.z});
            outTip  = s.xf.toWorld({lHead.x + t.x, lHead.y + t.y, lHead.z + t.z});
        };
        makeEar(+1.0, Q.earL, s.earLBase, s.earLTip);
        makeEar(-1.0, Q.earR, s.earRBase, s.earRTip);

        // Fluffy dark blue-grey tail protruding from lower back, extending clear to viewer's right (separated from sword hilt)
        double tailSway = std::sin(Q.tail.phase) * 0.25 + Q.tail.side * 0.5 + Q.tail.curlSide * 0.22;
        double tailLift = clamp(Q.tail.lift, -15.0 * DEG, 85.0 * DEG) + s.puff * 26.0 * DEG;
        for (int i = 0; i < 6; ++i) {
            double u = static_cast<double>(i) / 5.0;
            double tx = (6.5 + 22.0 * u + std::sin(u * PI) * 2.5) + tailSway * 8.0 * u * u;
            double ty = 15.0 + u * (8.5 + tailLift * 10.0 * (1.0 - 0.55 * s.runW)) + std::sin(u * PI) * 2.0;
            double tz = -12.0 - u * (12.5 + s.runW * 6.5 - s.puff * 4.0);
            s.tailPts[i] = s.xf.toWorld({tx, ty, tz});
        }

        // Back-mounted wide curved great sword (chunky top-right hilt, broad curved blade protruding bottom-left)
        double shiver = s.puff > 0.05 ? std::sin(Q.fx.phase * 42.0) * 1.6 * s.puff : 0.0;
        s.swordGrip  = s.xf.toWorld({ 30.0 + shiver, 73.0, -16.0});
        s.swordGuard = s.xf.toWorld({ 20.0 + shiver, 59.5, -16.0});
        s.swordMid   = s.xf.toWorld({ -8.0 + shiver, 29.0, -16.0});
        s.swordTip   = s.xf.toWorld({-40.5 + shiver,  8.0, -15.5});

        // Chunky two-lobed grey ribbon knot attached to head-local space so it never detaches when head nods/tilts
        double ribWave = std::sin(s.walkPhase + Q.fx.phase * 6.0) * (2.0 * strideW + 1.4 * s.puff);
        Vec3 rb = headLocalToBody({-13.5, 15.5, -13.2});
        Vec3 rl = headLocalToBody({-25.5, 22.5 + ribWave, -14.2});
        Vec3 rr = headLocalToBody({-23.5, 10.0 - ribWave, -14.2});
        s.ribbonBase = s.xf.toWorld({lHead.x + rb.x, lHead.y + rb.y, lHead.z + rb.z});
        s.ribbonL    = s.xf.toWorld({lHead.x + rl.x, lHead.y + rl.y, lHead.z + rl.z});
        s.ribbonR    = s.xf.toWorld({lHead.x + rr.x, lHead.y + rr.y, lHead.z + rr.z});

        // Compute depths (higher depth = closer to camera = drawn later)
        auto dOf = [](Vec3 p) { return proj(p).d; };
        s.swordDepth  = dOf(s.xf.toWorld({0.0, 40.0, -16.5}));
        s.ribbonDepth = dOf(s.ribbonBase) - 2.0;
        s.tailDepth   = dOf(s.tailPts[3]);
        s.legLDepth   = dOf(s.footL);
        s.legRDepth   = dOf(s.footR);
        s.torsoDepth  = dOf(s.torsoMid);
        s.armLDepth   = dOf(s.elbowL) + 1.5;
        s.armRDepth   = dOf(s.elbowR) + 1.5;
        s.headDepth   = dOf(s.headCenter) + 3.0;
        s.earLDepth   = dOf(s.earLBase) + 1.0;
        s.earRDepth   = dOf(s.earRBase) + 1.0;

        return s;
    }

    void drawShadow(Canvas2D& ctx, const CatPose& Q, const BipedState& st) const {
        double alpha = clamp(Q.shadow.alpha, 0.0, 1.0) * 0.19;
        if (alpha <= 0.004) return;
        double sc = Q.shadow.scale * (1.0 - clamp(Q.root.y / 90.0, 0.0, 0.45));
        double seatW = clamp(st.sitW + st.sleepW, 0.0, 1.0);
        Proj2 g = proj({Q.root.x, 0.0, Q.root.z});
        if (st.fallW > 0.01) {
            // Center shadow beneath horizontal lying body (between torsoMid and headCenter)
            Proj2 midG = proj({0.55 * st.torsoMid.x + 0.45 * st.headCenter.x, 0.0, 0.55 * st.torsoMid.z + 0.45 * st.headCenter.z});
            g.x = mix(g.x, midG.x, st.fallW);
            g.y = mix(g.y, midG.y, st.fallW);
        }
        double rx = (21.5 + seatW * 4.5 + st.fallW * 14.0) * sc;
        double ry = (8.2 + seatW * 1.8 + st.fallW * 8.5) * sc;
        double syOff = 1.5;

        ctx.save();
        ctx.setFillStyle(RGBA::fromFloatAlpha(0, 0, 0, alpha * 0.55));
        ctx.beginPath();
        ctx.ellipse(g.x, g.y + syOff, rx * 1.15, ry * 1.15, 0, 0, TAU);
        ctx.fill();

        ctx.setFillStyle(RGBA::fromFloatAlpha(0, 0, 0, alpha));
        ctx.beginPath();
        ctx.ellipse(g.x, g.y + syOff, rx * 0.85, ry * 0.85, 0, 0, TAU);
        ctx.fill();
        ctx.restore();
    }

    void drawRollBall(Canvas2D& ctx, const CatPose& Q, const BipedState& st, const DrawOpts& opts) const {
        (void)st;
        constexpr double R = 25.5;
        double pop = mix(0.84, 1.0, smooth(rollBlend_, 0.32, 0.78));
        double cy = std::cos(Q.root.yaw);
        double sy = std::sin(Q.root.yaw);
        double ca = std::cos(rollSpin_);
        double sa = std::sin(rollSpin_);

        double sq = 1.0 + 0.042 * std::cos(rollSpin_ * 2.0);
        double sqX = pop * sq;
        double sqY = pop / sq;

        Proj2 g = proj({Q.root.x, 0.0, Q.root.z});
        double bounceY = std::fabs(std::sin(rollSpin_ * 2.0)) * 3.6 + Q.root.y * 0.7;
        double cx = g.x;
        double cyScr = g.y - (R * pop + 1.5) * CE - bounceY * CE;

        double spinAbs = std::fabs(rollVel_);
        double speedVis = clamp((spinAbs - 2.0) / 14.0, 0.0, 1.0);
        double pitchSign = (rollVel_ >= 0.0) ? 1.0 : -1.0;
        double sideFactor = std::fabs(sy);      // 1 at pure side, 0 at pure front/back
        double fbFactor   = std::fabs(cy);      // 1 at pure front/back, 0 at pure side

        // True 3D ball transform: pitch rollSpin_ around local X axis, then yaw around world Y axis
        auto rotPt = [&](double lx, double ly, double lz) -> Proj2 {
            double x1 = lx;
            double y1 = ly * ca - lz * sa;
            double z1 = ly * sa + lz * ca;
            double wx = x1 * cy + z1 * sy;
            double wy = y1;
            double wz = -x1 * sy + z1 * cy;
            return {wx * R, (wz * SE - wy * CE) * R, wz * CE + wy * SE};
        };

        // 3D volumetric cone cat-ear (always plump from front, back, AND side views; never flattens to a needle)
        struct EarCone {
            Proj2 base, tip;
            double depth;
            bool isFront;
        };
        auto buildEar = [&](double side) -> EarCone {
            Proj2 base = rotPt(side * 0.48, 0.74, 0.14);
            Proj2 tip  = rotPt(side * 0.56, 1.32, -0.04 * pitchSign);
            double d = 0.55 * tip.d + 0.45 * base.d;
            return {base, tip, d, d >= 0.05};
        };
        EarCone earL = buildEar(-1.0);
        EarCone earR = buildEar( 1.0);

        auto traceEarCone = [&](const EarCone& e, bool openBase) {
            double dx = e.tip.x - e.base.x;
            double dy = e.tip.y - e.base.y;
            double len = std::hypot(dx, dy);
            if (len < 4.5) {
                // End-on foreshortened ear: soft rounded hood bump instead of sharp triangle
                ctx.beginPath();
                ctx.arc(0.5 * (e.base.x + e.tip.x), 0.5 * (e.base.y + e.tip.y), 5.8, 0.0, TAU);
                return;
            }
            double ux = dx / len, uy = dy / len;
            double nx = -uy, ny = ux;
            double halfW = clamp(6.6 + len * 0.14, 6.2, 8.6);
            double b0x = e.base.x + nx * halfW, b0y = e.base.y + ny * halfW;
            double b1x = e.base.x - nx * halfW, b1y = e.base.y - ny * halfW;
            double c0x = e.base.x + ux * (len * 0.58) + nx * (halfW * 0.62);
            double c0y = e.base.y + uy * (len * 0.58) + ny * (halfW * 0.62);
            double c1x = e.base.x + ux * (len * 0.58) - nx * (halfW * 0.62);
            double c1y = e.base.y + uy * (len * 0.58) - ny * (halfW * 0.62);
            // Rounded ear tip to prevent sharp stroke miter spikes
            double t0x = e.tip.x - ux * 1.4 + nx * 1.4, t0y = e.tip.y - uy * 1.4 + ny * 1.4;
            double t1x = e.tip.x - ux * 1.4 - nx * 1.4, t1y = e.tip.y - uy * 1.4 - ny * 1.4;
            ctx.beginPath();
            ctx.moveTo(b0x, b0y);
            ctx.quadraticCurveTo(c0x, c0y, t0x, t0y);
            ctx.quadraticCurveTo(e.tip.x, e.tip.y, t1x, t1y);
            ctx.quadraticCurveTo(c1x, c1y, b1x, b1y);
            if (!openBase) ctx.closePath();
        };

        // Trailing dust puffs (sideways for side-roll, symmetric behind/below for front/back roll)
        if (opts.fx && speedVis > 0.08) {
            ctx.save();
            for (int i = 0; i < 2; ++i) {
                double ph = std::fmod(std::fabs(rollSpin_) * 0.65 + i * 0.5, 1.0);
                double rad = (4.6 - ph * 2.6) * (0.6 + 0.4 * speedVis);
                double al = (1.0 - ph) * 0.34 * speedVis;
                ctx.setFillStyle(RGBA::fromFloatAlpha(235, 232, 224, al));
                if (sideFactor >= fbFactor) {
                    double sideDir = (sy >= 0.0 ? 1.0 : -1.0) * pitchSign;
                    double dx = -sideDir * (18.0 + ph * 22.0);
                    double dy = -3.0 - ph * 9.0;
                    ctx.beginPath();
                    ctx.arc(g.x + dx, g.y + dy, std::max(1.2, rad), 0.0, TAU);
                    ctx.fill();
                } else {
                    double sgn = (i == 0) ? -1.0 : 1.0;
                    double dx = sgn * (15.0 + ph * 12.0);
                    double dy = 2.0 - ph * 10.0;
                    ctx.beginPath();
                    ctx.arc(g.x + dx, g.y + dy, std::max(1.2, rad), 0.0, TAU);
                    ctx.fill();
                }
            }
            ctx.restore();
        }

        // Pass 1: White sticker outer halo around 3D ball + both 3D ears
        if (opts.outline) {
            ctx.save();
            ctx.translate(cx, cyScr);
            ctx.scale(sqX, sqY);
            ctx.setFillStyle(COL_STICKER);
            ctx.setStrokeStyle(COL_STICKER);
            ctx.setLineWidth(8.6);
            traceEarCone(earL, false); ctx.fill(); ctx.stroke();
            traceEarCone(earR, false); ctx.fill(); ctx.stroke();
            ctx.beginPath();
            ctx.arc(0.0, 0.0, R + 4.3, 0.0, TAU);
            ctx.fill();
            ctx.restore();
        }

        // Pass 2: 3D depth-sorted back ears -> clipped 3D sphere body -> front ears
        ctx.save();
        ctx.translate(cx, cyScr);
        ctx.scale(sqX, sqY);

        auto drawEarSolid = [&](const EarCone& e, RGBA fillCol) {
            traceEarCone(e, false);
            ctx.setFillStyle(fillCol);
            ctx.fill();
            traceEarCone(e, true);
            ctx.setStrokeStyle(COL_INK);
            ctx.setLineWidth(3.0);
            ctx.stroke();
        };

        // Ears currently behind the ball hemisphere
        if (!earL.isFront) drawEarSolid(earL, COL_HOODIE_SHAD);
        if (!earR.isFront) drawEarSolid(earR, COL_HOODIE_SHAD);

        // Clipped 3D sphere interior
        ctx.save();
        ctx.beginPath();
        ctx.arc(0.0, 0.0, R, 0.0, TAU);
        ctx.setFillStyle(COL_HOODIE);
        ctx.fill();
        ctx.clip();

        // Helper to draw a 3D spherical meridian/seam curve (visible front hemisphere only)
        auto drawSphereArc = [&](int steps, auto fn, RGBA col, double lw) {
            ctx.setStrokeStyle(col);
            ctx.setLineWidth(lw);
            ctx.beginPath();
            bool pen = false;
            for (int i = 0; i <= steps; ++i) {
                double t = static_cast<double>(i) / steps;
                Vec3 u = fn(t);
                Proj2 p = rotPt(u.x, u.y, u.z);
                if (p.d < -0.05) { pen = false; continue; }
                if (pen) ctx.lineTo(p.x, p.y);
                else ctx.moveTo(p.x, p.y);
                pen = true;
            }
            ctx.stroke();
        };

        // (A) Back hemisphere details: vertical hoodie spine seam + curved hoodie folds + grey ribbon
        drawSphereArc(24, [](double t) -> Vec3 {
            double ang = mix(-1.15, 1.15, t);
            return {0.0, std::sin(ang), -std::cos(ang)};
        }, COL_HOODIE_SHAD, 3.4);
        drawSphereArc(20, [](double t) -> Vec3 {
            double ang = mix(-0.85, 0.85, t);
            return {-0.46 * std::cos(ang), std::sin(ang), -0.88 * std::cos(ang)};
        }, COL_HOODIE_SHAD, 2.4);
        drawSphereArc(20, [](double t) -> Vec3 {
            double ang = mix(-0.85, 0.85, t);
            return {0.46 * std::cos(ang), std::sin(ang), -0.88 * std::cos(ang)};
        }, COL_HOODIE_SHAD, 2.4);

        // Hoodie back center ink stitch
        drawSphereArc(20, [](double t) -> Vec3 {
            double ang = mix(-0.95, 0.95, t);
            return {0.0, std::sin(ang), -std::cos(ang)};
        }, COL_INK, 2.2);

        // Grey twin-lobe ribbon on back of hoodie (visible when rolling through back hemisphere)
        if (opts.withSword) {
            Proj2 rC = rotPt(0.0, 0.30, -0.95);
            if (rC.d > 0.08) {
                Proj2 rL = rotPt(-0.26, 0.30, -0.92);
                Proj2 rR = rotPt( 0.26, 0.30, -0.92);
                double fScale = clamp(rC.d, 0.25, 1.0);
                double rAng = std::atan2(rR.y - rL.y, rR.x - rL.x);
                ctx.setFillStyle(COL_RIBBON);
                ctx.setStrokeStyle(COL_INK);
                ctx.setLineWidth(2.0);
                ctx.beginPath();
                ctx.ellipse(rL.x, rL.y, 4.8 * fScale, 2.9 * fScale, rAng - 0.25, 0.0, TAU);
                ctx.fill(); ctx.stroke();
                ctx.beginPath();
                ctx.ellipse(rR.x, rR.y, 4.8 * fScale, 2.9 * fScale, rAng + 0.25, 0.0, TAU);
                ctx.fill(); ctx.stroke();
                ctx.beginPath();
                ctx.arc(rC.x, rC.y, 2.2 * fScale, 0.0, TAU);
                ctx.fill(); ctx.stroke();
            }
        }

        // (B) Front hemisphere details: curled cream fur belly/face cap + two symmetric tucked paws
        Proj2 furC = rotPt(0.0, -0.26, 0.965);
        if (furC.d > -0.35) {
            // 3D spherical cap around (0, -0.26, 0.965)
            constexpr int NSEG = 24;
            double cY = -0.26, cZ = 0.965;
            // Tangent basis on sphere at (0, cY, cZ): right=(1,0,0), up=(0, cZ, -cY)
            ctx.beginPath();
            for (int i = 0; i <= NSEG; ++i) {
                double th = (static_cast<double>(i) / NSEG) * TAU;
                double aX = 0.60 * std::cos(th);
                double aY = 0.48 * std::sin(th);
                double ang = std::hypot(aX, aY);
                double caCap = std::cos(ang), saCap = (ang > 1e-6) ? (std::sin(ang) / ang) : 1.0;
                double lx = saCap * aX;
                double ly = caCap * cY + saCap * aY * cZ;
                double lz = caCap * cZ - saCap * aY * cY;
                Proj2 p = rotPt(lx, ly, lz);
                double px = p.x, py = p.y;
                if (p.d < 0.0) {
                    double rad = std::hypot(px, py);
                    if (rad > 1e-4) { px = px / rad * (R * 1.32); py = py / rad * (R * 1.32); }
                }
                if (i == 0) ctx.moveTo(px, py);
                else ctx.lineTo(px, py);
            }
            ctx.closePath();
            ctx.setFillStyle(COL_FUR);
            ctx.fill();
            ctx.setStrokeStyle(COL_INK);
            ctx.setLineWidth(2.6);
            ctx.stroke();

            // Two symmetric tucked cream paws/feet inside the fur cap
            for (double side : {-1.0, 1.0}) {
                Proj2 paw = rotPt(side * 0.25, -0.34, 0.90);
                if (paw.d > 0.05) {
                    double ps = clamp(paw.d, 0.25, 1.0);
                    ctx.beginPath();
                    ctx.ellipse(paw.x, paw.y, 4.6 * ps, 3.6 * ps, 0.0, 0.0, TAU);
                    ctx.setFillStyle(COL_FUR_SHAD);
                    ctx.fill();
                    ctx.setStrokeStyle(COL_INK);
                    ctx.setLineWidth(2.1);
                    ctx.stroke();
                }
            }
        }

        // Hoodie collar seam arc across front top of the curled ball
        drawSphereArc(20, [](double t) -> Vec3 {
            double u = mix(-0.78, 0.78, t);
            double lx = std::sin(u);
            double rem = std::cos(u);
            return {lx * 0.88, 0.36 * rem, 0.93 * rem};
        }, COL_INK, 2.2);

        // Screen-space fixed 3D spherical lighting (light always upper-left)
        ctx.beginPath();
        ctx.arc(R * 0.36, R * 0.40, R * 1.02, 0.0, TAU);
        ctx.setFillStyle(RGBA::fromFloatAlpha(22, 30, 62, 0.20));
        ctx.fill();

        ctx.beginPath();
        ctx.ellipse(-R * 0.34, -R * 0.36, R * 0.44, R * 0.26, -0.58, 0.0, TAU);
        ctx.setFillStyle(RGBA::fromFloatAlpha(168, 196, 255, 0.22));
        ctx.fill();
        ctx.restore(); // end sphere clip

        // Crisp outer ink rim
        ctx.beginPath();
        ctx.arc(0.0, 0.0, R, 0.0, TAU);
        ctx.setStrokeStyle(COL_INK);
        ctx.setLineWidth(3.2);
        ctx.stroke();

        // Ears currently in front of the ball hemisphere (sorted back-to-front)
        if (earL.isFront && earR.isFront) {
            if (earL.depth <= earR.depth) {
                drawEarSolid(earL, COL_HOODIE_SHAD);
                drawEarSolid(earR, COL_HOODIE);
            } else {
                drawEarSolid(earR, COL_HOODIE_SHAD);
                drawEarSolid(earL, COL_HOODIE);
            }
        } else if (earL.isFront) {
            drawEarSolid(earL, COL_HOODIE);
        } else if (earR.isFront) {
            drawEarSolid(earR, COL_HOODIE);
        }
        ctx.restore();

        // Pass 3: Orientation-aware motion blur arcs (circular for side roll, vertical symmetric for front/back roll)
        if (opts.fx && speedVis > 0.05) {
            ctx.save();
            ctx.translate(cx, cyScr);
            ctx.scale(sqX, sqY);
            double baseAlpha = 0.22 + 0.42 * speedVis;

            // Side-roll circular speed arcs
            if (sideFactor > 0.25) {
                double sAl = baseAlpha * smooth(sideFactor, 0.25, 0.70);
                double sDir = (sy >= 0.0 ? 1.0 : -1.0) * pitchSign;
                for (int k = 0; k < 2; ++k) {
                    double rArc = R + 6.8 + k * 4.2;
                    double aStart = rollSpin_ * sDir * (1.25 + k * 0.35) + k * PI;
                    double aSpan = (0.75 + 0.45 * speedVis) * sDir;
                    ctx.beginPath();
                    if (aSpan >= 0.0) ctx.arc(0.0, 0.0, rArc, aStart, aStart + aSpan);
                    else ctx.arc(0.0, 0.0, rArc, aStart + aSpan, aStart);
                    ctx.setStrokeStyle(k == 0 ? RGBA::fromFloatAlpha(246, 248, 255, sAl)
                                              : RGBA::fromFloatAlpha(132, 166, 232, sAl * 0.85));
                    ctx.setLineWidth(k == 0 ? 2.6 : 2.0);
                    ctx.stroke();
                }
            }

            // Front/back-roll symmetric vertical tumble speed streaks on left & right flanks
            if (fbFactor > 0.25) {
                double fbAl = baseAlpha * smooth(fbFactor, 0.25, 0.70);
                double vDir = (cy >= 0.0 ? 1.0 : -1.0) * pitchSign;
                for (double side : {-1.0, 1.0}) {
                    for (int k = 0; k < 2; ++k) {
                        double ph = std::fmod(std::fabs(rollSpin_) * 0.55 + k * 0.5 + (side > 0 ? 0.18 : 0.0), 1.0);
                        double yMid = vDir * mix(-16.0, 16.0, ph);
                        double xOff = side * (R + 7.2 + k * 3.8);
                        double len = 9.0 + 6.0 * speedVis;
                        double fade = std::sin(ph * PI);
                        ctx.beginPath();
                        ctx.moveTo(xOff - side * 1.5, yMid - len * 0.5);
                        ctx.quadraticCurveTo(xOff + side * 2.2, yMid, xOff - side * 1.5, yMid + len * 0.5);
                        ctx.setStrokeStyle(k == 0 ? RGBA::fromFloatAlpha(246, 248, 255, fbAl * fade)
                                                  : RGBA::fromFloatAlpha(132, 166, 232, fbAl * 0.85 * fade));
                        ctx.setLineWidth(k == 0 ? 2.5 : 1.9);
                        ctx.stroke();
                    }
                }
            }
            ctx.restore();
        }
    }

    static void drawCapsule(Canvas2D& ctx, Proj2 a, Proj2 b, double rA, double rB,
                            RGBA fillCol, RGBA strokeCol, double strokeW, bool haloOnly) {
        double dx = b.x - a.x, dy = b.y - a.y;
        double len = std::hypot(dx, dy);
        double ang = (len > 1e-4) ? std::atan2(dy, dx) : 0.0;
        double nx = -std::sin(ang), ny = std::cos(ang);

        ctx.beginPath();
        ctx.moveTo(a.x + nx * rA, a.y + ny * rA);
        ctx.lineTo(b.x + nx * rB, b.y + ny * rB);
        ctx.arc(b.x, b.y, rB, ang + PI * 0.5, ang - PI * 0.5);
        ctx.lineTo(a.x - nx * rA, a.y - ny * rA);
        ctx.arc(a.x, a.y, rA, ang - PI * 0.5, ang + PI * 0.5);
        ctx.closePath();

        if (haloOnly) {
            ctx.setFillStyle(COL_STICKER);
            ctx.fill();
            ctx.setStrokeStyle(COL_STICKER);
            ctx.setLineWidth(strokeW + 5.2);
            
            ctx.stroke();
        } else {
            ctx.setFillStyle(fillCol);
            ctx.fill();
            ctx.setStrokeStyle(strokeCol);
            ctx.setLineWidth(strokeW);
            
            ctx.stroke();
        }
    }

    void drawSword(Canvas2D& ctx, const BipedState& st, bool haloOnly) const {
        Proj2 grip  = proj(st.swordGrip);
        Proj2 guard = proj(st.swordGuard);
        Proj2 mid   = proj(st.swordMid);
        Proj2 tip   = proj(st.swordTip);

        double dx = tip.x - grip.x, dy = tip.y - grip.y;
        double len = std::max(1.0, std::hypot(dx, dy));
        double ux = dx / len, uy = dy / len;
        double nx = -uy, ny = ux; // perpendicular

        // Broad curved single-edge great sword blade (consistent in front & back views, protruding clearly at bottom-left)
        // Ensure convex belly always bulges downward (+y in screen space) regardless of yaw flip
        if (ny < 0.0) { nx = -nx; ny = -ny; }
        double bSpine1 = 3.2, bEdge1 = 6.2;
        double bSpine2 = 3.5, bEdge2 = 13.8;
        double tipHookX = tip.x + nx * 3.0 - ux * 5.0;
        double tipHookY = tip.y + ny * 3.0 - uy * 5.0;

        auto traceBlade = [&]() {
            ctx.beginPath();
            ctx.moveTo(guard.x - nx * bSpine1, guard.y - ny * bSpine1);
            ctx.quadraticCurveTo(mid.x - nx * bSpine2, mid.y - ny * bSpine2,
                                 tip.x - nx * 4.5, tip.y - ny * 4.5);
            ctx.quadraticCurveTo(tip.x + ux * 2.5, tip.y + uy * 2.5,
                                 tipHookX + nx * 6.0, tipHookY + ny * 6.0);
            ctx.quadraticCurveTo(mid.x + nx * bEdge2, mid.y + ny * bEdge2,
                                 guard.x + nx * bEdge1, guard.y + ny * bEdge1);
            ctx.closePath();
        };

        auto traceGuard = [&]() {
            double gLen = 10.0, gThk = 3.0;
            ctx.beginPath();
            ctx.moveTo(guard.x + nx * gLen - ux * gThk, guard.y + ny * gLen - uy * gThk);
            ctx.lineTo(guard.x + nx * gLen + ux * gThk, guard.y + ny * gLen + uy * gThk);
            ctx.lineTo(guard.x - nx * gLen + ux * gThk, guard.y - ny * gLen + uy * gThk);
            ctx.lineTo(guard.x - nx * gLen - ux * gThk, guard.y - ny * gLen - uy * gThk);
            ctx.closePath();
        };

        if (haloOnly) {
            traceBlade();
            ctx.setFillStyle(COL_STICKER);
            ctx.fill();
            ctx.setStrokeStyle(COL_STICKER);
            ctx.setLineWidth(9.2);
            
            ctx.stroke();

            drawCapsule(ctx, grip, guard, 3.0, 2.8, COL_STICKER, COL_STICKER, 4.0, true);

            traceGuard();
            ctx.setFillStyle(COL_STICKER);
            ctx.fill();
            ctx.setStrokeStyle(COL_STICKER);
            ctx.setLineWidth(8.5);
            
            ctx.stroke();
            return;
        }

        // Blade fill + bright cutting edge strip + heavy comic outline
        traceBlade();
        ctx.setFillStyle(COL_SWORD_BLADE);
        ctx.fill();

        // Brighter cutting-edge bevel along convex belly
        ctx.beginPath();
        ctx.moveTo(guard.x + nx * (bEdge1 * 0.35), guard.y + ny * (bEdge1 * 0.35));
        ctx.quadraticCurveTo(mid.x + nx * (bEdge2 * 0.55), mid.y + ny * (bEdge2 * 0.55),
                             tip.x - nx * 1.5, tip.y - ny * 1.5);
        ctx.quadraticCurveTo(tip.x + ux * 2.0, tip.y + uy * 2.0,
                             tipHookX + nx * 5.5, tipHookY + ny * 5.5);
        ctx.quadraticCurveTo(mid.x + nx * bEdge2, mid.y + ny * bEdge2,
                             guard.x + nx * bEdge1, guard.y + ny * bEdge1);
        ctx.closePath();
        ctx.setFillStyle(COL_SWORD_EDGE);
        ctx.fill();

        traceBlade();
        ctx.setStrokeStyle(COL_INK);
        ctx.setLineWidth(4.0);
        
        ctx.stroke();

        // Wrapped handle + pommel
        drawCapsule(ctx, grip, guard, 3.0, 2.7, COL_SWORD_GRIP, COL_INK, 3.4, false);
        // Pommel knob
        ctx.beginPath();
        ctx.arc(grip.x, grip.y, 4.0, 0, TAU);
        ctx.setFillStyle(COL_SWORD_BLADE);
        ctx.fill();
        ctx.setStrokeStyle(COL_INK);
        ctx.setLineWidth(3.0);
        ctx.stroke();

        // Cross-wrap grip notches
        ctx.setStrokeStyle(COL_INK);
        ctx.setLineWidth(1.8);
        for (int k = 1; k <= 3; ++k) {
            double t = k * 0.25;
            double wx = mix(grip.x, guard.x, t);
            double wy = mix(grip.y, guard.y, t);
            ctx.beginPath();
            ctx.moveTo(wx - nx * 2.4, wy - ny * 2.4);
            ctx.lineTo(wx + nx * 2.4, wy + ny * 2.4);
            ctx.stroke();
        }

        // Cross-guard
        traceGuard();
        ctx.setFillStyle(COL_SWORD_GRIP);
        ctx.fill();
        ctx.setStrokeStyle(COL_INK);
        ctx.setLineWidth(3.4);
        
        ctx.stroke();
    }

    void drawRibbon(Canvas2D& ctx, const BipedState& st, bool haloOnly) const {
        Proj2 base = proj(st.ribbonBase);
        Proj2 lTip = proj(st.ribbonL);
        Proj2 rTip = proj(st.ribbonR);

        auto drawLobe = [&](Proj2 a, Proj2 b, double rEnd) {
            drawCapsule(ctx, a, b, 3.2, rEnd, COL_RIBBON, COL_INK, 3.6, haloOnly);
        };
        drawLobe(base, lTip, 5.8);
        drawLobe(base, rTip, 5.4);
    }

    void drawTail(Canvas2D& ctx, const BipedState& st, bool haloOnly) const {
        std::array<Proj2, 6> p{};
        for (int i = 0; i < 6; ++i) p[i] = proj(st.tailPts[i]);

        double puffBoost = 1.0 + st.puff * 0.55;
        auto traceTail = [&]() {
            double rads[6] = {4.2 * puffBoost, 4.8 * puffBoost, 5.4 * puffBoost,
                              5.8 * puffBoost, 5.2 * puffBoost, 2.8 * puffBoost};
            std::array<Proj2, 6> leftPts{}, rightPts{};
            for (int i = 0; i < 6; ++i) {
                int i0 = std::max(0, i - 1);
                int i1 = std::min(5, i + 1);
                double dx = p[i1].x - p[i0].x, dy = p[i1].y - p[i0].y;
                double l = std::max(1e-4, std::hypot(dx, dy));
                double nx = -dy / l, ny = dx / l;
                // Subtle fluffy tufts along outer curve
                double tuft = (i == 2 || i == 4) ? (1.2 + st.puff * 1.8) : 0.0;
                leftPts[i]  = {p[i].x + nx * (rads[i] + tuft), p[i].y + ny * (rads[i] + tuft), 0};
                rightPts[i] = {p[i].x - nx * rads[i], p[i].y - ny * rads[i], 0};
            }
            ctx.beginPath();
            ctx.moveTo(leftPts[0].x, leftPts[0].y);
            for (int i = 1; i < 6; ++i) ctx.lineTo(leftPts[i].x, leftPts[i].y);
            ctx.lineTo(p[5].x + (p[5].x - p[4].x) * 0.45, p[5].y + (p[5].y - p[4].y) * 0.45);
            for (int i = 5; i >= 0; --i) ctx.lineTo(rightPts[i].x, rightPts[i].y);
            ctx.closePath();
        };

        traceTail();
        if (haloOnly) {
            ctx.setFillStyle(COL_STICKER);
            ctx.fill();
            ctx.setStrokeStyle(COL_STICKER);
            ctx.setLineWidth(8.4);
            
            ctx.stroke();
        } else {
            ctx.setFillStyle(COL_TAIL);
            ctx.fill();
            ctx.setStrokeStyle(COL_INK);
            ctx.setLineWidth(3.2);
            
            ctx.stroke();
        }
    }

    void drawLeg(Canvas2D& ctx, Vec3 hip, Vec3 foot, bool haloOnly) const {
        Proj2 a = proj(hip);
        Proj2 b = proj(foot);
        drawCapsule(ctx, a, b, 5.0, 4.4, COL_FUR, COL_INK, 3.0, haloOnly);
    }

    void drawArm(Canvas2D& ctx, Vec3 sh, Vec3 elb, Vec3 hand, bool haloOnly) const {
        Proj2 pSh = proj(sh);
        Proj2 pEl = proj(elb);
        Proj2 pHa = proj(hand);

        // Upper hoodie sleeve ends cleanly at elbow/cuff; lower hand segment is cream fur (same COL_FUR as legs)
        Proj2 cuff{mix(pSh.x, pEl.x, 0.85), mix(pSh.y, pEl.y, 0.85), 0};
        if (haloOnly) {
            drawCapsule(ctx, cuff, pHa, 4.4, 4.4, COL_STICKER, COL_STICKER, 2.8, true);
            drawCapsule(ctx, pSh, cuff, 5.2, 4.8, COL_STICKER, COL_STICKER, 3.0, true);
            return;
        }

        // Cream lower hand / paw segment (same COL_FUR as legs, clearly extending out of sleeve)
        drawCapsule(ctx, cuff, pHa, 4.0, 4.3, COL_FUR, COL_INK, 2.8, false);

        // Blue hoodie upper sleeve covering shoulder to cuff
        drawCapsule(ctx, pSh, cuff, 5.2, 4.8, COL_HOODIE, COL_INK, 3.0, false);
    }

    void drawTorso(Canvas2D& ctx, const BipedState& st, bool haloOnly) const {
        Proj2 top = proj(st.torsoTop);
        Proj2 mid = proj(st.torsoMid);
        Proj2 bot = proj(st.torsoBot);

        // Build local screen-space frame along torso axis (top -> bot) so lying flat rotates cleanly!
        double ax = bot.x - top.x, ay = bot.y - top.y;
        double len = std::max(1.0, std::hypot(ax, ay));
        double dx = ax / len, dy = ay / len; // down axis
        double rx = dy, ry = -dx;            // right axis (perpendicular)

        double sideFactor = std::fabs(st.sideSign);
        double topW = mix(14.0, 12.0, sideFactor);
        double botW = mix(17.5, 14.5, sideFactor);
        double bellyPush = st.sideSign * 2.2;

        auto pt = [&](Proj2 base, double alongR, double alongD) -> Proj2 {
            return {base.x + rx * alongR + dx * alongD, base.y + ry * alongR + dy * alongD, 0};
        };

        auto traceHoodieBody = [&]() {
            Proj2 p0 = pt(top, -topW, 0.0);
            Proj2 p1 = pt(mid, -botW * 1.05 + bellyPush * 0.4, 0.0);
            Proj2 p2 = pt(bot, -botW, 1.0);
            Proj2 p3 = pt(bot, bellyPush * 0.5, 6.5);
            Proj2 p4 = pt(bot,  botW, 1.0);
            Proj2 p5 = pt(mid,  botW * 1.05 + bellyPush * 0.4, 0.0);
            Proj2 p6 = pt(top,  topW, 0.0);
            Proj2 p7 = pt(top,  0.0, -4.0);
            ctx.beginPath();
            ctx.moveTo(p0.x, p0.y);
            ctx.quadraticCurveTo(p1.x, p1.y, p2.x, p2.y);
            ctx.quadraticCurveTo(p3.x, p3.y, p4.x, p4.y);
            ctx.quadraticCurveTo(p5.x, p5.y, p6.x, p6.y);
            ctx.quadraticCurveTo(p7.x, p7.y, p0.x, p0.y);
            ctx.closePath();
        };

        traceHoodieBody();
        if (haloOnly) {
            ctx.setFillStyle(COL_STICKER);
            ctx.fill();
            ctx.setStrokeStyle(COL_STICKER);
            ctx.setLineWidth(8.4);
            ctx.stroke();
            return;
        }

        ctx.setFillStyle(COL_HOODIE);
        ctx.fill();

        // Subtle hem shadow & neck shadow rotated with torso axis
        double bodyAng = std::atan2(ry, rx);
        ctx.save();
        ctx.clip();
        Proj2 hemC = pt(bot, 0.0, 5.5);
        ctx.beginPath();
        ctx.ellipse(hemC.x, hemC.y, botW * 1.15, 7.5, bodyAng, 0, TAU);
        ctx.setFillStyle(COL_HOODIE_SHAD);
        ctx.fill();

        Proj2 neckC = pt(top, 0.0, 2.0);
        ctx.beginPath();
        ctx.ellipse(neckC.x, neckC.y, topW * 0.95, 5.5, bodyAng, 0, TAU);
        ctx.setFillStyle(COL_HOODIE_SHAD);
        ctx.fill();
        ctx.restore();

        traceHoodieBody();
        ctx.setStrokeStyle(COL_INK);
        ctx.setLineWidth(3.2);
        ctx.stroke();
    }

    void drawEar(Canvas2D& ctx, Vec3 base, Vec3 tip, bool haloOnly) const {
        Proj2 b = proj(base);
        Proj2 t = proj(tip);
        double dx = t.x - b.x, dy = t.y - b.y;
        double len = std::max(1.0, std::hypot(dx, dy));
        double nx = -dy / len, ny = dx / len;

        auto traceEar = [&]() {
            double bw = 9.2;
            ctx.beginPath();
            ctx.moveTo(b.x + nx * bw, b.y + ny * bw);
            ctx.quadraticCurveTo(mix(b.x, t.x, 0.58) + nx * 5.8, mix(b.y, t.y, 0.58) + ny * 5.8,
                                 t.x + nx * 1.5, t.y + ny * 1.5);
            ctx.quadraticCurveTo(t.x, t.y - 1.2,
                                 t.x - nx * 1.5, t.y - ny * 1.5);
            ctx.quadraticCurveTo(mix(b.x, t.x, 0.58) - nx * 5.8, mix(b.y, t.y, 0.58) - ny * 5.8,
                                 b.x - nx * bw, b.y - ny * bw);
            ctx.closePath();
        };

        traceEar();
        if (haloOnly) {
            ctx.setFillStyle(COL_STICKER);
            ctx.fill();
            ctx.setStrokeStyle(COL_STICKER);
            ctx.setLineWidth(8.2);
            
            ctx.stroke();
        } else {
            ctx.setFillStyle(COL_HOODIE);
            ctx.fill();
            ctx.setStrokeStyle(COL_INK);
            ctx.setLineWidth(3.2);
            
            ctx.stroke();
        }
    }

    void drawHeadAndFace(Canvas2D& ctx, const BipedState& st, const CatPose& Q, bool haloOnly) const {
        Proj2 hc = proj(st.headCenter);
        double upSx = st.headUp.x;
        double upSy = st.headUp.z * SE - st.headUp.y * CE;
        double headTilt = std::atan2(upSx, -upSy);
        double ct = std::cos(-headTilt), stTilt = std::sin(-headTilt);

        constexpr double RX = 24.4;
        constexpr double RY = 20.6;
        constexpr double RZ = 23.0;

        // Project a point on the 3D head ellipsoid into head-local 2D canvas coords (matching traceHood)
        auto projHeadLocal = [&](double lx, double ly, double lz) -> Proj2 {
            Vec3 w{
                st.headRight.x * lx + st.headUp.x * ly + st.headFwd.x * lz,
                st.headRight.y * lx + st.headUp.y * ly + st.headFwd.y * lz,
                st.headRight.z * lx + st.headUp.z * ly + st.headFwd.z * lz
            };
            double sx = w.x;
            double sy = w.z * SE - w.y * CE;
            double d  = w.z * CE + w.y * SE;
            // Undo headTilt so coordinates live in the same canvas space as traceHood()
            return {sx * ct - sy * stTilt, sx * stTilt + sy * ct, d};
        };

        ctx.save();
        ctx.translate(hc.x, hc.y);
        ctx.rotate(headTilt);

        // Plump chibi spherical hood with gentle cheek roundness
        auto traceHood = [&]() {
            ctx.beginPath();
            ctx.moveTo(0.0, -RY);
            ctx.bezierCurveTo( RX * 0.78, -RY,
                               RX * 1.04, -RY * 0.25,
                               RX * 1.02,  RY * 0.22);
            ctx.bezierCurveTo( RX * 1.00,  RY * 0.78,
                               RX * 0.58,  RY * 1.01,
                               0.0,        RY * 1.0);
            ctx.bezierCurveTo(-RX * 0.58,  RY * 1.01,
                              -RX * 1.00,  RY * 0.78,
                              -RX * 1.02,  RY * 0.22);
            ctx.bezierCurveTo(-RX * 1.04, -RY * 0.25,
                              -RX * 0.78, -RY,
                               0.0,       -RY);
            ctx.closePath();
        };

        traceHood();
        if (haloOnly) {
            ctx.setFillStyle(COL_STICKER);
            ctx.fill();
            ctx.setStrokeStyle(COL_STICKER);
            ctx.setLineWidth(8.6);
            ctx.stroke();
            ctx.restore();
            return;
        }

        // Base blue hood fill
        ctx.setFillStyle(COL_HOODIE);
        ctx.fill();

        // Everything inside hood is clipped to the exact spherical hood silhouette so face & hood share ONE seamless arc!
        ctx.save();
        ctx.clip();

        // Top-left soft highlight & bottom rim shade on hood
        ctx.beginPath();
        ctx.ellipse(-6.0, -9.0, 14.0, 8.5, -0.25, 0, TAU);
        ctx.setFillStyle(COL_HOODIE_HI);
        ctx.fill();

        ctx.beginPath();
        ctx.ellipse(0.0, 15.0, RX * 1.05, 8.5, 0, 0, TAU);
        ctx.setFillStyle(COL_HOODIE_SHAD);
        ctx.fill();

        // True 3D spherical cap face opening (46 deg cone around +Z on head ellipsoid).
        // Front-facing rim points project to their exact 3D curved hood-opening arc;
        // points wrapping behind the sphere extend outward so traceHood()'s clip() merges the face
        // seamlessly with the blue hood's outer circular arc!
        if (st.faceDot > -0.68) {
            constexpr int N = 40;
            constexpr double CAP_ANG = 46.0 * DEG;
            const double sinC = std::sin(CAP_ANG);
            const double cosC = std::cos(CAP_ANG);
            constexpr double SHADOW_ANG = 51.0 * DEG;
            const double sinS = std::sin(SHADOW_ANG);
            const double cosS = std::cos(SHADOW_ANG);

            auto traceSphericalCap = [&](double sA, double cA, double yBias) {
                ctx.beginPath();
                for (int i = 0; i < N; ++i) {
                    double a = static_cast<double>(i) / N * TAU;
                    double lx = sA * std::cos(a) * RX;
                    double ly = (sA * std::sin(a) + yBias) * RY;
                    double lz = cA * RZ;
                    Proj2 p = projHeadLocal(lx, ly, lz);
                    if (p.d < 0.0) {
                        // Push back-facing cap rim outside the sphere silhouette so hood clip() forms one smooth arc
                        double r = std::max(1.0, std::hypot(p.x, p.y));
                        double push = 1.0 + clamp(-p.d / 8.0, 0.0, 1.0) * 0.75;
                        p.x = (p.x / r) * std::max(r * push, RX * 1.18);
                        p.y = (p.y / r) * std::max(r * push, RY * 1.18);
                    }
                    if (i == 0) ctx.moveTo(p.x, p.y);
                    else ctx.lineTo(p.x, p.y);
                }
                ctx.closePath();
            };

            // Inner blue hood rim shadow band along the spherical cap border
            traceSphericalCap(sinS, cosS, -0.05);
            ctx.setFillStyle(COL_HOODIE_SHAD);
            ctx.fill();

            // Cream spherical Felyne face opening
            traceSphericalCap(sinC, cosC, -0.05);
            ctx.setFillStyle(COL_FUR);
            ctx.fill();

            // Draw 3D-projected facial features clipped strictly inside the spherical face opening
            ctx.save();
            ctx.clip();
            drawFaceDetails3D(ctx, st, Q, projHeadLocal);
            ctx.restore();

            // Stroke ONLY the visible front-facing hood-rim arc (never stroke back-side pushed points)
            ctx.beginPath();
            bool penDown = false;
            for (int i = 0; i <= N; ++i) {
                double a = static_cast<double>(i % N) / N * TAU;
                double lx = sinC * std::cos(a) * RX;
                double ly = (sinC * std::sin(a) - 0.05) * RY;
                double lz = cosC * RZ;
                Proj2 p = projHeadLocal(lx, ly, lz);
                if (p.d >= -0.5) {
                    if (!penDown) { ctx.moveTo(p.x, p.y); penDown = true; }
                    else ctx.lineTo(p.x, p.y);
                } else {
                    penDown = false;
                }
            }
            ctx.setStrokeStyle(COL_INK);
            ctx.setLineWidth(2.6);
            ctx.stroke();
        }
        ctx.restore();

        // Bold outer hood ink outline (encloses both blue hood & cream spherical face as one smooth circle!)
        traceHood();
        ctx.setStrokeStyle(COL_INK);
        ctx.setLineWidth(3.3);
        ctx.stroke();
        ctx.restore();
    }

    template <typename ProjFn>
    void drawFaceDetails3D(Canvas2D& ctx, const BipedState& st, const CatPose& Q, ProjFn&& projHeadLocal) const {
        constexpr double RX = 24.4;
        constexpr double RY = 20.6;
        constexpr double RZ = 23.0;

        // Helper: project spherical (azimuth, elevation) angles on head ellipsoid
        auto sph = [&](double az, double el) -> Proj2 {
            double ce = std::cos(el), se = std::sin(el);
            double lx = ce * std::sin(az) * RX;
            double ly = se * RY;
            double lz = ce * std::cos(az) * RZ;
            return projHeadLocal(lx, ly, lz);
        };

        // Warm brown muzzle fur patch projected onto spherical surface (az=0, el=-0.28)
        Proj2 mz = sph(0.0, -0.28);
        double mzVis = clamp(mz.d / RZ, 0.15, 1.0);
        if (mz.d > -4.0) {
            ctx.beginPath();
            ctx.ellipse(mz.x, mz.y, 7.6 * mzVis, 5.0, 0, 0, TAU);
            ctx.setFillStyle(COL_MUZZLE);
            ctx.fill();
        }

        // Small dark nose + "omega" mouth on spherical surface
        Proj2 nose = sph(0.0, -0.21);
        double noseVis = clamp(nose.d / RZ, 0.15, 1.0);
        if (nose.d > -3.0) {
            ctx.beginPath();
            ctx.ellipse(nose.x, nose.y, 2.0 * noseVis, 1.3, 0, 0, TAU);
            ctx.setFillStyle(COL_INK);
            ctx.fill();

            double mOpen = clamp(Q.mouth.open, 0.0, 1.0);
            if (mOpen > 0.08) {
                ctx.beginPath();
                ctx.ellipse(nose.x, nose.y + 2.8, (2.4 + mOpen * 2.2) * noseVis, 1.8 + mOpen * 2.4, 0, 0, TAU);
                ctx.setFillStyle(COL_MOUTH_IN);
                ctx.fill();
                ctx.setStrokeStyle(COL_INK);
                ctx.setLineWidth(1.6);
                ctx.stroke();
            } else {
                double mw = 3.4 * noseVis;
                ctx.beginPath();
                ctx.moveTo(nose.x - mw, nose.y + 2.4);
                ctx.quadraticCurveTo(nose.x - mw * 0.45, nose.y + 4.3, nose.x, nose.y + 1.8);
                ctx.quadraticCurveTo(nose.x + mw * 0.45, nose.y + 4.3, nose.x + mw, nose.y + 2.4);
                ctx.setStrokeStyle(COL_INK);
                ctx.setLineWidth(1.7);
                ctx.stroke();
            }
        }

        // Subtle forehead tuft high near hood rim
        Proj2 fh = sph(0.0, 0.42);
        if (fh.d > 2.0) {
            double hw = 3.2 * clamp(fh.d / RZ, 0.2, 1.0);
            ctx.setStrokeStyle(RGBA::fromFloatAlpha(154, 128, 93, 0.52));
            ctx.setLineWidth(1.0);
            ctx.beginPath();
            ctx.moveTo(fh.x - hw, fh.y);
            ctx.quadraticCurveTo(fh.x, fh.y - 0.9, fh.x + hw, fh.y);
            ctx.stroke();
        }

        // Big innocent round eyes projected onto the 3D sphere (both eyes naturally wrap along spherical curvature)
        double open = clamp(Q.eyes.open, 0.0, 1.0);
        double happy = clamp(Q.eyes.happy, 0.0, 1.0);
        double dizzy = clamp(Q.eyes.dizzy, 0.0, 1.0);

        for (int side = -1; side <= 1; side += 2) {
            Proj2 ep = sph(side * 0.30, 0.02);
            double ex = ep.x;
            double ey = ep.y;
            double eyeForeshorten = clamp(ep.d / RZ, 0.28, 1.0);
            double eRx = 4.8 * (0.45 + 0.55 * eyeForeshorten);
            double eRy = 5.0;

            if (dizzy > 0.35) {
                // Spiral dizzy eyes
                ctx.setStrokeStyle(COL_INK);
                ctx.setLineWidth(1.7);
                ctx.beginPath();
                for (int k = 0; k <= 14; ++k) {
                    double t = static_cast<double>(k) / 14.0;
                    double ang = t * TAU * 1.6 + Q.eyes.phase * 6.0 * side;
                    double r = t * 3.8;
                    double px = ex + std::cos(ang) * r;
                    double py = ey + std::sin(ang) * r;
                    if (k == 0) ctx.moveTo(px, py);
                    else ctx.lineTo(px, py);
                }
                ctx.stroke();
            } else if (happy > 0.45) {
                // Happy ^ ^ arcs
                ctx.beginPath();
                ctx.moveTo(ex - eRx * 0.9, ey + 1.2);
                ctx.quadraticCurveTo(ex, ey - 3.4, ex + eRx * 0.9, ey + 1.2);
                ctx.setStrokeStyle(COL_INK);
                ctx.setLineWidth(2.2);
                
                ctx.stroke();
            } else if (open < 0.25) {
                // Sleeping / blinking closed eyes
                ctx.beginPath();
                ctx.moveTo(ex - eRx * 0.85, ey + 0.5);
                ctx.quadraticCurveTo(ex, ey + 2.8, ex + eRx * 0.85, ey + 0.5);
                ctx.setStrokeStyle(COL_INK);
                ctx.setLineWidth(2.0);
                
                ctx.stroke();
            } else {
                // White sclera outer circle + large dark pupil (shifts with lookX/lookY for moon-crescent look!)
                double curRy = eRy * (0.45 + 0.55 * open);
                ctx.beginPath();
                ctx.ellipse(ex, ey, eRx, curRy, 0, 0, TAU);
                ctx.setFillStyle(COL_WHITE);
                ctx.fill();
                ctx.setStrokeStyle(COL_INK);
                ctx.setLineWidth(1.5);
                ctx.stroke();

                double lookX = clamp(Q.eyes.lookX, -1.0, 1.0) * 0.9;
                double lookY = clamp(Q.eyes.lookY, -1.0, 1.0) * 0.8 - 0.95; // clear bottom moon-crescent sclera
                double pRx = eRx * 0.78;
                double pRy = curRy * 0.76;
                ctx.beginPath();
                ctx.ellipse(ex + lookX, ey + lookY, pRx, pRy, 0, 0, TAU);
                ctx.setFillStyle(COL_INK);
                ctx.fill();

                // Tiny crisp catchlight
                ctx.beginPath();
                ctx.arc(ex + lookX - pRx * 0.34, ey + lookY - pRy * 0.34, 1.05, 0, TAU);
                ctx.setFillStyle(COL_WHITE);
                ctx.fill();

                // Angry brow slant when puffing!
                if (st.puff > 0.08) {
                    double browDrop = st.puff * 3.0;
                    ctx.beginPath();
                    ctx.moveTo(ex - side * eRx * 1.05, ey - curRy + browDrop);
                    ctx.lineTo(ex + side * eRx * 1.05, ey - curRy - 1.5);
                    ctx.setStrokeStyle(COL_INK);
                    ctx.setLineWidth(2.4);
                    
                    ctx.stroke();
                }
            }
        }
    }

    void drawPart(Canvas2D& ctx, int id, const BipedState& st, const CatPose& Q,
                  const DrawOpts& opts, bool haloOnly) const {
        (void)opts;
        switch (id) {
            case 0: drawSword(ctx, st, haloOnly); break;
            case 1: drawRibbon(ctx, st, haloOnly); break;
            case 2: drawTail(ctx, st, haloOnly); break;
            case 3: drawLeg(ctx, st.hipL, st.footL, haloOnly); break;
            case 4: drawLeg(ctx, st.hipR, st.footR, haloOnly); break;
            case 5: drawTorso(ctx, st, haloOnly); break;
            case 6: drawArm(ctx, st.shL, st.elbowL, st.handL, haloOnly); break;
            case 7: drawArm(ctx, st.shR, st.elbowR, st.handR, haloOnly); break;
            case 8: drawHeadAndFace(ctx, st, Q, haloOnly); break;
            case 9: drawEar(ctx, st.earLBase, st.earLTip, haloOnly); break;
            case 10: drawEar(ctx, st.earRBase, st.earRTip, haloOnly); break;
            default: break;
        }
    }

    void drawFx(Canvas2D& ctx, const CatPose& Q, const BipedState& st) const {
        const auto& G = Q.fx;
        double impL = std::max(G.impactL, pawImpactL_);
        double impR = std::max(G.impactR, pawImpactR_);
        if (G.zzz < 0.01 && G.hearts < 0.01 && G.stars < 0.01 &&
            impL < 0.01 && impR < 0.01 && G.purr < 0.01 &&
            G.meow < 0.01 && G.puff < 0.01 && Q.spinner.alpha < 0.01 && st.runW < 0.25) {
            return;
        }

        Proj2 hc = proj(st.headCenter);
        double ph = G.phase;

        // Cute sprint dust puffs trailing behind feet when running to catch pointer
        if (st.runW > 0.25) {
            double a = smooth(st.runW, 0.25, 0.85);
            Proj2 backFoot = proj(st.xf.toWorld({0.0, 4.0, -14.0}));
            double bx = -std::sin(st.yaw);
            double by = -std::cos(st.yaw) * SE;
            ctx.save();
            for (int i = 0; i < 2; ++i) {
                double u = std::fmod(st.walkPhase / TAU + i * 0.5, 1.0);
                double fade = std::sin(u * PI) * a * 0.72;
                if (fade <= 0.02) continue;
                double px = backFoot.x + bx * (8.0 + u * 18.0);
                double py = backFoot.y + by * (8.0 + u * 18.0) - u * 4.0;
                double r = 3.2 + u * 3.8;
                ctx.setFillStyle(RGBA::fromFloatAlpha(246, 246, 243, fade));
                ctx.beginPath();
                ctx.arc(px, py, r, 0, TAU);
                ctx.fill();
                ctx.setStrokeStyle(RGBA::fromFloatAlpha(160, 166, 178, fade * 0.7));
                ctx.setLineWidth(1.2);
                ctx.stroke();
            }
            ctx.restore();
        }

        // Angry puff bristle marks + comic anger vein above head!
        if (G.puff > 0.01) {
            double a = clamp(G.puff, 0.0, 1.0);
            ctx.save();
            ctx.setStrokeStyle(RGBA::fromFloatAlpha(215, 58, 52, a * 0.95));
            ctx.setLineWidth(2.6);
            
            // Classic anime anger cross-mark positioned clearly outside upper-right of hood
            double ax = hc.x + 28.0, ay = hc.y - 26.0;
            double sz = 5.0 + 0.8 * std::sin(ph * 22.0);
            ctx.setStrokeStyle(RGBA::fromFloatAlpha(246, 246, 243, a * 0.95));
            ctx.setLineWidth(5.4);
            for (int k = 0; k < 4; ++k) {
                double ang = k * PI * 0.5 + PI * 0.25;
                double cx = ax + std::cos(ang) * sz;
                double cy = ay + std::sin(ang) * sz;
                double t1 = ang + PI * 0.62, t2 = ang - PI * 0.62;
                ctx.beginPath();
                ctx.moveTo(cx + std::cos(t1) * 3.6, cy + std::sin(t1) * 3.6);
                ctx.quadraticCurveTo(cx, cy, cx + std::cos(t2) * 3.6, cy + std::sin(t2) * 3.6);
                ctx.stroke();
            }
            ctx.setStrokeStyle(RGBA::fromFloatAlpha(225, 58, 52, a * 0.98));
            ctx.setLineWidth(2.8);
            for (int k = 0; k < 4; ++k) {
                double ang = k * PI * 0.5 + PI * 0.25;
                double cx = ax + std::cos(ang) * sz;
                double cy = ay + std::sin(ang) * sz;
                double t1 = ang + PI * 0.62, t2 = ang - PI * 0.62;
                ctx.beginPath();
                ctx.moveTo(cx + std::cos(t1) * 3.6, cy + std::sin(t1) * 3.6);
                ctx.quadraticCurveTo(cx, cy, cx + std::cos(t2) * 3.6, cy + std::sin(t2) * 3.6);
                ctx.stroke();
            }

            // Bold bristle spikes fanning out above hood & tail (with off-white backing for dark wallpapers)
            auto drawBristles = [&](RGBA col, double lw) {
                ctx.setStrokeStyle(col);
                ctx.setLineWidth(lw);
                for (int i = -1; i <= 1; ++i) {
                    double ang = -PI * 0.5 + i * 0.45;
                    double x0 = hc.x + std::cos(ang) * 26.5;
                    double y0 = hc.y + std::sin(ang) * 23.0;
                    double x1 = hc.x + std::cos(ang) * (35.5 + 2.2 * std::sin(ph * 26.0 + i));
                    double y1 = hc.y + std::sin(ang) * (31.5 + 2.2 * std::sin(ph * 26.0 + i));
                    ctx.beginPath();
                    ctx.moveTo(x0, y0);
                    ctx.lineTo(x1, y1);
                    ctx.stroke();
                }
            };
            drawBristles(RGBA::fromFloatAlpha(246, 246, 243, a * 0.92), 5.2);
            drawBristles(RGBA::fromFloatAlpha(30, 27, 24, a * 0.95), 2.4);
            ctx.restore();
        }

        // Sleeping Zzz (positioned cleanly above upper-right of hood, clear of sword hilt)
        if (G.zzz > 0.01) {
            ctx.save();
            double baseX = hc.x + 28.0;
            double baseY = hc.y - 30.0;
            for (int i = 0; i < 3; ++i) {
                double u = std::fmod(ph + i * 0.333, 1.0);
                double fade = std::pow(std::sin(u * PI), 0.7) * G.zzz;
                if (fade <= 0.02) continue;
                double zx = baseX + u * 22.0 + std::sin(u * TAU) * 2.5;
                double zy = baseY - u * 28.0;
                double s = 3.2 + u * 3.8;
                auto traceZ = [&]() {
                    ctx.beginPath();
                    ctx.moveTo(zx - s, zy - s);
                    ctx.lineTo(zx + s, zy - s);
                    ctx.lineTo(zx - s, zy + s);
                    ctx.lineTo(zx + s, zy + s);
                };
                traceZ();
                ctx.setStrokeStyle(RGBA::fromFloatAlpha(246, 246, 243, fade * 0.9));
                ctx.setLineWidth(4.4);
                ctx.stroke();
                traceZ();
                ctx.setStrokeStyle(RGBA::fromFloatAlpha(45, 58, 102, fade * 0.95));
                ctx.setLineWidth(2.2);
                ctx.stroke();
            }
            ctx.restore();
        }

        // Floating hearts (purr / happy)
        if (G.hearts > 0.01) {
            ctx.save();
            for (int i = 0; i < 2; ++i) {
                double u = std::fmod(ph * 1.2 + i * 0.5, 1.0);
                double fade = std::sin(u * PI) * G.hearts;
                if (fade <= 0.02) continue;
                double hx = hc.x + (i == 0 ? -18.0 : 18.0) + std::sin(u * TAU) * 3.0;
                double hy = hc.y - 20.0 - u * 22.0;
                double r = 3.8 + u * 1.5;
                ctx.setFillStyle(RGBA::fromFloatAlpha(232, 86, 118, fade * 0.92));
                ctx.beginPath();
                ctx.moveTo(hx, hy + r * 0.85);
                ctx.bezierCurveTo(hx - r * 1.4, hy - r * 0.1, hx - r * 0.7, hy - r * 1.25, hx, hy - r * 0.35);
                ctx.bezierCurveTo(hx + r * 0.7, hy - r * 1.25, hx + r * 1.4, hy - r * 0.1, hx, hy + r * 0.85);
                ctx.fill();
            }
            ctx.restore();
        }

        // Dizzy orbiting stars
        if (G.stars > 0.01) {
            ctx.save();
            for (int i = 0; i < 3; ++i) {
                double ang = ph * TAU * 1.5 + i * TAU / 3.0;
                double sx = hc.x + std::cos(ang) * 20.0;
                double sy = hc.y - 24.0 + std::sin(ang) * 6.0;
                ctx.setFillStyle(RGBA::fromFloatAlpha(246, 206, 72, G.stars * 0.95));
                ctx.beginPath();
                ctx.arc(sx, sy, 3.0, 0, TAU);
                ctx.fill();
            }
            ctx.restore();
        }

        // Paw impact sparks
        auto drawImpact = [&](double v, Vec3 handPos) {
            if (v < 0.02) return;
            Proj2 hp = proj(handPos);
            ctx.save();
            ctx.setStrokeStyle(RGBA::fromFloatAlpha(245, 185, 65, v * 0.95));
            ctx.setLineWidth(2.2);
            
            for (int k = 0; k < 4; ++k) {
                double ang = k * PI * 0.5 + 0.4;
                ctx.beginPath();
                ctx.moveTo(hp.x + std::cos(ang) * 5.0, hp.y + std::sin(ang) * 5.0);
                ctx.lineTo(hp.x + std::cos(ang) * (9.0 + v * 5.0), hp.y + std::sin(ang) * (9.0 + v * 5.0));
                ctx.stroke();
            }
            ctx.restore();
        };
        drawImpact(impL, st.handL);
        drawImpact(impR, st.handR);
    }
};

} // namespace cat
