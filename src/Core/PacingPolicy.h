#pragma once

#include "Core/Types.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <numbers>

namespace SuitProtocol
{
    // Contextual urgency playback tempo bounds and baseline multipliers.
    inline constexpr float kMinTransitionSpeed = 0.88F;
    inline constexpr float kMaxTransitionSpeed = 1.18F;
    inline constexpr float kManualTempo = 1.00F;
    inline constexpr float kCalmArrivalTempo = 0.95F;
    inline constexpr float kPostCombatCalmTempo = 0.92F;
    inline constexpr float kExposureUrgentTempo = 1.15F;
    inline constexpr float kCompanionTempoJitterHalfSpan = 0.07F; // ±7% -> [0.93, 1.07]

    struct TempoInput
    {
        TransitionUrgency urgency{ TransitionUrgency::Manual };
        std::uint32_t actorFormID{ kPlayerFormID };
        std::uint32_t transitionSequence{};
        bool isCompanion{};
    };

    float BaseTransitionTempo(TransitionUrgency urgency) noexcept;
    // Deterministic per-actor + per-event speed multiplier in [0.93, 1.07].
    float CompanionSpeedJitter(std::uint32_t actorFormID, std::uint32_t transitionSequence) noexcept;
    // Final playback tempo strictly bounded to [0.88, 1.18].
    float ComputeTransitionTempo(const TempoInput& input) noexcept;
    TransitionUrgency ClassifyAutoUrgency(TargetState target,
                                          bool breathable,
                                          bool airlockSealing,
                                          bool mirroredManual,
                                          bool recentlyExitedCombat) noexcept;

    // Deterministic [0, 1] hash mixer shared by pacing variance and companion stagger.
    double DeterministicUnitDouble(std::uint64_t seedA, std::uint64_t seedB) noexcept;

    // Proximity-rank organic stagger delay in seconds:
    // rank 0: [0.85, 1.55], rank 1: [1.65, 2.35], rank 2+: [2.40, 3.20] (capped).
    double CompanionStaggerDelaySeconds(std::size_t rank, std::uint32_t actorID, std::uint64_t eventSeq) noexcept;
    // Manual-mode companion follow delay in seconds:
    // rank 0: [0.35, 0.90], rank 1: [0.95, 1.50], rank 2+: [1.55, 2.20] (capped).
    double ManualFollowDelaySeconds(std::size_t rank, std::uint32_t actorID, std::uint64_t eventSeq) noexcept;

    struct SmartCarryDwellConfig
    {
        double promptStowScannerSeconds{ 1.0 };
        double promptStowRunningSeconds{ 1.3 };
        double promptStowIdleSeconds{ 1.8 };
        double extendedWalkSeconds{ 5.5 };
        double extendedNpcApproachSeconds{ 7.5 };
        float walkMinSpeedMps{ 0.4F };
        float walkMaxSpeedMps{ 2.5F };
        // Targets above this duration require suppressing OSF's 1-loop auto-advance on helmet_hold.af.
        double extendThresholdSeconds{ 2.4 };
    };

    enum class CarryDwellAction : std::uint8_t
    {
        None,
        Hold,
        Extend,
        StowNow
    };

    // Context-aware post-unseal under-arm helmet carry dwell timer.
    // Never drives the explicit Carry Helmet hotkey (which stays indefinite).
    class SmartCarryDwell
    {
    public:
        SmartCarryDwell() noexcept = default;
        explicit SmartCarryDwell(SmartCarryDwellConfig config) noexcept : m_config(config) {}

        void Begin() noexcept;
        void Reset() noexcept;
        double TargetSeconds(const CarryDwellContext& context) const noexcept;
        CarryDwellAction Update(double dtSeconds, const CarryDwellContext& context) noexcept;

        bool Active() const noexcept { return m_active; }
        bool Extended() const noexcept { return m_extended; }
        bool StowRequested() const noexcept { return m_stowRequested; }
        double ElapsedSeconds() const noexcept { return m_elapsed; }

    private:
        SmartCarryDwellConfig m_config{};
        double m_elapsed{};
        bool m_active{};
        bool m_extended{};
        bool m_stowRequested{};
    };

    // Pure-math forward-cone check (Starfield data.angle.z convention: forward = (-sin h, cos h)).
    bool IsNpcAheadInApproachCone(const std::array<float, 3>& actorPos,
                                  float actorHeadingRad,
                                  const std::array<float, 3>& npcPos,
                                  float maxDistanceM = 6.0F,
                                  float maxVerticalDiffM = 2.2F,
                                  float minForwardCos = 0.57357644F) noexcept;

    // Companion airlock / mirrored-toggle "social cue" glance parameters.
    inline constexpr float kSocialGlanceMaxYawRad = 32.0F * (std::numbers::pi_v<float> / 180.0F);
    inline constexpr float kSocialGlanceMaxPitchRad = 8.0F * (std::numbers::pi_v<float> / 180.0F);
    inline constexpr float kSocialGlanceDefaultDurationSec = 0.35F;
    inline constexpr float kSocialGlanceNeckShare = 0.40F;
    inline constexpr float kSocialGlanceHeadShare = 0.60F;

    struct SocialGlance
    {
        float yawRightRad{};   // Signed horizontal bearing (+right, -left), clamped to ±32 deg
        float pitchUpRad{};    // Signed vertical angle (+up, -down), clamped to ±8 deg
        float durationSec{ kSocialGlanceDefaultDurationSec };
        bool active{};

        bool operator==(const SocialGlance&) const = default;
    };

    // Compute a companion's relative bearing toward targetPos using Starfield heading convention.
    SocialGlance ComputeSocialGlance(const std::array<float, 3>& actorPos,
                                     float actorHeadingRad,
                                     const std::array<float, 3>& targetPos,
                                     float durationSec = kSocialGlanceDefaultDurationSec) noexcept;

    // Smoothstep C1-continuous glance envelope in [0, 1]; strictly 0 outside (0, durationSec).
    float EvaluateSocialGlanceWeight(float seconds, float durationSec = kSocialGlanceDefaultDurationSec) noexcept;

    // Local additive rotation deltas (w, x, y, z) for C_Neck and C_Head in Starfield's human rig frame.
    // Returns false (with identity outputs) when inactive or outside the envelope.
    bool EvaluateSocialGlanceQuaternions(float seconds,
                                         const SocialGlance& glance,
                                         std::array<float, 4>& neckDeltaQ,
                                         std::array<float, 4>& headDeltaQ) noexcept;

    // Composes additive glance rotations directly onto column-major OSF ClipPose local 4x4 matrices.
    bool ApplySocialGlance(float* neckSlot, float* headSlot, float seconds, const SocialGlance& glance) noexcept;
}
