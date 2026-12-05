#include "Integration/StarfieldRuntime.h"
#include "Integration/StarfieldRuntimeDetail.h"
#include "Integration/HelmetGripRuntime.h"
#include "Integration/FirstPersonHelmet.h"
#include "Integration/FirstPersonResources.h"
#include "Integration/RuntimeServiceTestHooks.h"
#include "Integration/PluginPaths.h"
#include "Core/HelmetScenes.h"
#include "Integration/PapyrusDispatch.h"
#include "Integration/PresentationPersistence.h"
#include "Integration/HelmetAppearance.h"
#include "Integration/HelmetModelSelection.h"
#include "Integration/CompanionApparel.h"
#include "Integration/OSFEngineAPI.h"

#include "RE/B/BSScriptUtil.h"
#include "RE/S/Script.h"
#include "Util/Clock.h"
#include "Util/FrameProfiler.h"
#include "Util/SceneGraph.h"
#include "Util/SceneGraphRead.h"

#include <bit>
#include "Core/Types.h"

namespace SuitProtocol
{
    namespace
    {
        using namespace RuntimeDetail;
        namespace Read = Util::GraphRead;

        constexpr RE::TESFormID kVanillaHideHelmetActorValueFormID = 0x000B120B;
        constexpr RE::TESFormID kForceHideHelmetActorValueFormID = 0x000B120D;
        constexpr RE::TESFormID kHelmetHideConditionFormID = 0x000B1208;
        constexpr RE::TESFormID kBreathableAtmosphereConditionFormID = 0x0020E1D9;
        // Companion suit presentation (NPC show-suit preference and settlement suppression).
        constexpr RE::TESFormID kShowSuitActorValueFormID = 0x000A73F8;
        constexpr RE::TESFormID kForceHideSuitActorValueFormID = 0x000B120E;
        constexpr RE::TESFormID kSuitCosmeticConditionFormID = 0x000E55E4;
        constexpr RE::TESFormID kHelmetWornSuitConditionFormID = 0x000BEA53;
        constexpr RE::TESFormID kArmorTypeSpacesuitHelmetFormID = 0x0023C7C1;
        constexpr RE::TESFormID kArmorTypeSpacesuitBodyFormID = 0x0023C7C0;
        constexpr RE::TESFormID kManufacturerStarbornFormID = 0x0035545C;
        // The non-playable Starborn suit without ManufacturerStarborn.
        constexpr RE::TESFormID kUnbrandedStarbornSuitFormID = 0x0022856E;
        constexpr RE::TESFormID kAirlockInsideActorsKeywordFormID = 0x00046614; // SQ_Airlock InsideActors alias keyword.
        constexpr std::uint32_t kHelmetSlotMask = 1U << (36U - 30U); // Biped slot 36.

        // 1.16.244 ARMA loader MOD2/MOD3 -> this+0x90/0xB8. Header comments
        // still say 0x88; the compiled layout includes the corrected TESObject base.
        static_assert(offsetof(RE::TESObjectARMA, bipedModel) == 0x90);

        RE::TESConditionItem* NextCondition(const RE::TESConditionItem* item)
        {
            return item ? item->next : nullptr;
        }

        bool EvaluateFor(RE::TESConditionItem& item, RE::TESObjectREFR* actor)
        {
            FrameProfiler::TestScope scope{ PerfZone::ConditionEvaluation };
            RE::ConditionCheckParams params{};
            params.actionRef.reset(actor);
            return item.IsTrue(params);
        }

        // Fault: the cache was being rebuilt. Miss: not cached or dirty, so the
        // engine recomputes it exactly as vanilla's own callers do.
        enum class CacheRead { Hit, Miss, Fault };

        // Mirrors the lock-free fast path of ActorValueOwner::GetActorValue
        // (ID 101589) for cached values, which include the render-only hide
        // value. An equipment change on a worker thread can rebuild the cache
        // while the frame drain reads it: the 2026-10-16 crash faulted at
        // Starfield.exe+197775F on the entry array during a helmet+weapon
        // equip. The cache reads go through SEH; a fault keeps the last state.
        CacheRead ReadCachedActorValue(const RE::Actor& actor, const RE::ActorValueInfo& info, float& value)
        {
            using Cache = RE::ActorValueCache;
            if (!(info.cacheFlags & RE::ActorValueInfo::kValueCached) || info.valueCacheIndex < 0) return CacheRead::Miss;
            const auto process = reinterpret_cast<std::uintptr_t>(actor.currentProcess);
            if (!process) return CacheRead::Miss;
            std::uintptr_t cache{}, entries{};
            std::uint32_t bits{}, dirty{};
            if (!Read::Pointer(process + offsetof(RE::AIProcess, actorValueCache), cache)) return CacheRead::Fault;
            if (!cache) return CacheRead::Miss;
            const auto entry = static_cast<std::uintptr_t>(info.valueCacheIndex) * sizeof(Cache::Entry);
            if (!Read::Pointer(cache + offsetof(Cache, entries), entries) || !entries ||
                !Read::U32(entries + entry + offsetof(Cache::Entry, value), bits) ||
                !Read::U32(entries + entry + offsetof(Cache::Entry, dirty), dirty)) return CacheRead::Fault;
            if (dirty & 0xFF) return CacheRead::Miss;
            value = std::bit_cast<float>(bits);
            // A rebuilt array can briefly hold anything; the hide value is only ever 0 or 1.
            return std::isfinite(value) && value >= -0.01F && value <= 1.01F ? CacheRead::Hit : CacheRead::Fault;
        }

        template <class T>
        T* LookupForm(RE::TESFormID formID)
        {
            return formID ? RE::TESForm::LookupByID<T>(formID) : nullptr;
        }

        bool IsMenuOpen(const RE::BSFixedString& name)
        {
            auto* ui = RE::UI::GetSingleton();
            return ui && ui->IsMenuOpen(name);
        }

        const char* FormEditorID(const RE::TESForm* form)
        {
            const char* editorID = form ? form->GetFormEditorID() : nullptr;
            return editorID && *editorID ? editorID : "<none>";
        }

        // The engine accessor, not PlayerCharacter's declared location member,
        // which overlaps unrelated runtime data in the current layout.
        RE::BGSLocation* ResolveCurrentLocation(RE::TESObjectREFR* reference)
        {
            return reference ? reference->GetCurrentLocation() : nullptr;
        }

        EnvironmentIdentity IdentityOf(const RE::Actor& actor, const RE::BGSLocation* location, const RE::TESObjectREFR* ship)
        {
            return {
                .cellFormID = actor.parentCell ? actor.parentCell->formID : 0,
                .locationFormID = location ? location->formID : 0,
                .shipFormID = ship ? ship->formID : 0
            };
        }

        bool HasKeywordInLocationHierarchy(RE::BGSLocation* location, RE::BGSKeyword* keyword)
        {
            if (!keyword) return false;
            // Location parent chains are expected to be shallow. The cap also
            // protects diagnostics/classification from malformed mod data.
            for (int depth = 0; location && depth < 32; ++depth) {
                if (location->HasKeyword(keyword)) return true;
                auto* parent = location->parentLocation.get();
                if (parent == location) break;
                location = parent;
            }
            return false;
        }

    }

    bool EngineMutationBlocked() noexcept
    {
        auto* main = RE::Main::GetSingleton();
        return !main || main->quitGame || main->resetGame;
    }

    StarfieldRuntime::StarfieldRuntime(const LiveSettings& settings, HelmetVariation& variation, RE::Actor* actor) :
        m_settings(settings), m_actor(actor), m_variation(variation)
    {}

    RE::Actor* StarfieldRuntime::GetActor() const
    {
        return m_actor ? m_actor.get() : RE::PlayerCharacter::GetSingleton();
    }

    std::uint32_t StarfieldRuntime::ActorFormID() const
    {
        return m_actor ? m_actor->formID : kPlayerFormID;
    }

    bool StarfieldRuntime::ReleasePresentation()
    {
        if (EngineMutationBlocked()) return false;
        RefreshHelmetPresentation();
        if (!m_vanillaSealed) return false;
        SetVisualSealed(*m_vanillaSealed);
        m_hairVisibility.Release(false);
        SetStowedHelmetVisible(false);
        DestroyProxy();
        if (m_proxy || m_apparelRefreshPending || m_presentation.Snapshot()) return false;
        Grip::Clear(ActorFormID());
        return true;
    }

    void StarfieldRuntime::DiscardRetiredWorld()
    {
        // No traversal, detach or AV restoration in a replaced world.
        Grip::Clear(ActorFormID());
        ResetHelmetSceneAppearance();
        m_hairVisibility.Release(true);
        m_apparelRefreshPending = false;
        DiscardProxy();
        ForgetProxyFailures();
        InvalidateEquippedHelmet();
        m_equippedHelmetInstance.reset();
    }

    bool StarfieldRuntime::Initialize()
    {
        m_hideHelmetAV = RE::TESForm::LookupByID<RE::ActorValueInfo>(kVanillaHideHelmetActorValueFormID);
        m_forceHideHelmetAV = RE::TESForm::LookupByID<RE::ActorValueInfo>(kForceHideHelmetActorValueFormID);
        const auto* hideCondition = RE::TESForm::LookupByID<RE::BGSConditionForm>(kHelmetHideConditionFormID);
        if (!m_hideHelmetAV || !m_forceHideHelmetAV || !hideCondition) {
            REX::ERROR("[Runtime] vanilla helmet presentation forms missing");
            return false;
        }
        // Starfield.esm B1208: GetValue(B120B)==1 AND
        // EvaluateConditionForm(B1205)==0 AND EvaluateConditionForm(11F365)==0.
        m_helmetBreathableItem = NextCondition(hideCondition->conditions.head);
        m_helmetHazardItem = NextCondition(m_helmetBreathableItem);
        if (!m_helmetBreathableItem || !m_helmetHazardItem) {
            REX::ERROR("[Runtime] vanilla helmet conditions missing; presentation disabled");
            return false;
        }

        if (m_actor) {
            m_showSuitAV = RE::TESForm::LookupByID<RE::ActorValueInfo>(kShowSuitActorValueFormID);
            m_forceHideSuitAV = RE::TESForm::LookupByID<RE::ActorValueInfo>(kForceHideSuitActorValueFormID);
            const auto* cosmetic = RE::TESForm::LookupByID<RE::BGSConditionForm>(kSuitCosmeticConditionFormID);
            const auto* helmet = RE::TESForm::LookupByID<RE::BGSConditionForm>(kHelmetWornSuitConditionFormID);
            // Starfield.esm forms: show-suit preference AND no settlement
            // suppression; the helmet also requires an equipped spacesuit.
            // Reuse the native predicates, including their complete nested rules.
            m_suitCosmeticAllowedItem = cosmetic ? NextCondition(cosmetic->conditions.head) : nullptr;
            m_wornSuitItem = helmet ? NextCondition(NextCondition(NextCondition(helmet->conditions.head))) : nullptr;
            if (!m_showSuitAV || !m_forceHideSuitAV || !m_suitCosmeticAllowedItem || !m_wornSuitItem) {
                REX::ERROR("[Runtime] NPC suit visibility forms missing; companion disabled");
                return false;
            }
        }

        m_spacesuitHelmetKeyword = LookupForm<RE::BGSKeyword>(kArmorTypeSpacesuitHelmetFormID);
        m_spacesuitBodyKeyword = LookupForm<RE::BGSKeyword>(kArmorTypeSpacesuitBodyFormID);
        m_starbornManufacturer = LookupForm<RE::BGSKeyword>(kManufacturerStarbornFormID);
        m_helmetKeyword = LookupEditorID<RE::BGSKeyword>("ArmorTypeHelmet");
        if (!m_spacesuitHelmetKeyword && !m_helmetKeyword) {
            REX::WARN("[Runtime] helmet keywords were not found; equipped-helmet detection will use biped slots only");
        } else {
            REX::INFO("[Runtime] helmet keywords resolved: spacesuit={}, generic={}", m_spacesuitHelmetKeyword != nullptr, m_helmetKeyword != nullptr);
        }

        m_notSealedEnvironmentKeyword = LookupEditorID<RE::BGSKeyword>("ENV_Loc_NotSealedEnvironment");
        m_airlockInteriorKeyword = LookupForm<RE::BGSKeyword>(kAirlockInsideActorsKeywordFormID);
        m_breathableAtmosphereCondition = LookupEditorID<RE::BGSConditionForm>("ENV_CND_NotSealedLocationDoorScript_BreathableAtmosphere");
        // CNDF records are not consistently present in the runtime editor-ID
        // index. This Starfield.esm FormID is the verified outer condition
        // whose single CTDA delegates to the complete atmosphere test.
        if (!m_breathableAtmosphereCondition) {
            m_breathableAtmosphereCondition = RE::TESForm::LookupByID<RE::BGSConditionForm>(kBreathableAtmosphereConditionFormID);
        }
        if (!m_notSealedEnvironmentKeyword || !m_breathableAtmosphereCondition) {
            REX::WARN("[Environment] vanilla forms incomplete: not-sealed keyword={} atmosphere condition={}",
                m_notSealedEnvironmentKeyword != nullptr, m_breathableAtmosphereCondition != nullptr);
        } else {
            REX::INFO("[Environment] vanilla not-sealed keyword {:08X} and atmosphere condition {:08X} resolved",
                m_notSealedEnvironmentKeyword->formID, m_breathableAtmosphereCondition->formID);
        }

        std::string sceneGraphStatus;
        m_sceneGraphProxySupported = Util::EnsureResolved(&sceneGraphStatus);
        if (!m_sceneGraphProxySupported && m_settings.helmetProxyEnabled) REX::ERROR("[Proxy] disabled: {}", sceneGraphStatus);

        if (!m_actor) {
            std::string fitsError;
            if (!s_modelFits.LoadDirectory(PluginPaths::HelmetFits(), fitsError)) {
                REX::WARN("[HelmetFit] external corrections were not loaded: {}", fitsError);
            } else {
                REX::INFO("[HelmetFit] loaded {} external model pairs from '{}'", s_modelFits.Size(), PluginPaths::HelmetFits().string());
            }
            // Explicit profiles also decide which helmets can animate with hip display off.
            LoadHelmetProfiles();
        }
        m_appliedProfileRevision = s_profileRevision;
        SceneAPI();
        m_lastVisualSealed = VisualSealed();
        REX::INFO("[Runtime] render-only helmet actor value resolved to {:08X}", m_hideHelmetAV->formID);
        return true;
    }

    // Live-apply of the OSF-Settings-owned subset. Most fields are read per use;
    // the proxy toggle is edge-triggered and would leave the stow wrong without
    // explicit handling.
    void StarfieldRuntime::ApplySettings(const LiveSettings& live)
    {
        m_policyCadence.Invalidate();
        const bool proxyWas = m_settings.helmetProxyEnabled;
        static_cast<LiveSettings&>(m_settings) = live;
        if (proxyWas && !m_settings.helmetProxyEnabled) {
            // m_stowedHelmetDesired is kept so re-enabling restores the stow
            // without a reconcile; EnsureProxy refuses while the flag is off.
            DestroyProxy();
            ForgetProxyFailures();
            m_stowedRetryFrames = 0;
        }
    }

    OSF::API::IOSFSceneAPI* StarfieldRuntime::SceneAPI()
    {
        if (!m_osf && (m_osf = OSF::API::RequestSceneAPI())) {
            REX::INFO("[Runtime] OSF Animation native scene API connected (ABI {:#x})", m_osf->GetInterfaceVersion());
        }
        return m_osf && m_osf->IsReady() ? m_osf : nullptr;
    }

    std::int32_t StarfieldRuntime::CurrentActorScene()
    {
        auto* osf = SceneAPI();
        auto* actor = GetActor();
        const auto scene = osf && actor ? osf->GetSceneForActor(actor) : 0;
        return scene || m_actor ? scene : FirstPersonHelmet::CurrentHandle();
    }

    std::uint64_t StarfieldRuntime::RegisterSceneEventCallback(OSF::API::OSFSceneEventCallback callback, void* context,
        std::int32_t sceneFilter, std::int32_t eventMask)
    {
        auto* osf = SceneAPI();
        return osf ? osf->RegisterSceneEventCallback(callback, context, sceneFilter, eventMask) : 0;
    }

    std::int32_t StarfieldRuntime::StartActorScene(const char* scene)
    {
        auto* osf = SceneAPI();
        auto* actor = GetActor();
        const auto* helmet = ResolveStandaloneHelmet();
        if (!osf || !actor || !helmet || !ResolveProfile(helmet->formID).SupportsProxy()) return 0;

        OSF::API::OSFStartOptions options;
        options.fadeMode = 0;
        options.followActorMode = 1;
        options.sceneControlsMode = 0;
        options.playerInputLockMode = 0;
        std::copy_n("none", 5, options.camera);
        options.speed = 1.0F;
        options.blendIn = 0.25F;

        RE::Actor* actors[]{ actor };
        std::int32_t handle{};
        m_appearanceSceneProp.reset();
        m_sceneOwnership.BeginStart();
        m_frameRoot.reset();
        {
            FrameProfiler::Scope scope{ PerfZone::SceneStart };
            handle = osf->StartScene(actors, 1, scene, options);
        }
        m_frameRoot.reset();
        m_sceneOwnership.EndStart(handle);
        REX::INFO("[Runtime] OSF scene '{}' -> handle {:#010x} actor={:08X}", scene, handle, actor->formID);
        return handle;
    }

    void StarfieldRuntime::ResetHelmetSceneAppearance()
    {
        m_sceneOwnership.Reset();
        m_appearanceSceneProp.reset();
    }

    bool StarfieldRuntime::HandleHelmetSceneEvent(const OSF::API::OSFSceneEvent& event, bool& needsReconcile)
    {
        auto* actor = GetActor();
        if (!actor || (event.actor && event.actor != actor)) return false;
        m_frameRoot.reset(); // A synchronous cue can arrive after apparel or actor 3D was unloaded.
        if (IsLoading() || !ActorLoaded()) {
            if (m_sceneOwnership.Owns(event.sceneHandle)) needsReconcile = true;
            return false;
        }
        if (!m_sceneOwnership.Accepts(event.sceneHandle, true,
            [&] { return m_osf ? m_osf->GetSceneForActor(actor) : 0; })) return false;
        if (HelmetPresentationExcluded()) {
            needsReconcile = true;
            return false;
        }
        RefreshHelmetPresentation(); // Accepted synchronous cues can write before the next actor frame.
        m_frameRoot.reset(); // Native scene work may rebuild apparel synchronously.
        if (event.eventType == OSF::API::SceneEventType::kSceneEnd) {
            ResetHelmetSceneAppearance();
        } else if (event.eventType == OSF::API::SceneEventType::kCue && event.cue &&
            std::string_view{ event.cue } == "suitprotocol.helmet.apply_appearance") {
            ApplySceneHelmetAppearance(actor, event.sceneHandle);
        }
        return true;
    }

    void StarfieldRuntime::ApplySceneHelmetAppearance(RE::Actor* actor, std::int32_t sceneHandle, bool restoreIdentity)
    {
        const auto* fit = ResolveEquippedModelFit();
        if ((!fit && !restoreIdentity) || EngineMutationBlocked() || !m_osf || m_osf->GetSceneForActor(actor) != sceneHandle) return;
        const auto root = ResolveActorRoot();
        auto* carrier = root ? root->GetObjectByName(RE::BSFixedString("R_AnimObject1")) : nullptr;
        std::vector<RE::NiPointer<RE::NiAVObject>> objects;
        if (!carrier || !Util::CollectObjects(carrier, objects)) return;
        RE::NiPointer<RE::NiAVObject> prop;
        for (const auto& object : objects) {
            if (std::string_view{ object->name.c_str() ? object->name.c_str() : "" } != "OSF_SceneProp") continue;
            if (prop) { REX::WARN("[HelmetAppearance] ambiguous scene props; skipping"); return; }
            prop = object;
        }
        if (!prop) return;
        // Every attach resets OSF's local transform, even for the same object.
        // Every built-in scene attaches at identity. Rebuild from identity
        // on every cue, never from the already-corrected local transform.
        ApplyTransform(*prop, ProxyAttachment{}, fit);
        std::string error;
        if (!Util::UpdateOwnedVisual(prop.get(), root.get(), &error)) {
            REX::WARN("[HelmetFit] scene prop update failed: {}", error);
        } else {
            REX::INFO("[HelmetFit] scene {:#010x} applied {} actor={:08X}", sceneHandle, fit ? fit->id : "identity", actor->formID);
        }
        // Material swaps mutate the clone once; a reattach only needs the fit.
        if (prop.get() != m_appearanceSceneProp.get() &&
            ApplyHelmetAppearance(prop.get(), ResolveEquippedHelmet(), m_equippedHelmetInstance.get())) m_appearanceSceneProp = prop;
    }

    std::int32_t StarfieldRuntime::StartTransition(const Request& request)
    {
        const bool equip = IsSealed(request.target);
        if (!m_actor && !request.fromHelmetHold && FirstPersonHelmet::Available(equip) && EquippedHelmetCarriable() &&
            FirstPersonHelmet::HasModelSlot(*ResolveStandaloneHelmet())) {
            const auto alignment = AlignHelmetPlacement(ProxyAttachment{}, ResolveEquippedModelFit());
            return FirstPersonHelmet::Start(equip, ResolveStandaloneHelmet(), m_equippedHelmetInstance.get(),
                TransformFromPlacement(alignment));
        }
        Grip::Select(GetActor(), ResolveStandaloneHelmet(), !equip);
        if (equip) {
            const auto actor = ActorFormID();
            const auto now = Util::NowSeconds();
            const auto choice = m_variation.ChooseEquip(actor, now);
            const auto* scene = HelmetScenes::Equip(choice, request.fromHelmetHold);
            const auto handle = StartActorScene(scene);
            if (handle) m_variation.CommitEquip(actor, choice, now);
            return handle;
        }
        return StartActorScene(HelmetScenes::Remove(request.kind == RequestKind::Manual));
    }

    std::int32_t StarfieldRuntime::StartHelmetHold()
    {
        if (!ResolveEquippedHelmet()) {
            REX::INFO("[Runtime] helmet hold unavailable: no equipped helmet");
            return 0;
        }
        return StartActorScene(HelmetScenes::Hold);
    }

    void StarfieldRuntime::StopTransition(std::int32_t handle)
    {
        if (!m_actor && handle < 0) {
            FirstPersonHelmet::Stop(handle);
            return;
        }
        if (!m_osf || !handle) return;
        FrameProfiler::Scope scope{ PerfZone::SceneStop };
        m_frameRoot.reset();
        m_osf->StopScene(handle);
        m_frameRoot.reset();
        if (m_sceneOwnership.Owns(handle)) ResetHelmetSceneAppearance();
    }

    bool StarfieldRuntime::IsLoading() const
    {
        static const RE::BSFixedString loadingMenu{ "LoadingMenu" };
        return EngineMutationBlocked() || IsMenuOpen(loadingMenu) || (m_actor ? !ActorLoaded() : !GetActor());
    }

    const OSF::API::OSFEngineAPI* StarfieldRuntime::EngineAPI() const
    {
        if (!m_engine) m_engine = OSF::API::RequestEngineAPI();
        return m_engine;
    }

    float StarfieldRuntime::SceneSpeed(std::int32_t handle) const
    {
        auto* actor = GetActor();
        const auto* engine = EngineAPI();
        if (EngineMutationBlocked() || !handle || !actor || !m_osf || !engine ||
            m_osf->GetSceneForActor(actor) != handle) return -1.0F;
        return engine->GetSceneSpeed(handle);
    }

    bool StarfieldRuntime::SetSceneSpeed(std::int32_t handle, float speed)
    {
        const auto* engine = EngineAPI();
        if (!engine || SceneSpeed(handle) < 0.0F || !engine->SetSceneSpeed(handle, speed)) return false;
        REX::INFO("[DialogueHold {:08X}] scene={} speed={:.3f}", ActorFormID(), handle, speed);
        return true;
    }

    std::optional<InterruptReason> StarfieldRuntime::TransitionBlocker(std::int32_t ownSceneHandle)
    {
        return TransitionBlocker(ownSceneHandle, IsLoading());
    }

    std::optional<InterruptReason> StarfieldRuntime::TransitionBlocker(std::int32_t ownSceneHandle, bool loading)
    {
        static const RE::BSFixedString faderMenu{ "FaderMenu" }, console{ "Console" },
            photoModeMenu{ "PhotoModeMenu" }, dialogueMenu{ "DialogueMenu" };
        auto* actor = GetActor();
        // Door travel uses FaderMenu while the old cell can still be current.
        // Treat that interval as unavailable for presentation, without treating
        // a screen fade as a world reset or dropping the committed helmet state.
        if (!actor || loading || EngineMutationBlocked() || IsMenuOpen(faderMenu) || !ResolveActorRoot()) return InterruptReason::Loading;
        auto* main = RE::Main::GetSingleton();
        if ((main && main->isGameMenuPaused) || IsMenuOpen(console) || IsMenuOpen(photoModeMenu)) return InterruptReason::Menu;
        if (actor->IsDead()) return InterruptReason::ExternalScene;
        if (actor->combatController) return InterruptReason::Combat;

        auto* process = actor->currentProcess;
        if (!process || !process->high || !process->middleHigh) return InterruptReason::Loading;
        if (process->middleHigh->currentFurniture || process->middleHigh->occupiedFurniture) return InterruptReason::Furniture;
        // 1.16.244 Papyrus IsWeaponDrawn (RVA 1FD1490) reads actor+FC:
        // (actorState2 & 7) >= 3. The AI alert flag misses a drawn weapon
        // held at rest, allowing helmet motion while the actor holds a gun.
        if ((actor->actorState2 & 7U) >= 3U || process->middleHigh->aimingTarget) return InterruptReason::WeaponDrawn;

        const auto scene = CurrentActorScene();
        if (scene != 0 && scene != ownSceneHandle) return InterruptReason::ExternalScene;
        // Dialogue may retain an existing held pose. Hard blockers must win
        // when they overlap it, including combat, weapon draw and furniture.
        if (IsMenuOpen(dialogueMenu) || process->high->dialoguewithPlayer) return InterruptReason::Dialogue;
        return std::nullopt;
    }

    DeferralReason StarfieldRuntime::ReadBodyDeferral() const
    {
        const auto* actor = GetActor();
        if (!actor) return DeferralReason::Loading;
        // Same verified boolBits word that IsDead() reads; plain bit tests,
        // no relocation. Both bits still need in-game confirmation.
        if (actor->boolBits.all(RE::Actor::BOOL_BITS::kSwimming)) return DeferralReason::Swimming;
        if (actor->boolBits.all(RE::Actor::BOOL_BITS::kHasSceneExtra)) return DeferralReason::ScriptedScene;
        return DeferralReason::None;
    }

    EnvironmentIdentity StarfieldRuntime::ReadEnvironmentIdentity() const
    {
        FrameProfiler::TestScope scope{ PerfZone::EnvironmentIdentity };
        auto* actor = GetActor();
        return actor ? IdentityOf(*actor, ResolveCurrentLocation(actor), actor->GetSpaceship(false)) : EnvironmentIdentity{};
    }

    std::optional<EnvironmentProbe> StarfieldRuntime::ProbeEnvironment(double now, const EnvironmentIdentity& previous,
        EnvironmentSampling sampling)
    {
        FrameProfiler::Scope scope{ PerfZone::EnvironmentProbe };
        // Keep the native location and ship reads frame-local and share them
        // between the identity comparison and the detailed evidence below.
        auto* actor = GetActor();
        auto* location = ResolveCurrentLocation(actor);
        auto* ship = actor ? actor->GetSpaceship(false) : nullptr;
        const auto identity = actor ? IdentityOf(*actor, location, ship) : EnvironmentIdentity{};
        const bool due = m_environmentProbeCadence.NeedsEnvironmentProbe(now, m_lastVisualSealed && m_observedVisualSealed,
            identity != previous, sampling);
        const auto hideValue = RefreshHelmetPresentation(now, due || sampling == EnvironmentSampling::Motion);
        // A cosmetic or safety edge can invalidate evidence during that read.
        if (!due && m_vanillaSealed && !m_environmentProbeCadence.Due(now, m_lastVisualSealed && m_observedVisualSealed))
            return std::nullopt;
        m_environmentProbeCadence.Sampled(now);
        EnvironmentProbe result;
        if (!actor) return result;
        auto* cell = actor->parentCell;
        result.playerPresent = true;
        result.identity = identity;
        if (cell) {
            result.cellAttached = cell->IsAttached();
            result.cellInterior = cell->IsInterior();
            result.cellExterior = cell->IsExterior();
            result.usesPlanetGravity = cell->UsesPlanetGravity();
            result.worldspaceFormID = cell->cellWorldspace ? cell->cellWorldspace->formID : 0;
        }
        result.vanillaHideValue = hideValue.value_or(m_lastVisualSealed ? 0.0F : 1.0F);
        result.sealedAirlockInterior = InSafeAirlockInterior();
        result.locationNotSealed = HasKeywordInLocationHierarchy(location, m_notSealedEnvironmentKeyword);
        if (ship) {
            result.shipNotSealed = m_notSealedEnvironmentKeyword && ship->HasKeyword(m_notSealedEnvironmentKeyword);
            result.shipInSpace = ship->IsInSpace(true);
        }

        // Bethesda uses this same condition form to decide whether an exterior
        // door's location needs ENV_Loc_NotSealedEnvironment. Its negative
        // result only proves exposure in an exterior cell; a sealed interior on
        // an airless planet remains deliberately UNKNOWN unless another signal
        // confirms it. Starfield.esm form 0x20E1D9 has one outer CTDA, which
        // delegates the complete atmosphere test to
        // ENV_CND_InBreathableAtmosphere_Any (0x23C7B8), so evaluating the head
        // evaluates the complete outer condition form.
        auto* atmosphere = m_breathableAtmosphereCondition ? m_breathableAtmosphereCondition->conditions.head : nullptr;
        if (result.cellExterior && atmosphere) result.breathablePlanetAtmosphere = EvaluateFor(*atmosphere, actor);
        return result;
    }

    bool StarfieldRuntime::InSafeAirlockInterior() const
    {
        auto* actor = GetActor();
        return actor && CanHideHelmet() && m_airlockInteriorKeyword && actor->HasKeyword(m_airlockInteriorKeyword);
    }

    EnvironmentClass StarfieldRuntime::ProbeAirlockExterior(std::uint32_t doorID) const
    {
        auto* door = LookupForm<RE::TESObjectREFR>(doorID);
        return ClassifyExteriorReference(door, door ? door->parentCell : nullptr);
    }

    EnvironmentClass StarfieldRuntime::ClassifyExteriorReference(RE::TESObjectREFR* reference, RE::TESObjectCELL* cell) const
    {
        auto* atmosphere = m_breathableAtmosphereCondition ? m_breathableAtmosphereCondition->conditions.head : nullptr;
        if (!reference || !cell || !cell->IsExterior() || !atmosphere) return EnvironmentClass::Unknown;
        if (HasKeywordInLocationHierarchy(ResolveCurrentLocation(reference), m_notSealedEnvironmentKeyword)) return EnvironmentClass::Exposed;
        return EvaluateFor(*atmosphere, reference) ? EnvironmentClass::Breathable : EnvironmentClass::Exposed;
    }

    StarfieldRuntime::DepartureDestination StarfieldRuntime::ProbeDepartureDestination(std::uint32_t doorID) const
    {
        auto* source = LookupForm<RE::TESObjectREFR>(doorID);
        const auto* extra = source && source->extraDataList ? source->extraDataList->GetByType<RE::ExtraTeleport>() : nullptr;
        // Same linked-door handle as the engine's GetTeleportCell. Papyrus
        // returns null when the target is unloaded; so does the handle.
        if (!extra || !extra->teleportData) return {};
        const auto reference = extra->teleportData->linkedDoor.get();
        if (!reference) return {};
        return ClassifyDepartureReference(reference.get());
    }

    StarfieldRuntime::DepartureDestination StarfieldRuntime::ProbeCockpitDestination() const
    {
        auto* actor = GetActor();
        if (!actor || !actor->parentCell || !actor->parentCell->IsInterior()) return {};
        auto* ship = actor->GetSpaceship(true);
        // Same landed predicate and exit marker as TakeoffMenu's travel worker.
        // No generic home-planet or fallback-marker inference.
        RE::NiPointer<RE::TESObjectREFR> destination;
        if (ship && ship->IsSpaceshipLanded()) destination = ship->GetSpaceshipExitMarker();
        return destination ? ClassifyDepartureReference(destination.get()) : DepartureDestination{};
    }

    StarfieldRuntime::DepartureDestination StarfieldRuntime::ClassifyDepartureReference(RE::TESObjectREFR* reference) const
    {
        auto* cell = reference->parentCell;
        if (!cell && reference->extraDataList) {
            // Native persistent-cell fallback. Never load a destination just to inspect it.
            const auto* persistent = reference->extraDataList->GetByType<RE::ExtraPersistentCell>();
            if (persistent) cell = persistent->persistentCell;
        }
        DepartureDestination result{ .door = reference->formID, .cell = cell ? cell->formID : 0 };
        result.environment = ClassifyExteriorReference(reference, cell);
        return result;
    }

    void StarfieldRuntime::LogEnvironmentDiagnostics(const EnvironmentProbe& probe) const
    {
        const auto& identity = probe.identity;
        REX::INFO("[EnvironmentProbe] actor={} cell={:08X} '{}' location={:08X} '{}' worldspace={:08X} '{}' ship={:08X} '{}'",
            probe.playerPresent, identity.cellFormID, FormEditorID(LookupForm<RE::TESObjectCELL>(identity.cellFormID)),
            identity.locationFormID, FormEditorID(LookupForm<RE::BGSLocation>(identity.locationFormID)), probe.worldspaceFormID,
            FormEditorID(LookupForm<RE::TESWorldSpace>(probe.worldspaceFormID)), identity.shipFormID,
            FormEditorID(LookupForm<RE::TESObjectREFR>(identity.shipFormID)));
        const char* atmosphere = !probe.breathablePlanetAtmosphere ? "UNAVAILABLE" : *probe.breathablePlanetAtmosphere ? "BREATHABLE" : "NOT_BREATHABLE";
        REX::INFO("[EnvironmentProbe] cell attached={} interior={} exterior={} planetGravity={} atmosphere={} locationNotSealed={} shipNotSealed={}",
            probe.cellAttached, probe.cellInterior, probe.cellExterior, probe.usesPlanetGravity, atmosphere, probe.locationNotSealed,
            probe.shipNotSealed);
        REX::INFO("[EnvironmentProbe] ship inSpace={} vanillaHidePreferenceAV={:.3f} visual={} policy={} canHide={} forceHide={}",
            probe.shipInSpace, probe.vanillaHideValue, SealedName(VisualSealed()), m_vanillaSealed ? SealedName(*m_vanillaSealed) : "UNAVAILABLE",
            m_canHideHelmet, m_presentationValues.forceHide);
        REX::INFO("[EnvironmentProbe] safeAirlockInterior={}", probe.sealedAirlockInterior);
    }

    bool StarfieldRuntime::HasHelmetKeyword(const RE::TESObjectARMO& armor) const
    {
        return (m_spacesuitHelmetKeyword && armor.HasKeyword(m_spacesuitHelmetKeyword)) || (m_helmetKeyword && armor.HasKeyword(m_helmetKeyword));
    }

    RE::TESObjectARMO* StarfieldRuntime::ResolveEquippedHelmet() const
    {
        if (m_equippedHelmet) return *m_equippedHelmet;
        auto* actor = GetActor();
        if (!actor) return nullptr;

        FrameProfiler::Scope scope{ PerfZone::HelmetInventoryScan };
        RE::TESObjectARMO* helmet{};
        m_equippedStarbornSuit = false;
        m_equippedHelmetInstance.reset();
        actor->ForEachEquippedItem([&](const RE::BGSInventoryItem& item) {
            auto* armor = item.object ? item.object->As<RE::TESObjectARMO>() : nullptr;
            if (!armor) return RE::BSContainer::ForEachResult::kContinue;
            // All vanilla Starborn suits combine the helmet and body keywords.
            if (m_spacesuitHelmetKeyword && armor->HasKeyword(m_spacesuitHelmetKeyword) &&
                m_spacesuitBodyKeyword && armor->HasKeyword(m_spacesuitBodyKeyword) &&
                ((m_starbornManufacturer && armor->HasKeyword(m_starbornManufacturer)) || armor->formID == kUnbrandedStarbornSuitFormID)) {
                m_equippedStarbornSuit = true;
                helmet = armor;
                m_equippedHelmetInstance = item.instanceData;
                return RE::BSContainer::ForEachResult::kStop;
            }
            if (helmet) return RE::BSContainer::ForEachResult::kContinue;
            const auto slots = armor->bipedModelData.bipedObjectSlots | AddonSlots(*armor);
            if (!(slots & kHelmetSlotMask) && !HasHelmetKeyword(*armor)) return RE::BSContainer::ForEachResult::kContinue;
            helmet = armor;
            m_equippedHelmetInstance = item.instanceData;
            return RE::BSContainer::ForEachResult::kContinue;
        });
        const char* ground = helmet ? helmet->worldModels[0].model.c_str() : nullptr;
        m_equippedSuitContainer = ground && IsSuitContainerModel(ground);
        m_equippedHelmet = helmet;
        return helmet;
    }

    std::uint32_t StarfieldRuntime::EquippedHelmetForm() const
    {
        const auto* helmet = ResolveEquippedHelmet();
        return helmet ? helmet->formID : 0;
    }

    bool StarfieldRuntime::EquippedHelmetFitted() const
    {
        const auto* helmet = ResolveStandaloneHelmet();
        if (!helmet) return false;
        const auto* fit = ResolveEquippedModelFit();
        if (m_equippedModelFitDisabled) return false;
        const auto it = s_resolvedProfiles.find(helmet->formID);
        return HasFittedProfile(it != s_resolvedProfiles.end() ? it->second : nullptr, fit != nullptr);
    }

    const HelmetModelFit* StarfieldRuntime::ResolveEquippedModelFit() const
    {
        const auto* helmet = ResolveStandaloneHelmet();
        const auto* actor = GetActor();
        const auto* npc = actor ? actor->GetNPC() : nullptr;
        // An unavailable NPC may become ready without an equipment event. Retry
        // then, but retain completed misses just like the inventory cache does.
        if (!helmet || !npc) return nullptr;
        const bool female = npc->IsFemale();
        const auto revision = Grip::FitRevision(GetActor());
        if (m_equippedModelFit && female == m_equippedModelFemale && m_fitRevision == revision) return *m_equippedModelFit;
        m_fitRevision = revision;
        m_equippedModelFemale = female;
        m_equippedModelFit = nullptr;
        m_equippedModelFitDisabled = false;
        if (!ResolveProfile(helmet->formID).SupportsProxy()) return nullptr;
        const char* ground = helmet->worldModels[0].model.c_str();
        if (!ground) return nullptr;
        const HelmetModelFit* fit{};
        bool ambiguous = false;
        // The survey admits only standalone helmets. Match its complete pair
        // among all addons, including helmets with separate caps/lights.
        // CommonLib's biped slot fields read zero on the live 1.16.244 forms;
        // they cannot identify the shell or validate this selection.
        for (const auto& entry : helmet->modelArray) {
            const auto* addon = entry.armorAddon;
            if (!addon) continue;
            const auto* model = ResolveHelmetWornModel(addon, female);
            const char* worn = model ? model->model.c_str() : nullptr;
            if (!worn) continue;
            if (s_modelFits.Disabled(ground, worn)) {
                m_equippedModelFitDisabled = true;
                return nullptr;
            }
            const auto* candidate = s_modelFits.Find(ground, worn);
            if (!candidate) continue;
            if (fit) ambiguous = true;
            fit = candidate;
        }
        if (auto alignment = Grip::CarriedFit(GetActor(), ResolveStandaloneHelmet())) {
            m_authoredModelFit = alignment->Fit();
            fit = &m_authoredModelFit;
        } else if (ambiguous) fit = nullptr;
        m_equippedModelFit = fit;
        return fit;
    }

    RE::TESObjectARMO* StarfieldRuntime::ResolveStandaloneHelmet() const
    {
        auto* helmet = ResolveEquippedHelmet();
        return m_equippedStarbornSuit || m_equippedSuitContainer ? nullptr : helmet;
    }

    bool StarfieldRuntime::EquippedHelmetCarriable() const
    {
        const auto* helmet = ResolveStandaloneHelmet();
        if (!helmet || !ResolveProfile(helmet->formID).SupportsProxy()) return false;
        const char* ground = helmet->worldModels[0].model.c_str();
        if (!ground || !*ground || IsSuitContainerModel(ground)) return false;
        ResolveEquippedModelFit();
        return !m_equippedModelFitDisabled;
    }

    void StarfieldRuntime::RefreshStudioAlignment()
    {
        m_equippedModelFit.reset();
        if (EngineMutationBlocked() || IsLoading() || !ActorLoaded()) return;
        const auto handle = CurrentActorScene();
        if (m_sceneOwnership.Owns(handle)) ApplySceneHelmetAppearance(GetActor(), handle, true);
        if (m_proxy && m_proxyLocation == ProxyLocation::Stow && m_proxyHelmetForm == EquippedHelmetForm() &&
            m_stowHandoffPhase == StowHandoffPhase::Inactive) {
            ApplyProxyTransform(ResolveProfile(m_proxyHelmetForm).stow);
            RefreshProxyVisual();
        }
    }

    RE::NiPointer<RE::NiAVObject> StarfieldRuntime::ResolveActorRoot() const
    {
        if (m_samplingFrame && m_frameRoot) return *m_frameRoot;
        RE::NiPointer<RE::NiAVObject> root;
        if (auto* actor = GetActor()) {
            const auto loaded = actor->loadedData.LockRead();
            if (*loaded) root = (*loaded)->data3D;
        }
        if (m_samplingFrame) m_frameRoot = root;
        return root;
    }

    std::optional<float> StarfieldRuntime::ReadHideActorValue(RE::Actor& actor, RE::ActorValueInfo& value) const
    {
        auto* owner = static_cast<RE::ActorValueOwner*>(&actor);
        float cached{};
        switch (ReadCachedActorValue(actor, value, cached)) {
        case CacheRead::Hit: return cached;
        case CacheRead::Fault:
            if (m_hideValueFaults++ == 0) REX::WARN("[Runtime] hide-helmet value cache was being rebuilt; kept the last presentation state");
            return std::nullopt;
        case CacheRead::Miss: break;
        }
        return owner->GetActorValue(value);
    }

    void StarfieldRuntime::RefreshHelmetPresentation()
    {
        const double now = Util::NowSeconds();
        RefreshHelmetPresentation(now, true);
    }

    std::optional<float> StarfieldRuntime::RefreshHelmetPresentation(double now, bool forceConditions)
    {
        FrameProfiler::TestScope scope{ PerfZone::PresentationRead };
        const bool hadSample = m_vanillaSealed.has_value();
        forceConditions |= !hadSample;
        m_vanillaSealed.reset();
        if (EngineMutationBlocked()) return std::nullopt;
        std::uint32_t snapshot{};
        if (PresentationPersistence::TakeLoaded(ActorFormID(), snapshot, m_presentationEpoch)) {
            m_presentation.Restore(snapshot);
            m_environmentProbeCadence.Invalidate();
            forceConditions = true;
            REX::INFO("[Presentation] restored cosmetic ownership {:#x}", snapshot);
        }
        auto* actor = GetActor();
        if (!actor) return std::nullopt;
        const auto preference = ReadHideActorValue(*actor, *m_hideHelmetAV);
        if (!preference) return std::nullopt;
        const auto force = ReadHideActorValue(*actor, *m_forceHideHelmetAV);
        if (!force) return preference;

        // Observe writes from vanilla, mods and the user every frame, even
        // when the more expensive native conditions can reuse their result.
        HelmetPresentation::Values actual{ *preference >= 0.5F, *force >= 0.5F };
        if (m_actor) {
            const auto suit = ReadHideActorValue(*actor, *m_showSuitAV);
            if (!suit) return preference;
            const auto forceSuit = ReadHideActorValue(*actor, *m_forceHideSuitAV);
            if (!forceSuit) return preference;
            actual.showSuit = *suit >= 0.5F;
            forceConditions |= m_forceHideSuit != (*forceSuit >= 0.5F);
            m_forceHideSuit = *forceSuit >= 0.5F;
            m_suitOverrideChanged |= m_presentation.SuitOverrideChanged(actual.showSuit);
        }
        const bool valuesChanged = actual != m_presentationValues;
        if (forceConditions || valuesChanged || m_policyCadence.Due(now, m_lastVisualSealed && m_observedVisualSealed)) {
            FrameProfiler::Get().CountHelmetPolicyRead();
            const bool couldHide = m_canHideHelmet;
            m_canHideHelmet = EvaluateFor(*m_helmetBreathableItem, actor) && EvaluateFor(*m_helmetHazardItem, actor);
            if (!hadSample || valuesChanged || couldHide != m_canHideHelmet) m_environmentProbeCadence.Invalidate();
            if (m_actor) m_companionSuitAllowed = !m_forceHideSuit && EvaluateFor(*m_suitCosmeticAllowedItem, actor) &&
                EvaluateFor(*m_wornSuitItem, actor);
            m_policyCadence.Sampled(now);
        }
        m_presentationValues = actual;
        m_presentation.Observe(m_presentationValues);
        m_vanillaSealed = m_presentation.VanillaSealed(m_canHideHelmet);
        m_observedVisualSealed = ObservedSealed();
        if (const auto current = m_presentation.Snapshot(); m_published != std::pair{ current, m_presentationEpoch })
            PublishPresentation(current);
        return preference;
    }

    // The save adapter takes a lock. Only this runtime writes its actor's
    // bits and a load moves the epoch, so an unchanged pair is already stored.
    bool StarfieldRuntime::PublishPresentation(std::uint32_t snapshot)
    {
        if (!PresentationPersistence::Publish(ActorFormID(), snapshot, m_presentationEpoch)) {
            m_published.reset();
            return false;
        }
        m_published = std::pair{ snapshot, m_presentationEpoch };
        return true;
    }

    void StarfieldRuntime::MaintainHelmetPresentation()
    {
        if (m_vanillaSealed) SetVisualSealed(m_lastVisualSealed);
    }

    bool StarfieldRuntime::ObservedSealed() const
    {
        return HelmetPresentation::Sealed(m_presentationValues, m_canHideHelmet) &&
            (!m_actor || (m_presentationValues.showSuit && m_companionSuitAllowed));
    }

    void StarfieldRuntime::SetVisualSealed(bool sealed)
    {
        // Quit/reset can begin while this task is in flight: check again
        // between the engine writes.
        if (EngineMutationBlocked()) return;
        if (m_actor && !ActorLoaded()) m_vanillaSealed.reset();
        if (!m_vanillaSealed) {
            // This frame's hide-value sample faulted. Keep the intent: the
            // next sampled frame's maintenance performs the write instead of
            // reasserting a state the protocol has already left.
            m_apparelRefreshPending |= m_actor && m_lastVisualSealed != sealed;
            m_lastVisualSealed = sealed;
            return;
        }
        auto* actor = GetActor();
        if (!actor) {
            m_lastVisualSealed = sealed;
            return;
        }
        const auto previousOwnership = m_presentation.Snapshot();
        const bool excluded = HelmetPresentationExcluded();
        if (excluded) sealed = *m_vanillaSealed;
        const auto values = excluded ? m_presentation.Release() : m_presentation.Present(sealed, m_canHideHelmet,
            m_actor && !m_releasingPresentation && CompanionPresentationAllowed());
        const bool preferenceChanged = values.hideInBreathable != m_presentationValues.hideInBreathable;
        const bool forceChanged = values.forceHide != m_presentationValues.forceHide;
        const bool suitChanged = m_actor && values.showSuit != m_presentationValues.showSuit;
        // Maintenance reasserts the held state every frame. When nothing would
        // be written, published or refreshed, skip the save lock as well.
        if (!preferenceChanged && !forceChanged && !suitChanged && sealed == m_lastVisualSealed && !m_apparelRefreshPending &&
            m_presentation.Snapshot() == previousOwnership) return;
        // Publish before writes, so a save during the cue retains their ownership.
        const auto written = HelmetPresentation::WriteSnapshot(previousOwnership, m_presentation.Snapshot());
        if (!PublishPresentation(written)) return;
        if (preferenceChanged || forceChanged || suitChanged) m_frameRoot.reset();
        // AV readback is not a rendered handoff. Refresh native worn apparel at
        // the same cue as the prop, including restoration when the session ends.
        m_apparelRefreshPending |= m_actor && (preferenceChanged || forceChanged || suitChanged || (!excluded && m_lastVisualSealed != sealed));
        if (preferenceChanged) actor->SetActorValue(*m_hideHelmetAV, values.hideInBreathable ? 1.0F : 0.0F);
        if (EngineMutationBlocked()) return;
        if (forceChanged) actor->SetActorValue(*m_forceHideHelmetAV, values.forceHide ? 1.0F : 0.0F);
        if (EngineMutationBlocked()) return;
        if (suitChanged) {
            actor->SetActorValue(*m_showSuitAV, values.showSuit ? 1.0F : 0.0F);
        }
        if (preferenceChanged || forceChanged || suitChanged) m_frameRoot.reset();
        m_presentationValues = values;
        PublishPresentation(m_presentation.Snapshot());
        m_observedVisualSealed = ObservedSealed();
        const bool changed = std::exchange(m_lastVisualSealed, sealed) != sealed;
        if (changed) REX::DEBUG("[Runtime] helmet presentation -> {}", SealedName(sealed));
        if (m_apparelRefreshPending) {
            if (RefreshCompanionApparel(*actor)) m_apparelRefreshPending = false;
            m_frameRoot.reset();
        }
        // Reapply a fade the actor-value handoff may have re-keyed synchronously.
        if ((changed || preferenceChanged || forceChanged) && m_hairVisibility.Alpha() < 1.0F) TickHairVisibility(false);
    }

    void StarfieldRuntime::SetHairFade(float target, float seconds)
    {
        if (!EngineMutationBlocked() && !IsLoading() && HelmetPresentationExcluded()) {
            if (m_hairVisibility.HasWork()) {
                m_hairVisibility.ResetForLoad();
                TickHairVisibility(false);
            }
            return;
        }
        // A restore requested while the helmet is presented sealed waits for
        // the native helmet to cover the hair instead of fading it in visibly.
        m_hairVisibility.SetFade(target, seconds, m_lastVisualSealed);
        TickHairVisibility(false);
    }

    void StarfieldRuntime::TickHairVisibility(bool loading)
    {
        if (!m_hairVisibility.HasWork() || EngineMutationBlocked()) return;
        FrameProfiler::Scope scope{ PerfZone::HairUpdate };
        if (loading || IsLoading()) {
            m_hairVisibility.ResetForLoad();
            return;
        }
        if (!m_sceneGraphProxySupported) return;
        auto* actor = GetActor();
        const auto root = ResolveActorRoot();
        if (root && actor) m_hairVisibility.Tick(root, actor->GetNPC());
    }

    void StarfieldRuntime::Notify(std::string_view message)
    {
        if (m_actor) {
            REX::INFO("[Companion {:08X}] {}", ActorFormID(), message);
            return;
        }
        DispatchStatic("Debug", "Notification", RE::BSFixedString(message));
    }
}
