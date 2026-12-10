#include "Core/FirstPersonJuice.h"
#include "Core/HelmetScenes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace SuitProtocol::FirstPerson
{
    namespace
    {
        constexpr float kPi = std::numbers::pi_v<float>;
        constexpr float kTwoPi = 2.0F * kPi;
        constexpr float kDegToRad = kPi / 180.0F;
        constexpr float kRadToDeg = 180.0F / kPi;
        constexpr float kEulerE = std::numbers::e_v<float>;

        constexpr float kMaxYawLagRad = kMaxViewmodelYawLagDeg * kDegToRad;
        constexpr float kMaxPitchLagRad = kMaxViewmodelPitchLagDeg * kDegToRad;
        constexpr float kYawLagGainSec = 0.030F;
        constexpr float kPitchLagGainSec = 0.025F;
        constexpr float kLagOmega = 14.0F;
        constexpr float kBobOmega = 24.0F;
        constexpr float kMaxSnapAngleRad = 1.4F;  // Reject camera teleport/cut spikes
        constexpr float kMaxSnapStepM = 1.5F;     // Reject actor teleport spikes
        constexpr float kNeutralPosEps = 1e-5F;
        constexpr float kNeutralVelEps = 1e-4F;

        constexpr float kMaxCameraPitchRad = 2.5F * kDegToRad;
        constexpr float kMaxCameraRollRad = 1.2F * kDegToRad;
        constexpr float kMaxCameraYawRad = 0.8F * kDegToRad;

        struct Vec3d
        {
            double x{}, y{}, z{};
            Vec3d operator+(Vec3d b) const noexcept { return { x + b.x, y + b.y, z + b.z }; }
            Vec3d operator-(Vec3d b) const noexcept { return { x - b.x, y - b.y, z - b.z }; }
            Vec3d operator*(double s) const noexcept { return { x * s, y * s, z * s }; }
        };

        double Dot(Vec3d a, Vec3d b) noexcept { return a.x * b.x + a.y * b.y + a.z * b.z; }
        Vec3d Cross(Vec3d a, Vec3d b) noexcept
        {
            return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
        }
        bool TryUnit(Vec3d v, Vec3d& out) noexcept
        {
            const double len = std::sqrt(Dot(v, v));
            if (!std::isfinite(len) || len < 1e-8) return false;
            out = v * (1.0 / len);
            return true;
        }

        struct Quatd
        {
            double w{ 1.0 }, x{}, y{}, z{};
            Quatd operator*(Quatd b) const noexcept
            {
                return {
                    w * b.w - x * b.x - y * b.y - z * b.z,
                    w * b.x + x * b.w + y * b.z - z * b.y,
                    w * b.y - x * b.z + y * b.w + z * b.x,
                    w * b.z + x * b.y - y * b.x + z * b.w
                };
            }
            Vec3d operator*(Vec3d v) const noexcept
            {
                const Vec3d u{ x, y, z };
                return v + Cross(u, Cross(u, v) + v * w) * 2.0;
            }
        };

        Quatd NormalizeQ(Quatd q) noexcept
        {
            const double n = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
            if (!std::isfinite(n) || n < 1e-12) return {};
            const double inv = 1.0 / n;
            return { q.w * inv, q.x * inv, q.y * inv, q.z * inv };
        }

        Quatd AxisAngleQ(Vec3d axis, double rad) noexcept
        {
            if (!std::isfinite(rad) || std::abs(rad) < 1e-12) return {};
            Vec3d unit{};
            if (!TryUnit(axis, unit)) return {};
            const double half = rad * 0.5;
            const double s = std::sin(half);
            return { std::cos(half), unit.x * s, unit.y * s, unit.z * s };
        }

        struct Posed
        {
            Quatd q{};
            Vec3d p{};
            Posed operator*(Posed b) const noexcept { return { NormalizeQ(q * b.q), p + q * b.p }; }
        };

        bool ReadColumnMajorPose(const float* m, Posed& out) noexcept
        {
            if (!m) return false;
            for (int i = 0; i < 16; ++i) {
                if (!std::isfinite(m[i])) return false;
            }
            const double c0 = double(m[0]) * m[0] + double(m[1]) * m[1] + double(m[2]) * m[2];
            if (!std::isfinite(c0) || c0 < 0.5) return false;
            const double tr = double(m[0]) + double(m[5]) + double(m[10]);
            if (tr > 0.0) {
                const double s = 2.0 * std::sqrt(tr + 1.0);
                out.q = NormalizeQ({ 0.25 * s, (double(m[6]) - m[9]) / s, (double(m[8]) - m[2]) / s, (double(m[1]) - m[4]) / s });
            } else if (m[0] > m[5] && m[0] > m[10]) {
                const double s = 2.0 * std::sqrt(std::max(1e-12, 1.0 + double(m[0]) - m[5] - m[10]));
                out.q = NormalizeQ({ (double(m[6]) - m[9]) / s, 0.25 * s, (double(m[4]) + m[1]) / s, (double(m[8]) + m[2]) / s });
            } else if (m[5] > m[10]) {
                const double s = 2.0 * std::sqrt(std::max(1e-12, 1.0 + double(m[5]) - m[0] - m[10]));
                out.q = NormalizeQ({ (double(m[8]) - m[2]) / s, (double(m[4]) + m[1]) / s, 0.25 * s, (double(m[9]) + m[6]) / s });
            } else {
                const double s = 2.0 * std::sqrt(std::max(1e-12, 1.0 + double(m[10]) - m[0] - m[5]));
                out.q = NormalizeQ({ (double(m[1]) - m[4]) / s, (double(m[8]) + m[2]) / s, (double(m[9]) + m[6]) / s, 0.25 * s });
            }
            out.p = { m[12], m[13], m[14] };
            return true;
        }

        void WriteColumnMajorPose(float* m, const Posed& pose) noexcept
        {
            const auto [w, x, y, z] = NormalizeQ(pose.q);
            const std::array<float, 12> vals{
                float(1.0 - 2.0 * (y * y + z * z)),
                float(2.0 * (x * y + w * z)),
                float(2.0 * (x * z - w * y)),
                float(2.0 * (x * y - w * z)),
                float(1.0 - 2.0 * (x * x + z * z)),
                float(2.0 * (y * z + w * x)),
                float(2.0 * (x * z + w * y)),
                float(2.0 * (y * z - w * x)),
                float(1.0 - 2.0 * (x * x + y * y)),
                float(pose.p.x),
                float(pose.p.y),
                float(pose.p.z),
            };
            for (float v : vals) {
                if (!std::isfinite(v)) return;
            }
            m[0] = vals[0]; m[1] = vals[1]; m[2] = vals[2];
            m[4] = vals[3]; m[5] = vals[4]; m[6] = vals[5];
            m[8] = vals[6]; m[9] = vals[7]; m[10] = vals[8];
            m[12] = vals[9]; m[13] = vals[10]; m[14] = vals[11];
        }

        // Starfield RE::NiQuaternion multiplication: operator*(a, b) = Hamilton(b, a).
        QuatWxyz MulNiQuat(const QuatWxyz& a, const QuatWxyz& b) noexcept
        {
            return {
                b.w * a.w - b.x * a.x - b.y * a.y - b.z * a.z,
                b.w * a.x + b.x * a.w - b.y * a.z + b.z * a.y,
                b.w * a.y + b.x * a.z + b.y * a.w - b.z * a.x,
                b.w * a.z - b.x * a.y + b.y * a.x + b.z * a.w
            };
        }

        QuatWxyz NiAngleAxis(float angleRad, float ax, float ay, float az) noexcept
        {
            const float half = angleRad * 0.5F;
            const float s = std::sin(half);
            return { std::cos(half), ax * s, ay * s, az * s };
        }

        QuatWxyz NormalizeNiQuat(const QuatWxyz& q) noexcept
        {
            const float n2 = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
            if (!std::isfinite(n2) || n2 <= 1e-8F) return { 1.0F, 0.0F, 0.0F, 0.0F };
            const float inv = 1.0F / std::sqrt(n2);
            return { q.w * inv, q.x * inv, q.y * inv, q.z * inv };
        }

        enum class MotionFamily : std::uint8_t
        {
            Equip,
            Remove
        };

        struct NodeTimelineSpec
        {
            const char* id{};
            MotionFamily family{ MotionFamily::Equip };
            bool firstPerson{};
            float liftStartFrame{}; // 3P frame corresponding 1:1 to 1P frame 0
            float commitFrame{};    // Frame of suitprotocol.transition.commit
            float fadeFrame{ -1.0F }; // Frame of hair.fade_out (3P) or helmet.fade_out (1P)
        };

        constexpr std::array<NodeTimelineSpec, 16> kNodeSpecs{ {
            { HelmetScenes::Equip1P,                   MotionFamily::Equip,  true,   0.0F, 53.0F, 44.0F },
            { HelmetScenes::Seal,                      MotionFamily::Equip,  false, 35.0F, 88.0F, 79.0F },
            { HelmetScenes::SealTucked,                MotionFamily::Equip,  false, 30.0F, 83.0F, 74.0F },
            { HelmetScenes::SealHeller,                MotionFamily::Equip,  false, 29.0F, 82.0F, 73.0F },
            { HelmetScenes::SealHellerTucked,          MotionFamily::Equip,  false, 24.0F, 77.0F, 68.0F },
            { HelmetScenes::SealFromHold,              MotionFamily::Equip,  false, 18.0F, 71.0F, 62.0F },
            { HelmetScenes::SealFromHoldHeller,        MotionFamily::Equip,  false, 20.0F, 73.0F, 64.0F },
            { HelmetScenes::Remove1P,                  MotionFamily::Remove, true,   0.0F, 21.0F, -1.0F },
            { HelmetScenes::Unseal,                    MotionFamily::Remove, false, 42.0F, 63.0F, -1.0F },
            { HelmetScenes::UnsealHold,                MotionFamily::Remove, false, 42.0F, 63.0F, -1.0F },
            { HelmetScenes::UnsealTucked,              MotionFamily::Remove, false, 42.0F, 63.0F, -1.0F },
            { HelmetScenes::UnsealHoldTucked,          MotionFamily::Remove, false, 42.0F, 63.0F, -1.0F },
            { HelmetScenes::UnsealConstellation,       MotionFamily::Remove, false, 42.0F, 63.0F, -1.0F },
            { HelmetScenes::UnsealHoldConstellation,   MotionFamily::Remove, false, 42.0F, 63.0F, -1.0F },
            { HelmetScenes::AbortToStowed,             MotionFamily::Remove, false, 42.0F, 63.0F, -1.0F },
            { HelmetScenes::AbortToStowedTucked,       MotionFamily::Remove, false, 42.0F, 63.0F, -1.0F },
        } };

        const NodeTimelineSpec* FindNodeSpec(std::string_view nodeId) noexcept
        {
            if (nodeId.empty()) return nullptr;
            for (const auto& spec : kNodeSpecs) {
                if (spec.id && nodeId == spec.id) return &spec;
            }
            return nullptr;
        }
    } // namespace

    float WrapAngleRad(float radians) noexcept
    {
        if (!std::isfinite(radians)) return 0.0F;
        float r = std::fmod(radians + kPi, kTwoPi);
        if (r < 0.0F) r += kTwoPi;
        return r - kPi;
    }

    float SmootherStep(float t) noexcept
    {
        if (!std::isfinite(t)) return 0.0F;
        const float u = std::clamp(t, 0.0F, 1.0F);
        return u * u * u * (u * (6.0F * u - 15.0F) + 10.0F);
    }

    void StepCriticallyDamped(float& value, float& velocity, float target, float omega, float dtSec) noexcept
    {
        if (!std::isfinite(value)) value = 0.0F;
        if (!std::isfinite(velocity)) velocity = 0.0F;
        if (!std::isfinite(target)) target = 0.0F;
        if (!std::isfinite(omega) || omega <= 0.0F || !std::isfinite(dtSec) || dtSec <= 0.0F) return;

        const float dt = std::min(dtSec, kMaxJuiceDtSec);
        const float e = std::exp(-omega * dt);
        const float d = value - target;
        const float c2 = velocity + omega * d;
        value = target + (d + c2 * dt) * e;
        velocity = (velocity - omega * c2 * dt) * e;
        if (!std::isfinite(value) || !std::isfinite(velocity)) {
            value = target;
            velocity = 0.0F;
        }
    }

    float EvaluateBrowSweepFadeIn(float t) noexcept
    {
        if (!std::isfinite(t) || t <= 0.0F) return 0.0F;
        if (t >= 1.0F) return 1.0F;
        // Exponent 1.35 holds alpha below ~3% across the first 25% of the ramp while
        // the helmet rim clears the 1P near-clip plane, then sweeps cleanly to opaque.
        return SmootherStep(std::pow(t, 1.35F));
    }

    float EvaluateBrowSweepFadeOut(float t) noexcept
    {
        if (!std::isfinite(t) || t <= 0.0F) return 1.0F;
        if (t >= 1.0F) return 0.0F;
        // Exact geometric complement of FadeIn relative to distance from the eye line:
        // drops swiftly through the brow sweep so alpha is < 3% before the near-clip plane.
        return EvaluateBrowSweepFadeIn(1.0F - t);
    }

    float EvaluateBrowSweepAlpha(float t, bool fadeIn, float fromAlpha) noexcept
    {
        const float from = std::isfinite(fromAlpha) ? std::clamp(fromAlpha, 0.0F, 1.0F) : (fadeIn ? 0.0F : 1.0F);
        if (fadeIn) {
            const float s = EvaluateBrowSweepFadeIn(t);
            return std::clamp(from + (1.0F - from) * s, 0.0F, 1.0F);
        }
        const float s = 1.0F - EvaluateBrowSweepFadeOut(t);
        return std::clamp(from * (1.0F - s), 0.0F, 1.0F);
    }

    bool ViewmodelLagPose::IsNeutral() const noexcept
    {
        return std::abs(yawLagRad) <= kNeutralPosEps &&
               std::abs(pitchLagRad) <= kNeutralPosEps &&
               std::abs(bobRightM) <= kNeutralPosEps &&
               std::abs(bobUpM) <= kNeutralPosEps;
    }

    void ViewmodelLag::Reset() noexcept
    {
        m_initialized = false;
        m_prevYawRad = 0.0F;
        m_prevPitchRad = 0.0F;
        m_prevPosX = 0.0F;
        m_prevPosY = 0.0F;
        m_lookAngularSpeed = 0.0F;
        m_speedFiltered = 0.0F;
        m_bobPhase = 0.0F;
        m_yawLag = 0.0F;
        m_yawVel = 0.0F;
        m_pitchLag = 0.0F;
        m_pitchVel = 0.0F;
        m_bobRight = 0.0F;
        m_bobRightVel = 0.0F;
        m_bobUp = 0.0F;
        m_bobUpVel = 0.0F;
    }

    ViewmodelLagPose ViewmodelLag::Current() const noexcept
    {
        return {
            std::clamp(m_yawLag, -kMaxYawLagRad, kMaxYawLagRad),
            std::clamp(m_pitchLag, -kMaxPitchLagRad, kMaxPitchLagRad),
            std::clamp(m_bobRight, -kMaxViewmodelBobRightM, kMaxViewmodelBobRightM),
            std::clamp(m_bobUp, -kMaxViewmodelBobUpM, kMaxViewmodelBobUpM)
        };
    }

    ViewmodelLagPose ViewmodelLag::Update(float dtSec, float yawRad, float pitchRad, float posX, float posY) noexcept
    {
        if (!std::isfinite(yawRad) || !std::isfinite(pitchRad) || !std::isfinite(posX) || !std::isfinite(posY)) {
            return Current();
        }
        if (!m_initialized) {
            m_initialized = true;
            m_prevYawRad = yawRad;
            m_prevPitchRad = pitchRad;
            m_prevPosX = posX;
            m_prevPosY = posY;
            m_lookAngularSpeed = 0.0F;
            return Current();
        }
        if (!std::isfinite(dtSec) || dtSec <= 1e-5F) {
            m_prevYawRad = yawRad;
            m_prevPitchRad = pitchRad;
            m_prevPosX = posX;
            m_prevPosY = posY;
            return Current();
        }

        const float dt = std::min(dtSec, kMaxJuiceDtSec);
        const float dYaw = WrapAngleRad(yawRad - m_prevYawRad);
        const float dPitch = pitchRad - m_prevPitchRad;
        const float dPos = std::hypot(posX - m_prevPosX, posY - m_prevPosY);

        m_prevYawRad = yawRad;
        m_prevPitchRad = pitchRad;
        m_prevPosX = posX;
        m_prevPosY = posY;

        float yawRate = 0.0F;
        float pitchRate = 0.0F;
        if (std::abs(dYaw) <= kMaxSnapAngleRad && std::abs(dPitch) <= kMaxSnapAngleRad) {
            yawRate = dYaw / dt;
            pitchRate = dPitch / dt;
        }
        m_lookAngularSpeed = std::hypot(yawRate, pitchRate);

        const float targetYaw = std::clamp(yawRate * kYawLagGainSec, -kMaxYawLagRad, kMaxYawLagRad);
        const float targetPitch = std::clamp(pitchRate * kPitchLagGainSec, -kMaxPitchLagRad, kMaxPitchLagRad);
        StepCriticallyDamped(m_yawLag, m_yawVel, targetYaw, kLagOmega, dt);
        StepCriticallyDamped(m_pitchLag, m_pitchVel, targetPitch, kLagOmega, dt);
        m_yawLag = std::clamp(m_yawLag, -kMaxYawLagRad, kMaxYawLagRad);
        m_pitchLag = std::clamp(m_pitchLag, -kMaxPitchLagRad, kMaxPitchLagRad);

        const float rawSpeed = (dPos <= kMaxSnapStepM) ? (dPos / dt) : 0.0F;
        const float speedAlpha = 1.0F - std::exp(-dt * 10.0F);
        m_speedFiltered += (rawSpeed - m_speedFiltered) * speedAlpha;
        if (m_speedFiltered < 0.01F) m_speedFiltered = 0.0F;

        const float moveWeight = SmootherStep((m_speedFiltered - 0.25F) / 3.25F);
        float targetBobRight = 0.0F;
        float targetBobUp = 0.0F;
        if (moveWeight > 1e-4F) {
            // Full L+R stride cycle: ~0.95 Hz walk (~1.9 steps/s) up to ~1.30 Hz jog (~2.6 steps/s).
            const float strideHz = 0.85F + 0.45F * moveWeight;
            m_bobPhase = std::fmod(m_bobPhase + kTwoPi * strideHz * dt, kTwoPi);
            targetBobRight = std::sin(m_bobPhase) * kMaxViewmodelBobRightM * moveWeight;
            targetBobUp = std::cos(2.0F * m_bobPhase) * kMaxViewmodelBobUpM * moveWeight;
        }
        StepCriticallyDamped(m_bobRight, m_bobRightVel, targetBobRight, kBobOmega, dt);
        StepCriticallyDamped(m_bobUp, m_bobUpVel, targetBobUp, kBobOmega, dt);
        m_bobRight = std::clamp(m_bobRight, -kMaxViewmodelBobRightM, kMaxViewmodelBobRightM);
        m_bobUp = std::clamp(m_bobUp, -kMaxViewmodelBobUpM, kMaxViewmodelBobUpM);

        // Snap microscopic tails to exact zero so idle state becomes a clean no-op.
        auto snapZero = [](float& x, float& v) {
            if (std::abs(x) < kNeutralPosEps && std::abs(v) < kNeutralVelEps) {
                x = 0.0F;
                v = 0.0F;
            }
        };
        snapZero(m_yawLag, m_yawVel);
        snapZero(m_pitchLag, m_pitchVel);
        snapZero(m_bobRight, m_bobRightVel);
        snapZero(m_bobUp, m_bobUpVel);

        return Current();
    }

    bool ApplyViewmodelLag(float* const* slots, unsigned count, const ViewmodelLagPose& lag) noexcept
    {
        if (lag.IsNeutral() || !slots || count < 6 ||
            !slots[0] || !slots[1] || !slots[2] || !slots[5]) {
            return false;
        }
        if (!std::isfinite(lag.yawLagRad) || !std::isfinite(lag.pitchLagRad) ||
            !std::isfinite(lag.bobRightM) || !std::isfinite(lag.bobUpM)) {
            return false;
        }

        Posed clavL{}, clavR{}, bicepsL{}, bicepsR{};
        if (!ReadColumnMajorPose(slots[0], clavL) || !ReadColumnMajorPose(slots[1], clavR) ||
            !ReadColumnMajorPose(slots[2], bicepsL) || !ReadColumnMajorPose(slots[5], bicepsR)) {
            return false;
        }

        // Derive the chest-space orthonormal frame (right, fwd, up) directly from the
        // live shoulder joints (L_Biceps -> R_Biceps) so both Starfield's Havok C_Chest
        // orientation (+X up, +Y fwd, -Z right) and standard actor-space fixtures work identically.
        const Vec3d shL = (clavL * bicepsL).p;
        const Vec3d shR = (clavR * bicepsR).p;
        Vec3d rightAxis{};
        if (!TryUnit(shR - shL, rightAxis)) return false;

        const Vec3d fwdSeed = std::abs(rightAxis.y) < 0.9 ? Vec3d{ 0.0, 1.0, 0.0 } : Vec3d{ 1.0, 0.0, 0.0 };
        Vec3d fwdAxis{};
        if (!TryUnit(fwdSeed - rightAxis * Dot(fwdSeed, rightAxis), fwdAxis)) return false;
        Vec3d upAxis{};
        if (!TryUnit(Cross(rightAxis, fwdAxis), upAxis)) return false;

        const Vec3d pivot = (shL + shR) * 0.5;
        const double yawClamped = std::clamp(static_cast<double>(lag.yawLagRad),
            -static_cast<double>(kMaxYawLagRad), static_cast<double>(kMaxYawLagRad));
        const double pitchClamped = std::clamp(static_cast<double>(lag.pitchLagRad),
            -static_cast<double>(kMaxPitchLagRad), static_cast<double>(kMaxPitchLagRad));
        const double bobRight = std::clamp(static_cast<double>(lag.bobRightM),
            -static_cast<double>(kMaxViewmodelBobRightM), static_cast<double>(kMaxViewmodelBobRightM));
        const double bobUp = std::clamp(static_cast<double>(lag.bobUpM),
            -static_cast<double>(kMaxViewmodelBobUpM), static_cast<double>(kMaxViewmodelBobUpM));

        const Quatd qLag = NormalizeQ(AxisAngleQ(upAxis, yawClamped) * AxisAngleQ(rightAxis, pitchClamped));
        const Vec3d shift = rightAxis * bobRight + upAxis * bobUp;
        const Posed delta{ qLag, pivot + shift - qLag * pivot };

        // Apply the exact same rigid transform in C_Chest space to BOTH clavicles so
        // both arm chains and R_AnimObject1 move together with zero inter-hand drift.
        WriteColumnMajorPose(slots[0], delta * clavL);
        WriteColumnMajorPose(slots[1], delta * clavR);
        return true;
    }

    bool CameraImpulseOutput::IsNeutral() const noexcept
    {
        return std::abs(pitchDownRad) <= kNeutralPosEps &&
               std::abs(rollCwRad) <= kNeutralPosEps &&
               std::abs(yawRightRad) <= kNeutralPosEps;
    }

    void CameraImpulse::Clear() noexcept
    {
        m_pitch = {};
        m_roll = {};
        m_yaw = {};
        m_panGain = 1.0F;
    }

    void CameraImpulse::InjectPeak(AxisSpring& axis, float peakRad, float omega) noexcept
    {
        if (!std::isfinite(peakRad) || !std::isfinite(omega) || omega <= 0.0F) return;
        axis.omega = omega;
        // For a critically-damped impulse x(t) = v0 * t * exp(-omega * t),
        // the exact peak occurs at t = 1/omega with amplitude v0 / (e * omega).
        axis.velocity += peakRad * kEulerE * omega;
    }

    void CameraImpulse::Trigger(CameraImpulseBeat beat) noexcept
    {
        switch (beat) {
        case CameraImpulseBeat::BrowDuck:
            InjectPeak(m_pitch, 0.8F * kDegToRad, 14.0F);
            break;
        case CameraImpulseBeat::CollarLock:
            InjectPeak(m_pitch, 1.2F * kDegToRad, 20.0F);
            InjectPeak(m_roll, 0.4F * kDegToRad, 20.0F);
            InjectPeak(m_yaw, 0.15F * kDegToRad, 20.0F);
            break;
        case CameraImpulseBeat::UnsealRecoil:
            InjectPeak(m_pitch, -0.7F * kDegToRad, 15.0F);
            InjectPeak(m_roll, -0.2F * kDegToRad, 15.0F);
            InjectPeak(m_yaw, -0.1F * kDegToRad, 15.0F);
            break;
        }
    }

    CameraImpulseOutput CameraImpulse::Current() const noexcept
    {
        const float gain = std::clamp(m_panGain, 0.0F, 1.0F);
        return {
            std::clamp(m_pitch.value * gain, -kMaxCameraPitchRad, kMaxCameraPitchRad),
            std::clamp(m_roll.value * gain, -kMaxCameraRollRad, kMaxCameraRollRad),
            std::clamp(m_yaw.value * gain, -kMaxCameraYawRad, kMaxCameraYawRad)
        };
    }

    bool CameraImpulse::Active() const noexcept
    {
        auto axisBusy = [](const AxisSpring& a) {
            return std::abs(a.value) > kNeutralPosEps || std::abs(a.velocity) > kNeutralVelEps;
        };
        return axisBusy(m_pitch) || axisBusy(m_roll) || axisBusy(m_yaw);
    }

    CameraImpulseOutput CameraImpulse::Update(float dtSec, float lookAngularSpeedRadPerSec) noexcept
    {
        if (!std::isfinite(dtSec) || dtSec <= 0.0F) return Current();
        const float dt = std::min(dtSec, kMaxJuiceDtSec);

        const float panDegPerSec = std::isfinite(lookAngularSpeedRadPerSec)
            ? std::abs(lookAngularSpeedRadPerSec) * kRadToDeg
            : 0.0F;
        const float targetGain = 1.0F - SmootherStep(
            (panDegPerSec - kPanGuardStartDegPerSec) / (kPanGuardZeroDegPerSec - kPanGuardStartDegPerSec));
        const float rate = targetGain < m_panGain ? 22.0F : 7.0F;
        m_panGain += (targetGain - m_panGain) * (1.0F - std::exp(-rate * dt));
        m_panGain = std::clamp(m_panGain, 0.0F, 1.0F);

        auto stepAxis = [dt](AxisSpring& a) {
            StepCriticallyDamped(a.value, a.velocity, 0.0F, a.omega, dt);
            if (std::abs(a.value) < kNeutralPosEps && std::abs(a.velocity) < kNeutralVelEps) {
                a.value = 0.0F;
                a.velocity = 0.0F;
            }
        };
        stepAxis(m_pitch);
        stepAxis(m_roll);
        stepAxis(m_yaw);
        return Current();
    }

    BeatTracker::ActiveNode BeatTracker::ClassifyNode(std::string_view nodeId) noexcept
    {
        if (nodeId == HelmetScenes::Equip1P) return ActiveNode::Equip1P;
        if (nodeId == HelmetScenes::Remove1P) return ActiveNode::Remove1P;
        return ActiveNode::None;
    }

    void BeatTracker::Reset(std::string_view nodeId, float entryFrame) noexcept
    {
        m_node = ClassifyNode(nodeId);
        const float f = std::isfinite(entryFrame) ? entryFrame : 0.0F;
        m_browDuckFired = (m_node == ActiveNode::Equip1P) && (f >= 48.0F);
        m_collarLockFired = (m_node == ActiveNode::Equip1P) && (f >= 58.0F);
        m_unsealRecoilFired = (m_node == ActiveNode::Remove1P) && (f >= 26.0F);
    }

    void BeatTracker::SyncNode(ActiveNode node, float entryFrame) noexcept
    {
        if (m_node != node) {
            m_node = node;
            const float f = std::isfinite(entryFrame) ? entryFrame : 0.0F;
            m_browDuckFired = (m_node == ActiveNode::Equip1P) && (f >= 48.0F);
            m_collarLockFired = (m_node == ActiveNode::Equip1P) && (f >= 58.0F);
            m_unsealRecoilFired = (m_node == ActiveNode::Remove1P) && (f >= 26.0F);
        }
    }

    std::optional<CameraImpulseBeat> BeatTracker::ObserveFrame(std::string_view nodeId, float clipFrame) noexcept
    {
        const auto node = ClassifyNode(nodeId);
        if (node == ActiveNode::None || !std::isfinite(clipFrame) || clipFrame < 0.0F) return std::nullopt;
        SyncNode(node, clipFrame);
        if (m_node == ActiveNode::Equip1P) {
            if (!m_browDuckFired && clipFrame >= kBrowDuckFrame && clipFrame < 50.0F) {
                m_browDuckFired = true;
                return CameraImpulseBeat::BrowDuck;
            }
            if (!m_collarLockFired && clipFrame >= kCollarLockFrame && clipFrame < 62.0F) {
                m_collarLockFired = true;
                return CameraImpulseBeat::CollarLock;
            }
        } else if (m_node == ActiveNode::Remove1P) {
            if (!m_unsealRecoilFired && clipFrame >= kUnsealRecoilFrame && clipFrame < 28.0F) {
                m_unsealRecoilFired = true;
                return CameraImpulseBeat::UnsealRecoil;
            }
        }
        return std::nullopt;
    }

    std::optional<CameraImpulseBeat> BeatTracker::ObserveCue(std::string_view nodeId, std::string_view cue) noexcept
    {
        const auto node = ClassifyNode(nodeId);
        if (node == ActiveNode::None || cue.empty()) return std::nullopt;
        SyncNode(node, 0.0F);
        if (m_node == ActiveNode::Equip1P && cue == "suitprotocol.seat.settled") {
            if (!m_collarLockFired) {
                m_collarLockFired = true;
                return CameraImpulseBeat::CollarLock;
            }
        } else if (m_node == ActiveNode::Remove1P &&
                   (cue == "suitprotocol.helmet.fade_in" || cue == "suitprotocol.helmet.hide_head")) {
            if (!m_unsealRecoilFired) {
                m_unsealRecoilFired = true;
                return CameraImpulseBeat::UnsealRecoil;
            }
        }
        return std::nullopt;
    }

    QuatWxyz ComposeCameraImpulseQuat(const QuatWxyz& baseQuat, const CameraImpulseOutput& impulse) noexcept
    {
        if (impulse.IsNeutral()) return baseQuat;
        if (!std::isfinite(baseQuat.w) || !std::isfinite(baseQuat.x) ||
            !std::isfinite(baseQuat.y) || !std::isfinite(baseQuat.z) ||
            !std::isfinite(impulse.pitchDownRad) || !std::isfinite(impulse.rollCwRad) ||
            !std::isfinite(impulse.yawRightRad)) {
            return baseQuat;
        }
        const float pitch = std::clamp(impulse.pitchDownRad, -kMaxCameraPitchRad, kMaxCameraPitchRad);
        const float roll = std::clamp(impulse.rollCwRad, -kMaxCameraRollRad, kMaxCameraRollRad);
        const float yaw = std::clamp(impulse.yawRightRad, -kMaxCameraYawRad, kMaxCameraYawRad);

        // Starfield camera local axes: +X right, +Y forward, +Z up.
        // Downward pitch is negative angle around +X; CW roll is positive around +Y;
        // rightward (CW) yaw is negative around +Z.
        // Because NiQuaternion::operator* obeys M(a * b) == M(b) * M(a), post-multiplying
        // baseQuat by qLocal applies qLocal in camera-local space before world orientation.
        const QuatWxyz qYaw = NiAngleAxis(-yaw, 0.0F, 0.0F, 1.0F);
        const QuatWxyz qPitch = NiAngleAxis(-pitch, 1.0F, 0.0F, 0.0F);
        const QuatWxyz qRoll = NiAngleAxis(roll, 0.0F, 1.0F, 0.0F);
        const QuatWxyz qLocal = MulNiQuat(MulNiQuat(qYaw, qPitch), qRoll);
        return NormalizeNiQuat(MulNiQuat(baseQuat, qLocal));
    }

    bool IsFirstPersonNode(std::string_view nodeId) noexcept
    {
        return nodeId == HelmetScenes::Equip1P || nodeId == HelmetScenes::Remove1P;
    }

    bool SupportsPerspectiveHandoffNode(std::string_view nodeId) noexcept
    {
        return FindNodeSpec(nodeId) != nullptr;
    }

    std::optional<PerspectiveHandoffPlan> PlanPerspectiveHandoff(const PerspectiveHandoffRequest& request) noexcept
    {
        if (!std::isfinite(request.currentTimeSec) || request.currentTimeSec < 0.0F) {
            return std::nullopt;
        }
        const auto* src = FindNodeSpec(request.currentNode);
        if (!src || src->firstPerson == request.toFirstPerson) {
            return std::nullopt;
        }

        const float currentFrame = request.currentTimeSec * kFps;

        // Post-commit removal handoff: helmet is already off the head and carried in hand
        // while lowering to the hip (1P F21..F112 or 3P F63..F105). Target a frame just
        // before the destination's osf.prop.attach so OSF reparents the live prop cleanly
        // across skeletons while hide_head/commit remain idempotent.
        if (request.committed) {
            if (src->family != MotionFamily::Remove) {
                return std::nullopt;
            }
            if (!request.toFirstPerson) {
                if (currentFrame < src->commitFrame - 0.5F || currentFrame >= 112.0F) {
                    return std::nullopt;
                }
                const float progress = std::clamp((currentFrame - 21.0F) / (114.0F - 21.0F), 0.0F, 1.0F);
                PerspectiveHandoffPlan plan{};
                plan.normalizedProgress = progress;
                plan.remainingToCommitSec = 0.0F;
                plan.toFirstPerson = false;
                if (currentFrame >= 75.0F && request.explicitTargetNode.empty()) {
                    plan.targetNode = HelmetScenes::HoldStow(request.beltClip);
                    plan.targetFrame = 0.0F;
                    plan.startTimeSec = 0.0F;
                    plan.blendInSec = 0.18F;
                    return plan;
                }
                const char* targetId = HelmetScenes::Remove(request.manualRequest, request.beltClip);
                if (!request.explicitTargetNode.empty()) {
                    const auto* explicitSpec = FindNodeSpec(request.explicitTargetNode);
                    if (!explicitSpec || explicitSpec->family != MotionFamily::Remove || explicitSpec->firstPerson) {
                        return std::nullopt;
                    }
                    targetId = explicitSpec->id;
                }
                plan.targetNode = targetId;
                plan.targetFrame = 62.5F;
                plan.startTimeSec = 62.5F / kFps;
                plan.blendInSec = 0.20F;
                return plan;
            }
            if (currentFrame < src->commitFrame - 0.5F || currentFrame >= 105.0F) {
                return std::nullopt;
            }
            PerspectiveHandoffPlan plan{};
            plan.targetNode = HelmetScenes::Remove1P;
            plan.targetFrame = 20.5F;
            plan.startTimeSec = 20.5F / kFps;
            plan.blendInSec = 0.16F;
            plan.normalizedProgress = std::clamp((currentFrame - 63.0F) / (142.0F - 63.0F), 0.0F, 1.0F);
            plan.remainingToCommitSec = 0.0F;
            plan.toFirstPerson = true;
            return plan;
        }

        if (currentFrame >= src->commitFrame) {
            return std::nullopt;
        }

        const char* targetId = nullptr;
        if (!request.explicitTargetNode.empty()) {
            const auto* explicitSpec = FindNodeSpec(request.explicitTargetNode);
            if (!explicitSpec || explicitSpec->family != src->family ||
                explicitSpec->firstPerson != request.toFirstPerson) {
                return std::nullopt;
            }
            targetId = explicitSpec->id;
        } else if (request.toFirstPerson) {
            targetId = (src->family == MotionFamily::Equip) ? HelmetScenes::Equip1P : HelmetScenes::Remove1P;
        } else if (src->family == MotionFamily::Equip) {
            // In 1P equip the helmet is already in hand from F0; held_to_head matches
            // its exact 53-frame lift-to-seat timeline and carries "enter" prop migration.
            targetId = HelmetScenes::Equip(request.equipStyle, /*fromHold=*/true, request.beltClip);
        } else {
            targetId = HelmetScenes::Remove(request.manualRequest, request.beltClip);
        }

        const auto* dst = FindNodeSpec(targetId);
        if (!dst || dst->family != src->family || dst->firstPerson != request.toFirstPerson) {
            return std::nullopt;
        }

        const float srcSpan = std::max(1.0F, src->commitFrame - src->liftStartFrame);
        const float dstSpan = std::max(1.0F, dst->commitFrame - dst->liftStartFrame);
        const float progress = std::clamp((currentFrame - src->liftStartFrame) / srcSpan, 0.0F, 1.0F);
        const float maxSafeFrame = std::max(0.0F, dst->commitFrame - 1.0F);
        const float mappedFrame = std::clamp(dst->liftStartFrame + progress * dstSpan, 0.0F, maxSafeFrame);

        PerspectiveHandoffPlan plan{};
        plan.targetNode = dst->id;
        plan.targetFrame = mappedFrame;
        plan.startTimeSec = mappedFrame / kFps;
        plan.blendInSec = request.toFirstPerson ? 0.12F : 0.16F;
        plan.normalizedProgress = progress;
        plan.remainingToCommitSec = std::max(0.03F, (dst->commitFrame - mappedFrame) / kFps);
        plan.toFirstPerson = request.toFirstPerson;
        plan.missedHairFadeOut = !request.toFirstPerson && dst->fadeFrame >= 0.0F && mappedFrame > dst->fadeFrame;
        plan.missedFirstPersonFadeOut = request.toFirstPerson && dst->fadeFrame >= 0.0F && mappedFrame > dst->fadeFrame;
        return plan;
    }
} // namespace SuitProtocol::FirstPerson
