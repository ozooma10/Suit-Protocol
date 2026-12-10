#pragma once

#include "Core/HelmetVariation.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace SuitProtocol::FirstPerson
{
    inline constexpr float kFps = 30.0F;
    inline constexpr float kMaxJuiceDtSec = 0.05F;
    inline constexpr std::size_t kFirstPersonSlotCount = 29; // L/R clavicles + 6 arm + 20 fingers + R_AnimObject1

    // 1P viewmodel inertial turn-lag & walk-cadence sway bounds.
    inline constexpr float kMaxViewmodelYawLagDeg = 3.5F;
    inline constexpr float kMaxViewmodelPitchLagDeg = 2.5F;
    inline constexpr float kMaxViewmodelBobRightM = 0.0055F;
    inline constexpr float kMaxViewmodelBobUpM = 0.0045F;

    // 1P camera collar-lock micro-impulse beat targets.
    inline constexpr float kBrowDuckFrame = 40.0F;
    inline constexpr float kCollarLockFrame = 53.0F;
    inline constexpr float kUnsealRecoilFrame = 20.0F;
    inline constexpr float kPanGuardStartDegPerSec = 45.0F;
    inline constexpr float kPanGuardZeroDegPerSec = 135.0F;

    // Asymmetric 1P brow-sweep near-plane alpha ramp durations.
    inline constexpr float kBrowSweepFadeOutSeconds = 0.28F;
    inline constexpr float kBrowSweepFadeInSeconds = 0.32F;

    // Wrap angle in radians to [-pi, +pi].
    float WrapAngleRad(float radians) noexcept;

    // Quintic C2 Hermite smootherstep on [0, 1].
    float SmootherStep(float t) noexcept;

    // Exact analytical critically-damped spring step toward target.
    void StepCriticallyDamped(float& value, float& velocity, float target, float omega, float dtSec) noexcept;

    // Smooth 1P brow-sweep alpha curves shaped symmetrically around distance to
    // the camera near-clip plane:
    //  - FadeIn  (0 -> 1): stays ghostly while rim clears near-plane, then blooms crisply.
    //  - FadeOut (1 -> 0): exact complement FadeIn(1 - t), feathers near-zero before near-clip slice.
    float EvaluateBrowSweepFadeIn(float t) noexcept;
    float EvaluateBrowSweepFadeOut(float t) noexcept;
    float EvaluateBrowSweepAlpha(float t, bool fadeIn, float fromAlpha) noexcept;

    // Published lock-free from game thread to the 1P clip-pose worker callback.
    struct ViewmodelLagPose
    {
        float yawLagRad{};   // + = lag left when turning right (around actor +Z / chest up)
        float pitchLagRad{}; // + = lag up when pitching down (around actor +X / chest right)
        float bobRightM{};   // + = right shift along actor +X
        float bobUpM{};      // + = up shift along actor +Z

        bool IsNeutral() const noexcept;
    };

    // Tracks player camera angular velocity + horizontal walk speed on the game thread
    // and produces smoothly damped viewmodel lag & walk-cadence bob.
    class ViewmodelLag
    {
    public:
        void Reset() noexcept;
        ViewmodelLagPose Update(float dtSec, float yawRad, float pitchRad, float posX, float posY) noexcept;

        ViewmodelLagPose Current() const noexcept;
        float LookAngularSpeedRadPerSec() const noexcept { return m_lookAngularSpeed; }
        float HorizontalSpeedMps() const noexcept { return m_speedFiltered; }
        bool Initialized() const noexcept { return m_initialized; }

    private:
        bool m_initialized{};
        float m_prevYawRad{};
        float m_prevPitchRad{};
        float m_prevPosX{};
        float m_prevPosY{};
        float m_lookAngularSpeed{};
        float m_speedFiltered{};
        float m_bobPhase{};

        float m_yawLag{};
        float m_yawVel{};
        float m_pitchLag{};
        float m_pitchVel{};
        float m_bobRight{};
        float m_bobRightVel{};
        float m_bobUp{};
        float m_bobUpVel{};
    };

    // Applies rigid chest-space turn-lag & walk-cadence sway to L_Clavicle (slot 0)
    // and R_Clavicle (slot 1) about the live shoulder midpoint, preserving two-handed
    // helmet contact and matrix orthonormality identically. Pure no-op when neutral.
    bool ApplyViewmodelLag(float* const* slots, unsigned count, const ViewmodelLagPose& lag) noexcept;

    enum class CameraImpulseBeat : std::uint8_t
    {
        BrowDuck,     // Equip ~F40: rim clears brow (~0.8 deg downward duck)
        CollarLock,   // Equip F53/seat.settled: bayonet collar lock (~1.2 deg down + ~0.4 deg twist roll)
        UnsealRecoil  // Remove ~F20: gasket suction break (~0.7 deg gentle upward recoil)
    };

    struct CameraImpulseOutput
    {
        float pitchDownRad{}; // + = downward pitch nudge, - = upward recoil
        float rollCwRad{};    // + = clockwise roll from viewer's perspective
        float yawRightRad{};  // + = subtle rightward yaw twist

        bool IsNeutral() const noexcept;
    };

    struct QuatWxyz
    {
        float w{ 1.0F };
        float x{};
        float y{};
        float z{};
    };

    // Critically-damped 3-DOF camera micro-impulse spring with rapid-pan attenuation.
    class CameraImpulse
    {
    public:
        void Clear() noexcept;
        void Trigger(CameraImpulseBeat beat) noexcept;
        CameraImpulseOutput Update(float dtSec, float lookAngularSpeedRadPerSec) noexcept;

        CameraImpulseOutput Current() const noexcept;
        float PanAttenuation() const noexcept { return m_panGain; }
        bool Active() const noexcept;

    private:
        struct AxisSpring
        {
            float value{};
            float velocity{};
            float omega{ 16.0F };
        };

        void InjectPeak(AxisSpring& axis, float peakRad, float omega) noexcept;

        AxisSpring m_pitch{};
        AxisSpring m_roll{};
        AxisSpring m_yaw{};
        float m_panGain{ 1.0F };
    };

    // Deduplicates visceral beat triggers per active 1P node across frame polling and cues.
    class BeatTracker
    {
    public:
        void Reset(std::string_view nodeId = {}, float entryFrame = 0.0F) noexcept;
        std::optional<CameraImpulseBeat> ObserveFrame(std::string_view nodeId, float clipFrame) noexcept;
        std::optional<CameraImpulseBeat> ObserveCue(std::string_view nodeId, std::string_view cue) noexcept;

    private:
        enum class ActiveNode : std::uint8_t { None, Equip1P, Remove1P };

        static ActiveNode ClassifyNode(std::string_view nodeId) noexcept;
        void SyncNode(ActiveNode node, float entryFrame) noexcept;

        ActiveNode m_node{ ActiveNode::None };
        bool m_browDuckFired{};
        bool m_collarLockFired{};
        bool m_unsealRecoilFired{};
    };

    // Composes camera-local micro-impulse onto a Starfield RE::NiQuaternion
    // (reversed-Hamilton multiplication: M(base * local) == M(local) * M(base)).
    QuatWxyz ComposeCameraImpulseQuat(const QuatWxyz& baseQuat, const CameraImpulseOutput& impulse) noexcept;

    struct PerspectiveHandoffRequest
    {
        std::string_view currentNode;
        float currentTimeSec{};
        bool toFirstPerson{};
        bool committed{};
        bool manualRequest{};
        bool beltClip{ true };
        HelmetEquip equipStyle{ HelmetEquip::Lin };
        // Optional explicit 3P target node override (e.g. stowed_to_head / heller / tucked).
        std::string_view explicitTargetNode{};
    };

    struct PerspectiveHandoffPlan
    {
        const char* targetNode{};
        float targetFrame{};
        float startTimeSec{};
        float blendInSec{};
        float normalizedProgress{};
        float remainingToCommitSec{};
        bool toFirstPerson{};
        bool missedHairFadeOut{};
        bool missedFirstPersonFadeOut{};
    };

    bool IsFirstPersonNode(std::string_view nodeId) noexcept;
    bool SupportsPerspectiveHandoffNode(std::string_view nodeId) noexcept;
    std::optional<PerspectiveHandoffPlan> PlanPerspectiveHandoff(const PerspectiveHandoffRequest& request) noexcept;
} // namespace SuitProtocol::FirstPerson
