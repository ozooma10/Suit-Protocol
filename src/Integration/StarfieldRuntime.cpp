#include "Integration/StarfieldRuntime.h"
#include "Integration/StarfieldRuntimeDetail.h"
#include "Profiling/Profile.h"
#include "Core/GripMotion.h"
#include "Core/HapticPatterns.h"
#include "Core/PacingPolicy.h"
#include "Integration/ControllerHaptics.h"
#include "Integration/FirstPersonCameraHook.h"
#include "Integration/HelmetAcoustics.h"
#include "Integration/HelmetGripRuntime.h"
#include "Integration/PluginPaths.h"
#include "Core/HelmetScenes.h"
#include "Integration/PapyrusDispatch.h"
#include "Integration/PresentationPersistence.h"
#include "Integration/HelmetAppearance.h"
#include "Integration/HeadlampControl.h"
#include "Integration/HelmetModelSelection.h"
#include "Integration/CompanionApparel.h"
#include "Integration/OSFEngineAPI.h"

#include "RE/B/BSScriptUtil.h"
#include "RE/P/ProcessLists.h"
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
        constexpr RE::TESFormID kShowSuitConditionFormID = 0x00194ABF;
        constexpr RE::TESFormID kArmorTypeSpacesuitHelmetFormID = 0x0023C7C1;
        constexpr RE::TESFormID kArmorTypeSpacesuitBodyFormID = 0x0023C7C0;
        constexpr RE::TESFormID kAirlockInsideActorsKeywordFormID = 0x00046614; // SQ_Airlock InsideActors alias keyword.
        constexpr std::uint32_t kHelmetSlotMask = 1U << (36U - 30U); // Biped slot 36.
        constexpr float kFirstPersonScaleGuard = 0.0001F;
        constexpr float kFirstPersonBlendInSeconds = 0.15F;
        constexpr char kFirstPersonEquipSound[] = "event:QSTMQ10108LinPutOnHelmetOneshot";
        constexpr char kFirstPersonRemoveSound[] = "Sound/OSF/SuitProtocol/helmet_unequip_foley_1p.wav";
        constexpr char kHellerEquipSound[] = "event:QSTMQ10106HellerPutOnHelmetOneshot";
        constexpr char kUnstowFoleySound[] = "Sound/OSF/SuitProtocol/helmet_unstow_foley.wav";
        constexpr char kUnstowFoleyTuckedSound[] = "Sound/OSF/SuitProtocol/helmet_unstow_foley_tucked.wav";
        constexpr char kStowFoleySound[] = "Sound/OSF/SuitProtocol/helmet_stow_foley.wav";
        constexpr char kStowFoleyTuckedSound[] = "Sound/OSF/SuitProtocol/helmet_stow_foley_tucked.wav";

        bool IsLoweringNode(std::string_view node) noexcept
        {
            return node == HelmetScenes::Unseal ||
                node == HelmetScenes::UnsealHold ||
                node == HelmetScenes::UnsealConstellation ||
                node == HelmetScenes::UnsealHoldConstellation ||
                node == HelmetScenes::AbortToStowed ||
                node == HelmetScenes::UnsealTucked ||
                node == HelmetScenes::UnsealHoldTucked ||
                node == HelmetScenes::AbortToStowedTucked;
        }

        bool IsPickupNode(std::string_view node) noexcept
        {
            return node == HelmetScenes::Hold ||
                node == HelmetScenes::HoldTucked;
        }

        // Frame offset mapping a continuous single-clip stowed_to_head timeline back onto
        // its source held_to_head (Lin/Heller) frame space (matching build_continuous_equip.py).
        std::optional<float> ContinuousEquipFrameOffset(std::string_view node) noexcept
        {
            if (node == HelmetScenes::Seal) return static_cast<float>(Grip::kContinuousLinFrameOffset);
            if (node == HelmetScenes::SealHeller) return static_cast<float>(Grip::kContinuousHellerFrameOffset);
            if (node == HelmetScenes::SealTucked) return static_cast<float>(Grip::kContinuousTuckedLinFrameOffset);
            if (node == HelmetScenes::SealHellerTucked) return static_cast<float>(Grip::kContinuousTuckedHellerFrameOffset);
            return std::nullopt;
        }

        bool IsHellerNode(std::string_view node) noexcept
        {
            return node.find(".heller") != std::string_view::npos;
        }

        const RE::BSFixedString& CarrierNodeName()
        {
            static const RE::BSFixedString kCarrier{ "R_AnimObject1" };
            return kCarrier;
        }

        RE::NiPointer<RE::NiAVObject> FindSceneProp(const RE::NiPointer<RE::NiAVObject>& root, bool* ambiguous = nullptr)
        {
            if (ambiguous) *ambiguous = false;
            auto* carrier = root ? root->GetObjectByName(CarrierNodeName()) : nullptr;
            if (!carrier) return {};
            std::vector<RE::NiPointer<RE::NiAVObject>> objects;
            Util::CollectObjects(carrier, objects);
            RE::NiPointer<RE::NiAVObject> prop;
            for (const auto& object : objects) {
                if (std::string_view{ object->name.c_str() ? object->name.c_str() : "" } != "OSF_SceneProp") continue;
                if (prop) {
                    if (ambiguous) *ambiguous = true;
                    return {};
                }
                prop = object;
            }
            return prop;
        }

        void CollectGeometryObjects(RE::NiAVObject* prop, std::vector<RE::NiPointer<RE::NiAVObject>>& out)
        {
            out.clear();
            if (!prop) return;
            Util::CollectObjects(prop, out);
            std::erase_if(out, [](const auto& object) { return !object || !object->GetAsBSGeometry(); });
        }

        bool Seated(RE::Actor* player)
        {
            static const auto* check = RE::Script::LocateScriptCommand("GetSitting");
            RE::ConditionCheckParams params{};
            params.actionRef.reset(player);
            float value{};
            return !check || !check->conditionFunction || !check->conditionFunction(params, nullptr, nullptr, value) || value != 0.0F;
        }

        bool Sleeping(RE::Actor* actor)
        {
            static const auto* check = RE::Script::LocateScriptCommand("GetSleeping");
            if (!check || !check->conditionFunction) {
                static bool warned{};
                if (!std::exchange(warned, true)) REX::WARN("[Runtime] GetSleeping condition unavailable; sleeping companions will not be detected");
                return false;
            }
            RE::ConditionCheckParams params{};
            params.actionRef.reset(actor);
            float value{};
            return check->conditionFunction(params, nullptr, nullptr, value) && value != 0.0F;
        }

        RE::TESConditionItem* NextCondition(const RE::TESConditionItem* item)
        {
            return item ? item->next : nullptr;
        }

        bool EvaluateFor(RE::TESConditionItem& item, RE::TESObjectREFR* actor)
        {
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
            const auto entry = static_cast<std::uintptr_t>(info.valueCacheIndex) * sizeof(Cache::Entry);
            std::uint32_t bits{}, dirty{};
            switch (Read::ActorValueCacheEntry(process, offsetof(RE::AIProcess, actorValueCache),
                offsetof(Cache, entries), entry, offsetof(Cache::Entry, value), offsetof(Cache::Entry, dirty), bits, dirty)) {
            case Read::CacheEntryResult::Empty: return CacheRead::Miss;
            case Read::CacheEntryResult::Fault: return CacheRead::Fault;
            case Read::CacheEntryResult::Ok: break;
            }
            if (dirty & 0xFF) return CacheRead::Miss;
            value = std::bit_cast<float>(bits);
            // No range test: mods and the console can stack these values past 1,
            // and callers only threshold them.
            return std::isfinite(value) ? CacheRead::Hit : CacheRead::Fault;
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

        // The engine accessor, not PlayerCharacter's declared location member,
        // which overlaps unrelated runtime data in the current layout.
        RE::BGSLocation* ResolveCurrentLocation(RE::TESObjectREFR* reference)
        {
            return reference ? reference->GetCurrentLocation() : nullptr;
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

        // Starfield TESForm instances are refcounted and can be destroyed or
        // recreated across world resets / reloads. Never retain raw TESForm* or
        // interior TESConditionItem* pointers across frames; validate once at
        // initialization and re-resolve live forms on demand via LookupByID.
        struct VanillaFormValidation
        {
            bool baseReady{};
            bool playerReady{};
            bool companionReady{};
        };
        VanillaFormValidation g_formsValidated;

        RE::BGSConditionForm* LookupBreathableAtmosphereCondition()
        {
            if (auto* condition = LookupEditorID<RE::BGSConditionForm>("ENV_CND_NotSealedLocationDoorScript_BreathableAtmosphere")) {
                return condition;
            }
            // CNDF records are not consistently present in the runtime editor-ID
            // index. This Starfield.esm FormID is the verified outer condition
            // whose single CTDA delegates to the complete atmosphere test.
            return LookupForm<RE::BGSConditionForm>(kBreathableAtmosphereConditionFormID);
        }

        bool ResolveHelmetHideConditions(RE::TESConditionItem*& breathable, RE::TESConditionItem*& hazard)
        {
            const auto* hideCondition = LookupForm<RE::BGSConditionForm>(kHelmetHideConditionFormID);
            // Starfield.esm B1208: GetValue(B120B)==1 AND
            // EvaluateConditionForm(B1205)==0 AND EvaluateConditionForm(11F365)==0.
            breathable = hideCondition ? NextCondition(hideCondition->conditions.head) : nullptr;
            hazard = NextCondition(breathable);
            return breathable && hazard;
        }

        bool ResolvePlayerSuitShownConditions(std::array<RE::TESConditionItem*, 7>& slots)
        {
            // Starfield.esm 194ABF (ActorShouldShowSpacesuit): allowed race AND
            // not force-hidden AND worn spacesuit body AND (no apparel worn OR
            // gameplay need OR cosmetic preference OR show-spacesuit location).
            const auto* showSuit = LookupForm<RE::BGSConditionForm>(kShowSuitConditionFormID);
            auto* item = showSuit ? showSuit->conditions.head : nullptr;
            for (auto& slot : slots) {
                slot = item;
                item = NextCondition(item);
            }
            return slots.back() != nullptr;
        }

        bool ResolveCompanionSuitConditions(RE::TESConditionItem*& cosmeticAllowed, RE::TESConditionItem*& wornSuit)
        {
            const auto* cosmetic = LookupForm<RE::BGSConditionForm>(kSuitCosmeticConditionFormID);
            const auto* helmet = LookupForm<RE::BGSConditionForm>(kHelmetWornSuitConditionFormID);
            // Starfield.esm forms: show-suit preference AND no settlement
            // suppression; the helmet also requires an equipped spacesuit.
            // Reuse the native predicates, including their complete nested rules.
            cosmeticAllowed = cosmetic ? NextCondition(cosmetic->conditions.head) : nullptr;
            wornSuit = helmet ? NextCondition(NextCondition(NextCondition(helmet->conditions.head))) : nullptr;
            return cosmeticAllowed && wornSuit;
        }

        bool EnsureVanillaForms(bool companion)
        {
            if (!g_formsValidated.baseReady) {
                const auto* hideHelmetAV = LookupForm<RE::ActorValueInfo>(kVanillaHideHelmetActorValueFormID);
                const auto* forceHideHelmetAV = LookupForm<RE::ActorValueInfo>(kForceHideHelmetActorValueFormID);
                RE::TESConditionItem* breathable{};
                RE::TESConditionItem* hazard{};
                if (!hideHelmetAV || !forceHideHelmetAV || !LookupForm<RE::BGSConditionForm>(kHelmetHideConditionFormID)) {
                    REX::ERROR("[Runtime] vanilla helmet presentation forms missing");
                    return false;
                }
                if (!ResolveHelmetHideConditions(breathable, hazard)) {
                    REX::ERROR("[Runtime] vanilla helmet conditions missing; presentation disabled");
                    return false;
                }

                const auto* spacesuitHelmetKeyword = LookupForm<RE::BGSKeyword>(kArmorTypeSpacesuitHelmetFormID);
                const auto* helmetKeyword = LookupEditorID<RE::BGSKeyword>("ArmorTypeHelmet");
                if (!spacesuitHelmetKeyword && !helmetKeyword) {
                    REX::WARN("[Runtime] helmet keywords were not found; equipped-helmet detection will use biped slots only");
                } else {
                    REX::INFO("[Runtime] helmet keywords resolved: spacesuit={}, generic={}",
                        spacesuitHelmetKeyword != nullptr, helmetKeyword != nullptr);
                }

                const auto* notSealedEnvironmentKeyword = LookupEditorID<RE::BGSKeyword>("ENV_Loc_NotSealedEnvironment");
                const auto* breathableAtmosphereCondition = LookupBreathableAtmosphereCondition();
                if (!notSealedEnvironmentKeyword || !breathableAtmosphereCondition) {
                    REX::WARN("[Environment] vanilla forms incomplete: not-sealed keyword={} atmosphere condition={}",
                        notSealedEnvironmentKeyword != nullptr, breathableAtmosphereCondition != nullptr);
                } else {
                    REX::INFO("[Environment] vanilla not-sealed keyword {:08X} and atmosphere condition {:08X} resolved",
                        notSealedEnvironmentKeyword->formID, breathableAtmosphereCondition->formID);
                }
                REX::INFO("[Runtime] render-only helmet actor value resolved to {:08X}", hideHelmetAV->formID);
                g_formsValidated.baseReady = true;
            }
            if (!companion && !g_formsValidated.playerReady) {
                std::array<RE::TESConditionItem*, 7> suitShownItems{};
                if (!ResolvePlayerSuitShownConditions(suitShownItems)) {
                    REX::ERROR("[Runtime] vanilla spacesuit visibility condition missing; presentation disabled");
                    return false;
                }
                g_formsValidated.playerReady = true;
            }
            if (companion && !g_formsValidated.companionReady) {
                const auto* showSuitAV = LookupForm<RE::ActorValueInfo>(kShowSuitActorValueFormID);
                const auto* forceHideSuitAV = LookupForm<RE::ActorValueInfo>(kForceHideSuitActorValueFormID);
                RE::TESConditionItem* suitCosmeticAllowedItem{};
                RE::TESConditionItem* wornSuitItem{};
                if (!showSuitAV || !forceHideSuitAV || !ResolveCompanionSuitConditions(suitCosmeticAllowedItem, wornSuitItem)) {
                    REX::ERROR("[Runtime] NPC suit visibility forms missing; companion disabled");
                    return false;
                }
                g_formsValidated.companionReady = true;
            }
            return true;
        }

    }

    bool EngineMutationBlocked() noexcept
    {
        auto* main = RE::Main::GetSingleton();
        return !main || main->quitGame || main->resetGame;
    }

    FrameUIState SampleFrameUI() noexcept
    {
        static const RE::BSFixedString loadingMenu{ "LoadingMenu" }, faderMenu{ "FaderMenu" },
            mainMenu{ "MainMenu" }, console{ "Console" }, pauseMenu{ "PauseMenu" },
            photoModeMenu{ "PhotoModeMenu" }, dialogueMenu{ "DialogueMenu" },
            osfSettingsMenu{ "OSFSettingsMenu" }, inventoryMenu{ "InventoryMenu" },
            dataMenu{ "DataMenu" }, containerMenu{ "ContainerMenu" }, chargenMenu{ "ChargenMenu" },
            workshopMenu{ "WorkshopMenu" }, spaceshipEditorMenu{ "SpaceshipEditorMenu" },
            monocleMenu{ "MonocleMenu" };
        auto* main = RE::Main::GetSingleton();
        auto* ui = RE::UI::GetSingleton();
        if (!main || main->quitGame || main->resetGame ||
            (ui && (ui->IsMenuOpen(loadingMenu) || ui->IsMenuOpen(mainMenu)))) {
            return { .loading = true };
        }
        if (ui && ui->IsMenuOpen(faderMenu)) return { .fading = true };
        const auto* camera = RE::PlayerCamera::GetSingleton();
        const bool photoCamera = camera && camera->QCameraEquals(RE::CameraState::kPhotoMode);
        const bool blockingMenu = ui && (ui->IsMenuOpen(console) || ui->IsMenuOpen(osfSettingsMenu) ||
            ui->IsMenuOpen(inventoryMenu) || ui->IsMenuOpen(dataMenu) || ui->IsMenuOpen(containerMenu) ||
            ui->IsMenuOpen(chargenMenu) || ui->IsMenuOpen(workshopMenu) || ui->IsMenuOpen(spaceshipEditorMenu));
        const bool photoOrPause = !blockingMenu && (photoCamera ||
            (ui && (ui->IsMenuOpen(photoModeMenu) || ui->IsMenuOpen(pauseMenu))));
        return {
            .menuPaused = !photoOrPause && (main->isGameMenuPaused || blockingMenu),
            .photoModeOpen = photoOrPause,
            .dialogueOpen = ui && ui->IsMenuOpen(dialogueMenu),
            .scannerOpen = ui && ui->IsMenuOpen(monocleMenu)
        };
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
        SyncPlayerHelmetAcoustics(true);
        StopCollarVapor(false);
        if (*m_vanillaSealed && m_headlampPolicy.SuppressedByProtocol()) {
            OnUnsealAbortedStayedSealed();
        }
        m_headlampPolicy.Reset();
        m_hairVisibility.Release(false);
        StopActorAudioChannel(false);
        StopFoleyLayerAudio();
        StopSealPressurizeAudio();
        StopRattleAudio();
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
        m_kinematicsTracker.Reset();
        m_kinematicsHasLast = false;
        ResetFirstPersonForLoad(true);
        ResetHelmetSceneAppearance();
        StopFoleyLayerAudio();
        StopSealPressurizeAudio();
        StopRattleAudio();
        m_exposureTracker.Reset();
        m_rattleDetector.Reset();
        m_headlampPolicy.Reset();
        ResetCollarVaporForLoad(true);
        m_hairVisibility.Release(true);
        m_apparelRefreshPending = false;
        m_adoptPlayerForceHide = false;
        DiscardProxy();
        ForgetProxyFailures();
        InvalidateEquippedHelmet();
        m_equippedHelmetInstance.reset();
        m_transitionSequence = 0;
        m_hasMoveSample = false;
        m_smoothedSpeedMps = 0.0F;
        m_nearbyNpcAhead = false;
        m_nearestNpcDistanceM = -1.0F;
        m_nextNpcScanAt = 0.0;
    }

    bool StarfieldRuntime::Initialize()
    {
        if (!EnsureVanillaForms(m_actor != nullptr)) return false;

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
        SceneAPI();
        m_lastVisualSealed = VisualSealed();
        return true;
    }

    // Live-apply of the OSF-Settings-owned subset. Most fields are read per use;
    // the proxy toggle is edge-triggered and would leave the stow wrong without
    // explicit handling.
    void StarfieldRuntime::ApplySettings(const LiveSettings& live)
    {
        m_policyCadence.Invalidate();
        const auto stowWas = m_settings.stowDisplay;
        static_cast<LiveSettings&>(m_settings) = live;
        if (stowWas == m_settings.stowDisplay) return;
        if (!m_settings.ShowStowedHelmet()) {
            // m_stowedHelmetDesired is kept so re-enabling restores the stow
            // without a reconcile; EnsureProxy refuses while Hidden is selected.
            DestroyProxy();
            ForgetProxyFailures();
            m_stowedRetryFrames = 0;
            return;
        }
        m_stowedRetryFrames = 0;
        if (!m_settings.UseBeltClip()) {
            DestroyTether();
            CancelStowHandoff();
        } else {
            m_tetherSuitDirty = true;
            m_tetherAnchorDirty = true;
            m_tetherHasTick = false;
        }
        if (m_proxy && m_proxyLocation == ProxyLocation::Stow && !IsLoading()) {
            ApplyProxyTransform(ResolveProfile(m_proxyHelmetForm).stow);
            (void)RefreshProxyVisual();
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
        return osf && actor ? osf->GetSceneForActor(actor) : 0;
    }

    std::uint64_t StarfieldRuntime::RegisterSceneEventCallback(OSF::API::OSFSceneEventCallback callback, void* context,
        std::int32_t sceneFilter, std::int32_t eventMask)
    {
        auto* osf = SceneAPI();
        return osf ? osf->RegisterSceneEventCallback(callback, context, sceneFilter, eventMask) : 0;
    }

    RE::NiPointer<RE::NiAVObject> StarfieldRuntime::FirstPersonRoot() const
    {
        if (m_actor) return {};
        auto* player = RE::PlayerCharacter::GetSingleton();
        return player ? player->Get3D(true) : RE::NiPointer<RE::NiAVObject>{};
    }

    RE::NiPointer<RE::NiAVObject> StarfieldRuntime::ActiveFirstPersonRoot(RE::Actor* player) const
    {
        if (m_actor || !player) return {};
        auto* camera = RE::PlayerCamera::GetSingleton();
        if (!camera || !camera->IsInFirstPerson()) return {};
        static const RE::BSFixedString kFirstPersonVar{ "bIsFirstPerson" };
        bool inView = false;
        if (!player->GetGraphVariableImplBool(kFirstPersonVar, inView) || !inView) return {};
        auto root = FirstPersonRoot();
        if (!root || (m_firstPersonPropRoot && root.get() != m_firstPersonPropRoot.get())) return {};
        return root;
    }

    bool StarfieldRuntime::IsPlayerInFirstPersonView(RE::Actor* player) const
    {
        return ActiveFirstPersonRoot(player) != nullptr;
    }

    bool StarfieldRuntime::CanStartFirstPerson(RE::Actor* player) const
    {
        const auto root = ActiveFirstPersonRoot(player);
        if (!root || Seated(player)) return false;
        auto* carrier = root->GetObjectByName(CarrierNodeName());
        return carrier && carrier->GetAsNiNode() != nullptr;
    }

    void StarfieldRuntime::PlayFirstPersonAudio(const char* spec)
    {
        const auto* engine = EngineAPI();
        if (!engine || !spec || !*spec) return;
        if (!m_firstPersonAudioChannel) {
            OSF::API::AudioChannelOptions opts{};
            opts.latestPending = 1;
            m_firstPersonAudioChannel = engine->CreateAudioChannelWithOptions(&opts);
            if (!m_firstPersonAudioChannel) m_firstPersonAudioChannel = engine->CreateAudioChannel();
        }
        if (!m_firstPersonAudioChannel || !engine->PlayAudioChannel(m_firstPersonAudioChannel, spec)) {
            REX::WARN("[FirstPerson] could not play '{}'", spec);
        }
    }

    void StarfieldRuntime::StopFirstPersonAudio()
    {
        m_firstPersonRedirectAudio = false;
        if (!m_firstPersonAudioChannel) return;
        // A world reset has already revoked the channel; closing it again is harmless.
        if (const auto* engine = EngineAPI()) engine->CloseAudioChannel(m_firstPersonAudioChannel);
        m_firstPersonAudioChannel = 0;
    }

    void StarfieldRuntime::EnsureActorAudioChannel(RE::Actor* actor)
    {
        const auto* engine = EngineAPI();
        if (!engine || !actor) return;
        if (!m_actorAudioChannel) {
            OSF::API::AudioChannelOptions opts{};
            opts.latestPending = 1;
            m_actorAudioChannel = engine->CreateAudioChannelWithOptions(&opts);
            if (!m_actorAudioChannel) m_actorAudioChannel = engine->CreateAudioChannel();
        }
        if (m_actorAudioChannel && !m_actorAudioBound) {
            m_actorAudioBound = engine->BindActorSoundChannel(actor, m_actorAudioChannel);
        }
    }

    void StarfieldRuntime::StopActorAudioChannel(bool rebind, RE::Actor* actor)
    {
        if (m_actorAudioChannel) {
            if (const auto* engine = EngineAPI()) engine->CloseAudioChannel(m_actorAudioChannel);
            m_actorAudioChannel = 0;
            m_actorAudioBound = false;
        }
        if (rebind && actor) EnsureActorAudioChannel(actor);
    }

    void StarfieldRuntime::PlayActorAudio(RE::Actor* actor, const char* spec, std::uint64_t detectedNs)
    {
        const auto* engine = EngineAPI();
        if (!engine || !actor || !spec || !*spec) return;
        EnsureActorAudioChannel(actor);
        if (!m_actorAudioChannel) return;
        bool played = false;
        if (engine->PlayRoleAudioChannelAt && engine->AudioClockNs) {
            const auto timestamp = detectedNs ? detectedNs : engine->AudioClockNs();
            played = engine->PlayRoleAudioChannelAt(m_actorAudioChannel, actor, spec, timestamp);
        } else if (!m_actor) {
            played = engine->PlayAudioChannel(m_actorAudioChannel, spec);
        }
        if (!played) REX::WARN("[Runtime] could not play actor audio '{}'", spec);
    }

    void StarfieldRuntime::EnsureFoleyLayerChannel()
    {
        const auto* engine = EngineAPI();
        if (!engine || m_foleyLayerChannel) return;
        OSF::API::AudioChannelOptions opts{};
        opts.latestPending = 1;
        opts.maxAgeMs = 250;
        m_foleyLayerChannel = engine->CreateAudioChannelWithOptions(&opts);
        if (!m_foleyLayerChannel) m_foleyLayerChannel = engine->CreateAudioChannel();
    }

    void StarfieldRuntime::StopFoleyLayerAudio()
    {
        if (!m_foleyLayerChannel) return;
        if (const auto* engine = EngineAPI()) engine->CloseAudioChannel(m_foleyLayerChannel);
        m_foleyLayerChannel = 0;
    }

    void StarfieldRuntime::PlayFoleyLayerAudio(RE::Actor* actor, const char* spec, std::uint64_t detectedNs)
    {
        const auto* engine = EngineAPI();
        if (!engine || !actor || !spec || !*spec) return;
        EnsureFoleyLayerChannel();
        if (!m_foleyLayerChannel) return;
        bool played = false;
        if (!m_actor && m_activeFirstPersonScene) {
            if (engine->PlayAudioChannelAt && engine->AudioClockNs) {
                const auto timestamp = detectedNs ? detectedNs : engine->AudioClockNs();
                played = engine->PlayAudioChannelAt(m_foleyLayerChannel, spec, timestamp);
            } else {
                played = engine->PlayAudioChannel(m_foleyLayerChannel, spec);
            }
        } else if (engine->PlayRoleAudioChannelAt && engine->AudioClockNs) {
            const auto timestamp = detectedNs ? detectedNs : engine->AudioClockNs();
            played = engine->PlayRoleAudioChannelAt(m_foleyLayerChannel, actor, spec, timestamp);
        } else if (!m_actor) {
            // Companions must never fall back to centered listener audio.
            played = engine->PlayAudioChannel(m_foleyLayerChannel, spec);
        }
        if (!played) REX::DEBUG("[Audio] could not play foley stem '{}' for actor {:08X}", spec, actor->formID);
    }

    void StarfieldRuntime::EnsureSealPressurizeChannel()
    {
        const auto* engine = EngineAPI();
        if (!engine || m_sealPressurizeChannel) return;
        OSF::API::AudioChannelOptions opts{};
        opts.latestPending = 1;
        opts.maxAgeMs = 250;
        m_sealPressurizeChannel = engine->CreateAudioChannelWithOptions(&opts);
        if (!m_sealPressurizeChannel) m_sealPressurizeChannel = engine->CreateAudioChannel();
    }

    void StarfieldRuntime::StopSealPressurizeAudio()
    {
        if (!m_sealPressurizeChannel) return;
        if (const auto* engine = EngineAPI()) engine->CloseAudioChannel(m_sealPressurizeChannel);
        m_sealPressurizeChannel = 0;
    }

    void StarfieldRuntime::PlaySealPressurizeAudio()
    {
        if (m_actor) return;
        const auto* engine = EngineAPI();
        if (!engine) return;
        EnsureSealPressurizeChannel();
        if (!m_sealPressurizeChannel) return;
        const char* spec = SealPressurizeStem();
        bool played = false;
        if (engine->PlayAudioChannelAt && engine->AudioClockNs) {
            played = engine->PlayAudioChannelAt(m_sealPressurizeChannel, spec, engine->AudioClockNs());
        } else {
            played = engine->PlayAudioChannel(m_sealPressurizeChannel, spec);
        }
        if (!played) REX::DEBUG("[Audio] could not play visor seal pressurize stem '{}'", spec);
    }

    void StarfieldRuntime::EnsureRattleAudioChannel()
    {
        const auto* engine = EngineAPI();
        if (!engine || m_rattleAudioChannel) return;
        OSF::API::AudioChannelOptions opts{};
        opts.latestPending = 1;
        opts.maxAgeMs = 250;
        m_rattleAudioChannel = engine->CreateAudioChannelWithOptions(&opts);
        if (!m_rattleAudioChannel) m_rattleAudioChannel = engine->CreateAudioChannel();
    }

    void StarfieldRuntime::StopRattleAudio()
    {
        if (!m_rattleAudioChannel) return;
        if (const auto* engine = EngineAPI()) engine->CloseAudioChannel(m_rattleAudioChannel);
        m_rattleAudioChannel = 0;
    }

    void StarfieldRuntime::PlayRattleAudio(RE::Actor* actor, const char* spec)
    {
        const auto* engine = EngineAPI();
        if (!engine || !actor || !spec || !*spec) return;
        EnsureRattleAudioChannel();
        if (!m_rattleAudioChannel) return;
        bool played = false;
        if (engine->PlayRoleAudioChannelAt && engine->AudioClockNs) {
            played = engine->PlayRoleAudioChannelAt(m_rattleAudioChannel, actor, spec, engine->AudioClockNs());
        } else if (!m_actor) {
            played = engine->PlayAudioChannel(m_rattleAudioChannel, spec);
        }
        if (!played) REX::DEBUG("[Audio] could not play belt rattle '{}' for actor {:08X}", spec, actor->formID);
    }

    void StarfieldRuntime::StopTransitionAudio()
    {
        if (m_activeFirstPersonScene) StopFirstPersonAudio();
        else StopActorAudioChannel(false);
        StopFoleyLayerAudio();
        StopSealPressurizeAudio();
        m_firstPersonRedirectAudio = false;
        m_thirdPersonRedirectAudio = false;
    }

    void StarfieldRuntime::BeginFirstPersonFade(bool fadeIn, std::optional<float> durationOverride)
    {
        if (!m_firstPersonProp) {
            const auto root = FirstPersonRoot();
            bool ambiguous = false;
            if (auto prop = FindSceneProp(root, &ambiguous)) {
                m_firstPersonProp = std::move(prop);
                m_firstPersonPropRoot = root;
                CollectGeometryObjects(m_firstPersonProp.get(), m_firstPersonPropObjects);
            } else if (ambiguous) {
                REX::WARN("[FirstPerson] ambiguous scene props; skipping fade");
            }
        }
        if (!m_firstPersonProp || m_firstPersonPropObjects.empty()) return;
        const auto nextMode = fadeIn ? FirstPersonFadeMode::FadeIn : FirstPersonFadeMode::FadeOut;
        if (m_firstPersonFadeMode == nextMode) return;
        const float target = fadeIn ? 1.0F : 0.0F;
        if (m_firstPersonFadeMode == FirstPersonFadeMode::None) {
            m_firstPersonFadeFrom = fadeIn ? 0.0F : 1.0F;
            m_firstPersonFadeAlpha = m_firstPersonFadeFrom;
        } else {
            m_firstPersonFadeFrom = std::clamp(m_firstPersonFadeAlpha, 0.0F, 1.0F);
        }
        const float baseDuration = fadeIn ? FirstPerson::kBrowSweepFadeInSeconds : FirstPerson::kBrowSweepFadeOutSeconds;
        const float span = std::abs(target - m_firstPersonFadeFrom);
        m_firstPersonFadeDuration = durationOverride && std::isfinite(*durationOverride)
            ? std::max(0.03F, *durationOverride)
            : std::max(0.03F, baseDuration * span);
        m_firstPersonFadeMode = nextMode;
        m_firstPersonFadeStart = std::chrono::steady_clock::now();
        TickFirstPersonFade(false);
    }

    void StarfieldRuntime::EndFirstPersonFade(bool retiredWorld)
    {
        const bool loading = m_firstPersonPropRoot && !retiredWorld && IsLoading();
        const auto currentRoot = m_firstPersonPropRoot && !retiredWorld && !loading ? FirstPersonRoot() : RE::NiPointer<RE::NiAVObject>{};
        switch (ChooseFadeCleanup(retiredWorld, loading, m_firstPersonPropRoot.get(), currentRoot.get())) {
        case FadeCleanup::Wait:
            // Keep both the Model and the old prop pinned through a transient load.
            // The original skeleton can return, with its keys and tiny scale intact.
            m_firstPersonFadeMode = FirstPersonFadeMode::AwaitingCleanup;
            return;
        case FadeCleanup::Restore:
            if (m_firstPersonScaleGuarded && m_firstPersonProp) {
                m_firstPersonProp->local.scale = m_firstPersonRestoredScale;
                Util::UpdateOwnedVisual(m_firstPersonProp.get(), m_firstPersonPropRoot.get());
            }
            m_firstPersonFade.Restore();
            break;
        case FadeCleanup::Discard:
            m_firstPersonFade.Discard();
            break;
        }
        m_firstPersonFadeMode = FirstPersonFadeMode::None;
        m_firstPersonFadeFrom = 1.0F;
        m_firstPersonFadeAlpha = 1.0F;
        m_firstPersonFadeDuration = FirstPerson::kBrowSweepFadeOutSeconds;
        m_firstPersonScaleGuarded = false;
        m_firstPersonRestoredScale = 1.0F;
        m_firstPersonProp.reset();
        m_firstPersonPropRoot.reset();
        m_firstPersonPropObjects.clear();
    }

    void StarfieldRuntime::TickFirstPersonFade(bool loading)
    {
        if (m_firstPersonFadeMode == FirstPersonFadeMode::None) return;
        SP_PROFILE_SCOPE("Vfx.FirstPersonFade");
        FrameProfiler::Scope scope{ PerfZone::FirstPersonFade };
        if (m_firstPersonFadeMode == FirstPersonFadeMode::AwaitingCleanup || loading || EngineMutationBlocked()) {
            EndFirstPersonFade();
            return;
        }
        const auto root = FirstPersonRoot();
        if (!m_firstPersonProp || !root || root.get() != m_firstPersonPropRoot.get()) {
            EndFirstPersonFade();
            return;
        }
        const float elapsed = std::chrono::duration<float>(std::chrono::steady_clock::now() - m_firstPersonFadeStart).count();
        const float t = m_firstPersonFadeDuration > 0.0F ? std::clamp(elapsed / m_firstPersonFadeDuration, 0.0F, 1.0F) : 1.0F;
        if (m_firstPersonFadeMode == FirstPersonFadeMode::FadeIn) {
            if (t >= 1.0F) {
                if (m_firstPersonScaleGuarded) {
                    m_firstPersonProp->local.scale = m_firstPersonRestoredScale;
                    Util::UpdateOwnedVisual(m_firstPersonProp.get(), root.get());
                    m_firstPersonScaleGuarded = false;
                }
                m_firstPersonFade.Restore();
                m_firstPersonFadeAlpha = 1.0F;
                m_firstPersonFadeFrom = 1.0F;
                m_firstPersonFadeMode = FirstPersonFadeMode::None;
                return;
            }
            const float opacity = FirstPerson::EvaluateBrowSweepAlpha(t, true, m_firstPersonFadeFrom);
            m_firstPersonFadeAlpha = opacity;
            const auto applied = m_firstPersonFade.Apply(m_firstPersonPropObjects, opacity);
            if (applied < m_firstPersonPropObjects.size()) {
                if (!m_firstPersonScaleGuarded) {
                    m_firstPersonRestoredScale = m_firstPersonProp->local.scale;
                    m_firstPersonProp->local.scale = kFirstPersonScaleGuard;
                    Util::UpdateOwnedVisual(m_firstPersonProp.get(), root.get());
                    m_firstPersonScaleGuarded = true;
                }
            } else if (m_firstPersonScaleGuarded) {
                m_firstPersonProp->local.scale = m_firstPersonRestoredScale;
                Util::UpdateOwnedVisual(m_firstPersonProp.get(), root.get());
                m_firstPersonScaleGuarded = false;
            }
            return;
        }

        const float opacity = FirstPerson::EvaluateBrowSweepAlpha(t, false, m_firstPersonFadeFrom);
        m_firstPersonFadeAlpha = opacity;
        const auto applied = m_firstPersonFade.Apply(m_firstPersonPropObjects, opacity);
        if (m_firstPersonScaleGuarded && applied == m_firstPersonPropObjects.size()) {
            m_firstPersonProp->local.scale = m_firstPersonRestoredScale;
            Util::UpdateOwnedVisual(m_firstPersonProp.get(), root.get());
            m_firstPersonScaleGuarded = false;
        }
    }

    void StarfieldRuntime::UpdateFirstPersonJuice(double nowSeconds, const FrameUIState& ui, bool loading, std::int32_t activeSceneHandle)
    {
        if (m_actor) return;
        SP_PROFILE_SCOPE("FirstPerson.JuiceUpdate");
        if (!loading && !FirstPersonCameraHook::Installed()) {
            (void)FirstPersonCameraHook::Install();
        }
        auto* player = GetActor();
        const bool in1P = !loading && !ui.fading && !ui.menuPaused && !ui.photoModeOpen &&
                          !EngineMutationBlocked() && player && IsPlayerInFirstPersonView(player);
        if (!in1P) {
            if (m_firstPersonCameraImpulse.Active()) {
                m_firstPersonCameraImpulse.Clear();
            }
            FirstPersonCameraHook::Clear();
            if (m_firstPersonLag.Initialized()) {
                m_firstPersonLag.Reset();
            }
            Grip::ResetFirstPersonLag();
            m_firstPersonJuiceLastTime = -1.0;
            return;
        }

        if (!m_activeFirstPersonScene && !m_firstPersonCameraImpulse.Active()) {
            if (m_firstPersonLag.Initialized()) {
                m_firstPersonLag.Reset();
                Grip::ResetFirstPersonLag();
            }
            FirstPersonCameraHook::Clear();
            m_firstPersonJuiceLastTime = -1.0;
            return;
        }

        float dt = 0.0F;
        if (m_firstPersonJuiceLastTime >= 0.0 && nowSeconds > m_firstPersonJuiceLastTime) {
            dt = static_cast<float>(std::clamp(
                nowSeconds - m_firstPersonJuiceLastTime, 0.0, static_cast<double>(FirstPerson::kMaxJuiceDtSec)));
        }
        m_firstPersonJuiceLastTime = nowSeconds;

        const float yawRad = player->data.angle.z;
        const float pitchRad = player->data.angle.x;
        const float posX = player->data.location.x;
        const float posY = player->data.location.y;
        const auto lagPose = m_firstPersonLag.Update(dt, yawRad, pitchRad, posX, posY);

        if (m_activeFirstPersonScene) {
            Grip::PublishFirstPersonLag(lagPose);
            if (activeSceneHandle && m_pendingRedirectNode.empty() && m_sceneOwnership.Owns(activeSceneHandle)) {
                if (const auto* engine = EngineAPI(); engine && engine->ReadScenePlayback) {
                    OSF::API::ScenePlaybackTime pb{};
                    if (engine->ReadScenePlayback(activeSceneHandle, &pb)) {
                        if (const auto beat = m_firstPersonBeats.ObserveFrame(m_activeNodeId, pb.time * FirstPerson::kFps)) {
                            m_firstPersonCameraImpulse.Trigger(*beat);
                        }
                    }
                }
            }
        } else {
            Grip::ResetFirstPersonLag();
        }

        const auto impulse = m_firstPersonCameraImpulse.Update(dt, m_firstPersonLag.LookAngularSpeedRadPerSec());
        FirstPersonCameraHook::PublishImpulse(impulse);
    }

    void StarfieldRuntime::ResetFirstPersonForLoad(bool retiredWorld)
    {
        StopFirstPersonAudio();
        StopFoleyLayerAudio();
        StopSealPressurizeAudio();
        EndFirstPersonFade(retiredWorld);
        m_activeFirstPersonScene = false;
        m_transitionSequence = 0;
        m_hasMoveSample = false;
        m_smoothedSpeedMps = 0.0F;
        m_nearbyNpcAhead = false;
        m_nearestNpcDistanceM = -1.0F;
        m_nextNpcScanAt = 0.0;
        m_pendingFirstPersonFadeOut = false;
        m_firstPersonLag.Reset();
        m_firstPersonCameraImpulse.Clear();
        m_firstPersonBeats.Reset();
        m_firstPersonJuiceLastTime = -1.0;
        if (!m_actor) {
            Grip::ResetFirstPersonLag();
            FirstPersonCameraHook::Clear();
        }
    }

    float StarfieldRuntime::ResolveHelmetTempoMultiplier() const
    {
        auto* helmet = ResolveStandaloneHelmet();
        if (!helmet) return 1.0F;
        return Grip::ResolveHelmetMassProfile(helmet, ResolveEquippedModelFit()).tempoMultiplier;
    }

    void StarfieldRuntime::TickProceduralKinematics(double nowSeconds, bool frozen)
    {
        auto* actor = GetActor();
        if (!actor || !std::isfinite(nowSeconds)) {
            m_kinematicsHasLast = false;
            return;
        }
        float dt = 1.0F / 60.0F;
        if (m_kinematicsHasLast) {
            dt = static_cast<float>(nowSeconds - m_kinematicsLastSec);
        }
        m_kinematicsLastSec = nowSeconds;
        m_kinematicsHasLast = true;
        const auto loc = actor->data.location;
        // Starfield data.angle.z increases clockwise; negate for right-handed CCW yaw around actor +Z.
        const float ccwYawRad = -actor->data.angle.z;
        const auto snapshot = m_kinematicsTracker.Step(dt, { loc.x, loc.y, loc.z }, ccwYawRad, frozen);
        Grip::UpdateActorKinematics(actor->formID, snapshot);
    }
    std::int32_t StarfieldRuntime::StartActorScene(const char* scene, float blendIn, bool firstPerson, float speed)
    {
        auto* osf = SceneAPI();
        auto* actor = GetActor();
        const auto* helmet = ResolveStandaloneHelmet();
        if (!osf || !actor || !helmet || !ResolveProfile(helmet->formID).SupportsProxy()) return 0;

        const float effectiveSpeed = (std::isfinite(speed) && speed > 0.0F) ? speed : 1.0F;
        OSF::API::OSFStartOptions options;
        options.fadeMode = 0;
        options.followActorMode = 1;
        options.sceneControlsMode = 0;
        options.playerInputLockMode = 0;
        std::copy_n("none", 5, options.camera);
        options.speed = effectiveSpeed;
        options.blendIn = blendIn;

        RE::Actor* actors[]{ actor };
        std::int32_t handle{};
        m_appearanceSceneProp.reset();
        EndFirstPersonFade();
        // Synchronous frame-0 cues can arrive inside StartScene before it returns.
        m_activeFirstPersonScene = firstPerson;
        m_activeNodeId = scene ? scene : "";
        m_pendingRedirectNode.clear();
        m_autoAdvanceSuppressed = false;
        m_pendingFirstPersonFadeOut = false;
        m_firstPersonRedirectAudio = false;
        m_thirdPersonRedirectAudio = false;
        if (!m_actor) {
            m_firstPersonLag.Reset();
            Grip::ResetFirstPersonLag();
            m_firstPersonJuiceLastTime = -1.0;
            m_firstPersonBeats.Reset(firstPerson ? std::string_view{ m_activeNodeId } : std::string_view{}, 0.0F);
        }
        if (!firstPerson) StopActorAudioChannel(true, actor);
        m_sceneOwnership.BeginStart();
        m_frameRoot.reset();
        try {
            FrameProfiler::Scope scope{ PerfZone::SceneStart };
            handle = osf->StartScene(actors, 1, scene, options);
        } catch (...) {
            // The ABI reports rejection as zero. Release first-person state
            // and temporary cue ownership on an exceptional return as well.
            m_sceneOwnership.Reset();
            REX::WARN("[Runtime] OSF threw while starting scene '{}'", scene);
        }
        m_frameRoot.reset();
        m_sceneOwnership.EndStart(handle);
        if (!handle) {
            if (m_activeFirstPersonScene) StopFirstPersonAudio();
            ResetHelmetSceneAppearance();
        } else if (std::abs(effectiveSpeed - 1.0F) > 1e-4F) {
            if (const auto* engine = EngineAPI(); engine && engine->SetSceneSpeed) {
                (void)engine->SetSceneSpeed(handle, effectiveSpeed);
            }
        }
        REX::INFO("[Runtime] OSF scene '{}' -> handle {:#010x} actor={:08X} speed={:.3f}", scene, handle, actor->formID, effectiveSpeed);
        return handle;
    }

    void StarfieldRuntime::ResetHelmetSceneAppearance()
    {
        EndFirstPersonFade();
        StopActorAudioChannel(false);
        m_activeFirstPersonScene = false;
        m_activeNodeId.clear();
        m_pendingRedirectNode.clear();
        m_autoAdvanceSuppressed = false;
        m_pendingFirstPersonFadeOut = false;
        m_firstPersonRedirectAudio = false;
        m_thirdPersonRedirectAudio = false;
        m_firstPersonLag.Reset();
        m_firstPersonBeats.Reset();
        if (!m_actor) Grip::ResetFirstPersonLag();
        m_sceneOwnership.Reset();
        m_appearanceSceneProp.reset();
        CancelPickupBlend();
        EndTetherStrapTracking();
    }

    bool StarfieldRuntime::HandleHelmetSceneEvent(const OSF::API::OSFSceneEvent& event, bool& needsReconcile)
    {
        auto* actor = GetActor();
        if (!actor) return false;
        if (event.actor && (event.actor != actor || event.actor->formID != actor->formID)) return false;
        m_frameRoot.reset(); // A synchronous cue can arrive after apparel or actor 3D was unloaded.
        if (IsLoading() || !ActorLoaded()) {
            if (m_sceneOwnership.Owns(event.sceneHandle)) needsReconcile = true;
            return false;
        }
        const auto actorScene = [&] { return m_osf ? m_osf->GetSceneForActor(actor) : 0; };
        if (!m_sceneOwnership.Accepts(event.sceneHandle, true, actorScene)) return false;
        // When event.actor is null (unscoped scene cues), also verify the actor's live
        // scene handle matches so a companion cue can never cross onto the player or a peer.
        if (!event.actor && event.eventType != OSF::API::SceneEventType::kSceneEnd && m_osf) {
            const auto liveHandle = actorScene();
            if (liveHandle != 0 && liveHandle != event.sceneHandle) return false;
        }
        if (HelmetPresentationExcluded()) {
            needsReconcile = true;
            return false;
        }
        if (!m_pendingRedirectNode.empty()) {
            if (event.eventType == OSF::API::SceneEventType::kNodeTransition) {
                m_pendingRedirectNode.clear();
            } else if (event.eventType == OSF::API::SceneEventType::kCue) {
                const std::string_view eventNode{ event.node ? event.node : "" };
                if (eventNode == m_pendingRedirectNode || !RedirectPending(event.sceneHandle)) {
                    m_pendingRedirectNode.clear();
                } else {
                    return false; // Ignore outgoing-node cues while the replacement is in flight.
                }
            }
        }
        RefreshHelmetPresentation(); // Accepted synchronous cues can write before the next actor frame.
        m_frameRoot.reset(); // Native scene work may rebuild apparel synchronously.
        if (event.eventType == OSF::API::SceneEventType::kSceneEnd) {
            if (m_activeFirstPersonScene) {
                REX::INFO("[FirstPerson] scene {:#010x} ended cause={}", event.sceneHandle, event.cause);
                if (event.cause != 0) StopFirstPersonAudio();
            }
            if (event.cause != 0) StopFoleyLayerAudio();
            ResetHelmetSceneAppearance();
        } else if (event.eventType == OSF::API::SceneEventType::kNodeTransition) {
            if (event.node && event.node[0]) {
                const bool wasFirstPerson = m_activeFirstPersonScene;
                m_activeNodeId = event.node;
                m_activeFirstPersonScene = !m_actor && FirstPerson::IsFirstPersonNode(m_activeNodeId);
                if (wasFirstPerson && !m_activeFirstPersonScene) {
                    EndFirstPersonFade(false);
                    m_firstPersonCameraImpulse.Clear();
                    FirstPersonCameraHook::Clear();
                    m_firstPersonLag.Reset();
                    Grip::ResetFirstPersonLag();
                    m_firstPersonBeats.Reset();
                    m_firstPersonJuiceLastTime = -1.0;
                    m_pendingFirstPersonFadeOut = false;
                } else if (!wasFirstPerson && m_activeFirstPersonScene) {
                    m_firstPersonLag.Reset();
                    Grip::ResetFirstPersonLag();
                    m_firstPersonJuiceLastTime = -1.0;
                }
            }
            if (m_tetherStrapTrack == TetherStrapTrackMode::PostUnclip) {
                m_tetherStrapTrack = TetherStrapTrackMode::None;
            }
        } else if (event.eventType == OSF::API::SceneEventType::kCue && event.cue) {
            if (event.node && event.node[0] && m_activeNodeId != event.node) {
                const bool wasFirstPerson = m_activeFirstPersonScene;
                m_activeNodeId = event.node;
                m_activeFirstPersonScene = !m_actor && FirstPerson::IsFirstPersonNode(m_activeNodeId);
                if (wasFirstPerson && !m_activeFirstPersonScene) {
                    EndFirstPersonFade(false);
                    m_firstPersonCameraImpulse.Clear();
                    FirstPersonCameraHook::Clear();
                    m_firstPersonLag.Reset();
                    Grip::ResetFirstPersonLag();
                    m_firstPersonBeats.Reset();
                    m_firstPersonJuiceLastTime = -1.0;
                    m_pendingFirstPersonFadeOut = false;
                } else if (!wasFirstPerson && m_activeFirstPersonScene) {
                    m_firstPersonLag.Reset();
                    Grip::ResetFirstPersonLag();
                    m_firstPersonJuiceLastTime = -1.0;
                }
            }
            const std::string_view cue{ event.cue };
            if (cue == "suitprotocol.helmet.apply_appearance") {
                ApplySceneHelmetAppearance(actor, event.sceneHandle);
            } else if (cue == "suitprotocol.helmet.show_head") {
                if (!VisualSealed()) {
                    PlayFoleyLayerAudio(actor, LatchStemFor(ResolveEquippedHelmetArchetype()), event.detectedNs);
                    if (!m_actor) ControllerHaptics::TriggerPlayerCue(HapticCue::CollarLock);
                }
                if (m_activeFirstPersonScene) EndFirstPersonFade(false);
            } else if (cue == "suitprotocol.helmet.hide_head") {
                if (VisualSealed()) {
                    const bool recentlyExposed = m_exposureTracker.ConsumeUnsealPressureState(Util::NowSeconds());
                    PlayFoleyLayerAudio(actor, UnsealGasketStem(recentlyExposed), event.detectedNs);
                    if (!m_actor) {
                        ControllerHaptics::TriggerPlayerCue(recentlyExposed ? HapticCue::PressurizeHiss : HapticCue::GasketBreak);
                    }
                }
            } else if (!m_activeFirstPersonScene && cue == "suitprotocol.stow.suspend") {
                if (m_activeNodeId != HelmetScenes::SealFromHold &&
                    m_activeNodeId != HelmetScenes::SealFromHoldHeller) {
                    BeginTetherUnstowPull();
                }
            } else if (!m_activeFirstPersonScene && cue == "suitprotocol.tether.unclip") {
                HandleTetherUnclipCue(event.detectedNs);
            } else if (!m_activeFirstPersonScene && cue == "suitprotocol.hold.exit") {
                if (m_tetherStrapTrack == TetherStrapTrackMode::PostUnclip) {
                    m_tetherStrapTrack = TetherStrapTrackMode::None;
                }
            } else if (!m_activeFirstPersonScene && cue == "suitprotocol.audio.unstow") {
                PlayActorAudio(actor, kUnstowFoleySound, event.detectedNs);
            } else if (!m_activeFirstPersonScene && cue == "suitprotocol.audio.stow") {
                PlayActorAudio(actor, kStowFoleySound, event.detectedNs);
            } else if (!m_activeFirstPersonScene && cue == "suitprotocol.audio.unstow_tucked") {
                PlayActorAudio(actor, kUnstowFoleyTuckedSound, event.detectedNs);
            } else if (!m_activeFirstPersonScene && cue == "suitprotocol.audio.stow_tucked") {
                PlayActorAudio(actor, kStowFoleyTuckedSound, event.detectedNs);
            } else if (!m_activeFirstPersonScene && cue == "suitprotocol.hold.enter" &&
                       std::exchange(m_thirdPersonRedirectAudio, false)) {
                // Cut the redirected F42 remove track before its early F114 hip click fires during the 3s hold.
                StopActorAudioChannel(true, actor);
            } else if (m_activeFirstPersonScene) {
                if (const auto beat = m_firstPersonBeats.ObserveCue(m_activeNodeId, cue)) {
                    m_firstPersonCameraImpulse.Trigger(*beat);
                    FirstPersonCameraHook::PublishImpulse(m_firstPersonCameraImpulse.Current());
                }
                if (cue == "suitprotocol.audio.1p_equip") {
                    m_firstPersonRedirectAudio = false;
                    PlayFirstPersonAudio(kFirstPersonEquipSound);
                    if (!m_actor && m_settings.UseBeltClip()) {
                        ControllerHaptics::TriggerPlayerCue(HapticCue::CarabinerSnap);
                    }
                } else if (cue == "suitprotocol.audio.1p_remove") {
                    m_firstPersonRedirectAudio = false;
                    PlayFirstPersonAudio(kFirstPersonRemoveSound);
                } else if (cue == "suitprotocol.audio.1p_stow") {
                    if (std::exchange(m_firstPersonRedirectAudio, false)) {
                        PlayFirstPersonAudio(m_settings.UseBeltClip() ? kStowFoleySound : kStowFoleyTuckedSound);
                    }
                    if (!m_actor && m_settings.UseBeltClip()) {
                        ControllerHaptics::TriggerPlayerCue(HapticCue::CarabinerSnap);
                    }
                } else if (cue == "suitprotocol.helmet.fade_in") BeginFirstPersonFade(true);
                else if (cue == "suitprotocol.helmet.fade_out") BeginFirstPersonFade(false);
                else if (cue == "suitprotocol.transition.commit") {
                    REX::INFO("[FirstPerson] scene {:#010x} committed", event.sceneHandle);
                } else if (cue == "suitprotocol.stow.resume") {
                    EndFirstPersonFade(false);
                }
            }
        }
        return true;
    }

    void StarfieldRuntime::ApplySceneHelmetAppearance(RE::Actor* actor, std::int32_t sceneHandle, bool restoreIdentity)
    {
        if (!m_osf || m_osf->GetSceneForActor(actor) != sceneHandle) return;
        const bool firstPerson = !m_actor && m_activeFirstPersonScene;
        const auto* fit = ResolveEquippedModelFit();
        const auto root = firstPerson ? FirstPersonRoot() : ResolveActorRoot();
        bool ambiguous = false;
        auto prop = FindSceneProp(root, &ambiguous);
        if (ambiguous) { REX::WARN("[HelmetAppearance] ambiguous scene props; skipping"); return; }
        if (!prop) return;
        (void)Util::StripCollision(prop.get());
        // Material swaps mutate the clone once; a reattach only needs the fit.
        // Always apply material swaps to non-disabled helmets even when no model fit is installed.
        if (!m_equippedModelFitDisabled && prop.get() != m_appearanceSceneProp.get() &&
            ApplyHelmetAppearance(prop.get(), ResolveEquippedHelmet(), m_equippedHelmetInstance.get())) {
            m_appearanceSceneProp = prop;
        }
        CancelPickupBlend();
        if (fit || restoreIdentity) {
            // Every attach resets OSF's local transform, even for the same object.
            // Every built-in scene attaches at identity. Rebuild from identity
            // on every cue, never from the already-corrected local transform.
            ApplyTransform(*prop, ProxyAttachment{}, fit);
            if (firstPerson && m_firstPersonScaleGuarded) {
                m_firstPersonRestoredScale = prop->local.scale;
                prop->local.scale = kFirstPersonScaleGuard;
            }
            if (!Util::UpdateOwnedVisual(prop.get(), root.get())) {
                REX::WARN("[HelmetFit] scene prop update failed");
            } else {
                REX::INFO("[HelmetFit] scene {:#010x} applied {} actor={:08X}{}", sceneHandle,
                    fit ? fit->id : "identity", actor->formID, firstPerson ? " (1P)" : "");
            }
        } else if (firstPerson) {
            REX::INFO("[HelmetFit] scene {:#010x} applied identity actor={:08X} (1P)", sceneHandle, actor->formID);
        }
        if (!firstPerson && !restoreIdentity) {
            BeginPickupBlend(prop, root, prop->local);
        }
        if (firstPerson) {
            m_firstPersonProp = prop;
            m_firstPersonPropRoot = root;
            CollectGeometryObjects(prop.get(), m_firstPersonPropObjects);
            if (std::exchange(m_pendingFirstPersonFadeOut, false)) {
                BeginFirstPersonFade(false, m_pendingFirstPersonFadeDuration);
            }
        }
    }

    std::int32_t StarfieldRuntime::StartTransition(const Request& request)
    {
        const bool equip = IsSealed(request.target);
        const auto* fit = ResolveEquippedModelFit();
        auto* actor = GetActor();
        auto* helmet = ResolveStandaloneHelmet();
        SocialGlance glance{};
        if (m_actor && request.socialGlance && actor) {
            if (auto* player = RE::PlayerCharacter::GetSingleton(); player && player != actor) {
                const auto& cPos = actor->data.location;
                const auto& pPos = player->data.location;
                glance = ComputeSocialGlance(
                    { cPos.x, cPos.y, cPos.z },
                    actor->data.angle.z,
                    { pPos.x, pPos.y, pPos.z });
            }
        }
        Grip::Select(actor, helmet, !equip, fit, ResolveBeltTetherReachDelta(), glance);

        const float urgencyTempo = ComputeTransitionTempo({
            .urgency = request.urgency,
            .actorFormID = ActorFormID(),
            .transitionSequence = m_transitionSequence,
            .isCompanion = m_actor != nullptr
        });
        const float massTempo = helmet ? Grip::ResolveHelmetMassProfile(helmet, fit).tempoMultiplier : 1.0F;
        const float tempo = Juice::ComposeMassScaledSpeed(urgencyTempo, massTempo);

        const auto finalizeStart = [&](std::int32_t handle) {
            if (handle) {
                ++m_transitionSequence;
                if (std::abs(tempo - 1.0F) > 1e-4F) {
                    (void)SetSceneSpeed(handle, tempo);
                }
                REX::DEBUG("[Pacing {:08X}] scene={:#010x} urgency={} speed={:.3f} glance={} (yaw={:+.1f}deg pitch={:+.1f}deg)",
                    ActorFormID(), handle, static_cast<int>(request.urgency), tempo, glance.active,
                    glance.yawRightRad * (180.0F / std::numbers::pi_v<float>),
                    glance.pitchUpRad * (180.0F / std::numbers::pi_v<float>));
            }
            return handle;
        };

        if (!m_actor && !request.fromHelmetHold && EquippedHelmetCarriable() && CanStartFirstPerson(actor)) {
            m_activeEquipStyle = HelmetEquip::Lin;
            return finalizeStart(StartActorScene(equip ? HelmetScenes::Equip1P : HelmetScenes::Remove1P,
                kFirstPersonBlendInSeconds, true, tempo));
        }
        if (equip) {
            const auto actorID = ActorFormID();
            const auto now = Util::NowSeconds();
            const auto choice = m_variation.ChooseEquip(actorID, now);
            m_activeEquipStyle = choice;
            const auto* scene = HelmetScenes::Equip(choice, request.fromHelmetHold, UseBeltClipRoutes());
            const auto handle = StartActorScene(scene, 0.25F, false, tempo);
            if (handle) {
                try {
                    m_variation.CommitEquip(actorID, choice, now);
                } catch (const std::bad_alloc&) {
                    // Variation history is optional. Preserve the live handle.
                    REX::WARN("[Runtime] could not record equip variation for actor {:08X}", actorID);
                }
            }
            return finalizeStart(handle);
        }
        return finalizeStart(StartActorScene(HelmetScenes::Remove(request.kind == RequestKind::Manual, UseBeltClipRoutes()),
            0.25F, false, tempo));
    }

    std::int32_t StarfieldRuntime::StartHelmetHold()
    {
        auto* helmet = ResolveStandaloneHelmet();
        if (!helmet) {
            REX::INFO("[Runtime] helmet hold unavailable: no equipped helmet");
            return 0;
        }
        const auto* fit = ResolveEquippedModelFit();
        Grip::Select(GetActor(), helmet, false, fit, ResolveBeltTetherReachDelta());
        const float massTempo = Grip::ResolveHelmetMassProfile(helmet, fit).tempoMultiplier;
        return StartActorScene(HelmetScenes::HoldRoute(UseBeltClipRoutes()), 0.25F, false, massTempo);
    }

    bool StarfieldRuntime::AdvanceHelmetHold(std::int32_t handle)
    {
        auto* actor = GetActor();
        if (!handle || !actor || !m_osf || !m_sceneOwnership.Owns(handle) ||
            m_osf->GetSceneForActor(actor) != handle) {
            return false;
        }
        const float massTempo = ResolveHelmetTempoMultiplier();
        // Use a crisp 0.14 s blend-in from stationary waist hold into F00-matched held_to_stow
        // so the stow arm starts immediately instead of double-easing over OSF's 0.40 s default.
        if (const auto* engine = EngineAPI(); engine && engine->ReplaceNode) {
            const bool activeTucked = m_activeNodeId.find(".tucked") != std::string::npos;
            const bool beltClip = m_activeNodeId.empty() ? UseBeltClipRoutes() : !activeTucked;
            const char* stowNode = HelmetScenes::HoldStow(beltClip);
            OSF::API::OSFTransitionOptions opts{};
            opts.blendIn = 0.14F;
            if (engine->ReplaceNode(handle, stowNode, nullptr, 0, &opts)) {
                m_pendingRedirectNode = stowNode;
                if (engine->SetSceneSpeed) (void)engine->SetSceneSpeed(handle, massTempo);
                REX::INFO("[Runtime] helmet carry stowing scene {:#010x} -> '{}' (blend=0.14s speed={:.3f})",
                    handle, stowNode, massTempo);
                return true;
            }
        }
        if (m_osf->Navigate(handle, "stow")) {
            if (const auto* engine = EngineAPI(); engine && engine->SetSceneSpeed) {
                (void)engine->SetSceneSpeed(handle, massTempo);
            }
            REX::INFO("[Runtime] helmet carry stowing scene {:#010x} (speed={:.3f})", handle, massTempo);
            return true;
        }
        return false;
    }

    void StarfieldRuntime::StopTransition(std::int32_t handle)
    {
        if (!m_osf || !handle) return;
        const bool owned = m_sceneOwnership.Owns(handle);
        if (owned && m_activeFirstPersonScene) {
            REX::INFO("[FirstPerson] stopping scene {:#010x}", handle);
            StopFirstPersonAudio();
            EndFirstPersonFade();
            m_firstPersonCameraImpulse.Clear();
            FirstPersonCameraHook::Clear();
            m_firstPersonLag.Reset();
            Grip::ResetFirstPersonLag();
        } else if (owned) {
            StopActorAudioChannel(false);
        }
        FrameProfiler::Scope scope{ PerfZone::SceneStop };
        m_frameRoot.reset();
        m_osf->StopScene(handle);
        m_frameRoot.reset();
        if (owned || m_sceneOwnership.Owns(handle)) ResetHelmetSceneAppearance();
    }

    bool StarfieldRuntime::RedirectTransition(std::int32_t handle, const RedirectPlan& plan)
    {
        auto* actor = GetActor();
        const auto* engine = EngineAPI();
        auto* helmet = ResolveStandaloneHelmet();
        if (!handle || !actor || !helmet || !m_osf || !engine ||
            !engine->ReplaceNode || !engine->ReadScenePlayback ||
            !m_sceneOwnership.Owns(handle) || m_osf->GetSceneForActor(actor) != handle) {
            return false;
        }
        const bool firstPerson = !m_actor && m_activeFirstPersonScene;
        if (firstPerson && !IsPlayerInFirstPersonView(actor)) return false;

        OSF::API::ScenePlaybackTime pb{};
        if (!engine->ReadScenePlayback(handle, &pb)) {
            REX::WARN("[Runtime] redirect aborted: ReadScenePlayback failed for scene {:#010x} (size={})",
                handle, pb.size);
            return false;
        }
        const float currentFrame = std::max(0.0F, pb.time * 30.0F);
        const float progress = pb.duration > 0.0F ? std::clamp(pb.time / pb.duration, 0.0F, 1.0F) : 0.0F;

        const bool beltClip = UseBeltClipRoutes();
        const char* targetNode = nullptr;
        float targetFrame = 0.0F;
        float blendIn = 0.24F;
        float speed = 1.15F;
        const char* manualAudio = nullptr;
        bool armFirstPersonStowAudio = false;
        bool armThirdPersonHoldAudioCut = false;
        bool recoverFirstPersonFade = false;
        std::optional<HelmetEquip> commitVariationChoice;
        double commitVariationNow = 0.0;

        switch (plan.kind) {
        case RedirectKind::LowerToStow:
            if (firstPerson) {
                targetNode = HelmetScenes::Remove1P;
                targetFrame = std::clamp(74.0F - currentFrame, 25.0F, 92.0F);
                blendIn = 0.24F;
                speed = 1.15F;
                armFirstPersonStowAudio = true;
                recoverFirstPersonFade = true;
            } else if (IsPickupNode(m_activeNodeId)) {
                targetNode = HelmetScenes::AbortStow(beltClip);
                targetFrame = 0.0F;
                blendIn = 0.20F;
                speed = progress < 0.35F ? 1.25F : 1.15F;
            } else {
                const float equipFrame = currentFrame - ContinuousEquipFrameOffset(m_activeNodeId).value_or(0.0F);
                if (equipFrame <= 30.0F) {
                    targetNode = HelmetScenes::AbortStow(beltClip);
                    targetFrame = 0.0F;
                    blendIn = 0.24F;
                    speed = 1.15F;
                } else {
                    targetNode = HelmetScenes::Abort(beltClip);
                    if (IsHellerNode(m_activeNodeId)) {
                        const float u = std::clamp((equipFrame - 12.0F) / (73.0F - 12.0F), 0.0F, 1.0F);
                        targetFrame = std::clamp(122.0F - u * (122.0F - 65.0F), 65.0F, 118.0F);
                    } else {
                        targetFrame = std::clamp(134.0F - equipFrame, 65.0F, 118.0F);
                    }
                    blendIn = 0.26F;
                    speed = 1.20F;
                }
            }
            break;

        case RedirectKind::FastRemoveFromHead:
            if (firstPerson) {
                targetNode = HelmetScenes::Remove1P;
                targetFrame = 0.0F;
                blendIn = 0.20F;
                speed = currentFrame < 105.0F ? 1.15F : 1.0F;
            } else {
                const float equipFrame = currentFrame - ContinuousEquipFrameOffset(m_activeNodeId).value_or(0.0F);
                targetNode = HelmetScenes::Remove(plan.request.kind == RequestKind::Manual, beltClip);
                const float handsUpCutoff = IsHellerNode(m_activeNodeId) ? 105.0F : 115.0F;
                if (equipFrame < handsUpCutoff) {
                    targetFrame = 42.0F;
                    blendIn = 0.24F;
                    speed = 1.10F;
                    manualAudio = kFirstPersonRemoveSound;
                    armThirdPersonHoldAudioCut = true;
                } else {
                    targetFrame = 0.0F;
                    blendIn = 0.22F;
                    speed = 1.05F;
                }
            }
            break;

        case RedirectKind::RaiseFromHand:
            if (firstPerson) {
                targetNode = HelmetScenes::Equip1P;
                targetFrame = std::clamp(74.0F - currentFrame, 0.0F, 40.0F);
                blendIn = 0.24F;
                speed = plan.urgent ? 1.25F : 1.15F;
                recoverFirstPersonFade = true;
                if (targetFrame > 0.0F) {
                    const float remSec = (53.0F - targetFrame) / (30.0F * speed);
                    if (remSec >= 1.35F) manualAudio = kFirstPersonEquipSound;
                    else if (remSec >= 0.80F) manualAudio = kHellerEquipSound;
                    else manualAudio = kStowFoleyTuckedSound;
                }
            } else {
                const double now = Util::NowSeconds();
                if (IsLoweringNode(m_activeNodeId) && currentFrame < 110.0F) {
                    const HelmetEquip choice = HelmetEquip::Lin;
                    targetNode = HelmetScenes::Equip(choice, true, beltClip);
                    targetFrame = std::clamp(134.0F - currentFrame, 12.0F, 56.0F);
                    blendIn = 0.26F;
                    speed = plan.urgent ? 1.25F : 1.15F;
                    commitVariationChoice = choice;
                    commitVariationNow = now;
                    if (targetFrame > 15.0F) {
                        manualAudio = targetFrame <= 42.0F ? kHellerEquipSound : kStowFoleyTuckedSound;
                    }
                } else {
                    const HelmetEquip choice = m_variation.ChooseEquip(ActorFormID(), now);
                    targetNode = HelmetScenes::Equip(choice, true, beltClip);
                    targetFrame = 12.0F;
                    blendIn = 0.24F;
                    speed = plan.urgent ? 1.25F : 1.10F;
                    commitVariationChoice = choice;
                    commitVariationNow = now;
                }
            }
            break;

        case RedirectKind::QuickPickupFromHip:
            if (firstPerson) {
                targetNode = HelmetScenes::Equip1P;
                targetFrame = 0.0F;
                blendIn = 0.18F;
                speed = plan.urgent ? 1.25F : 1.10F;
            } else {
                const double now = Util::NowSeconds();
                const HelmetEquip choice = m_variation.ChooseEquip(ActorFormID(), now);
                // If triggered in the single frame between stow.handoff (F16) and osf.prop.destroy (F17),
                // the hand prop is still alive; re-entering held_to_head at F0 reuses it and hides the hip proxy.
                const bool handPropAlive = FindSceneProp(ResolveActorRoot()) != nullptr;
                targetNode = HelmetScenes::Equip(choice, handPropAlive, beltClip);
                targetFrame = 0.0F;
                blendIn = 0.18F;
                speed = plan.urgent ? 1.25F : 1.20F;
                commitVariationChoice = choice;
                commitVariationNow = now;
            }
            break;
        }

        if (!targetNode) return false;

        if (m_autoAdvanceSuppressed && engine->SetSceneAutoAdvance) {
            (void)engine->SetSceneAutoAdvance(handle, true);
            m_autoAdvanceSuppressed = false;
        }

        OSF::API::OSFTransitionOptions opts{};
        opts.blendIn = blendIn;
        opts.startTime = targetFrame / 30.0F;
        if (!engine->ReplaceNode(handle, targetNode, nullptr, 0, &opts)) {
            REX::WARN("[Runtime] redirect aborted: ReplaceNode({:#010x} -> '{}' @{:.1f}f) failed (opts.size={})",
                handle, targetNode, targetFrame, opts.size);
            return false;
        }

        m_pendingRedirectNode = targetNode;
        EndTetherStrapTracking();
        const auto* fit = ResolveEquippedModelFit();
        Grip::Select(actor, helmet, !IsSealed(plan.request.target), fit, ResolveBeltTetherReachDelta());
        const float massTempo = Grip::ResolveHelmetMassProfile(helmet, fit).tempoMultiplier;
        const float scaledSpeed = Juice::ComposeMassScaledSpeed(speed, massTempo);
        engine->SetSceneSpeed(handle, scaledSpeed);
        if (commitVariationChoice) {
            try {
                m_variation.CommitEquip(ActorFormID(), *commitVariationChoice, commitVariationNow);
            } catch (const std::bad_alloc&) {
                REX::WARN("[Runtime] could not record equip variation for actor {:08X}", ActorFormID());
            }
        }
        StopFoleyLayerAudio();
        if (firstPerson) {
            StopFirstPersonAudio();
            m_firstPersonBeats.Reset(targetNode, targetFrame);
            m_firstPersonRedirectAudio = armFirstPersonStowAudio;
            if (recoverFirstPersonFade && m_firstPersonFadeMode == FirstPersonFadeMode::FadeOut) {
                BeginFirstPersonFade(true);
            }
            if (manualAudio) PlayFirstPersonAudio(manualAudio);
        } else {
            StopActorAudioChannel(true, actor);
            m_thirdPersonRedirectAudio = armThirdPersonHoldAudioCut;
            if (manualAudio) PlayActorAudio(actor, manualAudio);
        }
        REX::INFO("[Runtime] redirected scene {:#010x} ({} -> '{}' @{:.1f}f blend={:.2f}s speed={:.2f}x{})",
            handle, m_activeNodeId, targetNode, targetFrame, blendIn, scaledSpeed, firstPerson ? " 1P" : "");
        return true;
    }

    bool StarfieldRuntime::CanSwitchToFirstPerson(std::int32_t handle) const
    {
        if (m_actor || !handle || m_activeFirstPersonScene || !m_pendingRedirectNode.empty()) return false;
        if (!m_sceneOwnership.Owns(handle)) return false;
        if (!FirstPerson::SupportsPerspectiveHandoffNode(m_activeNodeId)) return false;
        auto* actor = GetActor();
        return actor && EquippedHelmetCarriable() && CanStartFirstPerson(actor);
    }

    bool StarfieldRuntime::SwitchPerspective(std::int32_t handle, bool toFirstPerson, const Request& activeRequest, bool committed)
    {
        SP_PROFILE_SCOPE("Scene.SwitchPerspective");
        if (m_actor) return false;
        auto* actor = GetActor();
        const auto* engine = EngineAPI();
        auto* helmet = ResolveStandaloneHelmet();
        if (!handle || !actor || !helmet || !m_osf || !engine ||
            !engine->ReplaceNode || !engine->ReadScenePlayback ||
            !m_sceneOwnership.Owns(handle) || m_osf->GetSceneForActor(actor) != handle) {
            return false;
        }
        if (toFirstPerson) {
            if (!EquippedHelmetCarriable() || !CanStartFirstPerson(actor)) return false;
        } else {
            const auto* camera = RE::PlayerCamera::GetSingleton();
            // Accept kFirstPerson as well when bIsFirstPerson has already flipped false on the
            // first frame of a 1P -> 3P toggle before camera->currentState switches to kPCTransition.
            const bool validThirdPersonTarget = camera && (
                camera->IsInThirdPerson() ||
                camera->QCameraEquals(RE::CameraState::kPCTransition) ||
                camera->QCameraEquals(RE::CameraState::kAutoVanity) ||
                camera->QCameraEquals(RE::CameraState::kFreeWalk) ||
                camera->QCameraEquals(RE::CameraState::kFreeAdvanced) ||
                camera->QCameraEquals(RE::CameraState::kFreeFly) ||
                camera->QCameraEquals(RE::CameraState::kFreeTethered) ||
                camera->IsInFirstPerson());
            if (!validThirdPersonTarget) {
                REX::INFO("[Runtime] 1P->3P perspective handoff skipped: unsupported camera state");
                return false;
            }
            const auto root3P = ResolveActorRoot();
            auto* carrier3P = root3P ? root3P->GetObjectByName(CarrierNodeName()) : nullptr;
            if (!carrier3P || !carrier3P->GetAsNiNode()) {
                REX::INFO("[Runtime] 1P->3P perspective handoff skipped: 3P carrier '{}' unavailable", CarrierNodeName());
                return false;
            }
        }

        OSF::API::ScenePlaybackTime pb{};
        if (!engine->ReadScenePlayback(handle, &pb)) {
            REX::WARN("[Runtime] perspective handoff failed: ReadScenePlayback rejected scene {:#010x} (size={})",
                handle, pb.size);
            return false;
        }

        const auto plan = FirstPerson::PlanPerspectiveHandoff({
            .currentNode = m_activeNodeId,
            .currentTimeSec = pb.time,
            .toFirstPerson = toFirstPerson,
            .committed = committed,
            .manualRequest = activeRequest.kind == RequestKind::Manual,
            .beltClip = UseBeltClipRoutes(),
            .equipStyle = m_activeEquipStyle
        });
        if (!plan || !plan->targetNode) {
            if (!toFirstPerson) {
                REX::DEBUG("[Runtime] 1P->3P perspective handoff declined (node='{}' frame={:.1f} committed={})",
                    m_activeNodeId, pb.time * FirstPerson::kFps, committed);
            }
            return false;
        }

        OSF::API::OSFTransitionOptions opts{};
        opts.blendIn = plan->blendInSec;
        opts.startTime = plan->startTimeSec;
        if (!engine->ReplaceNode(handle, plan->targetNode, nullptr, 0, &opts)) {
            REX::WARN("[Runtime] perspective handoff failed: ReplaceNode({:#010x} -> '{}' @{:.1f}f) rejected (opts.size={})",
                handle, plan->targetNode, plan->targetFrame, opts.size);
            return false;
        }

        m_pendingRedirectNode = plan->targetNode;
        EndTetherStrapTracking();
        CancelPickupBlend();
        Grip::Select(actor, helmet, !IsSealed(activeRequest.target), ResolveEquippedModelFit(), ResolveBeltTetherReachDelta());

        if (toFirstPerson) {
            StopActorAudioChannel(false);
            m_firstPersonRedirectAudio =
                std::string_view{ plan->targetNode } == HelmetScenes::Remove1P && plan->startTimeSec > 0.0F;
            m_firstPersonLag.Reset();
            Grip::ResetFirstPersonLag();
            m_firstPersonJuiceLastTime = -1.0;
            // Suppress duplicate UnsealRecoil beat when entering Remove1P post-commit.
            m_firstPersonBeats.Reset(plan->targetNode, committed ? 28.0F : plan->targetFrame);
            m_pendingFirstPersonFadeOut = plan->missedFirstPersonFadeOut;
            m_pendingFirstPersonFadeDuration = plan->remainingToCommitSec;
        } else {
            // Release any private 1P renderer fade Model before OSF reparents the prop to 3P.
            EndFirstPersonFade(false);
            StopFirstPersonAudio();
            StopActorAudioChannel(true, actor);
            m_firstPersonRedirectAudio = false;
            m_thirdPersonRedirectAudio = false;
            m_firstPersonCameraImpulse.Clear();
            FirstPersonCameraHook::Clear();
            m_firstPersonLag.Reset();
            Grip::ResetFirstPersonLag();
            m_firstPersonBeats.Reset();
            m_firstPersonJuiceLastTime = -1.0;
            m_pendingFirstPersonFadeOut = false;
            if (plan->missedHairFadeOut) {
                SetHairFade(0.0F, plan->remainingToCommitSec);
            }
        }
        REX::INFO("[Runtime] perspective handoff scene {:#010x} ({} @{:.1f}f -> '{}' @{:.1f}f {} committed={})",
            handle, m_activeNodeId, pb.time * FirstPerson::kFps, plan->targetNode, plan->targetFrame,
            toFirstPerson ? "3P->1P" : "1P->3P", committed);
        return true;
    }

    bool StarfieldRuntime::RedirectPending(std::int32_t handle) const
    {
        const auto* engine = EngineAPI();
        if (!handle || !engine || !engine->ReadPreparationState ||
            !m_sceneOwnership.Owns(handle)) {
            return false;
        }
        bool pending = false;
        std::uint64_t cover = 0;
        return engine->ReadPreparationState(handle, &pending, &cover, nullptr, nullptr) && pending;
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
        if (!handle || !actor || !m_osf || !engine ||
            m_osf->GetSceneForActor(actor) != handle) return -1.0F;
        return engine->GetSceneSpeed(handle);
    }

    bool StarfieldRuntime::SetSceneSpeed(std::int32_t handle, float speed)
    {
        const auto* engine = EngineAPI();
        if (!engine || SceneSpeed(handle) < 0.0F || !engine->SetSceneSpeed(handle, speed)) return false;
        REX::INFO("[SceneSpeed {:08X}] scene={:#010x} speed={:.3f}", ActorFormID(), handle, speed);
        return true;
    }

    bool StarfieldRuntime::SetSceneAutoAdvance(std::int32_t handle, bool enabled)
    {
        auto* actor = GetActor();
        const auto* engine = EngineAPI();
        if (!handle || !actor || !m_osf || !engine || !engine->SetSceneAutoAdvance ||
            !m_sceneOwnership.Owns(handle) || m_osf->GetSceneForActor(actor) != handle) {
            return false;
        }
        if (!engine->SetSceneAutoAdvance(handle, enabled)) return false;
        m_autoAdvanceSuppressed = !enabled;
        REX::INFO("[CarryDwell {:08X}] scene={:#010x} autoAdvance={}", ActorFormID(), handle, enabled);
        return true;
    }

    bool StarfieldRuntime::AdvanceUnsealHold(std::int32_t handle)
    {
        auto* actor = GetActor();
        const auto* engine = EngineAPI();
        if (!handle || !actor || !m_osf || !engine || !engine->ReplaceNode ||
            !m_sceneOwnership.Owns(handle) || m_osf->GetSceneForActor(actor) != handle) {
            return false;
        }
        if (m_autoAdvanceSuppressed && engine->SetSceneAutoAdvance) {
            (void)engine->SetSceneAutoAdvance(handle, true);
            m_autoAdvanceSuppressed = false;
        }
        std::string targetNode;
        if (m_activeNodeId.ends_with("/segment-2")) {
            targetNode = m_activeNodeId;
            targetNode.back() = '3';
        } else {
            const bool activeTucked = m_activeNodeId.find(".tucked") != std::string::npos;
            const bool beltClip = m_activeNodeId.empty() ? UseBeltClipRoutes() : !activeTucked;
            targetNode = HelmetScenes::HoldStow(beltClip);
        }
        OSF::API::OSFTransitionOptions opts{};
        opts.blendIn = 0.14F;
        if (!engine->ReplaceNode(handle, targetNode.c_str(), nullptr, 0, &opts)) return false;
        m_pendingRedirectNode = targetNode;
        REX::INFO("[CarryDwell {:08X}] stowing scene {:#010x} -> '{}' (blend=0.14s)", ActorFormID(), handle, targetNode);
        return true;
    }

    void StarfieldRuntime::UpdateMoveSpeed(double nowSeconds, bool loading)
    {
        auto* actor = loading ? nullptr : GetActor();
        auto* cell = actor ? actor->parentCell : nullptr;
        if (!actor || !cell || !cell->IsAttached()) {
            m_hasMoveSample = false;
            m_smoothedSpeedMps = 0.0F;
            return;
        }
        const auto pos = actor->data.location;
        const std::uint32_t cellID = cell->formID;
        if (m_hasMoveSample && cellID == m_lastMoveCell) {
            const double dt = nowSeconds - m_lastMoveTime;
            if (dt > 1e-4 && dt < 0.5) {
                const float inst = std::hypot(pos.x - m_lastMovePos.x, pos.y - m_lastMovePos.y) / static_cast<float>(dt);
                if (std::isfinite(inst) && inst <= 20.0F) {
                    const float alpha = 1.0F - std::exp(static_cast<float>(-dt / 0.12));
                    m_smoothedSpeedMps += alpha * (inst - m_smoothedSpeedMps);
                } else {
                    m_smoothedSpeedMps = 0.0F;
                }
            } else if (dt >= 0.5) {
                m_smoothedSpeedMps = 0.0F;
            }
        } else {
            m_smoothedSpeedMps = 0.0F;
        }
        m_lastMovePos = pos;
        m_lastMoveTime = nowSeconds;
        m_lastMoveCell = cellID;
        m_hasMoveSample = true;
    }

    void StarfieldRuntime::RefreshNearbyApproachNpc(double nowSeconds)
    {
        if (m_actor || nowSeconds < m_nextNpcScanAt) return;
        SP_PROFILE_SCOPE("Scene.NpcApproachScan");
        m_nextNpcScanAt = nowSeconds + 0.15;
        m_nearbyNpcAhead = false;
        m_nearestNpcDistanceM = -1.0F;

        auto* player = GetActor();
        auto* lists = RE::ProcessLists::GetSingleton();
        if (!player || !lists || !player->parentCell) return;

        const std::array<float, 3> pPos{ player->data.location.x, player->data.location.y, player->data.location.z };
        const float pHeading = player->data.angle.z;
        float bestDistSq = 36.0F; // 6.0 m radius

        for (const auto& handle : lists->highActorHandles) {
            const auto ref = handle.get();
            auto* candidate = ref.get();
            if (!candidate || candidate == player || candidate->IsDisabled() || candidate->IsDeleted() ||
                candidate->IsDead() || candidate->combatController) {
                continue;
            }
            if (!candidate->parentCell || !candidate->parentCell->IsAttached()) continue;
            const std::array<float, 3> cPos{ candidate->data.location.x, candidate->data.location.y, candidate->data.location.z };
            if (!IsNpcAheadInApproachCone(pPos, pHeading, cPos, 6.0F)) continue;
            const auto* npc = candidate->GetNPC();
            const auto* race = npc ? npc->GetRace() : nullptr;
            const auto* raceName = race ? race->GetFormEditorID() : nullptr;
            if (!raceName || std::string_view{ raceName } != "HumanRace") continue;
            if (candidate->IsHostileToActor(player)) continue;
            const float dx = cPos[0] - pPos[0];
            const float dy = cPos[1] - pPos[1];
            const float dSq = dx * dx + dy * dy;
            if (dSq < bestDistSq) {
                bestDistSq = dSq;
                m_nearbyNpcAhead = true;
                m_nearestNpcDistanceM = std::sqrt(dSq);
            }
        }
    }

    CarryDwellContext StarfieldRuntime::SampleCarryDwellContext(double nowSeconds,
                                                                const FrameUIState& ui,
                                                                bool loading,
                                                                bool breathable,
                                                                bool holdingUnseal)
    {
        UpdateMoveSpeed(nowSeconds, loading);
        if (!holdingUnseal || loading) {
            m_nearbyNpcAhead = false;
            m_nearestNpcDistanceM = -1.0F;
            m_nextNpcScanAt = 0.0;
            return {};
        }
        if (!m_actor) RefreshNearbyApproachNpc(nowSeconds);
        return CarryDwellContext{
            .active = true,
            .breathable = breathable,
            .scannerOpen = !m_actor && ui.scannerOpen,
            .moveSpeedMps = m_smoothedSpeedMps,
            .approachingNpc = !m_actor && m_nearbyNpcAhead,
            .nearestNpcDistanceM = !m_actor ? m_nearestNpcDistanceM : -1.0F
        };
    }

    std::optional<InterruptReason> StarfieldRuntime::TransitionBlocker(std::int32_t ownSceneHandle)
    {
        auto ui = SampleFrameUI();
        ui.loading |= m_actor ? !ActorLoaded() : !GetActor();
        return TransitionBlocker(ownSceneHandle, ui);
    }

    std::optional<InterruptReason> StarfieldRuntime::TransitionBlocker(std::int32_t ownSceneHandle, const FrameUIState& ui)
    {
        SP_PROFILE_SCOPE("Runtime.TransitionBlocker");
        auto* actor = GetActor();
        // Door travel uses FaderMenu while the old cell can still be current.
        // Treat that interval as unavailable for presentation, without treating
        // a screen fade as a world reset or dropping the committed helmet state.
        if (!actor || ui.loading || ui.fading || !ResolveActorRoot()) return InterruptReason::Loading;
        if (ui.menuPaused) return InterruptReason::Menu;
        if (actor->IsDead()) return InterruptReason::ExternalScene;
        if (actor->combatController) return InterruptReason::Combat;

        auto* process = actor->currentProcess;
        if (!process || !process->high || !process->middleHigh) return InterruptReason::Loading;
        if (process->middleHigh->currentFurniture || process->middleHigh->occupiedFurniture) {
            // Companions frequently sandbox into ship/hub furniture idles (leaning,
            // consoles, seating). Their 3P helmet scenes use followActor + upperBody/rightArm
            // masks, so allow non-sleeping furniture idles while still blocking beds/sleeping
            // and preserving player furniture blocking (e.g., pilot chair).
            if (!m_actor || Sleeping(actor)) return InterruptReason::Furniture;
        }
        // 1.16.244 Papyrus IsWeaponDrawn (RVA 1FD1490) reads actor+FC:
        // (actorState2 & 7) >= 3. The AI alert flag misses a drawn weapon
        // held at rest, allowing helmet motion while the actor holds a gun.
        if ((actor->actorState2 & 7U) >= 3U || process->middleHigh->aimingTarget) return InterruptReason::WeaponDrawn;

        const auto scene = CurrentActorScene();
        if (scene != 0 && scene != ownSceneHandle) return InterruptReason::ExternalScene;
        if (!m_actor && ownSceneHandle && m_sceneOwnership.Owns(ownSceneHandle)) {
            if (!m_pendingRedirectNode.empty() && !RedirectPending(ownSceneHandle)) {
                m_pendingRedirectNode.clear();
            }
            const bool effectiveFirstPerson = !m_pendingRedirectNode.empty()
                ? FirstPerson::IsFirstPersonNode(m_pendingRedirectNode)
                : m_activeFirstPersonScene;
            if (effectiveFirstPerson && !IsPlayerInFirstPersonView(actor)) {
                return InterruptReason::CameraChanged;
            }
        }
        // Photo mode freezes active third-person motion and holds; hard blockers
        // and first-person camera switches still take precedence above.
        if (ui.photoModeOpen) return InterruptReason::PhotoMode;
        // Dialogue may retain an existing held pose. Hard blockers must win
        // when they overlap it, including combat, weapon draw and furniture.
        if (ui.dialogueOpen || process->high->dialoguewithPlayer) return InterruptReason::Dialogue;
        return std::nullopt;
    }

    BusyReason StarfieldRuntime::ReadBodyBusy() const
    {
        const auto* actor = GetActor();
        if (!actor) return BusyReason::Loading;
        if (actor->boolBits.all(RE::Actor::BOOL_BITS::kSwimming)) return BusyReason::Swimming;
        if (actor->boolBits.all(RE::Actor::BOOL_BITS::kHasSceneExtra)) return BusyReason::ScriptedScene;
        return BusyReason::None;
    }

    ActorPlace StarfieldRuntime::ReadPlace(const ActorPlace* previous) const
    {
        auto* actor = GetActor();
        auto* cell = actor ? actor->parentCell : nullptr;
        if (!actor || !cell || !cell->IsAttached()) return {};
        if (previous && previous->valid && previous->cell == cell->formID) return *previous;
        const bool exterior = cell->IsExterior();
        // Only SameExteriorWalk reads ship, so interior cells never need it.
        auto* ship = exterior ? actor->GetSpaceship(false) : nullptr;
        return {
            .cell = cell->formID,
            .worldspace = cell->cellWorldspace ? cell->cellWorldspace->formID : 0,
            .ship = ship ? ship->formID : 0,
            .exterior = exterior,
            .valid = true
        };
    }

    bool StarfieldRuntime::InSafeAirlockInterior() const
    {
        auto* actor = GetActor();
        auto* airlockInteriorKeyword = LookupForm<RE::BGSKeyword>(kAirlockInsideActorsKeywordFormID);
        return actor && CanHideHelmet() && airlockInteriorKeyword && actor->HasKeyword(airlockInteriorKeyword);
    }

    bool StarfieldRuntime::IsAirlockExteriorExposed(std::uint32_t doorID) const
    {
        auto* door = LookupForm<RE::TESObjectREFR>(doorID);
        auto* cell = door ? door->parentCell : nullptr;
        auto* breathableCondition = LookupBreathableAtmosphereCondition();
        auto* atmosphere = breathableCondition ? breathableCondition->conditions.head : nullptr;
        if (!door || !cell || !cell->IsExterior() || !atmosphere) return false;
        auto* notSealedEnvironmentKeyword = LookupEditorID<RE::BGSKeyword>("ENV_Loc_NotSealedEnvironment");
        if (HasKeywordInLocationHierarchy(ResolveCurrentLocation(door), notSealedEnvironmentKeyword)) return true;
        return !EvaluateFor(*atmosphere, door);
    }

    bool StarfieldRuntime::HasHelmetKeyword(const RE::TESObjectARMO& armor) const
    {
        auto* spacesuitHelmetKeyword = LookupForm<RE::BGSKeyword>(kArmorTypeSpacesuitHelmetFormID);
        auto* helmetKeyword = LookupEditorID<RE::BGSKeyword>("ArmorTypeHelmet");
        return (spacesuitHelmetKeyword && armor.HasKeyword(spacesuitHelmetKeyword)) ||
            (helmetKeyword && armor.HasKeyword(helmetKeyword));
    }

    RE::TESObjectARMO* StarfieldRuntime::ResolveEquippedHelmet() const
    {
        if (m_equippedHelmetForm) return *m_equippedHelmetForm ? LookupForm<RE::TESObjectARMO>(*m_equippedHelmetForm) : nullptr;
        auto* actor = GetActor();
        if (!actor) return nullptr;

        FrameProfiler::Scope scope{ PerfZone::HelmetInventoryScan };
        SP_PROFILE_SCOPE("Presentation.InventoryScan");
        auto* spacesuitHelmetKeyword = LookupForm<RE::BGSKeyword>(kArmorTypeSpacesuitHelmetFormID);
        auto* spacesuitBodyKeyword = LookupForm<RE::BGSKeyword>(kArmorTypeSpacesuitBodyFormID);
        auto* helmetKeyword = LookupEditorID<RE::BGSKeyword>("ArmorTypeHelmet");
        RE::TESObjectARMO* helmet{};
        m_equippedIntegratedSuit = false;
        m_equippedHelmetInstance.reset();
        actor->ForEachEquippedItem([&](const RE::BGSInventoryItem& item) {
            auto* armor = item.object ? item.object->As<RE::TESObjectARMO>() : nullptr;
            if (!armor) return RE::BSContainer::ForEachResult::kContinue;
            const auto slots = armor->bipedModelData.bipedObjectSlots | AddonSlots(*armor);
            const bool hasHelmetKeyword = (spacesuitHelmetKeyword && armor->HasKeyword(spacesuitHelmetKeyword)) ||
                (helmetKeyword && armor->HasKeyword(helmetKeyword));
            if (!(slots & kHelmetSlotMask) && !hasHelmetKeyword) return RE::BSContainer::ForEachResult::kContinue;
            // A suit that is its own helmet (Starborn, Apollo, powered rigs,
            // costumes) has no separate helmet to remove or carry. Every such
            // official record combines the helmet and body keywords.
            if (spacesuitBodyKeyword && armor->HasKeyword(spacesuitBodyKeyword)) {
                m_equippedIntegratedSuit = true;
                helmet = armor;
                m_equippedHelmetInstance = item.instanceData;
                return RE::BSContainer::ForEachResult::kStop;
            }
            if (helmet) return RE::BSContainer::ForEachResult::kContinue;
            helmet = armor;
            m_equippedHelmetInstance = item.instanceData;
            return RE::BSContainer::ForEachResult::kContinue;
        });
        const char* ground = helmet ? helmet->worldModels[0].model.c_str() : nullptr;
        m_equippedSuitContainer = ground && IsSuitContainerModel(ground);
        m_equippedSkinnedGround = !m_equippedIntegratedSuit && !m_equippedSuitContainer && ground &&
            Grip::HasSkinnedGroundModel(ground);
        m_equippedProfile = helmet ? &ResolveProfile(helmet->formID) : nullptr;
        m_equippedHelmetForm = helmet ? helmet->formID : 0U;
        return helmet;
    }

    std::uint32_t StarfieldRuntime::EquippedHelmetForm() const
    {
        if (m_equippedHelmetForm) return *m_equippedHelmetForm;
        const auto* helmet = ResolveEquippedHelmet();
        return helmet ? helmet->formID : 0;
    }

    bool StarfieldRuntime::EquippedHelmetFitted() const
    {
        const auto* helmet = ResolveStandaloneHelmet();
        if (!helmet) return false;
        (void)ResolveEquippedModelFit();
        if (m_equippedModelFitDisabled) return false;
        const auto it = s_resolvedProfiles.find(helmet->formID);
        return HasFittedProfile(it != s_resolvedProfiles.end() ? it->second : nullptr, m_equippedModelFitVerified);
    }

    const HelmetModelFit* StarfieldRuntime::ResolveEquippedModelFit() const
    {
        auto* helmet = ResolveStandaloneHelmet();
        auto* actor = GetActor();
        const auto* npc = actor ? actor->GetNPC() : nullptr;
        // An unavailable NPC may become ready without an equipment event. Retry
        // then, but retain completed misses just like the inventory cache does.
        if (!helmet || !npc) return nullptr;
        const bool female = npc->IsFemale();
        const auto revision = Grip::FitRevision(actor);
        if (m_equippedModelFit && helmet->formID == m_equippedModelFitForm &&
            female == m_equippedModelFemale && m_fitRevision == revision) {
            // Keep the current hand placement through an authored scene/handoff.
            if (!m_waitingForModelFit || m_completedFits == Grip::CompletedFits() || m_sceneOwnership.Active() ||
                m_stowHandoffPhase != StowHandoffPhase::Inactive) return *m_equippedModelFit;
        }
        m_waitingForModelFit = false;
        m_completedFits = Grip::CompletedFits();
        m_fitRevision = revision;
        m_equippedModelFitForm = helmet->formID;
        m_equippedModelFemale = female;
        m_equippedModelFit = nullptr;
        m_equippedModelFitDisabled = false;
        m_equippedModelFitVerified = false;
        if (!m_equippedProfile || !m_equippedProfile->SupportsProxy()) return nullptr;
        const char* ground = helmet->worldModels[0].model.c_str();
        if (!ground) return nullptr;
        const HelmetModelFit* fit{};
        bool ambiguous = false;
        std::vector<std::string> wornPaths;
        // The survey admits only standalone helmets. Match its complete pair
        // among all addons, including helmets with separate caps/lights.
        // CommonLib's biped slot fields read zero on the live 1.16.244 forms;
        // they cannot identify the shell or validate this selection.
        for (const auto& entry : helmet->modelArray) {
            const auto* addon = entry.armorAddon;
            if (!addon) continue;
            const auto* model = ResolveHelmetWornModel(addon, female);
            const char* worn = model ? model->model.c_str() : nullptr;
            if (!worn || !*worn) continue;
            wornPaths.emplace_back(worn);
            const auto found = s_modelFits.Lookup(ground, worn);
            if (found.disabled) {
                m_equippedModelFitDisabled = true;
                return nullptr;
            }
            if (!found.fit) continue;
            if (fit) ambiguous = true;
            fit = found.fit;
        }
        if (auto alignment = Grip::CarriedFit(actor, helmet)) {
            m_authoredModelFit = alignment->Fit();
            fit = &m_authoredModelFit;
        } else if (ambiguous) fit = nullptr;
        m_equippedModelFitVerified = (fit != nullptr);
        if (!fit && !ambiguous && !IsSuitContainerModel(ground)) {
            if (auto runtimeFit = Grip::RuntimeHelmetFit(ground, wornPaths, m_waitingForModelFit)) {
                m_authoredModelFit = *runtimeFit;
                fit = &m_authoredModelFit;
                m_equippedModelFitVerified = true;
                m_stowFitChanged = m_proxyLocation == ProxyLocation::Stow;
            } else if (auto centered = Grip::AutoCenterFit(ground)) {
                m_authoredModelFit = *centered;
                fit = &m_authoredModelFit;
                REX::INFO("[HelmetFit] auto-centered '{}' by ({:+.1f}, {:+.1f}, {:+.1f}) mm",
                    ground, fit->translation[0] * 1000.0F, fit->translation[1] * 1000.0F, fit->translation[2] * 1000.0F);
            }
        }
        m_equippedModelFit = fit;
        return fit;
    }

    RE::TESObjectARMO* StarfieldRuntime::ResolveStandaloneHelmet() const
    {
        auto* helmet = ResolveEquippedHelmet();
        return m_equippedIntegratedSuit || m_equippedSuitContainer || m_equippedSkinnedGround ? nullptr : helmet;
    }

    bool StarfieldRuntime::EquippedHelmetCarriable() const
    {
        const auto* helmet = ResolveStandaloneHelmet();
        if (!helmet || !m_equippedProfile || !m_equippedProfile->SupportsProxy()) return false;
        const char* ground = helmet->worldModels[0].model.c_str();
        if (!ground || !*ground) return false;
        ResolveEquippedModelFit();
        return !m_equippedModelFitDisabled;
    }

    void StarfieldRuntime::RefreshStudioAlignment()
    {
        m_equippedModelFit.reset();
        m_tetherSuitDirty = true;
        if (IsLoading() || !ActorLoaded()) return;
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

    bool StarfieldRuntime::RefreshHelmetPresentation(double now, bool forceConditions)
    {
        const bool hadSample = m_vanillaSealed.has_value();
        forceConditions |= !hadSample;
        m_vanillaSealed.reset();
        if (EngineMutationBlocked()) return false;
        std::uint32_t snapshot{};
        bool recorded{};
        if (PresentationPersistence::TakeLoaded(ActorFormID(), snapshot, m_presentationEpoch, &recorded)) {
            m_presentation.Restore(snapshot);
            m_adoptPlayerForceHide = !m_actor && !recorded;
            forceConditions = true;
            REX::INFO("[Presentation] restored cosmetic ownership {:#x}{}", snapshot,
                recorded ? "" : " (no saved record)");
        }
        auto* actor = GetActor();
        if (!actor) return false;
        auto* hideHelmetAV = LookupForm<RE::ActorValueInfo>(kVanillaHideHelmetActorValueFormID);
        auto* forceHideHelmetAV = LookupForm<RE::ActorValueInfo>(kForceHideHelmetActorValueFormID);
        if (!hideHelmetAV || !forceHideHelmetAV) return false;
        const auto preference = ReadHideActorValue(*actor, *hideHelmetAV);
        if (!preference) return false;
        const auto force = ReadHideActorValue(*actor, *forceHideHelmetAV);
        if (!force) return false;

        // Observe writes from vanilla, mods and the user every frame, even
        // when the more expensive native conditions can reuse their result.
        HelmetPresentation::Values actual{ *preference >= 0.5F, *force >= 0.5F };
        if (m_actor) {
            auto* showSuitAV = LookupForm<RE::ActorValueInfo>(kShowSuitActorValueFormID);
            auto* forceHideSuitAV = LookupForm<RE::ActorValueInfo>(kForceHideSuitActorValueFormID);
            if (!showSuitAV || !forceHideSuitAV) return false;
            const auto suit = ReadHideActorValue(*actor, *showSuitAV);
            if (!suit) return false;
            const auto forceSuit = ReadHideActorValue(*actor, *forceHideSuitAV);
            if (!forceSuit) return false;
            actual.showSuit = *suit >= 0.5F;
            forceConditions |= m_forceHideSuit != (*forceSuit >= 0.5F);
            m_forceHideSuit = *forceSuit >= 0.5F;
            m_suitOverrideChanged |= m_presentation.SuitOverrideChanged(actual.showSuit);
        }
        const bool valuesChanged = actual != m_presentationValues;
        if (forceConditions || valuesChanged || m_policyCadence.Due(now, m_lastVisualSealed && m_observedVisualSealed)) {
            SP_PROFILE_SCOPE("Presentation.Conditions");
            FrameProfiler::Get().CountHelmetPolicyRead();
            RE::TESConditionItem* helmetBreathableItem{};
            RE::TESConditionItem* helmetHazardItem{};
            if (!ResolveHelmetHideConditions(helmetBreathableItem, helmetHazardItem)) return false;
            RE::TESConditionItem* suitCosmeticAllowedItem{};
            RE::TESConditionItem* wornSuitItem{};
            std::array<RE::TESConditionItem*, 7> suitShownItems{};
            const bool checkPlayerSuit = !m_actor && HasEquippedHelmet() && !m_equippedIntegratedSuit;
            if (m_actor && !ResolveCompanionSuitConditions(suitCosmeticAllowedItem, wornSuitItem)) return false;
            if (checkPlayerSuit && !ResolvePlayerSuitShownConditions(suitShownItems)) return false;

            m_canHideHelmet = EvaluateFor(*helmetBreathableItem, actor) && EvaluateFor(*helmetHazardItem, actor);
            if (m_actor) m_companionSuitAllowed = !m_forceHideSuit && EvaluateFor(*suitCosmeticAllowedItem, actor) &&
                EvaluateFor(*wornSuitItem, actor);
            else if (checkPlayerSuit) {
                const auto holds = [&](std::size_t index) { return EvaluateFor(*suitShownItems[index], actor); };
                m_suitShown = holds(0) && holds(1) && holds(2) && (holds(3) || holds(4) || holds(5) || holds(6));
            } else {
                m_suitShown = true;
            }
            m_policyCadence.Sampled(now);
        }
        m_presentationValues = actual;
        m_presentation.Observe(m_presentationValues);
        if (std::exchange(m_adoptPlayerForceHide, false) && m_presentation.AdoptForceHide()) {
            REX::INFO("[Presentation] adopted unowned player force-hide after load without saved record");
        }
        m_vanillaSealed = m_presentation.VanillaSealed(m_canHideHelmet);
        m_observedVisualSealed = ObservedSealed();
        if (const auto current = m_presentation.Snapshot(); m_published != std::pair{ current, m_presentationEpoch })
            PublishPresentation(current);
        SyncPlayerHelmetAcoustics(false);
        return true;
    }

    void StarfieldRuntime::SyncPlayerHelmetAcoustics(bool force)
    {
        if (m_actor || EngineMutationBlocked()) return;
        bool acousticSealed = false;
        if (!HasEquippedHelmet()) {
            acousticSealed = false;
        } else if (m_equippedIntegratedSuit) {
            acousticSealed = m_vanillaSealed.value_or(true);
        } else if (HelmetWithoutVisibleSuit()) {
            acousticSealed = false;
        } else {
            acousticSealed = VisualSealed();
        }
        (void)HelmetAcoustics::SetPlayerHelmetAcousticState(acousticSealed, force);
    }

    void StarfieldRuntime::ObserveExposure(double nowSeconds, bool breathable, bool airlockActive)
    {
        m_exposureTracker.Observe(nowSeconds, breathable, airlockActive);
    }

    HelmetAcousticArchetype StarfieldRuntime::ResolveEquippedHelmetArchetype() const
    {
        if (m_equippedArchetype) return *m_equippedArchetype;
        auto* helmet = ResolveEquippedHelmet();
        if (!helmet) {
            m_equippedArchetype = HelmetAcousticArchetype::StandardComposite;
            return *m_equippedArchetype;
        }

        HelmetAcousticInput input{};
        if (helmet->instanceData.has_value()) {
            input.weightKg = helmet->instanceData->weight;
        }
        auto* standalone = ResolveStandaloneHelmet();
        if (standalone) {
            input.profile = Grip::CachedProfileForHelmet(standalone, ResolveEquippedModelFit());
        }
        if (const char* edid = helmet->GetFormEditorID(); edid && *edid) input.editorID = edid;
        if (const char* name = helmet->GetFullName(); name && *name) input.fullName = name;
        if (const char* model = helmet->worldModels[0].model.c_str(); model && *model) input.modelPath = model;

        std::vector<std::string_view> kwIds;
        kwIds.reserve(helmet->keywords.size());
        for (const auto* kw : helmet->keywords) {
            if (!kw) continue;
            if (const char* id = kw->GetFormEditorID(); id && *id) {
                kwIds.emplace_back(id);
            }
        }
        input.keywords = kwIds;

        const auto archetype = ClassifyHelmetArchetype(input);
        m_equippedArchetype = archetype;
        REX::INFO("[Audio] helmet {:08X} '{}' weight={:.2f}kg -> archetype={}",
            helmet->formID, input.editorID, input.weightKg, ArchetypeName(archetype));
        return archetype;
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
        SP_PROFILE_SCOPE("Presentation.SetVisualSealed");
        // Checked once: stopping between the writes below would leave the
        // actor values and the tracked state disagreeing.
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
            m_presentation.Snapshot() == previousOwnership) {
            SyncPlayerHelmetAcoustics(false);
            return;
        }
        RE::ActorValueInfo* hideHelmetAV = preferenceChanged ? LookupForm<RE::ActorValueInfo>(kVanillaHideHelmetActorValueFormID) : nullptr;
        RE::ActorValueInfo* forceHideHelmetAV = forceChanged ? LookupForm<RE::ActorValueInfo>(kForceHideHelmetActorValueFormID) : nullptr;
        RE::ActorValueInfo* showSuitAV = suitChanged ? LookupForm<RE::ActorValueInfo>(kShowSuitActorValueFormID) : nullptr;
        if ((preferenceChanged && !hideHelmetAV) || (forceChanged && !forceHideHelmetAV) || (suitChanged && !showSuitAV)) return;
        // Publish before writes, so a save during the cue retains their ownership.
        const auto written = HelmetPresentation::WriteSnapshot(previousOwnership, m_presentation.Snapshot());
        if (!PublishPresentation(written)) return;
        if (preferenceChanged || forceChanged || suitChanged) m_frameRoot.reset();
        // AV readback is not a rendered handoff. Refresh native worn apparel at
        // the same cue as the prop, including restoration when the session ends.
        m_apparelRefreshPending |= m_actor && (preferenceChanged || forceChanged || suitChanged || (!excluded && m_lastVisualSealed != sealed));
        if (preferenceChanged) actor->SetActorValue(*hideHelmetAV, values.hideInBreathable ? 1.0F : 0.0F);
        if (forceChanged) actor->SetActorValue(*forceHideHelmetAV, values.forceHide ? 1.0F : 0.0F);
        if (suitChanged) actor->SetActorValue(*showSuitAV, values.showSuit ? 1.0F : 0.0F);
        if (preferenceChanged || forceChanged || suitChanged) m_frameRoot.reset();
        m_presentationValues = values;
        PublishPresentation(m_presentation.Snapshot());
        m_observedVisualSealed = ObservedSealed();
        const bool changed = std::exchange(m_lastVisualSealed, sealed) != sealed;
        if (changed) {
            REX::DEBUG("[Runtime] helmet presentation -> {}", SealedName(sealed));
            if (sealed && m_collarVapor.Active()) m_collarVapor.Stop(ResolveActorRoot(), false);
        }
        SyncPlayerHelmetAcoustics(false);
        if (m_apparelRefreshPending) {
            if (RefreshCompanionApparel(*actor)) m_apparelRefreshPending = false;
            m_frameRoot.reset();
        }
        // Reapply a fade the actor-value handoff may have re-keyed synchronously.
        if ((changed || preferenceChanged || forceChanged) && m_hairVisibility.Alpha() < 1.0F) TickHairVisibility(false);
    }

    void StarfieldRuntime::SetHairFade(float target, float seconds)
    {
        if (!IsLoading() && HelmetPresentationExcluded()) {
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
        if (!m_hairVisibility.HasWork()) return;
        FrameProfiler::Scope scope{ PerfZone::HairUpdate };
        SP_PROFILE_SCOPE("Vfx.HairVisibility");
        if (loading || IsLoading()) {
            m_hairVisibility.ResetForLoad();
            return;
        }
        auto* actor = GetActor();
        const auto root = ResolveActorRoot();
        if (root && actor) m_hairVisibility.Tick(root, actor->GetNPC());
    }

    void StarfieldRuntime::OnUnsealStarted()
    {
        if (IsLoading() || EngineMutationBlocked() || HelmetPresentationExcluded()) return;
        auto* actor = GetActor();
        if (!actor || !ActorLoaded()) return;
        const bool isPlayer = !m_actor;
        const auto currentLight = HeadlampControl::ReadHeadlampOn(actor, isPlayer);
        const auto command = m_headlampPolicy.OnUnsealStart(currentLight.value_or(false));
        const auto result = HeadlampControl::ApplyCommand(actor, isPlayer, command);
        if (command.setHeadlampOn == false && !result.headlampApplied) {
            m_headlampPolicy.Reset();
        } else if (result.confirmedOff) {
            m_headlampPolicy.ConfirmSuppressedOff();
        }
    }

    void StarfieldRuntime::OnUnsealAbortedStayedSealed()
    {
        StopCollarVapor(false);
        if (IsLoading() || EngineMutationBlocked()) return;
        auto* actor = GetActor();
        if (!actor || !ActorLoaded()) return;
        const bool isPlayer = !m_actor;
        const auto currentLight = HeadlampControl::ReadHeadlampOn(actor, isPlayer);
        if (!currentLight.has_value() && m_headlampPolicy.SuppressedByProtocol()) {
            m_headlampPolicy.Reset();
            return;
        }
        const auto command = m_headlampPolicy.OnUnsealAbortedStayedSealed(currentLight.value_or(false));
        (void)HeadlampControl::ApplyCommand(actor, isPlayer, command);
    }

    void StarfieldRuntime::OnSealSettled()
    {
        if (IsLoading() || EngineMutationBlocked() || HelmetPresentationExcluded()) return;
        auto* actor = GetActor();
        if (!actor || !ActorLoaded()) return;
        if (!m_actor) PlaySealPressurizeAudio();
        const auto command = m_headlampPolicy.OnSealSettled(Util::NowSeconds());
        (void)HeadlampControl::ApplyCommand(actor, !m_actor, command);
    }

    void StarfieldRuntime::OnSealFinished()
    {
        if (IsLoading() || EngineMutationBlocked() || HelmetPresentationExcluded()) return;
        auto* actor = GetActor();
        if (!actor || !ActorLoaded()) return;
        const auto command = m_headlampPolicy.OnSealFinished(Util::NowSeconds());
        (void)HeadlampControl::ApplyCommand(actor, !m_actor, command);
    }

    void StarfieldRuntime::TickHeadlamp(double nowSeconds, bool loading)
    {
        SP_PROFILE_SCOPE("Vfx.HeadlampTick");
        if (loading || IsLoading() || EngineMutationBlocked()) return;
        if (HelmetPresentationExcluded() || !HasEquippedHelmet()) {
            m_headlampPolicy.Reset();
            return;
        }
        if (!m_headlampPolicy.SuppressedByProtocol() && !m_headlampPolicy.RestorePending()) return;
        auto* actor = GetActor();
        if (!actor || !ActorLoaded()) return;
        const bool isPlayer = !m_actor;
        const auto currentLight = HeadlampControl::ReadHeadlampOn(actor, isPlayer);
        if (!currentLight.has_value()) return;
        const auto command = m_headlampPolicy.Tick(nowSeconds, m_lastVisualSealed, *currentLight);
        (void)HeadlampControl::ApplyCommand(actor, isPlayer, command);
    }

    void StarfieldRuntime::OnHelmetDetachedFromHead()
    {
        if (IsLoading() || EngineMutationBlocked() || HelmetPresentationExcluded()) return;
        const bool firstPerson = !m_actor && m_activeFirstPersonScene;
        (void)m_collarVapor.Trigger(ResolveActorRoot(), Util::NowSeconds(), firstPerson, ActorFormID());
    }

    void StarfieldRuntime::ObserveCollarVaporEnvironment(double nowSeconds, bool exposed, bool airlockActive)
    {
        m_collarVapor.ObserveEnvironment(nowSeconds, exposed, airlockActive);
    }

    void StarfieldRuntime::TickCollarVapor(double nowSeconds, bool loading)
    {
        if (!m_collarVapor.Active()) return;
        m_collarVapor.Tick(loading ? RE::NiPointer<RE::NiAVObject>{} : ResolveActorRoot(), nowSeconds, loading);
    }

    void StarfieldRuntime::StopCollarVapor(bool retiredWorld)
    {
        if (!m_collarVapor.Active()) return;
        m_collarVapor.Stop(retiredWorld ? RE::NiPointer<RE::NiAVObject>{} : ResolveActorRoot(), retiredWorld);
    }

    void StarfieldRuntime::ResetCollarVaporForLoad(bool retiredWorld)
    {
        m_collarVapor.ResetForLoad(retiredWorld ? RE::NiPointer<RE::NiAVObject>{} : ResolveActorRoot(), retiredWorld);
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
