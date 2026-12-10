#include "Core/ProceduralPoseJuice.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace SuitProtocol::Juice
{
    namespace
    {
        constexpr double kDegToRad = std::numbers::pi / 180.0;

        // Verified Starfield human_skeleton.rig bind-pose axes:
        // R_world^T * actor_axis -> bone-local unit vector for right-multiplied additive rotations.
        constexpr std::array<float, 3> kNeckActorRight{ 0.0000F, 0.0003F, -1.0000F };
        constexpr std::array<float, 3> kNeckActorUp{ 0.9601F, -0.2795F, -0.0001F };

        constexpr std::array<float, 3> kHeadActorRight{ -0.0001F, 0.0000F, -1.0000F };
        constexpr std::array<float, 3> kHeadActorUp{ 0.9999F, -0.0137F, -0.0001F };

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
} // namespace SuitProtocol::Juice
