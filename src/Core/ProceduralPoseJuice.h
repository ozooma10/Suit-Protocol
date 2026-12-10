#pragma once

#include <array>
#include <cstddef>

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

    // Pure matrix helpers for column-major 4x4 local joint slots (finite-checked; never writes NaN/Inf).
    bool ApplyLocalAxisRotation(float* localMat16,
                                const std::array<float, 3>& localAxis,
                                float angleDeg) noexcept;

    void ApplyHeadNeckAdditive(float* neckLocal16,
                               float* headLocal16,
                               const HeadNeckAdditiveDeg& delta) noexcept;
} // namespace SuitProtocol::Juice
