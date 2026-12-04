#pragma once

#include "Core/LiveSettings.h"
#include "Core/EnvironmentEvidenceTracker.h"
#include "Core/HelmetPresentation.h"
#include "Core/HelmetPolicyCadence.h"
#include "Core/HelmetProfiles.h"
#include "Core/HelmetModelFits.h"
#include "Core/HelmetFitCatalog.h"
#include "Core/Runtime.h"
#include "Core/SceneOwnership.h"
#include "Core/HelmetVariation.h"
#include "Integration/HairVisibility.h"
#include "Integration/OSFSceneAPI.h"

#include <chrono>
#include <optional>
#include <utility>

namespace OSF::API { struct OSFEngineAPI; }

namespace SuitProtocol
{
    // Quit and reset tear the world down under us; no engine write may start then.
    bool EngineMutationBlocked() noexcept;

    // The engine side of the protocol. Every method runs in OSF Animation's
    // verified frame drain or a synchronous scene callback from it.
    class StarfieldRuntime final : public IRuntime
    {
    public:
        StarfieldRuntime(const LiveSettings& settings, bool gameVersionVerified, HelmetVariation& variation, RE::Actor* actor = nullptr);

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
        void ApplySettings(const LiveSettings& live);
        BehaviorMode Mode() const { return m_settings.mode; }

        // OSF Animation.
        bool AnimationAvailable() { return SceneAPI() != nullptr; }
        std::int32_t CurrentActorScene() override;
        std::uint64_t RegisterSceneEventCallback(OSF::API::OSFSceneEventCallback callback, void* context, std::int32_t sceneFilter,
            std::int32_t eventMask);
        std::int32_t StartTransition(const Request& request) override;
        std::int32_t StartHelmetHold() override;
        void StopTransition(std::int32_t handle) override;
        float SceneSpeed(std::int32_t handle) const override;
        bool SetSceneSpeed(std::int32_t handle, float speed) override;
        // A true result routes this actor's event to its protocol.
        bool HandleHelmetSceneEvent(const OSF::API::OSFSceneEvent& event, bool& needsReconcile);
        void ResetHelmetSceneAppearance();

        // Bound actor state.
        bool IsLoading() const;
        // Why the bound actor cannot start or continue helmet motion now; nullopt when free.
        std::optional<InterruptReason> TransitionBlocker(std::int32_t ownSceneHandle);
        std::optional<InterruptReason> TransitionBlocker(std::int32_t ownSceneHandle, bool loading);
        // Swimming and scripted-scene deferrals from the actor's own flag word.
        DeferralReason ReadBodyDeferral() const;
        EnvironmentIdentity ReadEnvironmentIdentity() const;
        std::optional<EnvironmentProbe> ProbeEnvironment(double now, const EnvironmentIdentity& previous, EnvironmentSampling sampling);
        struct DepartureDestination { std::uint32_t door{}, cell{}; EnvironmentClass environment{ EnvironmentClass::Unknown }; };
        DepartureDestination ProbeDepartureDestination(std::uint32_t doorID) const;
        DepartureDestination ProbeCockpitDestination() const;
        EnvironmentClass ProbeAirlockExterior(std::uint32_t doorID) const;
        bool InSafeAirlockInterior() const;
        void LogEnvironmentDiagnostics(const EnvironmentProbe& probe) const;

        // Equipped helmet. Cached until equipment events or world/load changes invalidate it.
        void InvalidateEquippedHelmet()
        {
            m_equippedHelmet.reset();
            m_equippedModelFit.reset();
            m_equippedModelFitDisabled = false;
            m_frameRoot.reset();
            m_policyCadence.Invalidate();
        }
        bool HasEquippedHelmet() const { return ResolveEquippedHelmet(); }
        bool HelmetPresentationExcluded() const override { return ResolveEquippedHelmet() && m_equippedStarbornSuit; }
        std::uint32_t EquippedHelmetForm() const;
        // Automatic motion plays only for helmets with a fitted profile.
        bool EquippedHelmetFitted() const;
        bool StudioCanAlign() const;
        bool StudioHipAvailable() const { return m_settings.helmetProxyEnabled && m_sceneGraphProxySupported; }
        const HelmetModelFit* StudioCurrentFit() const { return ResolveEquippedModelFit(); }
        void RefreshStudioAlignment();

        // Worn-helmet presentation through vanilla's own hide values.
        void RefreshHelmetPresentation();
        std::optional<float> RefreshHelmetPresentation(double now, bool forceConditions);
        void MaintainHelmetPresentation();
        std::optional<bool> VanillaSealed() const { return m_vanillaSealed; }
        bool VisualSealed() const override { return m_vanillaSealed ? m_observedVisualSealed : m_lastVisualSealed; }
        void SetVisualSealed(bool sealed) override;

        // Scalp-hair fade.
        void SetHairFade(float target, float seconds) override;
        void TickHairVisibility(bool loading);
        void ResetHairVisibilityForLoad() { m_hairVisibility.ResetForLoad(); }

        // Stowed helmet proxy.
        void SetStowedHelmetVisible(bool visible) override;
        void BeginStowedHelmetHandoff() override;
        void TickProxyMaintenance(bool loading);
        // Releases the stow clone entirely; also the diagnostic "clear" command.
        void DestroyProxy();
        void ResetProxyForLoad();

        void Notify(std::string_view message) override;
        void LogHelmetDiagnostics() const;

    private:
        friend class ActorFrame;
        DepartureDestination ClassifyDepartureReference(RE::TESObjectREFR* reference) const;
        EnvironmentClass ClassifyExteriorReference(RE::TESObjectREFR* reference, RE::TESObjectCELL* cell) const;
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

        OSF::API::IOSFSceneAPI* SceneAPI(); // Null until OSF Animation is ready.
        const OSF::API::OSFEngineAPI* EngineAPI() const;
        std::int32_t StartActorScene(const char* scene);
        void ApplySceneHelmetAppearance(RE::Actor* actor, std::int32_t sceneHandle, bool restoreIdentity = false);
        // A hide value, or nullopt when the read faulted because the engine was rebuilding its cache.
        std::optional<float> ReadHideActorValue(RE::Actor& actor, RE::ActorValueInfo& value) const;
        RE::TESObjectARMO* ResolveEquippedHelmet() const;
        RE::TESObjectARMO* ResolveStandaloneHelmet() const;
        bool HasHelmetKeyword(const RE::TESObjectARMO& armor) const;
        RE::NiPointer<RE::NiAVObject> ResolveActorRoot() const;

        void LoadHelmetProfiles();
        void ResolveHelmetProfiles();
        // Opt-in content poll; reloads and re-places a live stow when it changed.
        // Live profiles.json reload: test-hook builds only, a no-op in production.
        void PollHelmetProfilesFile();
        bool HelmetProfilesFileChanged(std::string& text);
        void ReapplyProxyPlacement();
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
        void ResetStowRetry(std::uint32_t form) { m_stowedRetryHelmetForm = form; m_stowedRetryFrames = 0; }

        LiveSettings m_settings;
        RE::NiPointer<RE::Actor> m_actor;
        bool m_gameVersionVerified{};
        OSF::API::IOSFSceneAPI* m_osf{};
        mutable const OSF::API::OSFEngineAPI* m_engine{};

        // Vanilla forms, all present after a successful Initialize.
        RE::ActorValueInfo* m_hideHelmetAV{};
        RE::ActorValueInfo* m_forceHideHelmetAV{};
        RE::ActorValueInfo* m_showSuitAV{};
        RE::ActorValueInfo* m_forceHideSuitAV{};
        RE::TESConditionItem* m_suitCosmeticAllowedItem{};
        RE::TESConditionItem* m_wornSuitItem{};
        RE::TESConditionItem* m_helmetBreathableItem{};
        RE::TESConditionItem* m_helmetHazardItem{};
        // Optional forms; their absence only weakens detection.
        RE::BGSKeyword* m_notSealedEnvironmentKeyword{};
        RE::BGSKeyword* m_airlockInteriorKeyword{};
        RE::BGSConditionForm* m_breathableAtmosphereCondition{};
        RE::BGSKeyword* m_spacesuitHelmetKeyword{};
        RE::BGSKeyword* m_spacesuitBodyKeyword{};
        RE::BGSKeyword* m_starbornManufacturer{};
        RE::BGSKeyword* m_helmetKeyword{};

        HelmetPresentation m_presentation;
        HelmetPolicyCadence m_policyCadence;
        HelmetPolicyCadence m_environmentProbeCadence;
        HelmetPresentation::Values m_presentationValues;
        bool m_forceHideSuit{};
        std::uint64_t m_presentationEpoch{};
        std::optional<std::pair<std::uint32_t, std::uint64_t>> m_published; // Last stored snapshot and epoch.
        std::optional<bool> m_vanillaSealed; // Null when this frame's sample is unavailable.
        bool m_canHideHelmet{};
        bool m_companionSuitAllowed{ true };
        bool m_suitOverrideChanged{};
        bool m_releasingPresentation{};
        bool m_apparelRefreshPending{};
        bool m_observedVisualSealed{ true };
        bool m_lastVisualSealed{ true };
        mutable std::optional<bool> m_hideValueFastPath; // Cached-value reads verified for this runtime.
        mutable std::uint32_t m_hideValueFaults{};
        // Engaged nullptr means a completed scan found no helmet.
        mutable std::optional<RE::TESObjectARMO*> m_equippedHelmet;
        mutable bool m_equippedSuitContainer{};
        mutable bool m_equippedStarbornSuit{};
        mutable std::optional<const HelmetModelFit*> m_equippedModelFit;
        mutable HelmetModelFit m_authoredModelFit{};
        mutable std::uint64_t m_fitRevision{};
        mutable bool m_equippedModelFitDisabled{};
        mutable bool m_equippedModelFemale{};
        bool m_samplingFrame{};
        mutable std::optional<RE::NiPointer<RE::NiAVObject>> m_frameRoot;
        mutable RE::BSTSmartPointer<RE::TBO_InstanceData> m_equippedHelmetInstance;
        RE::BSTSmartPointer<RE::TBO_InstanceData> m_proxyHelmetInstance;
        SceneOwnership m_sceneOwnership;
        RE::NiPointer<RE::NiAVObject> m_appearanceSceneProp;
        HelmetVariation& m_variation;

        HairVisibility m_hairVisibility;

        bool m_sceneGraphProxySupported{};
        // Initialized by the player before follower enrollment. Only the game thread accesses these.
        inline static HelmetProfileSet s_profiles;
        inline static HelmetFitCatalog s_modelFits;
        inline static std::unordered_map<std::uint32_t, const HelmetProfile*> s_resolvedProfiles;
        inline static std::uint64_t s_profileRevision{};
        std::uint64_t m_appliedProfileRevision{};
        static constexpr std::string_view kHelmetProfilesFile{ "Data/SFSE/Plugins/SuitProtocol/profiles.json" };
        static constexpr std::string_view kHelmetFitsDirectory{ "Data/SFSE/Plugins/SuitProtocol/HelmetFits" };
        // Live-reload watch state; used only by test-hook builds.
        std::size_t m_profilesHash{};
        bool m_profilesFilePresent{};
        bool m_profilesWatchPrimed{};
        std::uint16_t m_profilesPollCountdown{};
        bool m_stowedHelmetDesired{};
        std::uint16_t m_stowedRetryFrames{};
        std::uint32_t m_stowedRetryHelmetForm{};
        // Consecutive gameplay clone/attach failures for one helmet form and
        // instance; cleared only when the clone is placed on the hip.
        static constexpr std::uint32_t kMaxProxyFailures{ 3 };
        std::uint32_t m_proxyFailures{};
        std::uint32_t m_proxyFailedForm{};
        RE::BSTSmartPointer<RE::TBO_InstanceData> m_proxyFailedInstance;
        StowHandoffPhase m_stowHandoffPhase{ StowHandoffPhase::Inactive };
        std::chrono::steady_clock::time_point m_stowHandoffStarted{};
        RE::NiTransform m_stowHandoffOrigin{}; // Already model-fitted, in the stow parent's space.
        RE::NiPointer<RE::NiAVObject> m_proxy;
        RE::NiPointer<RE::NiAVObject> m_proxyActorRoot;
        std::uint32_t m_proxyHelmetForm{};
        ProxyLocation m_proxyLocation{ ProxyLocation::Detached };
        RE::NiPointer<RE::NiAVObject> m_proxyTarget;
        std::string m_proxyTargetName;
    };
}
