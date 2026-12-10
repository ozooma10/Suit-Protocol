#pragma once

#include "Core/BeltTether.h"
#include "Core/FirstPersonJuice.h"
#include "Core/HeadlampPolicy.h"
#include "Core/HelmetAudio.h"
#include "Core/ProceduralPoseJuice.h"
#include "Core/LiveSettings.h"
#include "Core/HelmetPresentation.h"
#include "Core/HelmetPolicyCadence.h"
#include "Core/HelmetProfiles.h"
#include "Core/HelmetModelFits.h"
#include "Core/HelmetFitCatalog.h"
#include "Core/Runtime.h"
#include "Core/SceneOwnership.h"
#include "Core/HelmetVariation.h"
#include "Integration/CollarVaporVfx.h"
#include "Integration/GeometryModelFade.h"
#include "Integration/HairVisibility.h"
#include "Integration/OSFSceneAPI.h"

#include <chrono>
#include <optional>
#include <utility>
#include <vector>

namespace OSF::API { struct OSFEngineAPI; }
namespace RE { class BGSModelNode; }

namespace SuitProtocol
{
    struct Status;
    namespace Telemetry { struct RuntimeSnapshot; }
    // Quit and reset tear the world down under us; no engine write may start then.
    bool EngineMutationBlocked() noexcept;

    // UI and pause menus sampled once per engine tick and shared across the
    // player and all active companions.
    struct FrameUIState
    {
        bool loading{};
        bool fading{};
        bool menuPaused{};
        bool photoModeOpen{};
        bool dialogueOpen{};
        bool scannerOpen{};
    };

    FrameUIState SampleFrameUI() noexcept;

    // The engine side of the protocol. Every method runs in OSF Animation's
    // verified frame drain or a synchronous scene callback from it.
    class StarfieldRuntime final : public IRuntime
    {
    public:
        StarfieldRuntime(const LiveSettings& settings, HelmetVariation& variation, RE::Actor* actor = nullptr);

        // A companion binding owns this exact actor until frame-drain teardown.
        // The player uses its normal singleton across world replacement.
        RE::Actor* GetActor() const;
        std::uint32_t ActorFormID() const;
        bool ReleasePresentation();
        void BeginPresentationRelease() { m_releasingPresentation = true; }
        bool CompanionPresentationAllowed() const { return m_companionSuitAllowed && !m_suitOverrideChanged; }
        void DiscardRetiredWorld();
        std::uint64_t PresentationEpoch() const { return m_presentationEpoch; }
        bool ActorLoaded() const
        {
            auto* actor = GetActor();
            return actor && actor->parentCell && actor->parentCell->IsAttached() && ResolveActorRoot();
        }
        bool CanHideHelmet() const { return m_vanillaSealed && m_canHideHelmet; }

        bool Initialize();
        static void SetSkyWindLayoutSupported(bool supported) noexcept;
        void ApplySettings(const LiveSettings& live);
        BehaviorMode Mode() const { return m_settings.mode; }

        // OSF Animation.
        bool AnimationAvailable() { return SceneAPI() != nullptr; }
        std::int32_t CurrentActorScene() override;
        std::uint64_t RegisterSceneEventCallback(OSF::API::OSFSceneEventCallback callback, void* context, std::int32_t sceneFilter,
            std::int32_t eventMask);
        std::int32_t StartTransition(const Request& request) override;
        std::int32_t StartHelmetHold() override;
        bool AdvanceHelmetHold(std::int32_t handle) override;
        void StopTransition(std::int32_t handle) override;
        bool RedirectTransition(std::int32_t handle, const RedirectPlan& plan) override;
        bool SwitchPerspective(std::int32_t handle, bool toFirstPerson, const Request& activeRequest, bool committed = false) override;
        bool RedirectPending(std::int32_t handle) const override;
        bool CanSwitchToFirstPerson(std::int32_t handle) const;
        void StopTransitionAudio() override;
        float SceneSpeed(std::int32_t handle) const override;
        bool SetSceneSpeed(std::int32_t handle, float speed) override;
        bool SetSceneAutoAdvance(std::int32_t handle, bool enabled) override;
        bool AdvanceUnsealHold(std::int32_t handle) override;
        CarryDwellContext SampleCarryDwellContext(double nowSeconds, const FrameUIState& ui, bool loading, bool breathable, bool holdingUnseal);
        // A true result routes this actor's event to its protocol.
        bool HandleHelmetSceneEvent(const OSF::API::OSFSceneEvent& event, bool& needsReconcile);
        void ResetHelmetSceneAppearance();

        // Bound actor state.
        bool IsLoading() const;
        // Why the bound actor cannot start or continue helmet motion now; nullopt when free.
        std::optional<InterruptReason> TransitionBlocker(std::int32_t ownSceneHandle);
        std::optional<InterruptReason> TransitionBlocker(std::int32_t ownSceneHandle, const FrameUIState& ui);
        // Swimming and scripted-scene busy signals from the actor's own flag word.
        BusyReason ReadBodyBusy() const;
        ActorPlace ReadPlace(const ActorPlace* previous = nullptr) const;
        bool IsAirlockExteriorExposed(std::uint32_t doorID) const;
        bool InSafeAirlockInterior() const;

        // Equipped helmet. Cached until equipment events or world/load changes invalidate it.
        void InvalidateEquipmentObservation()
        {
            m_equippedHelmetForm.reset();
            m_equippedHelmetInstance.reset();
            m_equippedProfile = nullptr;
            m_equippedArchetype.reset();
            m_frameRoot.reset();
            m_policyCadence.Invalidate();
            m_tetherSuitDirty = true;
        }
        void InvalidateEquippedHelmet()
        {
            InvalidateEquipmentObservation();
            m_equippedModelFit.reset();
            m_equippedModelFitForm = 0;
            m_waitingForModelFit = false;
            m_stowFitChanged = false;
            m_equippedModelFitDisabled = false;
        }
        bool HasEquippedHelmet() const { return EquippedHelmetForm() != 0; }
        // Vanilla draws the helmet only with the spacesuit. With no suit worn,
        // or one hidden for a settlement, there is no worn state to perform.
        // Companions release their session through their own suit conditions.
        bool HelmetWithoutVisibleSuit() const { return !m_actor && HasEquippedHelmet() && !m_suitShown; }
        // Integrated suits and helmets vanilla is not drawing stay entirely with vanilla.
        bool HelmetPresentationExcluded() const override
        {
            return HasEquippedHelmet() && (m_equippedIntegratedSuit || HelmetWithoutVisibleSuit());
        }
        std::uint32_t EquippedHelmetForm() const;
        // A measured or authored fit. Diagnostics only; animation does not require one.
        bool EquippedHelmetFitted() const;
        // A standalone helmet whose ground model can be carried, fitted or not.
        // The player and companions animate any such helmet; an unfitted one gets no model correction.
        bool EquippedHelmetCarriable() const;
        bool StudioHipAvailable() const { return m_settings.ShowStowedHelmet(); }
        const HelmetModelFit* StudioCurrentFit() const { return ResolveEquippedModelFit(); }
        void RefreshStudioAlignment();

        // Worn-helmet presentation through vanilla's own hide values.
        void RefreshHelmetPresentation();
        bool RefreshHelmetPresentation(double now, bool forceConditions);
        void MaintainHelmetPresentation();
        void SyncPlayerHelmetAcoustics(bool force = false);
        void ObserveExposure(double nowSeconds, bool breathable, bool airlockActive);
        void ResetExposureAudio() { m_exposureTracker.Reset(); }
        HelmetAcousticArchetype ResolveEquippedHelmetArchetype() const;
        std::optional<bool> VanillaSealed() const { return m_vanillaSealed; }
        bool VisualSealed() const override { return m_vanillaSealed ? m_observedVisualSealed : m_lastVisualSealed; }
        void SetVisualSealed(bool sealed) override;

        // Scalp-hair fade.
        void SetHairFade(float target, float seconds) override;
        void TickHairVisibility(bool loading);
        void ResetHairVisibilityForLoad() { m_hairVisibility.ResetForLoad(); }

        // First-person helmet face-fade, visceral juice, and audio lifecycle.
        void TickFirstPersonFade(bool loading);
        void UpdateFirstPersonJuice(double nowSeconds, const FrameUIState& ui, bool loading, std::int32_t activeSceneHandle);
        void ResetFirstPersonForLoad(bool retiredWorld = false);

        // Headlamp & visor light continuity.
        void OnUnsealStarted() override;
        void OnUnsealAbortedStayedSealed() override;
        void OnSealSettled() override;
        void OnSealFinished() override;
        void TickHeadlamp(double nowSeconds, bool loading);
        void ResetHeadlamp() { m_headlampPolicy.Reset(); }

        // Collar condensation vapor micro-VFX.
        void OnHelmetDetachedFromHead() override;
        void ObserveCollarVaporEnvironment(double nowSeconds, bool exposed, bool airlockActive);
        void TickCollarVapor(double nowSeconds, bool loading);
        void StopCollarVapor(bool retiredWorld = false);
        void ResetCollarVaporForLoad(bool retiredWorld = false);

        // Stowed helmet proxy.
        void SetStowedHelmetVisible(bool visible) override;
        void BeginStowedHelmetHandoff() override;
        void TickProxyMaintenance(bool loading);
        // Lock-free locomotion/clock publication for procedural carry inertia & living hold idle.
        void TickProceduralKinematics(double nowSeconds, bool frozen);
        // Releases the stow clone entirely; also the diagnostic "clear" command.
        void DestroyProxy();
        void ResetProxyForLoad();

        void Notify(std::string_view message) override;
        void LogHelmetDiagnostics() const;
        bool HasActiveTelemetryMotion() const noexcept
        {
            return m_stowHandoffPhase != StowHandoffPhase::Inactive ||
                   m_pickupBlend.active ||
                   m_tetherReleaseActive;
        }
        void FillTelemetrySnapshot(const Status& status, Telemetry::RuntimeSnapshot& out, const RE::BGSModelNode*& outModel) const;

    private:
        friend class ActorFrame;
        bool ObservedSealed() const;
        enum class ProxyLocation
        {
            Detached,
            Stow,
            // Still attached to the stow node, hidden by a sub-pixel scale.
            // The 2026-07-30 guarded attach/detach timings included validation
            // overhead (~72/145 ms attach, 35-45 ms detach). Keep the accepted
            // transform-only hide/show path; native-only profiling now separates
            // engine cost from the wrapper's checks.
            Stashed
        };
        enum class StowHandoffPhase { Inactive, Pending, Active };
        enum class FirstPersonFadeMode { None, FadeIn, FadeOut, AwaitingCleanup };
        enum class TetherStrapTrackMode { None, UnstowPull, PostUnclip };

        OSF::API::IOSFSceneAPI* SceneAPI(); // Null until OSF Animation is ready.
        const OSF::API::OSFEngineAPI* EngineAPI() const;
        float ResolveHelmetTempoMultiplier() const;
        std::int32_t StartActorScene(const char* scene, float blendIn = 0.25F, bool firstPerson = false, float speed = 1.0F);
        void UpdateMoveSpeed(double nowSeconds, bool loading);
        void RefreshNearbyApproachNpc(double nowSeconds);
        void ApplySceneHelmetAppearance(RE::Actor* actor, std::int32_t sceneHandle, bool restoreIdentity = false);
        RE::NiPointer<RE::NiAVObject> FirstPersonRoot() const;
        RE::NiPointer<RE::NiAVObject> ActiveFirstPersonRoot(RE::Actor* player) const;
        bool IsPlayerInFirstPersonView(RE::Actor* player) const;
        bool CanStartFirstPerson(RE::Actor* player) const;
        void PlayFirstPersonAudio(const char* spec);
        void StopFirstPersonAudio();
        void EnsureActorAudioChannel(RE::Actor* actor);
        void StopActorAudioChannel(bool rebind, RE::Actor* actor = nullptr);
        void PlayActorAudio(RE::Actor* actor, const char* spec, std::uint64_t detectedNs = 0);
        void EnsureFoleyLayerChannel();
        void StopFoleyLayerAudio();
        void PlayFoleyLayerAudio(RE::Actor* actor, const char* spec, std::uint64_t detectedNs = 0);
        void EnsureSealPressurizeChannel();
        void StopSealPressurizeAudio();
        void PlaySealPressurizeAudio();
        void EnsureRattleAudioChannel();
        void StopRattleAudio();
        void PlayRattleAudio(RE::Actor* actor, const char* spec);
        void BeginFirstPersonFade(bool fadeIn, std::optional<float> durationOverride = std::nullopt);
        void EndFirstPersonFade(bool retiredWorld = false);
        // A hide value, or nullopt when the read faulted because the engine was rebuilding its cache.
        std::optional<float> ReadHideActorValue(RE::Actor& actor, RE::ActorValueInfo& value) const;
        RE::TESObjectARMO* ResolveEquippedHelmet() const;
        RE::TESObjectARMO* ResolveStandaloneHelmet() const;
        bool HasHelmetKeyword(const RE::TESObjectARMO& armor) const;
        RE::NiPointer<RE::NiAVObject> ResolveActorRoot() const;

        void LoadHelmetProfiles();
        void ResolveHelmetProfiles();
        std::optional<std::uint32_t> ResolveProfileForm(std::string_view form) const;
        const HelmetProfile& ResolveProfile(std::uint32_t formID) const;
        const HelmetModelFit* ResolveEquippedModelFit() const;
        void ApplyProxyTransform(const ProxyAttachment& attachment);
        bool RefreshProxyVisual();

        bool EnsureProxy(bool loading = false);
        void AttachStowedProxy(bool loading = false);
        bool AttachProxy(const ProxyAttachment& attachment, bool loading = false);
        RE::NiNode* ResolveProxyTarget(const RE::NiPointer<RE::NiAVObject>& root, std::string_view node);
        void StashProxy();
        bool DetachProxy();
        bool DetachProxyForRebind();
        void ClearProxyBinding();
        void DiscardProxy();
        bool NoteProxyFailure(std::uint32_t helmetForm, bool loading);
        void ForgetProxyFailures();
        bool PublishPresentation(std::uint32_t snapshot);
        void TickStowHandoff(bool loading = false);
        void CancelStowHandoff() { m_stowHandoffPhase = StowHandoffPhase::Inactive; }
        void BeginPickupBlend(const RE::NiPointer<RE::NiAVObject>& prop,
                              const RE::NiPointer<RE::NiAVObject>& root,
                              const RE::NiTransform& targetLocal);
        void TickPickupBlend(bool loading);
        void CancelPickupBlend();
        void ResetStowRetry(std::uint32_t form) { m_stowedRetryHelmetForm = form; m_stowedRetryFrames = 0; }
        bool UseBeltTetherFor(std::uint32_t helmetForm) const;
        bool UseBeltClipRoutes() const;
        std::array<float, 3> ResolveBeltTetherReachDelta();
        void RefreshTetherLayout(bool force = false);
        BeltTetherLayout ResolveLiveTetherLayout(const RE::NiPointer<RE::NiAVObject>& root, RE::NiAVObject* hipsNode = nullptr);
        bool EnsureTether(bool loading = false);
        bool AttachTether(const RE::NiPointer<RE::NiAVObject>& root, bool loading = false);
        void StashTether();
        bool DetachTether();
        void ClearTetherBinding();
        void DestroyTether();
        void DiscardTether();
        void BeginTetherUnstowPull();
        void HandleTetherUnclipCue(std::uint64_t detectedNs = 0);
        void EndTetherStrapTracking();
        bool SyncTetherVisualSubtree(const RE::NiPointer<RE::NiAVObject>& root,
                                     const BeltTetherLayout& layout,
                                     float strapOutRad,
                                     float strapTanRad);
        void TickBeltTether(const RE::NiPointer<RE::NiAVObject>& root, bool loading);

        LiveSettings m_settings;
        RE::NiPointer<RE::Actor> m_actor;
        OSF::API::IOSFSceneAPI* m_osf{};
        mutable const OSF::API::OSFEngineAPI* m_engine{};

        HelmetPresentation m_presentation;
        HelmetPolicyCadence m_policyCadence;
        HelmetPresentation::Values m_presentationValues;
        bool m_forceHideSuit{};
        bool m_adoptPlayerForceHide{};
        std::uint64_t m_presentationEpoch{};
        std::optional<std::pair<std::uint32_t, std::uint64_t>> m_published; // Last stored snapshot and epoch.
        std::optional<bool> m_vanillaSealed; // Null when this frame's sample is unavailable.
        bool m_canHideHelmet{};
        bool m_companionSuitAllowed{ true };
        bool m_suitShown{ true }; // Player only: vanilla draws the worn spacesuit here.
        bool m_suitOverrideChanged{};
        bool m_releasingPresentation{};
        bool m_apparelRefreshPending{};
        bool m_observedVisualSealed{ true };
        bool m_lastVisualSealed{ true };
        mutable std::uint32_t m_hideValueFaults{};
        // Engaged 0 means a completed scan found no helmet.
        mutable std::optional<std::uint32_t> m_equippedHelmetForm;
        mutable const HelmetProfile* m_equippedProfile{};
        mutable std::optional<HelmetAcousticArchetype> m_equippedArchetype;
        mutable bool m_equippedSuitContainer{};
        mutable bool m_equippedSkinnedGround{};
        mutable bool m_equippedIntegratedSuit{}; // The worn spacesuit body is also the helmet.
        mutable std::optional<const HelmetModelFit*> m_equippedModelFit;
        mutable std::uint32_t m_equippedModelFitForm{};
        mutable bool m_waitingForModelFit{};
        mutable bool m_stowFitChanged{};
        mutable std::uint64_t m_completedFits{};
        mutable HelmetModelFit m_authoredModelFit{};
        mutable std::uint64_t m_fitRevision{};
        mutable bool m_equippedModelFitDisabled{};
        mutable bool m_equippedModelFitVerified{};
        mutable bool m_equippedModelFemale{};
        bool m_samplingFrame{};
        mutable std::optional<RE::NiPointer<RE::NiAVObject>> m_frameRoot;
        mutable RE::BSTSmartPointer<RE::TBO_InstanceData> m_equippedHelmetInstance;
        RE::BSTSmartPointer<RE::TBO_InstanceData> m_proxyHelmetInstance;
        SceneOwnership m_sceneOwnership;
        std::string m_activeNodeId;
        std::string m_pendingRedirectNode;
        bool m_autoAdvanceSuppressed{};
        std::uint32_t m_transitionSequence{};
        RE::NiPoint3 m_lastMovePos{};
        double m_lastMoveTime{ -1.0 };
        std::uint32_t m_lastMoveCell{};
        bool m_hasMoveSample{};
        float m_smoothedSpeedMps{};
        double m_nextNpcScanAt{};
        bool m_nearbyNpcAhead{};
        float m_nearestNpcDistanceM{ -1.0F };
        RE::NiPointer<RE::NiAVObject> m_appearanceSceneProp;
        bool m_activeFirstPersonScene{};
        std::uint64_t m_firstPersonAudioChannel{};
        std::uint64_t m_actorAudioChannel{};
        std::uint64_t m_foleyLayerChannel{};
        std::uint64_t m_sealPressurizeChannel{};
        std::uint64_t m_rattleAudioChannel{};
        bool m_actorAudioBound{};
        ExposureAudioTracker m_exposureTracker{};
        RattleImpulseDetector m_rattleDetector{};
        bool m_firstPersonRedirectAudio{};
        bool m_thirdPersonRedirectAudio{};
        GeometryModelFade m_firstPersonFade{ GeometryModelFade::Channel::MaterialAlpha };
        FirstPersonFadeMode m_firstPersonFadeMode{ FirstPersonFadeMode::None };
        std::chrono::steady_clock::time_point m_firstPersonFadeStart{};
        float m_firstPersonFadeFrom{ 1.0F };
        float m_firstPersonFadeAlpha{ 1.0F };
        float m_firstPersonFadeDuration{ 0.30F };
        RE::NiPointer<RE::NiAVObject> m_firstPersonProp;
        RE::NiPointer<RE::NiAVObject> m_firstPersonPropRoot;
        std::vector<RE::NiPointer<RE::NiAVObject>> m_firstPersonPropObjects;
        bool m_firstPersonScaleGuarded{};
        float m_firstPersonRestoredScale{ 1.0F };
        bool m_pendingFirstPersonFadeOut{};
        float m_pendingFirstPersonFadeDuration{ FirstPerson::kBrowSweepFadeOutSeconds };
        FirstPerson::ViewmodelLag m_firstPersonLag;
        FirstPerson::CameraImpulse m_firstPersonCameraImpulse;
        FirstPerson::BeatTracker m_firstPersonBeats;
        double m_firstPersonJuiceLastTime{ -1.0 };
        HelmetEquip m_activeEquipStyle{ HelmetEquip::Lin };
        HelmetVariation& m_variation;

        HairVisibility m_hairVisibility;
        HeadlampPolicy m_headlampPolicy;
        CollarVaporVfx m_collarVapor;

        // Initialized by the player before follower enrollment. Only the game thread accesses these.
        inline static HelmetProfileSet s_profiles;
        inline static HelmetFitCatalog s_modelFits;
        inline static std::unordered_map<std::uint32_t, const HelmetProfile*> s_resolvedProfiles;
        bool m_stowedHelmetDesired{};
        std::uint16_t m_stowedRetryFrames{};
        std::uint32_t m_stowedRetryHelmetForm{};
        // Consecutive gameplay clone/attach failures for one helmet form and
        // instance; cleared only when the clone is placed on the hip.
        static constexpr std::uint32_t kMaxProxyFailures{ 3 };
        std::uint32_t m_proxyFailures{};
        std::uint32_t m_proxyFailedForm{};
        RE::BSTSmartPointer<RE::TBO_InstanceData> m_proxyFailedInstance;
        struct StowHandoffLerp
        {
            RE::NiPoint3 fromPos{}, toPos{};
            RE::NiQuaternion fromRot{}, toRot{};
            float fromScale{ 1.0F }, toScale{ 1.0F };
        };
        StowHandoffPhase m_stowHandoffPhase{ StowHandoffPhase::Inactive };
        std::chrono::steady_clock::time_point m_stowHandoffStarted{};
        StowHandoffLerp m_stowHandoffLerp{}; // Precomputed origin/target in the stow parent's space.
        struct PickupBlend
        {
            RE::NiPointer<RE::NiAVObject> prop;
            RE::NiPointer<RE::NiAVObject> parent;
            StowHandoffLerp lerp{};
            std::chrono::steady_clock::time_point started{};
            bool active{};
        };
        PickupBlend m_pickupBlend{};
        RE::NiPointer<RE::NiAVObject> m_proxy;
        RE::NiPointer<RE::NiAVObject> m_proxyActorRoot;
        std::uint32_t m_proxyHelmetForm{};
        ProxyLocation m_proxyLocation{ ProxyLocation::Detached };
        RE::NiPointer<RE::NiAVObject> m_proxyTarget;
        std::string m_proxyTargetName;

        // Grounded belt carabiner / quickdraw tether hardware + damped pendulum.
        BeltTetherLayout m_tetherLayout{};
        TetherPendulum m_tetherPendulum{};
        CarabinerGateSpring m_tetherGateSpring{};
        std::array<float, 3> m_tetherGateOrigin{ 0.02496F, 0.0F, -0.08904F };
        float m_tetherGateRestScale{ 1.0F };
        std::chrono::steady_clock::time_point m_tetherLastTick{};
        bool m_tetherHasTick{};
        bool m_tetherLayoutReady{};
        bool m_tetherSuitDirty{ true };
        bool m_waitingForSuitMeasure{};
        std::uint64_t m_completedSuitMeasures{};
        bool m_tetherLoadFailed{};
        bool m_tetherWasLoaded{};
        bool m_tetherAnchorDirty{ true };
        bool m_tetherGateDirty{ true };
        std::uint32_t m_tetherSuitForm{};
        std::uint32_t m_tetherHelmetForm{};
        std::string m_tetherFitId;
        std::array<float, 3> m_tetherReleaseOffsetInHips{};
        std::chrono::steady_clock::time_point m_tetherReleaseStarted{};
        bool m_tetherReleaseActive{};
        TetherStrapTrackMode m_tetherStrapTrack{ TetherStrapTrackMode::None };
        struct TetherApproachSample
        {
            BeltTetherReleaseState pose{};
            std::chrono::steady_clock::time_point time{};
            bool valid{};
        };
        TetherApproachSample m_tetherApproachPrev{};
        TetherApproachSample m_tetherApproachCurr{};
        RE::NiPointer<RE::NiAVObject> m_tether;
        RE::NiPointer<RE::NiAVObject> m_tetherPivot;
        RE::NiPointer<RE::NiAVObject> m_tetherGate;
        RE::NiPointer<RE::NiAVObject> m_tetherRightThigh;
        std::array<RE::NiPointer<RE::NiAVObject>, kBeltSkinBoneCount> m_tetherSkinBones{};
        std::array<bool, kBeltSkinBoneCount> m_tetherSkinBoneLookedUp{};
        ProxyLocation m_tetherLocation{ ProxyLocation::Detached };

        // Filtered actor locomotion kinematics for lock-free procedural hold idle & carry inertia.
        Juice::ActorKinematicsTracker m_kinematicsTracker{};
        double m_kinematicsLastSec{};
        bool m_kinematicsHasLast{};
    };
}
