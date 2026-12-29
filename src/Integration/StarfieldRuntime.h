#pragma once

#include "Core/ApparelVisibility.h"
#include "Core/BeltTether.h"
#include "Core/FirstPersonJuice.h"
#include "Core/FrameUI.h"
#include "Core/HeadlampPolicy.h"
#include "Core/HelmetAudio.h"
#include "Core/LiveSettings.h"
#include "Core/ManualWeaponHolster.h"
#include "Core/HelmetPolicyCadence.h"
#include "Core/HelmetProfiles.h"
#include "Core/HelmetModelFits.h"
#include "Core/HelmetFitCatalog.h"
#include "Core/RedirectMotion.h"
#include "Core/Runtime.h"
#include "Core/SceneOwnership.h"
#include "Core/HelmetVariation.h"
#include "Integration/GeometryModelFade.h"
#include "Integration/HairVisibility.h"
#include "Integration/WornHelmet.h"
#include "Integration/OSFSceneAPI.h"
#include "Util/SceneGraph.h"

#include <chrono>
#include <optional>
#include <utility>
#include <vector>

namespace OSF::API { struct OSFEngineAPI; }
namespace RE { class ActorValueInfo; class BGSModelNode; }

namespace SuitProtocol
{
    struct Status;
    namespace Telemetry { struct RuntimeSnapshot; }
    // Quit and reset tear the world down under us; no engine write may start then.
    bool EngineMutationBlocked() noexcept;

    [[nodiscard]] constexpr bool SceneEndCompleted(const OSF::API::OSFSceneEvent& event) noexcept
    {
        return IsSceneEndCompleted(event.cause);
    }

    FrameUIState SampleFrameUI() noexcept;
    void InstallMenuStateSink() noexcept;
    void ResyncMenuStateMask() noexcept;

    enum class CompanionSuitBindCheck : std::uint8_t
    {
        Allowed,
        HiddenByPolicy,
        NoSpacesuitBody,
        Unavailable
    };

    // Owned cloned proxy/tether visuals moved out of a companion session on a
    // non-resetting WorldReset (e.g. SaveLoadEvent begin) so the companion's
    // Actor and BSFadeNode refs release immediately while a refused quickload
    // can still detach our clones cleanly on the next verified frame drain.
    struct DetachedActorVisuals
    {
        std::uint32_t actorFormID{};
        std::uintptr_t expectedRootAddr{};
        RE::NiPointer<RE::NiAVObject> proxy;
        RE::NiPointer<RE::NiAVObject> tether;
        RE::NiPointer<RE::NiAVObject> hand;
        std::uintptr_t handRootAddr{};

        [[nodiscard]] bool Empty() const noexcept { return !proxy && !tether && !hand; }
    };

    // The engine side of the protocol. Every method runs in OSF Animation's
    // verified frame drain or a synchronous scene callback from it.
    class StarfieldRuntime final : public IRuntime
    {
    public:
        StarfieldRuntime(const LiveSettings& settings, HelmetVariation& variation, RE::Actor* actor = nullptr);
        ~StarfieldRuntime() override;

        // A companion binding owns this exact actor until frame-drain teardown.
        // The player uses its normal singleton across world replacement.
        RE::Actor* GetActor() const;
        std::uint32_t ActorFormID() const noexcept { return m_actorFormID; }
        bool ReleasePresentation();
        void BeginPresentationRelease();
        bool CompanionPresentationAllowed() const { return m_suitShown; }
        bool SuitShown() const noexcept { return m_suitShown; }
        static CompanionSuitBindCheck CheckCompanionSuitForBind(RE::Actor& actor);
        // One-shot restore of legacy v1.0.x / v1.1.0 owned Actor Values from old .osf sidecars.
        static bool MigrateLegacyActorValues(RE::Actor& actor, std::uint32_t bits, bool isCompanion);
        enum class RecoveryResult { Recovered, NoMatch, Unavailable, StillOverridden };
        static RecoveryResult RecoverUnrecordedCompanionVisibility(RE::Actor& actor);
        void DiscardRetiredWorld(DetachedActorVisuals* outVisuals = nullptr);
        static void CleanupDetachedVisuals(std::vector<DetachedActorVisuals>& visuals, bool retiredWorld);
        bool ActorLoaded() const
        {
            auto* actor = GetActor();
            return actor && actor->parentCell && actor->parentCell->IsAttached() && ResolveActorRoot();
        }
        bool HasPresentationSample() const noexcept { return m_vanillaSealed.has_value(); }
        bool AtmosphereSafe() const noexcept { return m_vanillaSealed.has_value() && m_atmosphereSafe; }
        bool CanHideHelmet() const noexcept { return m_vanillaSealed.has_value() && m_canHideHelmet; }

        bool Initialize();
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
        NodeTransitionState PollNodeTransition(std::int32_t handle) override;
        bool CanSwitchToFirstPerson(std::int32_t handle) const;
        void StopTransitionAudio() override;
        float SceneSpeed(std::int32_t handle) const override;
        bool SetSceneSpeed(std::int32_t handle, float speed) override;
        // A true result routes this actor's event to its protocol.
        bool HandleHelmetSceneEvent(const OSF::API::OSFSceneEvent& event, bool& needsReconcile);
        void ResetHelmetSceneAppearance();

        // Bound actor state.
        bool IsLoading() const;
        // Why the bound actor cannot start or continue helmet motion now; nullopt when free.
        std::optional<InterruptReason> TransitionBlocker(std::int32_t ownSceneHandle);
        std::optional<InterruptReason> TransitionBlocker(std::int32_t ownSceneHandle, const FrameUIState& ui);
        bool InDialogue(const FrameUIState& ui) const;
        bool CanHolsterForManualToggle(const FrameUIState& ui, bool allowInDialogue);
        WeaponDrawState WeaponState() const noexcept;
        bool IsAiming() const noexcept;
        bool DrawWeapon(bool draw);
        // Swimming and scripted-scene busy signals from the actor's own flag word.
        BusyReason ReadBodyBusy() const;
        ActorPlace ReadPlace(const ActorPlace* previous = nullptr) const;
        bool IsAirlockExteriorExposed(std::uint32_t doorID) const;
        bool IsLoadDoorDestinationExposed(const RE::TESObjectREFR& door) const;
        bool HasAirlockInteriorKeyword() const;
        bool InSafeAirlockInterior() const;

        // Equipped helmet. Cached until equipment events or world/load changes invalidate it.
        void InvalidateEquipmentObservation()
        {
            m_equippedHelmetForm.reset();
            m_equippedHelmetInstance.reset();
            m_equippedProfile = nullptr;
            m_equippedCarriableCache.reset();
            m_frameRoot.reset();
            m_policyCadence.Invalidate();
            m_tetherSuitDirty = true;
        }
        void InvalidateEquippedHelmet()
        {
            InvalidateEquipmentObservation();
            m_wornHelmet.reset();
            m_preparedShell.reset();
            m_equippedModelFit.reset();
            m_equippedModelFitForm = 0;
            m_waitingForModelFit = false;
            m_stowFitChanged = false;
            m_equippedModelFitDisabled = false;
        }
        bool HasEquippedHelmet() const { return EquippedHelmetForm() != 0; }
        bool HasEquippedSpacesuitBody() const;
        bool EquippedIntegratedSuit() const { return HasEquippedHelmet() && m_equippedIntegratedSuit; }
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
        std::uint32_t StandaloneHelmetForm() const;
        // A measured or authored fit. Diagnostics only; animation does not require one.
        bool EquippedHelmetFitted() const;
        // A standalone helmet with a ground model or a private rigid head copy.
        // The player and companions animate any such helmet; an unfitted one gets no model correction.
        bool EquippedHelmetCarriable() const;
        bool StudioHipAvailable() const { return m_settings.ShowStowedHelmet(); }
        const HelmetModelFit* StudioCurrentFit() const { return ResolveEquippedModelFit(); }
        void RefreshStudioAlignment();

        // Worn-helmet presentation via the ComputeApparelVisibilityMask hook (zero AV mutation).
        void RefreshHelmetPresentation();
        bool RefreshHelmetPresentation(double now, bool forceConditions, const Status* status = nullptr);
        void MaintainHelmetPresentation();
        void ResetPresentationForLoad();
        void SyncPlayerHelmetAcoustics(bool force = false);
        void ObserveExposure(double nowSeconds, bool breathable, bool airlockActive);
        void ResetExposureAudio() { m_exposureTracker.Reset(); }
        std::optional<bool> VanillaSealed() const { return m_vanillaSealed; }
        bool VisualSealed() const override { return m_vanillaSealed ? m_observedVisualSealed : m_lastVisualSealed; }
        void SetVisualSealed(bool sealed) override;

        // Scalp-hair fade.
        void SetHairFade(float target, float seconds) override;
        void TickHairVisibility(bool loading);
        void ResetHairVisibilityForLoad() { m_hairVisibility.ResetForLoad(); }

        // First-person helmet face-fade and audio lifecycle.
        void TickFirstPersonFade(bool loading);
        void ResetFirstPersonForLoad(bool retiredWorld = false);

        // Headlamp & visor light continuity.
        void OnUnsealStarted() override;
        void OnUnsealAbortedStayedSealed() override;
        void OnSealSettled() override;
        void OnSealFinished() override;
        void TickHeadlamp(double nowSeconds, bool loading);
        void ResetHeadlamp() { m_headlampPolicy.Reset(); }

        // Stowed helmet proxy.
        void SetStowedHelmetVisible(bool visible) override;
        void BeginStowedHelmetHandoff() override;
        void TickProxyMaintenance(double nowSeconds, bool loading);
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
        friend class HipPreview;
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
        std::int32_t StartActorScene(const char* scene, float blendIn = 0.25F, bool firstPerson = false, float speed = 1.0F);
        void ApplySceneHelmetAppearance(RE::Actor* actor, std::int32_t sceneHandle, bool restoreIdentity = false);
        void ReleaseWornHand();
        RE::NiPointer<RE::NiAVObject> TakeWornShell();
        RE::NiPointer<RE::NiAVObject> FirstPersonRoot() const;
        RE::NiPointer<RE::NiAVObject> ActiveFirstPersonRoot(RE::Actor* player) const;
        bool IsPlayerInFirstPersonView(RE::Actor* player) const;
        bool CanStartFirstPerson(RE::Actor* player) const;
        void PlayFirstPersonAudio(const char* spec);
        void StopFirstPersonAudio();
        void EnsureActorAudioChannel(RE::Actor* actor);
        void StopActorAudioChannel(bool rebind, RE::Actor* actor = nullptr);
        void PlayActorAudio(RE::Actor* actor, const char* spec, std::uint64_t detectedNs = 0);
        void CommitPendingNodeTransition(std::int32_t handle, std::string_view activeNode);
        void BeginFirstPersonFade(bool fadeIn, std::optional<float> durationOverride = std::nullopt);
        void EndFirstPersonFade(bool retiredWorld = false);
        RE::TESObjectARMO* ResolveEquippedHelmet() const;
        RE::TESObjectARMO* ResolveStandaloneHelmet() const;
        bool HasHelmetKeyword(const RE::TESObjectARMO& armor) const;
        bool HasSpacesuitBodyKeyword(const RE::TESObjectARMO& armor) const;
        RE::NiPointer<RE::NiAVObject> ResolveActorRoot() const;

        void LoadHelmetProfiles();
        void ResolveHelmetProfiles();
        std::optional<std::uint32_t> ResolveProfileForm(std::string_view form) const;
        const HelmetProfile& ResolveProfile(std::uint32_t formID) const;
        const HelmetModelFit* ResolveEquippedModelFit() const;
        static const HelmetModelFit* ResolveModelFit(RE::Actor* actor, RE::TESObjectARMO* helmet, bool female,
            HelmetModelFit& storage, bool& disabled, bool& verified, bool& pending, bool& solved);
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
        void TickStowHandoff(double nowSeconds, bool loading = false);
        void CancelStowHandoff() { m_stowHandoffPhase = StowHandoffPhase::Inactive; }
        void BeginPickupBlend(const RE::NiPointer<RE::NiAVObject>& prop,
                              const RE::NiPointer<RE::NiAVObject>& root,
                              const RE::NiTransform& targetLocal);
        void TickPickupBlend(double nowSeconds, bool loading);
        void CancelPickupBlend();
        void ResetStowRetry(std::uint32_t form) { m_stowedRetryHelmetForm = form; m_stowedRetryFrames = 0; }
        bool UseBeltTetherFor(std::uint32_t helmetForm) const;
        bool UseBeltClipRoutes() const;
        std::array<float, 3> ResolveBeltTetherReachDelta();
        void SelectSceneGrip(bool removal, bool starting);
        RE::NiAVObject* ThirdPersonCarrier(const RE::NiPointer<RE::NiAVObject>& root) const;
        void RefreshTetherLayout(bool force = false);
        RE::NiAVObject* ResolveTetherBone(RE::NiAVObject& root, BeltSkinBone bone);
        BeltTetherLayout ResolveLiveTetherLayout(const RE::NiPointer<RE::NiAVObject>& root, RE::NiAVObject* hipsNode = nullptr);
        bool EnsureTether(bool loading = false);
        bool AttachTether(const RE::NiPointer<RE::NiAVObject>& root, bool loading = false);
        void StashTether();
        bool DetachTether();
        void ClearTetherBinding();
        bool DestroyTether();
        void DiscardTether();
        void BeginTetherUnstowPull();
        void HandleTetherUnclipCue();
        void EndTetherStrapTracking();
        bool SyncTetherVisualSubtree(const RE::NiPointer<RE::NiAVObject>& root,
                                     const BeltTetherLayout& layout,
                                     float strapOutRad,
                                     float strapTanRad);
        void TickBeltTether(const RE::NiPointer<RE::NiAVObject>& root, double nowSeconds, bool loading);

        LiveSettings m_settings;
        RE::NiPointer<RE::Actor> m_actor;
        std::uint32_t m_actorFormID{ kPlayerFormID };
        OSF::API::IOSFSceneAPI* m_osf{};
        mutable const OSF::API::OSFEngineAPI* m_engine{};

        HelmetPolicyCadence m_policyCadence;
        std::uint64_t m_legacyMigrationEpoch{};
        std::uint32_t m_vanillaMask{};
        HelmetMaskOverride m_activeOverride{ HelmetMaskOverride::None };
        std::optional<bool> m_vanillaSealed; // Null when this frame's sample is unavailable.
        bool m_atmosphereSafe{};
        bool m_canHideHelmet{};
        bool m_suitShown{ true }; // Vanilla/mod spacesuit body bit (0x01) from ComputeApparelVisibilityMask.
        bool m_releasingPresentation{};
        bool m_apparelRefreshPending{};
        bool m_observedVisualSealed{ true };
        bool m_lastVisualSealed{ true };
        // Engaged 0 means a completed scan found no helmet.
        mutable std::optional<std::uint32_t> m_equippedHelmetForm;
        mutable const HelmetProfile* m_equippedProfile{};
        mutable bool m_equippedSpacesuitBody{};
        mutable bool m_equippedSuitContainer{};
        mutable bool m_equippedSkinnedGround{};
        mutable std::optional<WornHelmet> m_wornHelmet;
        mutable RE::NiPointer<RE::NiAVObject> m_preparedShell;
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
        mutable std::optional<bool> m_equippedCarriableCache;
        bool m_samplingFrame{};
        mutable std::optional<RE::NiPointer<RE::NiAVObject>> m_frameRoot;
        mutable RE::BSTSmartPointer<RE::TBO_InstanceData> m_equippedHelmetInstance;
        RE::BSTSmartPointer<RE::TBO_InstanceData> m_proxyHelmetInstance;
        SceneOwnership m_sceneOwnership;
        std::string m_activeNodeId;
        bool m_leftHand{}; // Third-person hand locked for the entire scene, including redirects.
        struct PendingNodeTransition
        {
            enum class Kind : std::uint8_t { HoldRelease, Redirect, PerspectiveSwitch };
            Kind kind{ Kind::Redirect };
            std::int32_t handle{};
            std::string targetNode; // Empty when Navigate("stow") lets OSF pick the edge target.
            bool firstPersonTarget{};
            bool updateGrip{};
            bool removeGrip{};
            bool applySpeed{};
            float scaledSpeed{ 1.0F };
            bool commitVariationChoice{};
            HelmetEquip committedStyle{ HelmetEquip::Lin };
            double variationCommitTime{};
            bool resetAudio{};
            RedirectAudioCue audioCue{ RedirectAudioCue::None };
            bool armFirstPersonStowAudio{};
            bool armThirdPersonHoldAudioCut{};
            bool recoverFirstPersonFade{};
            bool armPendingFirstPersonFadeOut{};
            float pendingFirstPersonFadeDuration{ FirstPerson::kBrowSweepFadeOutSeconds };
            bool applyMissedHairFadeOut{};
            float missedHairFadeDuration{ 0.0F };

            [[nodiscard]] bool Matches(std::int32_t eventHandle, std::string_view eventNode) const noexcept
            {
                return handle == eventHandle && (targetNode.empty() || eventNode == targetNode);
            }
        };
        std::optional<PendingNodeTransition> m_pendingNodeTransition;
        RE::NiPointer<RE::NiAVObject> m_appearanceSceneProp;
        std::uintptr_t m_wornHandRoot{};
        bool m_wornHandFirstPerson{};
        bool m_activeFirstPersonScene{};
        std::uint64_t m_firstPersonAudioChannel{};
        std::uint64_t m_actorAudioChannel{};
        bool m_actorAudioBound{};
        ExposureAudioTracker m_exposureTracker{};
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
        Util::OwnedRigCache m_firstPersonPropRigCache{};
        std::vector<RE::NiPointer<RE::NiAVObject>> m_firstPersonPropObjects;
        bool m_firstPersonScaleGuarded{};
        float m_firstPersonRestoredScale{ 1.0F };
        bool m_pendingFirstPersonFadeOut{};
        float m_pendingFirstPersonFadeDuration{ FirstPerson::kBrowSweepFadeOutSeconds };
        HelmetEquip m_activeEquipStyle{ HelmetEquip::Lin };
        HelmetVariation& m_variation;

        HairVisibility m_hairVisibility;
        HeadlampPolicy m_headlampPolicy;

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
        double m_stowHandoffStarted{};
        StowHandoffLerp m_stowHandoffLerp{}; // Precomputed origin/target in the stow parent's space.
        struct PickupBlend
        {
            RE::NiPointer<RE::NiAVObject> prop;
            RE::NiPointer<RE::NiAVObject> parent;
            StowHandoffLerp lerp{};
            double started{};
            bool active{};
        };
        PickupBlend m_pickupBlend{};
        Util::OwnedRigCache m_pickupBlendRigCache{};
        RE::NiPointer<RE::NiAVObject> m_proxy;
        RE::NiPointer<RE::NiAVObject> m_proxyActorRoot;
        Util::OwnedRigCache m_proxyRigCache{};
        std::uint32_t m_proxyHelmetForm{};
        std::string m_proxyWornPath;
        ProxyLocation m_proxyLocation{ ProxyLocation::Detached };
        RE::NiPointer<RE::NiAVObject> m_proxyTarget;
        std::string m_proxyTargetName;

        // Grounded belt carabiner / quickdraw tether hardware + damped pendulum.
        BeltTetherLayout m_tetherLayout{};
        TetherPendulum m_tetherPendulum{};
        double m_tetherLastTick{};
        bool m_tetherHasTick{};
        bool m_tetherLayoutReady{};
        bool m_tetherSuitDirty{ true };
        bool m_waitingForSuitMeasure{};
        std::uint64_t m_completedSuitMeasures{};
        bool m_tetherLoadFailed{};
        bool m_tetherWasLoaded{};
        bool m_tetherAnchorDirty{ true };
        std::uint32_t m_tetherSuitForm{};
        std::uint32_t m_tetherHelmetForm{};
        std::string m_tetherFitId;
        std::array<float, 3> m_tetherReleaseOffsetInHips{};
        double m_tetherReleaseStarted{};
        bool m_tetherReleaseActive{};
        TetherStrapTrackMode m_tetherStrapTrack{ TetherStrapTrackMode::None };
        struct TetherApproachSample
        {
            BeltTetherReleaseState pose{};
            double time{};
            bool valid{};
        };
        TetherApproachSample m_tetherApproachPrev{};
        TetherApproachSample m_tetherApproachCurr{};
        RE::NiPointer<RE::NiAVObject> m_tether;
        RE::NiPointer<RE::NiAVObject> m_tetherPivot;
        Util::OwnedRigCache m_tetherRigCache{};
        std::array<RE::NiPointer<RE::NiAVObject>, kBeltSkinBoneCount> m_tetherSkinBones{};
        std::array<bool, kBeltSkinBoneCount> m_tetherSkinBoneLookedUp{};
        ProxyLocation m_tetherLocation{ ProxyLocation::Detached };
        // Cached environment gravity and dirty/sleep state to avoid redundant scene-graph writes & pendulum steps at rest.
        TetherEnvironment m_tetherEnvCache{};
        std::uint32_t m_tetherEnvCell{};
        double m_tetherEnvSampledAt{};
        bool m_tetherEnvValid{};
        bool m_tetherVisualSynced{};
        ModelPlacement m_tetherLastWrittenAnchor{};
        float m_tetherLastStrapOut{};
        float m_tetherLastStrapTan{};
        bool m_tetherProxySynced{};
        TetherPose m_tetherLastWrittenPose{};
        bool m_tetherLastReleaseActive{};
        bool m_tetherSleepRefValid{};
        std::array<float, 3> m_tetherLastActorLoc{};
        std::array<float, 3> m_tetherLastHipsPos{};
        std::array<float, 9> m_tetherLastHipsRot{};
        std::array<float, 3> m_tetherLastPivotPos{};
        std::array<float, 9> m_tetherLastAnchorRot{};
        float m_tetherLastThighRear{};
        float m_tetherLastThighFwd{};
        float m_tetherLastMinOut{};
        float m_tetherLastGravityG{ 1.0F };
        std::array<std::array<float, 3>, kBeltSkinBoneCount> m_tetherLastSkinPos{};
        std::array<std::array<float, 9>, kBeltSkinBoneCount> m_tetherLastSkinRot{};
        std::array<bool, kBeltSkinBoneCount> m_tetherLastSkinValid{};
        std::array<float, 3> m_tetherLastThighAxis{};
        bool m_tetherLastThighAxisValid{};
    };
}
