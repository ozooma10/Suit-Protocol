#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace SuitProtocol::Juice
{
    inline constexpr std::size_t kDigitCount = 5;
    inline constexpr double kDefaultFingerRollStaggerSeconds = 0.035; // 35 ms per finger

    // Sequential finger-roll weights across grab/acquire and release transition windows.
    // digit: 0 = Thumb, 1 = Index, 2 = Middle, 3 = Ring, 4 = Pinky.
    // Acquire (0 -> 1): Thumb & Index lead ahead of Middle -> Ring -> Pinky.
    [[nodiscard]] double FingerRollAcquireWeight(double frame,
                                                 double startFrame,
                                                 double endFrame,
                                                 std::size_t digit,
                                                 double fps = 30.0) noexcept;

    // Release (1 -> 0): Pinky peels open first -> Ring -> Middle -> Index -> Thumb last.
    [[nodiscard]] double FingerRollReleaseWeight(double frame,
                                                 double startFrame,
                                                 double endFrame,
                                                 std::size_t digit,
                                                 double fps = 30.0) noexcept;

    // Combined acquire -> peak contact hold (exact 1.0) -> release envelope for one digit.
    [[nodiscard]] double FingerRollHoldEnvelope(double frame,
                                                double acquireStartFrame,
                                                double acquireEndFrame,
                                                double releaseStartFrame,
                                                double releaseEndFrame,
                                                std::size_t digit,
                                                double fps = 30.0) noexcept;

    // Additive C_Neck / C_Head pitch-down and yaw-right angles (degrees).
    struct HeadNeckAdditiveDeg
    {
        float neckPitchDownDeg{}; // positive = chin down
        float neckYawRightDeg{};  // positive = look right
        float headPitchDownDeg{}; // positive = chin down
        float headYawRightDeg{};  // positive = look right
    };

    // ~220 ms smoothstep-enveloped down-right glance (~8-11 deg total) toward the right-hip
    // carabiner as the hand moves to clip/unclip, returning smoothly to exact 0 outside [startFrame, endFrame].
    [[nodiscard]] HeadNeckAdditiveDeg EvaluateHipGlance(float frame,
                                                        float startFrame,
                                                        float peakFrame,
                                                        float endFrame) noexcept;

    // Filtered per-actor locomotion kinematics published lock-free from the game-thread tick.
    struct ActorKinematicsSnapshot
    {
        float horizontalSpeedMps{}; // planar speed >= 0 (m/s)
        float yawRateRadPerSec{};   // filtered right-handed CCW yaw velocity (rad/s; +left, -right)
        float monotonicSeconds{};   // continuous clock (s) advancing in gameplay & dialogue, frozen in photo mode/pause
        float stridePhaseRad{};     // integrated locomotion stride phase (rad)
        bool valid{};
    };

    // Game-thread filter converting raw world position & CCW yaw into smooth kinematics.
    class ActorKinematicsTracker
    {
    public:
        void Reset() noexcept;
        [[nodiscard]] ActorKinematicsSnapshot Step(float dtSeconds,
                                                   const std::array<float, 3>& worldPos,
                                                   float ccwYawRad,
                                                   bool frozen) noexcept;

    private:
        std::array<float, 3> m_prevPos{};
        float m_prevYaw{};
        float m_filteredSpeed{};
        float m_filteredYawRate{};
        float m_monotonicSec{};
        float m_stridePhase{};
        bool m_hasPrev{};
    };

    // Procedural pose deltas for the held waist-carry idle (helmet_hold.af, rightArm mask).
    struct HoldIdlePoseDelta
    {
        float clavicleDroopDeg{};               // right shoulder droop around actor +Y (deg, positive = down)
        std::array<float, 3> wristShiftActor{}; // actor-space (+X right, +Y fwd, +Z up) clamped shift (m)
        float wristPitchDeg{};                  // actor +X pitch (deg)
        float wristRollDeg{};                   // actor +Y roll (deg)
        float wristYawDeg{};                    // actor +Z yaw lag (deg)
    };

    // Combines shoulder droop, non-repeating breathing drift, ~7-9 s micro-regrip weight shifts,
    // locomotion-coupled vertical bob, and turn-rate rotational lag (all smoothly clamped).
    [[nodiscard]] HoldIdlePoseDelta EvaluateHoldIdle(const ActorKinematicsSnapshot& kin) noexcept;

    // Pure matrix helpers for column-major 4x4 local joint slots (finite-checked; never writes NaN/Inf).
    bool ApplyLocalAxisRotation(float* localMat16,
                                const std::array<float, 3>& localAxis,
                                float angleDeg) noexcept;

    void ApplyHeadNeckAdditive(float* neckLocal16,
                               float* headLocal16,
                               const HeadNeckAdditiveDeg& delta) noexcept;

    bool ApplyRightClavicleDroop(float* rClavicleLocal16, float clavicleDroopDeg) noexcept;

    // Projects actor-space (+X right, +Y fwd, +Z up) pitch/roll/yaw into R_Wrist's live local frame
    // using the right-arm kinematic chain (falling back safely to R_Clavicle bind frame if null).
    bool ApplyWristActorRotation(const float* rClavicleLocal16,
                                 const float* rBicepsLocal16,
                                 const float* rForearmLocal16,
                                 float* rWristLocal16,
                                 float pitchDeg,
                                 float rollDeg,
                                 float yawDeg) noexcept;
} // namespace SuitProtocol::Juice
