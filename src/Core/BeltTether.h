#pragma once

#include "Core/HelmetBoundsGrip.h"
#include "Core/HelmetModelFits.h"
#include "Core/Types.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace SuitProtocol
{
    // Skeleton bones that deform spacesuit waist/belt geometry via Linear Blend Skinning (LBS).
    // In Starfield's human skeleton, C_Spine and C_Waist are siblings of C_Hips under COM rather
    // than children of C_Hips, so spacesuit belts typically carry 50-94% non-Hips skinning weight.
    enum class BeltSkinBone : std::uint8_t
    {
        Hips = 0,
        Spine,
        Spine1,
        Spine2,
        Chest,
        RButt,
        LButt,
        RThigh,
        LThigh,
        Waist,
        Count
    };

    inline constexpr std::size_t kBeltSkinBoneCount = static_cast<std::size_t>(BeltSkinBone::Count);

    [[nodiscard]] std::string_view BeltSkinBoneName(BeltSkinBone bone) noexcept;

    struct BeltSkinBoneWorld
    {
        ModelPlacement world{};
        bool valid{};
    };

    // Radial profile of a worn spacesuit around C_Hips in the rear-right tether wedge (-55 deg +/- 12 deg).
    // All distances are in meters from the C_Hips vertical axis (excluding arm-weighted geometry).
    struct SuitHipProfile
    {
        float beltRadius{ 0.184F };                 // Z_rel in [+0.024, +0.038] m (visual belt line at +0.034 m)
        float upperHipRadius{ 0.176F };             // Z_rel in [-0.140, -0.005) m (glute / outer hip curve)
        float lowerHipRadius{ 0.167F };             // Z_rel in [-0.270, -0.140) m (upper thigh / hip taper)
        float beltNormalAzRad{ -0.95993109F };      // outward belt surface normal azimuth (default radial -55 deg)
        float beltNormalPitchRad{ 0.0F };           // outward belt surface normal elevation pitch (+ = upward)
        std::array<float, kBeltSkinBoneCount> beltSkinWeights{ 1.0F }; // normalized LBS weights at the belt footprint
        float morphHeavyDelta{ 0.0F };              // measured Overweight radial delta (m) from suit morph.dat
        float morphMuscularDelta{ 0.0F };           // measured Strong radial delta (m) from suit morph.dat
        float morphThinDelta{ 0.0F };               // measured Thin radial delta (m) from suit morph.dat
        bool morphMeasured{};
        bool measured{};
    };

    struct BodyMorphWeights
    {
        float thin{};
        float muscular{};
        float heavy{};
    };

    // Full articulated 2-link pose for the belt carabiner and hanging helmet:
    //   Link 1 (TetherPivot): belt D-ring -> webbing + carabiner body
    //   Link 2 (Helmet at cradle): independent gravity-driven swing + swivel on the carabiner ring
    struct TetherPose
    {
        float strapOutRad{};  // Link 1 outward tilt from belt (>= dynamic hip floor)
        float strapTanRad{};  // Link 1 fore/aft tangential sway
        float helmOutRad{};   // Link 2 independent outward/inward swing around carabiner cradle
        float helmTanRad{};   // Link 2 independent fore/aft swing around carabiner cradle
        float helmTwistRad{}; // Link 2 swivel around carabiner hook axis
    };

    // Solved rigid-body layout for the Candidate B (Chin-Collar) belt-carabiner hang.
    // The carabiner root attaches to C_Hips at anchorInHips; its child node "TetherPivot"
    // articulates around pivotOriginInAnchor; the stowed helmet proxy attaches to C_Hips
    // and evaluates EvaluateTetheredHelmetInHips(layout, pose, fit) so the collar rim stays
    // locked to cradleInPivot while swinging freely on the carabiner ring.
    struct BeltTetherLayout
    {
        ModelPlacement anchorInHips{};
        std::array<float, kBeltSkinBoneCount> beltSkinWeights{ 1.0F };
        std::array<float, 3> pivotOriginInAnchor{ 0.012F, 0.0F, -0.015F };
        std::array<float, 3> cradleInPivot{ 0.004F, 0.0F, -0.090F };
        ModelPlacement helmetInPivot{};
        float emptyRestOutRad{ 0.08726646F };  // ~5 deg flat against belt when unclipped
        float loadedRestOutRad{ 0.19198622F }; // ~11 deg taut gravity hang on tapered suits
    };

    // Evaluate the live LBS-deformed belt anchor in C_Hips local coordinates so the carabiner base
    // tracks multi-bone spacesuit belt skinning (C_Hips + C_Spine/Spine1/Spine2/Chest/R_Butt/...)
    // during breathing, idle twist, locomotion, and crouching instead of floating rigidly on C_Hips.
    // Falls back cleanly to layout.anchorInHips if C_Hips is invalid or matrices are degenerate.
    ModelPlacement EvaluateLiveBeltAnchorInHips(
        const BeltTetherLayout& layout,
        const std::array<BeltSkinBoneWorld, kBeltSkinBoneCount>& liveBonesWorld) noexcept;

    // Measure a worn spacesuit's hip/belt radii from its skinned NIF(s) + LOD0 .mesh files,
    // excluding arm-weighted vertices so resting arms never inflate belt/hip measurements.
    SuitHipProfile MeasureSuitHipProfile(std::span<const std::string> wornSuitNifs,
                                         const Grip::MeshBytesLoader& loadResource);

    // Fast filename-stem pre-filter skipping non-waist spacesuit accessories (sleeves, gloves,
    // patches, decals, watches, collars, visors, helmets, packs, 1st-person meshes) before VFS I/O.
    [[nodiscard]] bool IsLikelyNonWaistSuitMesh(std::string_view normalizedNifPath) noexcept;

    // Returns true if boneName is in Starfield's hip/waist/spine skinning bind table.
    [[nodiscard]] bool IsHipRegionBoneName(std::string_view boneName) noexcept;

    // Candidate Starfield chargen morph.dat VFS paths for a worn spacesuit NIF.
    [[nodiscard]] std::vector<std::string> BuildSuitMorphDatCandidates(std::string_view nifRel);

    // Adjust a base suit profile for NPC body morph weights (thin/muscular/heavy).
    SuitHipProfile ApplyBodyMorphToSuitProfile(const SuitHipProfile& base, const BodyMorphWeights& morph) noexcept;

    // Production physics and rest-hang parameters (tuned to the accepted "Weighty Pendulum" profile).
    struct TetherTuning
    {
        float motionGain{ 2.15F };   // inertial, turn, and centrifugal drive scale
        float damping{ 0.40F };      // Link 2 damping ratio (Link 1 = +0.10, twist = +0.08)
        float stiffness{ 4.10F };    // Link 2 natural freq omega (Link 1 = *1.42)
        float maxSwingDeg{ 17.5F };  // max outward/tangential swing envelope (deg)
        float thighPush{ 0.36F };    // right-thigh back-stride outward clearance gain
        float strideSway{ 0.28F };   // smooth footstep-synced fore/aft + outward hip-stride sway
        float speedTrail{ 0.026F };  // subtle rearward trail lean while running/sprinting (rad per m/s)
        float filterMs{ 50.0F };     // fast velocity smoothing window (ms)
        float restDroopDeg{ 58.0F }; // world-relative crown droop below horizontal (deg)
        float restStrapDeg{ 11.0F }; // base loaded strap outward tilt (deg)
    };

    // Solve Candidate B belt-carabiner anchor, pivot standoff, taut gravity rest tilt,
    // and crown-down chin-collar hang placement for any spacesuit + helmet combination.
    BeltTetherLayout SolveBeltTetherLayout(const SuitHipProfile& suit,
                                           const Grip::HelmetProfile* helmetProfile,
                                           const TetherTuning& tuning = {}) noexcept;

    // Compose two rigid ModelPlacements: out = a * b.
    ModelPlacement ComposePlacement(const ModelPlacement& a, const ModelPlacement& b) noexcept;

    // Local transform of the "TetherPivot" child node inside the belt carabiner NIF.
    ModelPlacement BuildTetherPivotPlacement(const std::array<float, 3>& pivotOrigin,
                                             float outTiltRad,
                                             float tanSwayRad) noexcept;

    // Local transform of the "CarabinerGate" child node inside TetherPivot.
    // Positive openRad rotates the gate bar inward (-X toward carabiner spine) around +Y.
    ModelPlacement BuildCarabinerGatePlacement(const std::array<float, 3>& hingeOrigin,
                                               float openRad,
                                               float scale = 1.0F) noexcept;

    // Pure-math articulated spring-latch for the carabiner gate bar.
    // Deflects inward ~25 deg (~0.44 rad) over ~80 ms on clip-on and unclip, then snaps shut
    // against the nose stop with a tiny elastic rebound and settles cleanly to 0.0 rad.
    class CarabinerGateSpring
    {
    public:
        static constexpr float kDefaultPeakRad = 0.44F; // ~25.2 deg inward deflection
        static constexpr float kPushDurationSec = 0.080F;

        void Reset() noexcept;
        void Trigger(float peakRad = kDefaultPeakRad) noexcept;
        void Step(float dt) noexcept;

        [[nodiscard]] float AngleRad() const noexcept { return m_angleRad; }
        [[nodiscard]] bool IsActive() const noexcept { return m_active; }

    private:
        float m_angleRad{};
        float m_velRad{};
        float m_pushElapsed{};
        float m_pushStartRad{};
        float m_pushTargetRad{ kDefaultPeakRad };
        bool m_pushing{};
        bool m_active{};
    };

    // Ambient gravity and exterior wind sampled around the actor each frame.
    // Defaults represent standard 1g still air so callers omitting this parameter
    // preserve exact 1g baseline behavior.
    struct TetherEnvironment
    {
        float gravityG{ 1.0F };                                  // local gravity in Earth g (0.0 = zero-G, 1.0 = 1g)
        std::array<float, 3> windWorldAccel{ 0.0F, 0.0F, 0.0F }; // exterior wind horizontal acceleration (world m/s^2)
        float windTurbulence{ 0.0F };                            // normalized gustiness [0, 1]
    };

    // Convert raw Starfield Sky exterior wind fields (speed, direction radians, turbulence)
    // into a conservatively bounded TetherEnvironment wind perturbation.
    void ApplySkyWindToEnvironment(TetherEnvironment& env,
                                   float rawWindSpeed,
                                   float windDirectionRad,
                                   float rawWindTurbulence) noexcept;

    // Evaluate the stowed helmet proxy transform in C_Hips local space for a given 2-link TetherPose.
    // Link 2 rotates strictly around layout.cradleInPivot so the collar rim stays locked on the carabiner.
    ModelPlacement EvaluateTetheredHelmetInHips(const BeltTetherLayout& layout,
                                                const TetherPose& pose,
                                                const HelmetModelFit* fit) noexcept;

    // Convenience overload for zero secondary offset (static rest / handoff target).
    ModelPlacement EvaluateTetheredHelmetInHips(const BeltTetherLayout& layout,
                                                float outTiltRad,
                                                float tanSwayRad,
                                                const HelmetModelFit* fit) noexcept;

    // Actor-space (+X right, +Y forward, +Z up) translation delta from the baked Constellation
    // Candidate B hang target to this suit+helmet layout's actual rest target, clamped to a
    // comfortable ergonomic reach sphere (<= 60 mm) for live right-arm IK adaptation.
    std::array<float, 3> SolveBeltTetherReachDeltaActor(const BeltTetherLayout& layout) noexcept;

    // Analytical Link 1 inverse kinematics: aims TetherPivot's cradle directly at a live
    // carried helmet's chin-collar hook in C_Hips space, returning clamped (strapOut, strapTan)
    // and the remaining distance from the solved cradle to the live collar hook.
    struct BeltTetherStrapSolve
    {
        float strapOutRad{};
        float strapTanRad{};
        float cradleGapM{};
        bool valid{};
    };

    BeltTetherStrapSolve SolveBeltTetherStrapToHook(const BeltTetherLayout& layout,
                                                    const ModelPlacement& helmetInHips,
                                                    const HelmetModelFit* fit,
                                                    float minOutRad) noexcept;

    // Decomposed 2-link release pose (Link 1 swung strap + Link 2 hinge angles strictly around
    // layout.cradleInPivot) plus any tiny residual C_Hips translation offset at clip-on.
    struct BeltTetherReleaseState
    {
        float strapOutRad{};
        float strapTanRad{};
        float helmOutRad{};
        float helmTanRad{};
        float helmTwistRad{};
        std::array<float, 3> residualOffsetInHips{};
    };

    BeltTetherReleaseState DecomposeBeltTetherRelease(const BeltTetherLayout& layout,
                                                      const ModelPlacement& releaseInHips,
                                                      const HelmetModelFit* fit) noexcept;

    // Angular velocities (rad/s) for all 5 DOFs of the coupled 2-link belt tether,
    // used to inherit true C1 hand-carried momentum at fly-through stow clip-on.
    struct TetherVelocity
    {
        float strapOut{};
        float strapTan{};
        float helmOut{};
        float helmTan{};
        float helmTwist{};
    };

    // Coupled 2-link gravity-aligned, inward-clamped double pendulum for the belt tether & helmet.
    // Driven by true world linear acceleration, yaw-turn centrifugal/tangential forces, gravity,
    // and live right-thigh stride contact.
    class TetherPendulum
    {
    public:
        void Reset(float restOutRad) noexcept;
        void SetDrivenStrap(float strapOutRad, float strapTanRad) noexcept;
        void BeginReleaseDrop(float initStrapOutRad,
                              float initStrapTanRad,
                              float initHelmOutRad,
                              float initHelmTanRad,
                              float initHelmTwistRad,
                              const TetherVelocity* measuredVel = nullptr) noexcept;
        void BeginEmptyRelease(float initStrapOutRad, float initStrapTanRad) noexcept;
        void KickReleaseImpulse(const TetherTuning& tuning = {}) noexcept;
        void Step(float dt,
                  const std::array<float, 9>& anchorWorldRotation,
                  const std::array<float, 3>& pivotWorldPos,
                  float minOutRad,
                  bool loaded,
                  float thighRearward = 0.0F,
                  const TetherTuning& tuning = {},
                  float thighForward = 0.0F,
                  const TetherEnvironment& env = {}) noexcept;

        [[nodiscard]] TetherPose Pose() const noexcept { return m_pose; }
        [[nodiscard]] TetherVelocity Velocity() const noexcept
        {
            return { m_strapOutVel, m_strapTanVel, m_helmOutVel, m_helmTanVel, m_helmTwistVel };
        }
        [[nodiscard]] float LastHipImpactSpeed() const noexcept { return m_lastHipImpactSpeed; }
        [[nodiscard]] bool ReleaseDropActive() const noexcept { return m_releaseDropTimer > 0.0F; }
        [[nodiscard]] float OutTiltRad() const noexcept { return m_pose.strapOutRad; }
        [[nodiscard]] float TanSwayRad() const noexcept { return m_pose.strapTanRad; }

    private:
        TetherPose m_pose{ .strapOutRad = 0.08726646F };
        float m_strapOutVel{};
        float m_strapTanVel{};
        float m_helmOutVel{};
        float m_helmTanVel{};
        float m_helmTwistVel{};

        std::array<float, 3> m_prevPos{};
        std::array<float, 3> m_fastVel{};
        std::array<float, 3> m_slowVel{};
        float m_prevYaw{};
        float m_fastYawVel{};
        float m_slowYawVel{};
        float m_filteredThighRear{};
        float m_filteredThighFwd{};
        float m_prevThighFwd{};
        float m_releaseDropStrapOutMax{};
        float m_releaseDropStrapTanMax{};
        float m_releaseDropOutMax{};
        float m_releaseDropTanMax{};
        float m_releaseDropTwistMax{};
        float m_releaseDropTimer{};
        double m_simTime{};
        float m_lastHipImpactSpeed{};
        bool m_hasPrevPos{};
        bool m_hasPrevYaw{};
    };
} // namespace SuitProtocol
