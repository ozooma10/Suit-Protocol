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
        constexpr float kDegToRadF = kPiF / 180.0F;
        constexpr float kRadToDegF = 180.0F / kPiF;

        // Constellation reference bounding half-extents (metres, from HelmetBoundsGrip.cpp).
        constexpr double kRefHalfWidthX = 0.1220;
        constexpr double kRefHalfDepthY = 0.1567;
        constexpr double kRefHalfHeightZ = 0.1413; // (0.2846 - 0.0020) * 0.5
        constexpr double kRefVolumeFactor = kRefHalfWidthX * kRefHalfDepthY * kRefHalfHeightZ;

        // Verified Starfield human_skeleton.rig bind-pose axes:
        // R_world^T * actor_axis -> bone-local unit vector for right-multiplied additive rotations.
        constexpr std::array<float, 3> kSpine1ActorRight{ 0.0000F, 0.0000F, -1.0000F };
        constexpr std::array<float, 3> kSpine1ActorFwd{ -0.0447F, 0.9990F, 0.0000F };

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

        // Exact baked Constellation C_Head^-1 * R_AnimObject1 rigid transform (matches RuntimeHelmetFit.cpp).
        // Row-major 3x3 rotation + translation in C_Head metres.
        struct Rigid3D
        {
            std::array<double, 9> r{ 1, 0, 0, 0, 1, 0, 0, 0, 1 };
            std::array<double, 3> t{};
        };

        constexpr Rigid3D kConstellationHeadFromCarrier{
            .r = {
                -6.439019316301832e-05, -0.40250033619469944,   0.915419835494652,
                -2.0934794929842424e-05, 0.9154198377343327,    0.40250033570691923,
                -0.9999999977078184,     6.752947833661924e-06, -6.737032217453477e-05
            },
            .t = { -0.0874734312872034, -0.038461296063351726, 6.516261832399028e-06 }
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

        std::array<double, 3> MulMat3Vec(const std::array<double, 9>& r, const std::array<double, 3>& v) noexcept
        {
            return {
                r[0] * v[0] + r[1] * v[1] + r[2] * v[2],
                r[3] * v[0] + r[4] * v[1] + r[5] * v[2],
                r[6] * v[0] + r[7] * v[1] + r[8] * v[2],
            };
        }

        std::array<double, 3> MulMat3TVec(const std::array<double, 9>& r, const std::array<double, 3>& v) noexcept
        {
            return {
                r[0] * v[0] + r[3] * v[1] + r[6] * v[2],
                r[1] * v[0] + r[4] * v[1] + r[7] * v[2],
                r[2] * v[0] + r[5] * v[1] + r[8] * v[2],
            };
        }

        Rigid3D ComposeRigid(const Rigid3D& a, const Rigid3D& b) noexcept
        {
            const auto rt = MulMat3Vec(a.r, b.t);
            return {
                .r = MulMat3(a.r, b.r),
                .t = { a.t[0] + rt[0], a.t[1] + rt[1], a.t[2] + rt[2] },
            };
        }

        Rigid3D InverseRigid(const Rigid3D& a) noexcept
        {
            const std::array<double, 9> rt{
                a.r[0], a.r[3], a.r[6],
                a.r[1], a.r[4], a.r[7],
                a.r[2], a.r[5], a.r[8],
            };
            const auto nt = MulMat3Vec(rt, { -a.t[0], -a.t[1], -a.t[2] });
            return { .r = rt, .t = nt };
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

        QuatD Mat3ToQuat(const std::array<double, 9>& r) noexcept
        {
            const double tr = r[0] + r[4] + r[8];
            QuatD q{};
            if (tr > 0.0) {
                const double s = 2.0 * std::sqrt(tr + 1.0);
                q = { 0.25 * s, (r[7] - r[5]) / s, (r[2] - r[6]) / s, (r[3] - r[1]) / s };
            } else if (r[0] > r[4] && r[0] > r[8]) {
                const double s = 2.0 * std::sqrt(std::max(1e-12, 1.0 + r[0] - r[4] - r[8]));
                q = { (r[7] - r[5]) / s, 0.25 * s, (r[1] + r[3]) / s, (r[2] + r[6]) / s };
            } else if (r[4] > r[8]) {
                const double s = 2.0 * std::sqrt(std::max(1e-12, 1.0 + r[4] - r[0] - r[8]));
                q = { (r[2] - r[6]) / s, (r[1] + r[3]) / s, 0.25 * s, (r[5] + r[7]) / s };
            } else {
                const double s = 2.0 * std::sqrt(std::max(1e-12, 1.0 + r[8] - r[0] - r[4]));
                q = { (r[3] - r[1]) / s, (r[2] + r[6]) / s, (r[5] + r[7]) / s, 0.25 * s };
            }
            q = NormalizeQuat(q);
            if (q.w < 0.0) {
                q = { -q.w, -q.x, -q.y, -q.z };
            }
            return q;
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

    HelmetMassProfile ComputeHelmetMassProfile(float armorWeightKg, const Grip::HelmetProfile* profile) noexcept
    {
        HelmetMassProfile out{};
        const bool validWeight = std::isfinite(armorWeightKg) && armorWeightKg > 0.05F && armorWeightKg <= 30.0F;
        if (validWeight) {
            out.weightKg = armorWeightKg;
            out.fromWeight = true;
        } else if (profile &&
                   std::isfinite(profile->halfWidthX) && std::isfinite(profile->halfDepthY) && std::isfinite(profile->halfHeightZ) &&
                   profile->halfWidthX >= 0.04 && profile->halfWidthX <= 0.45 &&
                   profile->halfDepthY >= 0.04 && profile->halfDepthY <= 0.45 &&
                   profile->halfHeightZ >= 0.04 && profile->halfHeightZ <= 0.45) {
            double hx = profile->halfWidthX;
            double hy = profile->halfDepthY;
            double hz = profile->halfHeightZ;
            if (profile->hasWideBrim) {
                // Wide hat brims inflate AABB volume without adding heavy armored shell mass.
                hx = std::min(hx, 0.105);
                hy = std::min(hy, 0.125);
                hz = std::min(hz, 0.095);
            }
            const double volRatio = (hx * hy * hz) / kRefVolumeFactor;
            out.weightKg = std::clamp(static_cast<float>(2.6 * volRatio), 1.4F, 7.0F);
            out.fromWeight = false;
        } else {
            out.weightKg = 2.6F;
            out.fromWeight = false;
        }

        // Piecewise mapping calibrated to Starfield.esm standalone helmets:
        // <= 1.8 kg -> 0.0 (Recon/Sniper/Groundcrew), 2.6 kg -> 0.5 (Explorer/Standard), >= 6.0 kg -> 1.0 (Bounty Hunter).
        float m = 0.5F;
        if (out.weightKg <= 1.8F) {
            m = 0.0F;
        } else if (out.weightKg <= 2.6F) {
            m = 0.5F * (out.weightKg - 1.8F) / 0.8F;
        } else if (out.weightKg < 6.0F) {
            m = 0.5F + 0.5F * (out.weightKg - 2.6F) / 3.4F;
        } else {
            m = 1.0F;
        }
        out.massFactor = std::clamp(m, 0.0F, 1.0F);

        // Tempo: 1.10x (light snappy) -> 1.00x (standard 2.6 kg exact sync) -> 0.84x (heavy deliberate heave).
        out.tempoMultiplier = out.massFactor <= 0.5F
            ? (1.10F - 0.20F * out.massFactor)
            : (1.00F - 0.32F * (out.massFactor - 0.5F));
        out.tempoMultiplier = std::clamp(out.tempoMultiplier, 0.84F, 1.10F);
        out.wristDroopGain = 0.15F + 0.85F * out.massFactor;
        out.counterBalanceGain = 0.20F + 0.80F * out.massFactor;
        return out;
    }

    float ComposeMassScaledSpeed(float baseSpeed, float tempoMultiplier) noexcept
    {
        if (!std::isfinite(baseSpeed) || baseSpeed <= 0.0F) return 0.0F;
        const float safeTempo = std::isfinite(tempoMultiplier) ? std::clamp(tempoMultiplier, 0.80F, 1.18F) : 1.0F;
        return std::clamp(baseSpeed * safeTempo, 0.78F, 1.45F);
    }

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

    HeadNeckAdditiveDeg operator+(const HeadNeckAdditiveDeg& a, const HeadNeckAdditiveDeg& b) noexcept
    {
        return {
            .neckPitchDownDeg = a.neckPitchDownDeg + b.neckPitchDownDeg,
            .neckYawRightDeg = a.neckYawRightDeg + b.neckYawRightDeg,
            .headPitchDownDeg = a.headPitchDownDeg + b.headPitchDownDeg,
            .headYawRightDeg = a.headYawRightDeg + b.headYawRightDeg,
        };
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

    HeadNeckAdditiveDeg EvaluatePostSealComfortNod(float frame, float seatSettledFrame, float massFactor) noexcept
    {
        if (!std::isfinite(frame) || !std::isfinite(seatSettledFrame)) return {};
        // ~140 ms (4.2 frames) crisp chin-tuck micro-dip + ~220 ms (6.6 frames) smooth settle back to zero.
        constexpr float kRiseFrames = 4.2F;
        constexpr float kFallFrames = 6.6F;
        const float rel = frame - seatSettledFrame;
        if (rel <= 0.0F || rel >= kRiseFrames + kFallFrames) return {};

        const float w = rel <= kRiseFrames
            ? SmoothF(rel / kRiseFrames)
            : (1.0F - SmoothF((rel - kRiseFrames) / kFallFrames));
        if (w <= 1e-6F) return {};

        const float m = std::isfinite(massFactor) ? std::clamp(massFactor, 0.0F, 1.0F) : 0.5F;
        const float peakPitchDeg = 2.8F + 1.4F * m; // 2.8 deg light -> 3.5 deg std -> 4.2 deg heavy
        return {
            .neckPitchDownDeg = peakPitchDeg * 0.42F * w,
            .neckYawRightDeg = 0.0F,
            .headPitchDownDeg = peakPitchDeg * 0.58F * w,
            .headYawRightDeg = 0.0F,
        };
    }

    float ComputeBulkyChinTuckMaxDeg(const Grip::HelmetProfile* profile) noexcept
    {
        if (!profile) return 0.0F;
        if (!std::isfinite(profile->halfWidthX) || !std::isfinite(profile->halfDepthY) || !std::isfinite(profile->halfHeightZ)) {
            return 0.0F;
        }
        const double extraDepth = std::max(0.0, profile->halfDepthY - kRefHalfDepthY);
        const double extraHeight = std::max(0.0, profile->halfHeightZ - kRefHalfHeightZ);
        const double extraWidth = profile->hasWideBrim ? 0.0 : std::max(0.0, profile->halfWidthX - kRefHalfWidthX);

        const double excessMm = (extraDepth * 1.15 + extraHeight * 0.90 + extraWidth * 0.50) * 1000.0;
        constexpr double kDeadzoneMm = 4.0;
        constexpr double kFullBulkMm = 38.0;
        double bulk = excessMm > kDeadzoneMm
            ? std::clamp((excessMm - kDeadzoneMm) / (kFullBulkMm - kDeadzoneMm), 0.0, 1.0)
            : 0.0;
        if (profile->hasWideBrim) {
            // Subtle chin duck helps clear wide front hat brims during pass-over.
            bulk = std::max(bulk, 0.35);
        }
        return std::clamp(static_cast<float>(6.0 * bulk), 0.0F, 6.0F);
    }

    HeadNeckAdditiveDeg EvaluateBulkyChinTuck(float frame, float startFrame, float endFrame, float maxChinTuckDeg) noexcept
    {
        if (!std::isfinite(frame) || !std::isfinite(startFrame) || !std::isfinite(endFrame) ||
            !std::isfinite(maxChinTuckDeg) || maxChinTuckDeg <= 1e-4F) {
            return {};
        }
        const float span = endFrame - startFrame;
        if (span <= 1e-4F || frame <= startFrame || frame >= endFrame) return {};

        const float clampedMax = std::clamp(maxChinTuckDeg, 0.0F, 6.0F);
        // Smooth rise over first 38%, crown plateau across middle 24%, smooth release over last 38%.
        const float u = (frame - startFrame) / span;
        const float w = SmoothF(u / 0.38F) * SmoothF((1.0F - u) / 0.38F);
        if (w <= 1e-6F) return {};

        const float pitch = clampedMax * w;
        return {
            .neckPitchDownDeg = pitch * 0.45F,
            .neckYawRightDeg = 0.0F,
            .headPitchDownDeg = pitch * 0.55F,
            .headYawRightDeg = 0.0F,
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

    HoldIdlePoseDelta EvaluateHoldIdle(const ActorKinematicsSnapshot& kin, const HelmetMassProfile& mass) noexcept
    {
        HoldIdlePoseDelta out{};
        const float m = std::isfinite(mass.massFactor) ? std::clamp(mass.massFactor, 0.0F, 1.0F) : 0.5F;
        const float t = (kin.valid && std::isfinite(kin.monotonicSeconds)) ? kin.monotonicSeconds : 0.0F;
        const float speed = (kin.valid && std::isfinite(kin.horizontalSpeedMps)) ? std::max(0.0F, kin.horizontalSpeedMps) : 0.0F;
        const float yawRate = (kin.valid && std::isfinite(kin.yawRateRadPerSec)) ? std::clamp(kin.yawRateRadPerSec, -6.0F, 6.0F) : 0.0F;
        const float phase = (kin.valid && std::isfinite(kin.stridePhaseRad)) ? kin.stridePhaseRad : 0.0F;

        // 1. Non-repeating organic breathing drift (three incommensurate harmonics).
        const float b1 = std::sin(t * 1.48F);
        const float b2 = std::sin(t * 0.69F + 1.13F);
        const float b3 = std::sin(t * 2.33F + 2.41F);
        const float breath = 0.62F * b1 + 0.26F * b2 + 0.12F * b3;

        // 2. Occasional micro-regrip weight shift every ~7-9 seconds (smooth warped cycle, non-repeating).
        const float warpedCycle = t / 8.0F + 0.085F * std::sin(t * 0.29F + 0.70F);
        const float frac = warpedCycle - std::floor(warpedCycle);
        float regripPulse = 0.0F;
        if (frac > 0.42F && frac < 0.56F) {
            const float p = (frac - 0.42F) / 0.14F;
            const float s = std::sin(kPiF * p);
            regripPulse = s * s;
        }
        const float regripScale = 0.75F + 0.50F * m;

        // 3. Locomotion-coupled vertical bob & gentle fore-aft carry inertia.
        const float speedW = SmoothF((speed - 0.15F) / 3.4F);
        const float locoBobZ = -0.0068F * speedW * std::sin(2.0F * phase);
        const float locoSwayY = 0.0036F * speedW * std::cos(phase);
        const float locoPitchDeg = -1.15F * speedW * std::cos(2.0F * phase);

        // 4. Turn-rate rotational & lateral inertia lag (opposes turn direction, clamped to prevent clipping).
        const float turnYawLagDeg = std::clamp(-yawRate * 1.15F, -3.5F, 3.5F);
        const float turnBankRollDeg = std::clamp(yawRate * 0.65F, -2.0F, 2.0F);
        const float turnLatShiftX = std::clamp(yawRate * 0.0020F, -0.006F, 0.006F);

        // 5. Mass-proportional R_Clavicle shoulder droop + breath rise + regrip heft.
        const float baseDroopDeg = 0.50F + 3.30F * m; // 0.5 deg light -> 2.15 deg std -> 3.8 deg heavy
        out.clavicleDroopDeg = std::clamp(baseDroopDeg - 0.35F * breath - 0.45F * regripPulse * regripScale, -1.5F, 4.8F);

        // Compose & hard-clamp wrist actor-space shift (m) and rotation (deg).
        const float shiftX = turnLatShiftX + 0.0012F * b2;
        const float shiftY = locoSwayY + 0.0010F * b3 - 0.0018F * regripPulse * regripScale;
        const float shiftZ = 0.0028F * breath + 0.0052F * regripScale * regripPulse + locoBobZ;

        out.wristShiftActor = {
            std::clamp(shiftX, -0.008F, 0.008F),
            std::clamp(shiftY, -0.008F, 0.008F),
            std::clamp(shiftZ, -0.012F, 0.012F),
        };
        out.wristPitchDeg = std::clamp(0.45F * b1 + locoPitchDeg + 0.85F * regripScale * regripPulse, -4.5F, 4.5F);
        out.wristRollDeg = std::clamp(0.40F * b2 + turnBankRollDeg + 1.35F * regripScale * regripPulse, -4.5F, 4.5F);
        out.wristYawDeg = std::clamp(turnYawLagDeg + 0.25F * b3, -4.5F, 4.5F);
        return out;
    }

    UpperBodyMassBalanceDelta EvaluateUpperBodyMassBalance(float balanceEnvelope,
                                                           float droopEnvelope,
                                                           float catchDroopEnvelope,
                                                           const HelmetMassProfile& mass,
                                                           bool twoHandedOverhead) noexcept
    {
        const float bEnv = std::isfinite(balanceEnvelope) ? std::clamp(balanceEnvelope, 0.0F, 1.0F) : 0.0F;
        const float dEnv = std::isfinite(droopEnvelope) ? std::clamp(droopEnvelope, 0.0F, 1.0F) : 0.0F;
        const float cEnv = std::isfinite(catchDroopEnvelope) ? std::clamp(catchDroopEnvelope, 0.0F, 1.0F) : 0.0F;
        const float m = std::isfinite(mass.massFactor) ? std::clamp(mass.massFactor, 0.0F, 1.0F) : 0.5F;

        // Spine counter-balance scales cleanly across 1.2-3.4 deg at full weight, scaled by massFactor.
        const float spineScale = 1.20F + 2.20F * m; // 1.2 deg light -> 2.3 deg std -> 3.4 deg heavy
        const float leanLeft = twoHandedOverhead ? (spineScale * 0.35F * bEnv) : (spineScale * 0.85F * bEnv);
        const float leanBack = twoHandedOverhead ? (spineScale * 0.90F * bEnv) : (spineScale * 0.40F * bEnv);

        // Matches helmet_hold.af's base shoulder droop (0.50 + 3.30 * m) for seamless boundary continuity.
        const float clavicleDroop = (0.50F + 3.30F * m) * dEnv;
        // Mass-scaled wrist catch droop: clear gravity dip when taking full helmet weight (0.8 deg light -> 4.5 deg heavy).
        const float catchDroop = (0.80F + 3.70F * m) * cEnv;

        return {
            .spineLeanLeftDeg = leanLeft,
            .spineLeanBackDeg = leanBack,
            .clavicleDroopDeg = clavicleDroop,
            .wristCatchDroopDeg = catchDroop,
        };
    }

    float SmoothWindowEnvelope(float frame,
                               float startFrame,
                               float holdStartFrame,
                               float holdEndFrame,
                               float endFrame) noexcept
    {
        if (!std::isfinite(frame) || frame <= startFrame || frame >= endFrame) return 0.0F;
        if (frame < holdStartFrame) {
            return holdStartFrame > startFrame ? SmoothF((frame - startFrame) / (holdStartFrame - startFrame)) : 1.0F;
        }
        if (frame <= holdEndFrame) return 1.0F;
        return endFrame > holdEndFrame ? (1.0F - SmoothF((frame - holdEndFrame) / (endFrame - holdEndFrame))) : 0.0F;
    }

    HeadHandoffDelta ComputeHeadHandoffDelta(const float* headInChest16, const float* carrierInChest16) noexcept
    {
        HeadHandoffDelta out{};
        Rigid3D head{}, carrier{};
        if (!ReadRigid(headInChest16, head) || !ReadRigid(carrierInChest16, carrier)) return out;

        const Rigid3D targetCarrier = ComposeRigid(head, kConstellationHeadFromCarrier);
        const Rigid3D rawDelta = ComposeRigid(InverseRigid(carrier), targetCarrier);

        const double posLen = std::sqrt(
            rawDelta.t[0] * rawDelta.t[0] +
            rawDelta.t[1] * rawDelta.t[1] +
            rawDelta.t[2] * rawDelta.t[2]);
        if (!std::isfinite(posLen)) return out;
        out.measuredPosMm = static_cast<float>(posLen * 1000.0);

        double posScale = 1.0;
        if (posLen > double(kMaxHeadHandoffPosM)) {
            posScale = double(kMaxHeadHandoffPosM) / posLen;
            out.clamped = true;
        }
        out.translation = {
            static_cast<float>(rawDelta.t[0] * posScale),
            static_cast<float>(rawDelta.t[1] * posScale),
            static_cast<float>(rawDelta.t[2] * posScale),
        };

        QuatD q = Mat3ToQuat(rawDelta.r);
        const double vNorm = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
        const double angleRad = 2.0 * std::atan2(vNorm, std::clamp(q.w, 0.0, 1.0));
        if (!std::isfinite(angleRad)) return out;
        out.measuredRotDeg = static_cast<float>(angleRad * (180.0 / kPi));

        constexpr double kMaxRotRad = double(kMaxHeadHandoffRotDeg) * kDegToRad;
        if (angleRad > kMaxRotRad && vNorm > 1e-12) {
            const double half = 0.5 * kMaxRotRad;
            const double s = std::sin(half) / vNorm;
            q = NormalizeQuat({ std::cos(half), q.x * s, q.y * s, q.z * s });
            out.clamped = true;
        }
        out.rotation = {
            static_cast<float>(q.w),
            static_cast<float>(q.x),
            static_cast<float>(q.y),
            static_cast<float>(q.z),
        };
        out.valid = true;
        return out;
    }

    float EvaluateHeadHandoffEnvelope(float frame, float handoffFrame, bool entering, float windowFrames) noexcept
    {
        if (!std::isfinite(frame) || !std::isfinite(handoffFrame) || !std::isfinite(windowFrames) || windowFrames <= 1e-4F) {
            return 0.0F;
        }
        if (entering) {
            // Equip -> show_head: converge smoothly over the 3 frames entering show_head,
            // hold dead-locked through the 2-frame overlap until osf.prop.destroy, then fade cleanly.
            const float enterStart = handoffFrame - windowFrames;
            const float overlapEnd = handoffFrame + 2.0F;
            const float exitEnd = overlapEnd + windowFrames;
            return SmoothWindowEnvelope(frame, enterStart, handoffFrame, overlapEnd, exitEnd);
        }
        // Remove -> hide_head: hold dead-locked across F62..F63 attach/hide overlap,
        // then smoothly blend out the residual delta over the 3 frames leaving hide_head.
        const float preRampStart = handoffFrame - 1.0F - windowFrames;
        const float holdStart = handoffFrame - 1.0F;
        const float exitEnd = handoffFrame + windowFrames;
        return SmoothWindowEnvelope(frame, preRampStart, holdStart, handoffFrame, exitEnd);
    }

    bool ApplyHeadHandoffDelta(float* carrierLocal16, const HeadHandoffDelta& delta, float weight) noexcept
    {
        if (!delta.valid || !IsFiniteMat16(carrierLocal16) || !std::isfinite(weight) || weight <= 1e-5F) {
            return false;
        }
        const double w = std::clamp(static_cast<double>(weight), 0.0, 1.0);
        if (!std::isfinite(delta.translation[0]) || !std::isfinite(delta.translation[1]) || !std::isfinite(delta.translation[2]) ||
            !std::isfinite(delta.rotation[0]) || !std::isfinite(delta.rotation[1]) ||
            !std::isfinite(delta.rotation[2]) || !std::isfinite(delta.rotation[3])) {
            return false;
        }

        // Slerp identity -> delta.rotation by w.
        QuatD q = NormalizeQuat({ delta.rotation[0], delta.rotation[1], delta.rotation[2], delta.rotation[3] });
        if (q.w < 0.0) q = { -q.w, -q.x, -q.y, -q.z };
        const double vNorm = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
        QuatD weightedQ{};
        if (vNorm > 1e-10) {
            const double halfAngle = std::atan2(vNorm, std::clamp(q.w, 0.0, 1.0)) * w;
            const double s = std::sin(halfAngle) / vNorm;
            weightedQ = NormalizeQuat({ std::cos(halfAngle), q.x * s, q.y * s, q.z * s });
        }
        const auto dR = QuatToMat3(weightedQ);
        const double tx = double(delta.translation[0]) * w;
        const double ty = double(delta.translation[1]) * w;
        const double tz = double(delta.translation[2]) * w;

        // Right-multiply column-major 4x4 carrierLocal16 by [dR, t]:
        //   t_out = t_in + R_in * t_delta
        //   R_out = R_in * dR
        const double nx = double(carrierLocal16[12]) + double(carrierLocal16[0]) * tx + double(carrierLocal16[4]) * ty + double(carrierLocal16[8]) * tz;
        const double ny = double(carrierLocal16[13]) + double(carrierLocal16[1]) * tx + double(carrierLocal16[5]) * ty + double(carrierLocal16[9]) * tz;
        const double nz = double(carrierLocal16[14]) + double(carrierLocal16[2]) * tx + double(carrierLocal16[6]) * ty + double(carrierLocal16[10]) * tz;
        if (!std::isfinite(nx) || !std::isfinite(ny) || !std::isfinite(nz)) return false;

        if (!RightMultiplyRotation(carrierLocal16, dR)) return false;
        carrierLocal16[12] = static_cast<float>(nx);
        carrierLocal16[13] = static_cast<float>(ny);
        carrierLocal16[14] = static_cast<float>(nz);
        return true;
    }

    bool ApplyLiveHeadHandoffConvergence(const float* neckLocal16,
                                         const float* neck1Local16,
                                         const float* headLocal16,
                                         const float* rClavicleLocal16,
                                         const float* rBicepsLocal16,
                                         const float* rForearmLocal16,
                                         const float* rWristLocal16,
                                         float* carrierLocal16,
                                         float envelopeWeight) noexcept
    {
        if (!std::isfinite(envelopeWeight) || envelopeWeight <= 1e-5F) return false;
        Rigid3D neck{}, neck1{}, head{}, rClav{}, rBiceps{}, rForearm{}, rWrist{}, carrier{};
        if (!ReadRigid(neckLocal16, neck) || !ReadRigid(neck1Local16, neck1) || !ReadRigid(headLocal16, head) ||
            !ReadRigid(rClavicleLocal16, rClav) || !ReadRigid(rBicepsLocal16, rBiceps) ||
            !ReadRigid(rForearmLocal16, rForearm) || !ReadRigid(rWristLocal16, rWrist) ||
            !ReadRigid(carrierLocal16, carrier)) {
            return false;
        }

        const Rigid3D headInChest = ComposeRigid(ComposeRigid(neck, neck1), head);
        const Rigid3D wristInChest = ComposeRigid(ComposeRigid(ComposeRigid(rClav, rBiceps), rForearm), rWrist);
        const Rigid3D carrierInChest = ComposeRigid(wristInChest, carrier);

        auto writeColMajor = [](const Rigid3D& xf, std::array<float, 16>& m) noexcept {
            m = {
                static_cast<float>(xf.r[0]), static_cast<float>(xf.r[3]), static_cast<float>(xf.r[6]), 0.0F,
                static_cast<float>(xf.r[1]), static_cast<float>(xf.r[4]), static_cast<float>(xf.r[7]), 0.0F,
                static_cast<float>(xf.r[2]), static_cast<float>(xf.r[5]), static_cast<float>(xf.r[8]), 0.0F,
                static_cast<float>(xf.t[0]), static_cast<float>(xf.t[1]), static_cast<float>(xf.t[2]), 1.0F,
            };
        };
        std::array<float, 16> headBuf{}, carrierBuf{};
        writeColMajor(headInChest, headBuf);
        writeColMajor(carrierInChest, carrierBuf);

        const auto delta = ComputeHeadHandoffDelta(headBuf.data(), carrierBuf.data());
        if (!delta.valid || (delta.measuredPosMm < 0.05F && delta.measuredRotDeg < 0.02F)) return false;
        return ApplyHeadHandoffDelta(carrierLocal16, delta, envelopeWeight);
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

    void ApplySpineClavicleBalance(float* spine1Local16,
                                   float* rClavicleLocal16,
                                   float spineLeanLeftDeg,
                                   float spineLeanBackDeg,
                                   float clavicleDroopDeg) noexcept
    {
        if (spine1Local16) {
            // Lean left = -actorY; lean back = +actorX.
            if (std::isfinite(spineLeanLeftDeg) && std::abs(spineLeanLeftDeg) >= 1e-4F) {
                (void)ApplyLocalAxisRotation(spine1Local16,
                    { -kSpine1ActorFwd[0], -kSpine1ActorFwd[1], -kSpine1ActorFwd[2] }, spineLeanLeftDeg);
            }
            if (std::isfinite(spineLeanBackDeg) && std::abs(spineLeanBackDeg) >= 1e-4F) {
                (void)ApplyLocalAxisRotation(spine1Local16, kSpine1ActorRight, spineLeanBackDeg);
            }
        }
        if (rClavicleLocal16 && std::isfinite(clavicleDroopDeg) && std::abs(clavicleDroopDeg) >= 1e-4F) {
            // Positive rotation around actor +Y (forward) moves right shoulder (+X) down (-Z).
            (void)ApplyLocalAxisRotation(rClavicleLocal16, kRClavActorFwd, clavicleDroopDeg);
        }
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
