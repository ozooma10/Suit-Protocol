#include "Core/PacingPolicy.h"

#include <algorithm>
#include <cmath>

namespace SuitProtocol
{
    namespace
    {
        std::uint64_t SplitMix64(std::uint64_t x) noexcept
        {
            x += 0x9E3779B97F4A7C15ULL;
            x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
            x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
            return x ^ (x >> 31);
        }

        float SmoothStep01(float x) noexcept
        {
            const float u = std::clamp(x, 0.0F, 1.0F);
            return u * u * (3.0F - 2.0F * u);
        }

        struct Quat
        {
            double w{ 1.0 }, x{}, y{}, z{};

            Quat operator*(const Quat& b) const noexcept
            {
                return {
                    w * b.w - x * b.x - y * b.y - z * b.z,
                    w * b.x + x * b.w + y * b.z - z * b.y,
                    w * b.y - x * b.z + y * b.w + z * b.x,
                    w * b.z + x * b.y - y * b.x + z * b.w
                };
            }
        };

        Quat Normalize(const Quat& q) noexcept
        {
            const double lenSq = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
            if (!std::isfinite(lenSq) || lenSq < 1e-18) return {};
            const double inv = 1.0 / std::sqrt(lenSq);
            return { q.w * inv, q.x * inv, q.y * inv, q.z * inv };
        }

        bool ReadColumnMajorRotation(const float* m, Quat& out) noexcept
        {
            if (!m) return false;
            const double c0 = double(m[0]) * m[0] + double(m[1]) * m[1] + double(m[2]) * m[2];
            if (!std::isfinite(c0) || c0 < 0.5) return false;
            for (int idx : { 0, 1, 2, 4, 5, 6, 8, 9, 10 }) {
                if (!std::isfinite(m[idx])) return false;
            }
            const double tr = double(m[0]) + m[5] + m[10];
            if (tr > 0.0) {
                const double s = 2.0 * std::sqrt(tr + 1.0);
                out = Normalize({ 0.25 * s, (double(m[6]) - m[9]) / s, (double(m[8]) - m[2]) / s, (double(m[1]) - m[4]) / s });
            } else if (m[0] > m[5] && m[0] > m[10]) {
                const double s = 2.0 * std::sqrt(std::max(1e-12, 1.0 + double(m[0]) - m[5] - m[10]));
                out = Normalize({ (double(m[6]) - m[9]) / s, 0.25 * s, (double(m[4]) + m[1]) / s, (double(m[8]) + m[2]) / s });
            } else if (m[5] > m[10]) {
                const double s = 2.0 * std::sqrt(std::max(1e-12, 1.0 + double(m[5]) - m[0] - m[10]));
                out = Normalize({ (double(m[8]) - m[2]) / s, (double(m[4]) + m[1]) / s, 0.25 * s, (double(m[9]) + m[6]) / s });
            } else {
                const double s = 2.0 * std::sqrt(std::max(1e-12, 1.0 + double(m[10]) - m[0] - m[5]));
                out = Normalize({ (double(m[1]) - m[4]) / s, (double(m[8]) + m[2]) / s, (double(m[9]) + m[6]) / s, 0.25 * s });
            }
            return true;
        }

        void WriteColumnMajorRotation(float* m, const Quat& q) noexcept
        {
            const auto [w, x, y, z] = q;
            m[0] = static_cast<float>(1.0 - 2.0 * (y * y + z * z));
            m[1] = static_cast<float>(2.0 * (x * y + w * z));
            m[2] = static_cast<float>(2.0 * (x * z - w * y));
            m[4] = static_cast<float>(2.0 * (x * y - w * z));
            m[5] = static_cast<float>(1.0 - 2.0 * (x * x + z * z));
            m[6] = static_cast<float>(2.0 * (y * z + w * x));
            m[8] = static_cast<float>(2.0 * (x * z + w * y));
            m[9] = static_cast<float>(2.0 * (y * z - w * x));
            m[10] = static_cast<float>(1.0 - 2.0 * (x * x + y * y));
        }

        Quat MakeBoneGlanceDelta(float yawRightRad, float pitchUpRad, float share) noexcept
        {
            // Verified against Starfield human_skeleton.rig for C_Neck and C_Head:
            //   local +X points UP (+Z_world), local +Y points FORWARD (+Y_world), local +Z points LEFT (-X_world).
            // Therefore:
            //   - rotation around local +X by (-yawRightRad) turns gaze RIGHT (+X_world)
            //   - rotation around local +Z by (-pitchUpRad) tilts gaze UP (+Z_world)
            const double halfYaw = -0.5 * static_cast<double>(yawRightRad) * static_cast<double>(share);
            const double halfPitch = -0.5 * static_cast<double>(pitchUpRad) * static_cast<double>(share);
            const Quat qYaw{ std::cos(halfYaw), std::sin(halfYaw), 0.0, 0.0 };
            const Quat qPitch{ std::cos(halfPitch), 0.0, 0.0, std::sin(halfPitch) };
            return Normalize(qYaw * qPitch);
        }

        bool ApplyDeltaToSlot(float* slot, const std::array<float, 4>& deltaQ) noexcept
        {
            Quat base{};
            if (!ReadColumnMajorRotation(slot, base)) return false;
            const Quat delta{ deltaQ[0], deltaQ[1], deltaQ[2], deltaQ[3] };
            WriteColumnMajorRotation(slot, Normalize(base * delta));
            return true;
        }
    }

    float BaseTransitionTempo(TransitionUrgency urgency) noexcept
    {
        switch (urgency) {
        case TransitionUrgency::Manual: return kManualTempo;
        case TransitionUrgency::CalmArrival: return kCalmArrivalTempo;
        case TransitionUrgency::PostCombatCalm: return kPostCombatCalmTempo;
        case TransitionUrgency::ExposureUrgent: return kExposureUrgentTempo;
        }
        return kManualTempo;
    }

    double DeterministicUnitDouble(std::uint64_t seedA, std::uint64_t seedB) noexcept
    {
        const std::uint64_t mixed = SplitMix64(seedA ^ SplitMix64(seedB + 0xA0761D6478BD642FULL));
        // Top 53 bits -> uniform double in [0.0, 1.0].
        return static_cast<double>(mixed >> 11) * (1.0 / static_cast<double>((1ULL << 53) - 1ULL));
    }

    float CompanionSpeedJitter(std::uint32_t actorFormID, std::uint32_t transitionSequence) noexcept
    {
        const double u = DeterministicUnitDouble(
            static_cast<std::uint64_t>(actorFormID) * 0xD6E8FEB86659FD93ULL + 0x517CC1B727220A95ULL,
            static_cast<std::uint64_t>(transitionSequence));
        const float signedUnit = static_cast<float>(2.0 * u - 1.0); // [-1, +1]
        return std::clamp(1.0F + kCompanionTempoJitterHalfSpan * signedUnit,
                          1.0F - kCompanionTempoJitterHalfSpan,
                          1.0F + kCompanionTempoJitterHalfSpan);
    }

    float ComputeTransitionTempo(const TempoInput& input) noexcept
    {
        const float base = BaseTransitionTempo(input.urgency);
        const float jitter = input.isCompanion ? CompanionSpeedJitter(input.actorFormID, input.transitionSequence) : 1.0F;
        const float speed = base * jitter;
        if (!std::isfinite(speed)) return kManualTempo;
        return std::clamp(speed, kMinTransitionSpeed, kMaxTransitionSpeed);
    }

    TransitionUrgency ClassifyAutoUrgency(TargetState target,
                                          bool breathable,
                                          bool airlockSealing,
                                          bool mirroredManual,
                                          bool recentlyExitedCombat) noexcept
    {
        if (IsSealed(target)) {
            if (!breathable || airlockSealing) return TransitionUrgency::ExposureUrgent;
            return TransitionUrgency::Manual;
        }
        if (mirroredManual) return TransitionUrgency::Manual;
        if (recentlyExitedCombat) return TransitionUrgency::PostCombatCalm;
        return TransitionUrgency::CalmArrival;
    }

    double CompanionStaggerDelaySeconds(std::size_t rank, std::uint32_t actorID, std::uint64_t eventSeq) noexcept
    {
        double minSec{};
        double maxSec{};
        if (rank == 0) {
            minSec = 0.85;
            maxSec = 1.55;
        } else if (rank == 1) {
            minSec = 1.65;
            maxSec = 2.35;
        } else if (rank == 2) {
            minSec = 2.40;
            maxSec = 2.85;
        } else if (rank == 3) {
            minSec = 2.60;
            maxSec = 3.05;
        } else {
            minSec = 2.75;
            maxSec = 3.20;
        }
        const double u = DeterministicUnitDouble(
            (static_cast<std::uint64_t>(actorID) << 16) ^ static_cast<std::uint64_t>(rank),
            eventSeq + 0x243F6A8885A308D3ULL);
        return minSec + (maxSec - minSec) * u;
    }

    double ManualFollowDelaySeconds(std::size_t rank, std::uint32_t actorID, std::uint64_t eventSeq) noexcept
    {
        double minSec{};
        double maxSec{};
        if (rank == 0) {
            minSec = 0.35;
            maxSec = 0.90;
        } else if (rank == 1) {
            minSec = 0.95;
            maxSec = 1.50;
        } else {
            minSec = 1.55;
            maxSec = 2.20;
        }
        const double u = DeterministicUnitDouble(
            (static_cast<std::uint64_t>(actorID) << 16) ^ static_cast<std::uint64_t>(rank),
            eventSeq + 0x13198A2E03707344ULL);
        return minSec + (maxSec - minSec) * u;
    }

    void SmartCarryDwell::Begin() noexcept
    {
        m_elapsed = 0.0;
        m_active = true;
        m_extended = false;
        m_stowRequested = false;
    }

    void SmartCarryDwell::Reset() noexcept
    {
        m_elapsed = 0.0;
        m_active = false;
        m_extended = false;
        m_stowRequested = false;
    }

    double SmartCarryDwell::TargetSeconds(const CarryDwellContext& context) const noexcept
    {
        if (!context.breathable || context.scannerOpen) {
            return m_config.promptStowScannerSeconds;
        }
        const float speed = std::isfinite(context.moveSpeedMps) ? std::max(0.0F, context.moveSpeedMps) : 0.0F;
        if (speed > m_config.walkMaxSpeedMps) {
            return m_config.promptStowRunningSeconds;
        }
        if (context.approachingNpc) {
            return m_config.extendedNpcApproachSeconds;
        }
        if (speed >= m_config.walkMinSpeedMps) {
            return m_config.extendedWalkSeconds;
        }
        return m_config.promptStowIdleSeconds;
    }

    CarryDwellAction SmartCarryDwell::Update(double dtSeconds, const CarryDwellContext& context) noexcept
    {
        if (!m_active || !context.active || m_stowRequested) {
            return CarryDwellAction::None;
        }
        if (std::isfinite(dtSeconds) && dtSeconds > 0.0) {
            m_elapsed += std::min(dtSeconds, 0.25);
        }
        const double target = TargetSeconds(context);
        if (m_elapsed + 1e-9 >= target) {
            m_stowRequested = true;
            return CarryDwellAction::StowNow;
        }
        if (target > m_config.extendThresholdSeconds && !m_extended) {
            m_extended = true;
            return CarryDwellAction::Extend;
        }
        return CarryDwellAction::Hold;
    }

    bool IsNpcAheadInApproachCone(const std::array<float, 3>& actorPos,
                                  float actorHeadingRad,
                                  const std::array<float, 3>& npcPos,
                                  float maxDistanceM,
                                  float maxVerticalDiffM,
                                  float minForwardCos) noexcept
    {
        if (!std::isfinite(actorHeadingRad) || maxDistanceM <= 0.0F) return false;
        for (int i = 0; i < 3; ++i) {
            if (!std::isfinite(actorPos[i]) || !std::isfinite(npcPos[i])) return false;
        }
        const float dx = npcPos[0] - actorPos[0];
        const float dy = npcPos[1] - actorPos[1];
        const float dz = npcPos[2] - actorPos[2];
        if (std::abs(dz) > maxVerticalDiffM) return false;
        const float horizSq = dx * dx + dy * dy;
        if (horizSq < 0.04F || horizSq > maxDistanceM * maxDistanceM) return false;
        const float horiz = std::sqrt(horizSq);
        const float fwdX = -std::sin(actorHeadingRad);
        const float fwdY = std::cos(actorHeadingRad);
        const float fwdDot = dx * fwdX + dy * fwdY;
        return fwdDot > 0.0F && (fwdDot / horiz) >= minForwardCos;
    }

    SocialGlance ComputeSocialGlance(const std::array<float, 3>& actorPos,
                                     float actorHeadingRad,
                                     const std::array<float, 3>& targetPos,
                                     float durationSec) noexcept
    {
        SocialGlance out{};
        if (!std::isfinite(actorHeadingRad) || !std::isfinite(durationSec) || durationSec <= 0.0F) return out;
        for (int i = 0; i < 3; ++i) {
            if (!std::isfinite(actorPos[i]) || !std::isfinite(targetPos[i])) return out;
        }
        const float dx = targetPos[0] - actorPos[0];
        const float dy = targetPos[1] - actorPos[1];
        const float dz = targetPos[2] - actorPos[2];
        const float horiz = std::hypot(dx, dy);
        if (!std::isfinite(horiz) || horiz < 0.15F || horiz > 20.0F) return out;

        // Starfield data.angle.z convention: forward = (-sin h, cos h), right = (cos h, sin h).
        const float sinH = std::sin(actorHeadingRad);
        const float cosH = std::cos(actorHeadingRad);
        const float fwdDot = dx * (-sinH) + dy * cosH;
        const float rightDot = dx * cosH + dy * sinH;

        const float rawYawRight = std::atan2(rightDot, fwdDot);
        const float absYaw = std::abs(rawYawRight);
        // Full clamped side glance up to 120 deg; taper smoothly to 0 behind the head (120..170 deg)
        // to prevent a left/right discontinuity if the player stands directly behind the companion.
        constexpr float kTaperStart = 120.0F * (std::numbers::pi_v<float> / 180.0F);
        constexpr float kTaperEnd = 170.0F * (std::numbers::pi_v<float> / 180.0F);
        const float rearAttenuation = absYaw <= kTaperStart
            ? 1.0F
            : (1.0F - SmoothStep01((absYaw - kTaperStart) / (kTaperEnd - kTaperStart)));

        const float clampedYaw = std::clamp(rawYawRight, -kSocialGlanceMaxYawRad, kSocialGlanceMaxYawRad) * rearAttenuation;
        const float rawPitchUp = std::atan2(dz, horiz);
        const float clampedPitch = std::clamp(rawPitchUp, -kSocialGlanceMaxPitchRad, kSocialGlanceMaxPitchRad) * rearAttenuation;

        out.yawRightRad = clampedYaw;
        out.pitchUpRad = clampedPitch;
        out.durationSec = durationSec;
        out.active = true;
        return out;
    }

    float EvaluateSocialGlanceWeight(float seconds, float durationSec) noexcept
    {
        if (!std::isfinite(seconds) || !std::isfinite(durationSec) || durationSec <= 0.0F) return 0.0F;
        if (seconds <= 0.0F || seconds >= durationSec) return 0.0F;
        const float u = seconds / durationSec;
        // Quick natural turn-in (0..30%), crisp social-cue hold (30..50%), smooth return forward (50..100%).
        if (u < 0.30F) return SmoothStep01(u / 0.30F);
        if (u <= 0.50F) return 1.0F;
        return 1.0F - SmoothStep01((u - 0.50F) / 0.50F);
    }

    bool EvaluateSocialGlanceQuaternions(float seconds,
                                         const SocialGlance& glance,
                                         std::array<float, 4>& neckDeltaQ,
                                         std::array<float, 4>& headDeltaQ) noexcept
    {
        neckDeltaQ = { 1.0F, 0.0F, 0.0F, 0.0F };
        headDeltaQ = { 1.0F, 0.0F, 0.0F, 0.0F };
        if (!glance.active) return false;
        const float w = EvaluateSocialGlanceWeight(seconds, glance.durationSec);
        if (w <= 1e-5F) return false;

        const float yaw = std::clamp(glance.yawRightRad, -kSocialGlanceMaxYawRad, kSocialGlanceMaxYawRad) * w;
        const float pitch = std::clamp(glance.pitchUpRad, -kSocialGlanceMaxPitchRad, kSocialGlanceMaxPitchRad) * w;
        if (!std::isfinite(yaw) || !std::isfinite(pitch)) return false;

        const Quat qNeck = MakeBoneGlanceDelta(yaw, pitch, kSocialGlanceNeckShare);
        const Quat qHead = MakeBoneGlanceDelta(yaw, pitch, kSocialGlanceHeadShare);
        neckDeltaQ = { static_cast<float>(qNeck.w), static_cast<float>(qNeck.x), static_cast<float>(qNeck.y), static_cast<float>(qNeck.z) };
        headDeltaQ = { static_cast<float>(qHead.w), static_cast<float>(qHead.x), static_cast<float>(qHead.y), static_cast<float>(qHead.z) };
        return true;
    }

    bool ApplySocialGlance(float* neckSlot, float* headSlot, float seconds, const SocialGlance& glance) noexcept
    {
        std::array<float, 4> neckQ{};
        std::array<float, 4> headQ{};
        if (!EvaluateSocialGlanceQuaternions(seconds, glance, neckQ, headQ)) return false;
        bool applied = false;
        if (neckSlot) applied |= ApplyDeltaToSlot(neckSlot, neckQ);
        if (headSlot) applied |= ApplyDeltaToSlot(headSlot, headQ);
        return applied;
    }
}
