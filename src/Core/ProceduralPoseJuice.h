#pragma once

#include "Core/HelmetBoundsGrip.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace SuitProtocol::Juice
{
    inline constexpr std::size_t kDigitCount = 5;
    inline constexpr double kDefaultFingerRollStaggerSeconds = 0.035; // 35 ms per finger

    // Hard bounds for zero-pop head-handoff micro-convergence (R_AnimObject1 vs C_Head).
    inline constexpr float kMaxHeadHandoffPosM = 0.012F;   // 12 mm
    inline constexpr float kMaxHeadHandoffRotDeg = 3.0F;   // 3 deg

    // Derived helmet physical weight feel, scaling playback tempo, wrist catch droop,
    // and upper-body spine/clavicle counter-balance.
    struct HelmetMassProfile
    {
        float weightKg{ 3.5F };
        float massFactor{ 0.5F };         // 0.0 = ultra-light (<=1.5 kg), 0.5 = standard (3.5 kg), 1.0 = heavy (>=6.5 kg)
        float tempoMultiplier{ 1.0F };    // 1.06 (ultra-light) -> 1.00 (standard) -> 0.90 (heavy)
        float wristDroopGain{ 0.575F };   // scales procedural wrist catch droop
        float counterBalanceGain{ 0.6F }; // scales spine/clavicle counter-balance
        bool fromWeight{};                // true when derived from valid ARMO weight; false on volume/default fallback
    };

    // Derive mass scaling from RE::TESObjectARMO weight (kg), smoothly falling back to
    // HelmetProfile bounding volume when weight is zero, non-finite, or out of normal bounds.
    [[nodiscard]] HelmetMassProfile ComputeHelmetMassProfile(float armorWeightKg,
                                                             const Grip::HelmetProfile* profile = nullptr) noexcept;

    // Compose a base transition playback speed with a mass tempo multiplier (preserving 0.0 pause).
    [[nodiscard]] float ComposeMassScaledSpeed(float baseSpeed, float tempoMultiplier) noexcept;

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

    [[nodiscard]] HeadNeckAdditiveDeg operator+(const HeadNeckAdditiveDeg& a, const HeadNeckAdditiveDeg& b) noexcept;

    // ~220 ms smoothstep-enveloped down-right glance (~8-11 deg total) toward the right-hip
    // carabiner as the hand moves to clip/unclip, returning smoothly to exact 0 outside [startFrame, endFrame].
    [[nodiscard]] HeadNeckAdditiveDeg EvaluateHipGlance(float frame,
                                                        float startFrame,
                                                        float peakFrame,
                                                        float endFrame) noexcept;

    // Subtle ~140 ms rise / ~220 ms settle chin-tuck micro-nod after helmet seating (seat.settled).
    // Exact 0 at or before seatSettledFrame and after settle completes.
    [[nodiscard]] HeadNeckAdditiveDeg EvaluatePostSealComfortNod(float frame,
                                                                 float seatSettledFrame,
                                                                 float massFactor) noexcept;

    // Proportional 0-6 deg max chin-tuck angle derived from HelmetProfile crown/chin/depth bulk
    // relative to the Constellation reference shell. Returns 0.0 for Constellation/standard helmets.
    [[nodiscard]] float ComputeBulkyChinTuckMaxDeg(const Grip::HelmetProfile* profile) noexcept;

    // Smoothstep-enveloped bulky-shell chin-tuck across a crown-clearance frame window.
    // Exact 0 outside [startFrame, endFrame].
    [[nodiscard]] HeadNeckAdditiveDeg EvaluateBulkyChinTuck(float frame,
                                                            float startFrame,
                                                            float endFrame,
                                                            float maxChinTuckDeg) noexcept;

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

    // Combines mass shoulder droop, non-repeating breathing drift, ~7-9 s micro-regrip weight shifts,
    // locomotion-coupled vertical bob, and turn-rate rotational lag (all smoothly clamped).
    [[nodiscard]] HoldIdlePoseDelta EvaluateHoldIdle(const ActorKinematicsSnapshot& kin,
                                                     const HelmetMassProfile& mass) noexcept;

    // Mass-scaled upper-body counter-balance and wrist catch droop for lift/stow/remove clips.
    struct UpperBodyMassBalanceDelta
    {
        float spineLeanLeftDeg{};   // counter-lean left around -actorY (deg)
        float spineLeanBackDeg{};   // counter-lean back around +actorX (deg)
        float clavicleDroopDeg{};   // right shoulder droop around +actorY (deg)
        float wristCatchDroopDeg{}; // downward gravity sag on right wrist (deg)
    };

    [[nodiscard]] UpperBodyMassBalanceDelta EvaluateUpperBodyMassBalance(float balanceEnvelope,
                                                                         float droopEnvelope,
                                                                         float catchDroopEnvelope,
                                                                         const HelmetMassProfile& mass,
                                                                         bool twoHandedOverhead = false) noexcept;

    // Smooth bell envelope [startFrame, endFrame] with separate rise/fall ramps, exact 0 outside.
    [[nodiscard]] float SmoothWindowEnvelope(float frame,
                                             float startFrame,
                                             float holdStartFrame,
                                             float holdEndFrame,
                                             float endFrame) noexcept;

    // Bounded local-space residual correction for zero-pop head handoff convergence.
    struct HeadHandoffDelta
    {
        std::array<float, 3> translation{};          // local R_AnimObject1 meters (clamped <= 12 mm)
        std::array<float, 4> rotation{ 1, 0, 0, 0 }; // unit quaternion (w, x, y, z) (clamped <= 3 deg)
        float measuredPosMm{};
        float measuredRotDeg{};
        bool clamped{};
        bool valid{};
    };

    // Computes bounded R_AnimObject1 local delta so carrierInChest * delta matches
    // headInChest * kConstellationHeadFromCarrier (clamped to <= 12 mm / <= 3 deg).
    [[nodiscard]] HeadHandoffDelta ComputeHeadHandoffDelta(const float* headInChest16,
                                                           const float* carrierInChest16) noexcept;

    // 3-frame micro-convergence envelope entering (equip -> show_head) or leaving (remove -> hide_head).
    [[nodiscard]] float EvaluateHeadHandoffEnvelope(float frame,
                                                    float handoffFrame,
                                                    bool entering,
                                                    float windowFrames = 3.0F) noexcept;

    // Right-multiplies column-major 4x4 carrierLocal16 by the weighted handoff delta.
    bool ApplyHeadHandoffDelta(float* carrierLocal16,
                               const HeadHandoffDelta& delta,
                               float weight) noexcept;

    // Composes C_Neck->C_Neck1->C_Head and R_Clavicle->R_Biceps->R_Forearm->R_Wrist->R_AnimObject1
    // in C_Chest space and smoothly converges any measured residual head-vs-prop delta into carrierLocal16.
    bool ApplyLiveHeadHandoffConvergence(const float* neckLocal16,
                                         const float* neck1Local16,
                                         const float* headLocal16,
                                         const float* rClavicleLocal16,
                                         const float* rBicepsLocal16,
                                         const float* rForearmLocal16,
                                         const float* rWristLocal16,
                                         float* carrierLocal16,
                                         float envelopeWeight) noexcept;

    // Pure matrix helpers for column-major 4x4 local joint slots (finite-checked; never writes NaN/Inf).
    bool ApplyLocalAxisRotation(float* localMat16,
                                const std::array<float, 3>& localAxis,
                                float angleDeg) noexcept;

    void ApplyHeadNeckAdditive(float* neckLocal16,
                               float* headLocal16,
                               const HeadNeckAdditiveDeg& delta) noexcept;

    void ApplySpineClavicleBalance(float* spine1Local16,
                                   float* rClavicleLocal16,
                                   float spineLeanLeftDeg,
                                   float spineLeanBackDeg,
                                   float clavicleDroopDeg) noexcept;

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
