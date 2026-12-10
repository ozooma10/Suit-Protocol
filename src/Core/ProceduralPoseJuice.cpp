#include "Core/ProceduralPoseJuice.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace SuitProtocol::Juice
{
    namespace
    {
        constexpr double kPi = std::numbers::pi;
        constexpr float kPiF = std::numbers::pi_v<float>;
        constexpr double kDegToRad = kPi / 180.0;

        // Verified Starfield human_skeleton.rig bind-pose axes:
        // R_world^T * actor_axis -> bone-local unit vector for right-multiplied additive rotations.
        constexpr std::array<float, 3> kNeckActorRight{ 0.0000F, 0.0003F, -1.0000F };
        constexpr std::array<float, 3> kNeckActorUp{ 0.9601F, -0.2795F, -0.0001F };

        constexpr std::array<float, 3> kHeadActorRight{ -0.0001F, 0.0000F, -1.0000F };
        constexpr std::array<float, 3> kHeadActorUp{ 0.9999F, -0.0137F, -0.0001F };

        constexpr std::array<float, 3> kRClavActorFwd{ -0.0920F, 0.9957F, -0.0093F };

        // C_Chest bind rotation mapping C_Chest local vectors -> actor-root (+X right, +Y fwd, +Z up).
        // Columns are C_Chest's local +X, +Y, +Z in actor space (verified from skeleton.rig).
        // Row-major 3x3 for column vectors: v_actor = kChestToActor * v_chest.
        constexpr std::array<double, 9> kChestToActor{
             0.000000,  0.000000, -1.000000,
            -0.084785,  0.996399,  0.000000,
             0.996399,  0.084785,  0.000000,
        };

        // R_Clavicle bind-pose rotation in C_Chest space (fallback when R_Clavicle slot is null).
        constexpr std::array<double, 9> kRClavInChestBind{
             0.182790, -0.059062,  0.981376,
            -0.076819,  0.994284,  0.074147,
            -0.980146, -0.088942,  0.177208,
        };

        struct Rigid3D
        {
            std::array<double, 9> r{ 1, 0, 0, 0, 1, 0, 0, 0, 1 };
            std::array<double, 3> t{};
        };

        double SmoothD(double x) noexcept
        {
            const double u = std::clamp(x, 0.0, 1.0);
            return u * u * (3.0 - 2.0 * u);
        }

        float SmoothF(float x) noexcept
        {
            const float u = std::clamp(x, 0.0F, 1.0F);
            return u * u * (3.0F - 2.0F * u);
        }

        bool IsFiniteMat16(const float* m) noexcept
        {
            if (!m) return false;
            for (int i = 0; i < 15; ++i) {
                if (i == 3 || i == 7 || i == 11) continue;
                if (!std::isfinite(m[i])) return false;
            }
            return true;
        }

        // Read column-major 4x4 matrix into Rigid3D (row-major 3x3 column-vector rotation + translation).
        bool ReadRigid(const float* m, Rigid3D& out) noexcept
        {
            if (!IsFiniteMat16(m)) return false;
            const double c0 = double(m[0]) * m[0] + double(m[1]) * m[1] + double(m[2]) * m[2];
            const double c1 = double(m[4]) * m[4] + double(m[5]) * m[5] + double(m[6]) * m[6];
            const double c2 = double(m[8]) * m[8] + double(m[9]) * m[9] + double(m[10]) * m[10];
            if (!std::isfinite(c0) || !std::isfinite(c1) || !std::isfinite(c2) ||
                c0 < 0.25 || c1 < 0.25 || c2 < 0.25) {
                return false;
            }
            const double i0 = 1.0 / std::sqrt(c0);
            const double i1 = 1.0 / std::sqrt(c1);
            const double i2 = 1.0 / std::sqrt(c2);
            out.r = {
                m[0] * i0, m[4] * i1, m[8] * i2,
                m[1] * i0, m[5] * i1, m[9] * i2,
                m[2] * i0, m[6] * i1, m[10] * i2,
            };
            out.t = { m[12], m[13], m[14] };
            return true;
        }

        std::array<double, 9> MulMat3(const std::array<double, 9>& a, const std::array<double, 9>& b) noexcept
        {
            std::array<double, 9> out{};
            for (int row = 0; row < 3; ++row) {
                for (int col = 0; col < 3; ++col) {
                    out[row * 3 + col] =
                        a[row * 3 + 0] * b[0 * 3 + col] +
                        a[row * 3 + 1] * b[1 * 3 + col] +
                        a[row * 3 + 2] * b[2 * 3 + col];
                }
            }
            return out;
        }

        struct QuatD
        {
            double w{ 1.0 }, x{}, y{}, z{};
        };

        QuatD NormalizeQuat(QuatD q) noexcept
        {
            const double n = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
            if (!std::isfinite(n) || n < 1e-12) return {};
            const double inv = 1.0 / n;
            return { q.w * inv, q.x * inv, q.y * inv, q.z * inv };
        }

        std::array<double, 9> QuatToMat3(QuatD q) noexcept
        {
            q = NormalizeQuat(q);
            const auto [w, x, y, z] = q;
            return {
                1.0 - 2.0 * (y * y + z * z), 2.0 * (x * y - w * z),       2.0 * (x * z + w * y),
                2.0 * (x * y + w * z),       1.0 - 2.0 * (x * x + z * z), 2.0 * (y * z - w * x),
                2.0 * (x * z - w * y),       2.0 * (y * z + w * x),       1.0 - 2.0 * (x * x + y * y),
            };
        }

        std::array<double, 9> AxisAngleMat3(const std::array<double, 3>& axis, double angleRad) noexcept
        {
            const double len = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
            if (!std::isfinite(len) || len < 1e-9 || !std::isfinite(angleRad) || std::abs(angleRad) < 1e-9) {
                return { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
            }
            const double inv = 1.0 / len;
            const double half = 0.5 * angleRad;
            const double s = std::sin(half);
            return QuatToMat3({ std::cos(half), axis[0] * inv * s, axis[1] * inv * s, axis[2] * inv * s });
        }

        bool RightMultiplyRotation(float* m, const std::array<double, 9>& deltaR) noexcept
        {
            if (!IsFiniteMat16(m)) return false;
            std::array<float, 9> next{};
            for (int col = 0; col < 3; ++col) {
                for (int row = 0; row < 3; ++row) {
                    const double v =
                        double(m[0 + row]) * deltaR[0 * 3 + col] +
                        double(m[4 + row]) * deltaR[1 * 3 + col] +
                        double(m[8 + row]) * deltaR[2 * 3 + col];
                    if (!std::isfinite(v)) return false;
                    next[col * 3 + row] = static_cast<float>(v);
                }
            }
            for (int col = 0; col < 3; ++col) {
                m[col * 4 + 0] = next[col * 3 + 0];
                m[col * 4 + 1] = next[col * 3 + 1];
                m[col * 4 + 2] = next[col * 3 + 2];
            }
            return true;
        }
    } // namespace

    double FingerRollAcquireWeight(double frame, double startFrame, double endFrame, std::size_t digit, double fps) noexcept
    {
        if (!std::isfinite(frame) || !std::isfinite(startFrame) || !std::isfinite(endFrame) || !std::isfinite(fps) || fps <= 0.0) {
            return 0.0;
        }
        const double span = endFrame - startFrame;
        if (span <= 1e-6) return frame >= endFrame ? 1.0 : 0.0;
        if (frame <= startFrame) return 0.0;
        if (frame >= endFrame) return 1.0;

        const std::size_t d = std::min(digit, kDigitCount - 1);
        // Thumb & Index lead closely as the primary pinch, then Middle -> Ring -> Pinky wrap sequentially.
        constexpr std::array<double, kDigitCount> kAcquireOrder{ 0.0, 0.65, 1.80, 2.90, 4.00 };
        const double maxStep = (0.55 * span) / 4.0;
        const double stepFrames = std::min(kDefaultFingerRollStaggerSeconds * fps, maxStep);
        const double totalSpread = 4.0 * stepFrames;
        const double ramp = std::max(1e-6, span - totalSpread);
        const double digitStart = startFrame + kAcquireOrder[d] * stepFrames;
        return SmoothD((frame - digitStart) / ramp);
    }

    double FingerRollReleaseWeight(double frame, double startFrame, double endFrame, std::size_t digit, double fps) noexcept
    {
        if (!std::isfinite(frame) || !std::isfinite(startFrame) || !std::isfinite(endFrame) || !std::isfinite(fps) || fps <= 0.0) {
            return 0.0;
        }
        const double span = endFrame - startFrame;
        if (span <= 1e-6) return frame <= startFrame ? 1.0 : 0.0;
        if (frame <= startFrame) return 1.0;
        if (frame >= endFrame) return 0.0;

        const std::size_t d = std::min(digit, kDigitCount - 1);
        // Pinky peels open first -> Ring -> Middle -> Index -> Thumb releases last.
        const double releaseOrder = static_cast<double>((kDigitCount - 1) - d);
        const double maxStep = (0.55 * span) / 4.0;
        const double stepFrames = std::min(kDefaultFingerRollStaggerSeconds * fps, maxStep);
        const double totalSpread = 4.0 * stepFrames;
        const double ramp = std::max(1e-6, span - totalSpread);
        const double digitStart = startFrame + releaseOrder * stepFrames;
        return 1.0 - SmoothD((frame - digitStart) / ramp);
    }

    double FingerRollHoldEnvelope(double frame,
                                  double acquireStartFrame,
                                  double acquireEndFrame,
                                  double releaseStartFrame,
                                  double releaseEndFrame,
                                  std::size_t digit,
                                  double fps) noexcept
    {
        const double acq = FingerRollAcquireWeight(frame, acquireStartFrame, acquireEndFrame, digit, fps);
        if (acq <= 0.0) return 0.0;
        const double rel = FingerRollReleaseWeight(frame, releaseStartFrame, releaseEndFrame, digit, fps);
        return acq * rel;
    }

    HeadNeckAdditiveDeg EvaluateHipGlance(float frame, float startFrame, float peakFrame, float endFrame) noexcept
    {
        if (!std::isfinite(frame) || !std::isfinite(startFrame) || !std::isfinite(peakFrame) || !std::isfinite(endFrame)) {
            return {};
        }
        if (frame <= startFrame || frame >= endFrame || peakFrame <= startFrame || endFrame <= peakFrame) {
            return {};
        }
        const float w = frame <= peakFrame
            ? SmoothF((frame - startFrame) / (peakFrame - startFrame))
            : (1.0F - SmoothF((frame - peakFrame) / (endFrame - peakFrame)));
        if (w <= 1e-6F) return {};

        // Total down-right glance: ~9.6 deg yaw right, ~8.8 deg pitch down (split 45% C_Neck / 55% C_Head).
        constexpr float kTotalYawRightDeg = 9.6F;
        constexpr float kTotalPitchDownDeg = 8.8F;
        return {
            .neckPitchDownDeg = kTotalPitchDownDeg * 0.45F * w,
            .neckYawRightDeg = kTotalYawRightDeg * 0.45F * w,
            .headPitchDownDeg = kTotalPitchDownDeg * 0.55F * w,
            .headYawRightDeg = kTotalYawRightDeg * 0.55F * w,
        };
    }

    void ActorKinematicsTracker::Reset() noexcept
    {
        m_prevPos = {};
        m_prevYaw = 0.0F;
        m_filteredSpeed = 0.0F;
        m_filteredYawRate = 0.0F;
        m_stridePhase = 0.0F;
        m_hasPrev = false;
    }

    ActorKinematicsSnapshot ActorKinematicsTracker::Step(float dtSeconds,
                                                         const std::array<float, 3>& worldPos,
                                                         float ccwYawRad,
                                                         bool frozen) noexcept
    {
        const bool finitePos = std::isfinite(worldPos[0]) && std::isfinite(worldPos[1]) && std::isfinite(worldPos[2]);
        const bool finiteYaw = std::isfinite(ccwYawRad);
        if (!finitePos || !finiteYaw) {
            return {
                .horizontalSpeedMps = m_filteredSpeed,
                .yawRateRadPerSec = m_filteredYawRate,
                .monotonicSeconds = m_monotonicSec,
                .stridePhaseRad = m_stridePhase,
                .valid = m_hasPrev,
            };
        }
        if (frozen || !std::isfinite(dtSeconds) || dtSeconds <= 1e-5F) {
            if (!m_hasPrev) {
                m_prevPos = worldPos;
                m_prevYaw = ccwYawRad;
                m_hasPrev = true;
            }
            return {
                .horizontalSpeedMps = frozen ? 0.0F : m_filteredSpeed,
                .yawRateRadPerSec = frozen ? 0.0F : m_filteredYawRate,
                .monotonicSeconds = m_monotonicSec,
                .stridePhaseRad = m_stridePhase,
                .valid = true,
            };
        }

        const float dt = std::clamp(dtSeconds, 1e-4F, 0.12F);
        m_monotonicSec += dt;
        if (m_monotonicSec > 1.0e6F) {
            m_monotonicSec = std::fmod(m_monotonicSec, 1.0e5F);
        }

        if (!m_hasPrev) {
            m_prevPos = worldPos;
            m_prevYaw = ccwYawRad;
            m_hasPrev = true;
            return {
                .horizontalSpeedMps = 0.0F,
                .yawRateRadPerSec = 0.0F,
                .monotonicSeconds = m_monotonicSec,
                .stridePhaseRad = m_stridePhase,
                .valid = true,
            };
        }

        const float dx = worldPos[0] - m_prevPos[0];
        const float dy = worldPos[1] - m_prevPos[1];
        const float dz = worldPos[2] - m_prevPos[2];
        const float jumpDist = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (jumpDist > 1.5F) {
            // Teleport / load cell jump: decay smoothly rather than injecting a velocity spike.
            m_prevPos = worldPos;
            m_prevYaw = ccwYawRad;
            m_filteredSpeed *= 0.25F;
            m_filteredYawRate = 0.0F;
        } else {
            const float rawSpeed = std::clamp(std::hypot(dx, dy) / dt, 0.0F, 9.0F);
            float dYaw = ccwYawRad - m_prevYaw;
            while (dYaw > kPiF) dYaw -= 2.0F * kPiF;
            while (dYaw < -kPiF) dYaw += 2.0F * kPiF;
            const float rawYawRate = std::clamp(dYaw / dt, -6.0F, 6.0F);

            const float alphaSpeed = std::clamp(dt / (0.095F + dt), 0.0F, 1.0F);
            const float alphaYaw = std::clamp(dt / (0.085F + dt), 0.0F, 1.0F);
            m_filteredSpeed += alphaSpeed * (rawSpeed - m_filteredSpeed);
            m_filteredYawRate += alphaYaw * (rawYawRate - m_filteredYawRate);
            if (m_filteredSpeed < 0.01F) m_filteredSpeed = 0.0F;
            if (std::abs(m_filteredYawRate) < 0.005F) m_filteredYawRate = 0.0F;

            // Advance gait stride phase proportional to planar speed (~1.0 Hz walk -> ~1.55 Hz sprint;
            // vertical bob uses 2x stride phase = 2 footsteps per cycle).
            if (m_filteredSpeed > 0.12F) {
                const float strideHz = std::clamp(0.75F + 0.18F * m_filteredSpeed, 0.75F, 1.65F);
                m_stridePhase += 2.0F * kPiF * strideHz * dt;
                if (m_stridePhase > 2.0F * kPiF) {
                    m_stridePhase = std::fmod(m_stridePhase, 2.0F * kPiF);
                }
            }
            m_prevPos = worldPos;
            m_prevYaw = ccwYawRad;
        }

        return {
            .horizontalSpeedMps = m_filteredSpeed,
            .yawRateRadPerSec = m_filteredYawRate,
            .monotonicSeconds = m_monotonicSec,
            .stridePhaseRad = m_stridePhase,
            .valid = true,
        };
    }

    HoldIdlePoseDelta EvaluateHoldIdle(const ActorKinematicsSnapshot& kin) noexcept
    {
        HoldIdlePoseDelta out{};
        const float t = (kin.valid && std::isfinite(kin.monotonicSeconds)) ? kin.monotonicSeconds : 0.0F;
        const float speed = (kin.valid && std::isfinite(kin.horizontalSpeedMps)) ? std::max(0.0F, kin.horizontalSpeedMps) : 0.0F;
        const float yawRate = (kin.valid && std::isfinite(kin.yawRateRadPerSec)) ? std::clamp(kin.yawRateRadPerSec, -6.0F, 6.0F) : 0.0F;
        const float phase = (kin.valid && std::isfinite(kin.stridePhaseRad)) ? kin.stridePhaseRad : 0.0F;

        // 1. Non-repeating organic breathing drift (three incommensurate harmonics).
        const float b1 = std::sin(t * 1.48F);
        const float b2 = std::sin(t * 0.69F + 1.13F);
        const float b3 = std::sin(t * 2.33F + 2.41F);
        const float breath = 0.62F * b1 + 0.26F * b2 + 0.12F * b3;

        // 2. Occasional micro-regrip weight shift every ~6.5-8.5 seconds (smooth warped cycle, non-repeating).
        const float warpedCycle = t / 7.2F + 0.085F * std::sin(t * 0.29F + 0.70F);
        const float frac = warpedCycle - std::floor(warpedCycle);
        float regripPulse = 0.0F;
        if (frac > 0.41F && frac < 0.57F) {
            const float p = (frac - 0.41F) / 0.16F;
            const float s = std::sin(kPiF * p);
            regripPulse = s * s;
        }

        // 3. Locomotion-coupled vertical bob & fore-aft carry inertia.
        const float speedW = SmoothF((speed - 0.15F) / 3.2F);
        const float locoBobZ = -0.0180F * speedW * std::sin(2.0F * phase);
        const float locoSwayY = 0.0110F * speedW * std::cos(phase);
        const float locoPitchDeg = -3.50F * speedW * std::cos(2.0F * phase);

        // 4. Turn-rate rotational & lateral inertia lag (opposes turn direction, clamped to prevent clipping).
        const float turnYawLagDeg = std::clamp(-yawRate * 2.50F, -7.5F, 7.5F);
        const float turnBankRollDeg = std::clamp(yawRate * 1.50F, -4.5F, 4.5F);
        const float turnLatShiftX = std::clamp(yawRate * 0.0045F, -0.014F, 0.014F);

        // 5. R_Clavicle shoulder droop + breath rise + regrip heft.
        constexpr float kBaseDroopDeg = 2.15F;
        out.clavicleDroopDeg = std::clamp(kBaseDroopDeg - 0.85F * breath - 1.40F * regripPulse, -1.5F, 4.8F);

        // Compose & hard-clamp wrist actor-space shift (m) and rotation (deg).
        const float shiftX = turnLatShiftX + 0.0025F * b2;
        const float shiftY = locoSwayY + 0.0024F * b3 - 0.0045F * regripPulse;
        const float shiftZ = 0.0075F * breath + 0.0150F * regripPulse + locoBobZ;

        out.wristShiftActor = {
            std::clamp(shiftX, -0.020F, 0.020F),
            std::clamp(shiftY, -0.018F, 0.018F),
            std::clamp(shiftZ, -0.026F, 0.026F),
        };
        out.wristPitchDeg = std::clamp(1.80F * b1 + locoPitchDeg + 3.40F * regripPulse, -9.0F, 9.0F);
        out.wristRollDeg = std::clamp(1.40F * b2 + turnBankRollDeg + 4.20F * regripPulse, -9.0F, 9.0F);
        out.wristYawDeg = std::clamp(turnYawLagDeg + 0.70F * b3, -9.0F, 9.0F);
        return out;
    }

    bool ApplyLocalAxisRotation(float* localMat16, const std::array<float, 3>& localAxis, float angleDeg) noexcept
    {
        if (!localMat16 || !std::isfinite(angleDeg) || std::abs(angleDeg) < 1e-5F) return false;
        const auto dR = AxisAngleMat3({ localAxis[0], localAxis[1], localAxis[2] }, double(angleDeg) * kDegToRad);
        return RightMultiplyRotation(localMat16, dR);
    }

    void ApplyHeadNeckAdditive(float* neckLocal16, float* headLocal16, const HeadNeckAdditiveDeg& delta) noexcept
    {
        // Yaw right (-actorZ) then pitch down (-actorX) for natural anatomical head turn.
        if (neckLocal16) {
            if (std::isfinite(delta.neckYawRightDeg) && std::abs(delta.neckYawRightDeg) >= 1e-4F) {
                (void)ApplyLocalAxisRotation(neckLocal16,
                    { -kNeckActorUp[0], -kNeckActorUp[1], -kNeckActorUp[2] }, delta.neckYawRightDeg);
            }
            if (std::isfinite(delta.neckPitchDownDeg) && std::abs(delta.neckPitchDownDeg) >= 1e-4F) {
                (void)ApplyLocalAxisRotation(neckLocal16,
                    { -kNeckActorRight[0], -kNeckActorRight[1], -kNeckActorRight[2] }, delta.neckPitchDownDeg);
            }
        }
        if (headLocal16) {
            if (std::isfinite(delta.headYawRightDeg) && std::abs(delta.headYawRightDeg) >= 1e-4F) {
                (void)ApplyLocalAxisRotation(headLocal16,
                    { -kHeadActorUp[0], -kHeadActorUp[1], -kHeadActorUp[2] }, delta.headYawRightDeg);
            }
            if (std::isfinite(delta.headPitchDownDeg) && std::abs(delta.headPitchDownDeg) >= 1e-4F) {
                (void)ApplyLocalAxisRotation(headLocal16,
                    { -kHeadActorRight[0], -kHeadActorRight[1], -kHeadActorRight[2] }, delta.headPitchDownDeg);
            }
        }
    }

    bool ApplyRightClavicleDroop(float* rClavicleLocal16, float clavicleDroopDeg) noexcept
    {
        if (!rClavicleLocal16 || !std::isfinite(clavicleDroopDeg) || std::abs(clavicleDroopDeg) < 1e-4F) {
            return false;
        }
        // Positive rotation around actor +Y (forward) moves right shoulder (+X) down (-Z).
        return ApplyLocalAxisRotation(rClavicleLocal16, kRClavActorFwd, clavicleDroopDeg);
    }

    bool ApplyWristActorRotation(const float* rClavicleLocal16,
                                 const float* rBicepsLocal16,
                                 const float* rForearmLocal16,
                                 float* rWristLocal16,
                                 float pitchDeg,
                                 float rollDeg,
                                 float yawDeg) noexcept
    {
        if (!rWristLocal16 || !std::isfinite(pitchDeg) || !std::isfinite(rollDeg) || !std::isfinite(yawDeg)) {
            return false;
        }
        if (std::abs(pitchDeg) < 1e-4F && std::abs(rollDeg) < 1e-4F && std::abs(yawDeg) < 1e-4F) {
            return false;
        }
        Rigid3D rBiceps{}, rForearm{}, rWrist{};
        if (!ReadRigid(rBicepsLocal16, rBiceps) || !ReadRigid(rForearmLocal16, rForearm) || !ReadRigid(rWristLocal16, rWrist)) {
            return false;
        }
        std::array<double, 9> clavR = kRClavInChestBind;
        Rigid3D rClav{};
        if (ReadRigid(rClavicleLocal16, rClav)) {
            clavR = rClav.r;
        }

        // Compute R_wrist_to_actor = kChestToActor * R_clav * R_biceps * R_forearm * R_wrist.
        const auto wristInChestR = MulMat3(MulMat3(MulMat3(clavR, rBiceps.r), rForearm.r), rWrist.r);
        const auto wristToActorR = MulMat3(kChestToActor, wristInChestR);

        // Compose small actor-space delta rotation: Rz(yaw) * Ry(roll) * Rx(pitch),
        // then conjugate into R_Wrist's live local space: R_local = R_w2a^T * R_actor * R_w2a.
        const auto rx = AxisAngleMat3({ 1.0, 0.0, 0.0 }, double(pitchDeg) * kDegToRad);
        const auto ry = AxisAngleMat3({ 0.0, 1.0, 0.0 }, double(rollDeg) * kDegToRad);
        const auto rz = AxisAngleMat3({ 0.0, 0.0, 1.0 }, double(yawDeg) * kDegToRad);
        const auto rActor = MulMat3(MulMat3(rz, ry), rx);

        const std::array<double, 9> w2aT{
            wristToActorR[0], wristToActorR[3], wristToActorR[6],
            wristToActorR[1], wristToActorR[4], wristToActorR[7],
            wristToActorR[2], wristToActorR[5], wristToActorR[8],
        };
        const auto deltaLocal = MulMat3(MulMat3(w2aT, rActor), wristToActorR);
        return RightMultiplyRotation(rWristLocal16, deltaLocal);
    }
} // namespace SuitProtocol::Juice
