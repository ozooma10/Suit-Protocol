#include "Integration/StarfieldRuntime.h"
#include "Integration/HelmetGripRuntime.h"
#include "Integration/FirstPersonHelmet.h"
#include "Integration/FirstPersonResources.h"
#include "Integration/RuntimeServiceTestHooks.h"
#include "Core/HelmetScenes.h"
#include "Integration/PapyrusDispatch.h"
#include "Integration/CockpitExit.h"
#include "Integration/PresentationPersistence.h"
#include "Integration/HelmetAppearance.h"
#include "Integration/HelmetModelSelection.h"
#include "Integration/CompanionApparel.h"
#include "Integration/OSFEngineAPI.h"

#include "RE/B/BSScriptUtil.h"
#include "RE/S/Script.h"
#include "Util/FrameProfiler.h"
#include "Util/SceneGraph.h"
#include "Util/SceneGraphRead.h"

#include <bit>

namespace SuitProtocol
{
    namespace
    {
        namespace Read = OSF::RE::GraphRead;

        constexpr RE::TESFormID kVanillaHideHelmetActorValueFormID = 0x000B120B;
        constexpr RE::TESFormID kForceHideHelmetActorValueFormID = 0x000B120D;
        constexpr RE::TESFormID kHelmetHideConditionFormID = 0x000B1208;
        constexpr RE::TESFormID kBreathableAtmosphereConditionFormID = 0x0020E1D9;
        constexpr std::uint32_t kHelmetSlotMask = 1U << (36U - 30U); // Biped slot 36.
        // Starfield 1.16.244: RVA 0x00B4E650. Recovered from the registered
        // Papyrus GetCurrentLocation native and verified against versionlib.
        constexpr std::uint64_t kGetCurrentLocationID{ 63412 };
        // Hidden-stow scale: sub-pixel at any distance, but far enough from
        // zero that nothing in the engine divides by a degenerate scale.
        constexpr float kStashedProxyScale = 0.0001F;

        // ActorValueOwner::GetActorValue (vslot 1) on 1.16.244, RVA 0x19776F0.
        // For a cached actor value, which includes the render-only hide value,
        // its fast path reads this chain without a lock:
        //   info+0x15C bit 4 = cached; info+0x168 = int32 slot (negative: none);
        //   owner+0x1B8 -> +0x58 -> +0x40 -> { float value; u8 dirty; }[slot].
        // An equipment change on a worker thread can rebuild that cache while
        // the frame drain reads it. The 2026-10-16 crash faulted at
        // Starfield.exe+197775F on the entry array during a helmet+weapon equip.
        // The same reads go through SEH here; a fault keeps the last state.
        constexpr std::uintptr_t kGetActorValueRVA = 0x19776F0;
        constexpr std::uintptr_t kActorValueInfoFlags = 0x15C;
        constexpr std::uint32_t kActorValueCachedFlag = 1U << 4;
        constexpr std::uintptr_t kActorValueInfoCacheSlot = 0x168;
        constexpr std::uintptr_t kOwnerCacheHolder = 0x1B8;
        constexpr std::uintptr_t kHolderCache = 0x58;
        constexpr std::uintptr_t kCacheEntries = 0x40;
        constexpr std::uintptr_t kCacheEntrySize = 8;
        constexpr std::uintptr_t kCacheEntryDirty = 4;

        // 1.16.244 ARMA loader MOD2/MOD3 -> this+0x90/0xB8. Header comments
        // still say 0x88; the compiled layout includes the corrected TESObject base.
        static_assert(offsetof(RE::TESObjectARMA, bipedModel) == 0x90);

        // 1.16.244 TESCondition evaluator, RVA E467CF, follows item+8.
        // CommonLib's incomplete TESConditionItem declares next at +0.
        RE::TESConditionItem* NextCondition(const RE::TESConditionItem* item)
        {
            std::uintptr_t next{};
            return item && Read::Pointer(reinterpret_cast<std::uintptr_t>(item) + 8, next) ? reinterpret_cast<RE::TESConditionItem*>(next) : nullptr;
        }

        bool MatchesCondition(const RE::TESConditionItem* item, std::uint16_t function, RE::TESFormID argument, float comparison = 0.0F)
        {
            const auto address = reinterpret_cast<std::uintptr_t>(item);
            std::uint32_t functionID{}, flags{}, comparisonBits{};
            std::uintptr_t parameter{};
            return item && Read::U32(address + 0x20, functionID) && (functionID & 0xFFFF) == function &&
                Read::U32(address + 0x10, comparisonBits) && comparisonBits == std::bit_cast<std::uint32_t>(comparison) &&
                Read::U32(address + 0x38, flags) && (flags & 0xFFFF) == 0 && Read::Pointer(address + 0x28, parameter) &&
                parameter == reinterpret_cast<std::uintptr_t>(RE::TESForm::LookupByID(argument));
        }

        // The native evaluator copies through params+68 (RVA E478E1).
        // CommonLib's 0x68 declaration omits the final eight bytes. All extra
        // forms/count/flags are zero here; keep its owning reference members.
        struct ConditionContext244
        {
            RE::ConditionCheckParams params{};
            std::uint64_t tail{};
        };
        static_assert(sizeof(ConditionContext244) == 0x70);

        bool EvaluateFor(RE::TESConditionItem& item, RE::TESObjectREFR* actor)
        {
            FrameProfiler::TestScope scope{ PerfZone::ConditionEvaluation };
            ConditionContext244 context;
            context.params.actionRef.reset(actor);
            return item.IsTrue(context.params);
        }

        // Fault: the cache was being rebuilt. Miss: not cached or dirty, so the
        // engine recomputes it exactly as vanilla's own callers do.
        enum class CacheRead { Hit, Miss, Fault };

        CacheRead ReadCachedActorValue(std::uintptr_t owner, std::uintptr_t info, float& value)
        {
            std::uint32_t flags{}, slot{}, bits{}, dirty{};
            std::uintptr_t holder{}, cache{}, entries{};
            if (!Read::U32(info + kActorValueInfoFlags, flags) || !Read::U32(info + kActorValueInfoCacheSlot, slot) ||
                !Read::Pointer(owner + kOwnerCacheHolder, holder)) return CacheRead::Fault;
            const auto index = static_cast<std::int32_t>(slot);
            if (!(flags & kActorValueCachedFlag) || !holder || index < 0) return CacheRead::Miss;
            if (!Read::Pointer(holder + kHolderCache, cache)) return CacheRead::Fault;
            if (!cache) return CacheRead::Miss;
            const auto entry = static_cast<std::uintptr_t>(index) * kCacheEntrySize;
            if (!Read::Pointer(cache + kCacheEntries, entries) || !entries || !Read::U32(entries + entry, bits) ||
                !Read::U32(entries + entry + kCacheEntryDirty, dirty)) return CacheRead::Fault;
            if (dirty & 0xFF) return CacheRead::Miss;
            value = std::bit_cast<float>(bits);
            // A rebuilt array can briefly hold anything; the hide value is only ever 0 or 1.
            return std::isfinite(value) && value >= -0.01F && value <= 1.01F ? CacheRead::Hit : CacheRead::Fault;
        }

        template <class T>
        T* LookupEditorID(std::string_view editorID)
        {
            const std::string name{ editorID };
            return RE::TESForm::LookupByEditorID<T>(RE::BSFixedString(name.c_str()));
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

        const char* SealedName(bool sealed) { return sealed ? "SEALED" : "UNSEALED"; }

        RE::BGSLocation* ResolveCurrentLocation(RE::TESObjectREFR* reference)
        {
            if (!reference) return nullptr;
            // The current CommonLibSF PlayerCharacter layout places its declared
            // location member over unrelated runtime data. Calling the engine
            // accessor avoids interpreting that data as a BGSLocation pointer.
            using func_t = decltype(&RE::TESObjectREFR::GetCurrentLocation);
            static REL::Relocation<func_t> func{ REL::ID(kGetCurrentLocationID) };
            return func(reference);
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

        bool EqualNoCase(std::string_view lhs, std::string_view rhs)
        {
            const auto lower = [](unsigned char c) { return std::tolower(c); };
            return std::ranges::equal(lhs, rhs, {}, lower, lower);
        }

        std::optional<std::uint32_t> ParseHex(std::string_view text)
        {
            if (text.starts_with("0x") || text.starts_with("0X")) text.remove_prefix(2);
            std::uint32_t result{};
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), result, 16);
            if (text.empty() || error != std::errc{} || end != text.data() + text.size()) return std::nullopt;
            return result;
        }

        std::uint32_t AddonSlots(const RE::TESObjectARMO& armor)
        {
            std::uint32_t slots{};
            for (const auto& entry : armor.modelArray) {
                if (entry.armorAddon) slots |= entry.armorAddon->bipedModelData.bipedObjectSlots;
            }
            return slots;
        }

        ModelPlacement PlacementFromTransform(const RE::NiTransform& transform)
        {
            const auto& r = transform.rotate;
            const auto& t = transform.translate;
            // Engine storage is transposed relative to column-vector math.
            // Read it with the exact inverse mapping of TransformFromPlacement.
            return { { r[0].x, r[1].x, r[2].x, r[0].y, r[1].y, r[2].y, r[0].z, r[1].z, r[2].z },
                { t.x, t.y, t.z }, transform.scale };
        }

        RE::NiTransform TransformFromPlacement(const ModelPlacement& placement)
        {
            RE::NiTransform transform;
            const auto& r = placement.rotation;
            transform.translate = { placement.translation[0], placement.translation[1], placement.translation[2] };
            // Compose in authored column-vector space first, then transpose
            // once for the engine (same convention as OSF's PropService).
            // The authored/engine transpose was validated in game 2026-07-30.
            transform.rotate = RE::NiMatrix3{
                r[0], r[3], r[6], 0.0F, r[1], r[4], r[7], 0.0F, r[2], r[5], r[8], 0.0F
            };
            transform.scale = placement.scale;
            return transform;
        }

        void ApplyTransform(RE::NiAVObject& object, const ProxyAttachment& attachment, const HelmetModelFit* fit)
        {
            object.local = TransformFromPlacement(AlignHelmetPlacement(attachment, fit));
        }

        RE::NiTransform InterpolateTransform(const RE::NiTransform& from, const RE::NiTransform& to, float t)
        {
            RE::NiTransform result;
            result.translate = from.translate * (1.0F - t) + to.translate * t;
            RE::NiQuaternion::Slerp(RE::NiQuaternion{ from.rotate }.Normalize(),
                RE::NiQuaternion{ to.rotate }.Normalize(), t).Normalize().ToMatrix(result.rotate);
            result.scale = std::lerp(from.scale, to.scale, t);
            return result;
        }

        void LogTransform(std::string_view label, const RE::NiTransform& transform)
        {
            const auto& t = transform.translate;
            const auto& r = transform.rotate;
            REX::INFO("[Proxy] transform {}: T ({:.6f}, {:.6f}, {:.6f}) S {:.6f} R [{:.6f}, {:.6f}, {:.6f}; {:.6f}, {:.6f}, {:.6f}; "
                "{:.6f}, {:.6f}, {:.6f}]", label, t.x, t.y, t.z, transform.scale, r[0].x, r[0].y, r[0].z, r[1].x, r[1].y, r[1].z,
                r[2].x, r[2].y, r[2].z);
        }

        void LogAttachment(std::string_view label, const ProxyAttachment& placement)
        {
            const auto& p = placement.position;
            const auto& r = placement.rotation;
            REX::INFO("[Proxy] {} '{}' pos ({:.6f}, {:.6f}, {:.6f}) rot ({:.3f}, {:.3f}, {:.3f}) scale {:.3f}", label, placement.node,
                p[0], p[1], p[2], r[0], r[1], r[2], placement.scale);
        }
    }

    bool EngineMutationBlocked() noexcept
    {
        auto* main = RE::Main::GetSingleton();
        return !main || main->quitGame || main->resetGame;
    }

    StarfieldRuntime::StarfieldRuntime(const LiveSettings& settings, bool gameVersionVerified, HelmetVariation& variation, RE::Actor* actor) :
        m_settings(settings), m_actor(actor), m_gameVersionVerified(gameVersionVerified), m_variation(variation)
    {}

    RE::Actor* StarfieldRuntime::GetActor() const
    {
        return m_actor ? m_actor.get() : RE::PlayerCharacter::GetSingleton();
    }

    std::uint32_t StarfieldRuntime::ActorFormID() const
    {
        return m_actor ? m_actor->formID : 0x14;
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
        // Verified Starfield.esm B1208: GetValue(B120B)==1 AND
        // EvaluateConditionForm(B1205)==0 AND EvaluateConditionForm(11F365)==0.
        const auto* preferenceItem = hideCondition->conditions.head;
        m_helmetBreathableItem = NextCondition(preferenceItem);
        m_helmetHazardItem = NextCondition(m_helmetBreathableItem);
        if (!MatchesCondition(preferenceItem, 14, kVanillaHideHelmetActorValueFormID, 1.0F) ||
            !MatchesCondition(m_helmetBreathableItem, 837, 0xB1205) || !MatchesCondition(m_helmetHazardItem, 837, 0x11F365) ||
            NextCondition(m_helmetHazardItem)) {
            REX::ERROR("[Runtime] unsupported native helmet condition layout; presentation disabled");
            return false;
        }
        REX::INFO("[Runtime] vanilla helmet preference/environment conditions verified");

        if (m_actor) {
            m_showSuitAV = RE::TESForm::LookupByID<RE::ActorValueInfo>(0xA73F8);
            m_forceHideSuitAV = RE::TESForm::LookupByID<RE::ActorValueInfo>(0xB120E);
            const auto* cosmetic = RE::TESForm::LookupByID<RE::BGSConditionForm>(0xE55E4);
            const auto* helmet = RE::TESForm::LookupByID<RE::BGSConditionForm>(0xBEA53);
            m_suitCosmeticAllowedItem = cosmetic ? NextCondition(cosmetic->conditions.head) : nullptr;
            m_wornSuitItem = helmet ? NextCondition(NextCondition(NextCondition(helmet->conditions.head))) : nullptr;
            // Installed 1.16.244 forms: show-suit preference AND no settlement
            // suppression; the helmet also requires an equipped spacesuit.
            // Reuse the native predicates, including their complete nested rules.
            if (!m_showSuitAV || !m_forceHideSuitAV || !cosmetic ||
                !MatchesCondition(cosmetic->conditions.head, 14, 0xA73F8, 1.0F) ||
                !MatchesCondition(m_suitCosmeticAllowedItem, 837, 0xB120A) || NextCondition(m_suitCosmeticAllowedItem) ||
                !MatchesCondition(m_wornSuitItem, 682, 0x23C7C0, 1.0F) || NextCondition(m_wornSuitItem)) {
                REX::ERROR("[Runtime] unsupported NPC suit visibility conditions; companion disabled");
                return false;
            }
        }

        m_spacesuitHelmetKeyword = LookupForm<RE::BGSKeyword>(0x23C7C1); // ArmorTypeSpacesuitHelmet
        m_spacesuitBodyKeyword = LookupForm<RE::BGSKeyword>(0x23C7C0);   // ArmorTypeSpacesuitBody
        m_starbornManufacturer = LookupForm<RE::BGSKeyword>(0x35545C);  // ManufacturerStarborn
        m_helmetKeyword = LookupEditorID<RE::BGSKeyword>("ArmorTypeHelmet");
        if (!m_spacesuitHelmetKeyword && !m_helmetKeyword) {
            REX::WARN("[Runtime] helmet keywords were not found; equipped-helmet detection will use biped slots only");
        } else {
            REX::INFO("[Runtime] helmet keywords resolved: spacesuit={}, generic={}", m_spacesuitHelmetKeyword != nullptr, m_helmetKeyword != nullptr);
        }

        m_notSealedEnvironmentKeyword = LookupEditorID<RE::BGSKeyword>("ENV_Loc_NotSealedEnvironment");
        m_airlockInteriorKeyword = LookupForm<RE::BGSKeyword>(0x46614); // SQ_Airlock InsideActors alias keyword.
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

        if (!m_gameVersionVerified) {
            if (m_settings.helmetProxyEnabled) REX::WARN("[Proxy] disabled on an unverified game version; address-library IDs were not resolved");
        } else {
            std::string sceneGraphStatus;
            m_sceneGraphProxySupported = OSF::RE::EnsureResolved(&sceneGraphStatus);
            if (m_sceneGraphProxySupported) REX::INFO("[Proxy] verified scene-graph API: {}", sceneGraphStatus);
            else if (m_settings.helmetProxyEnabled) REX::ERROR("[Proxy] disabled: {}", sceneGraphStatus);
        }

        if (!m_actor) {
            std::string fitsError;
            if (!s_modelFits.LoadDirectory(kHelmetFitsDirectory, fitsError)) {
                REX::WARN("[HelmetFit] external corrections were not loaded: {}", fitsError);
            } else {
                REX::INFO("[HelmetFit] loaded {} external model pairs from '{}'", s_modelFits.Size(), kHelmetFitsDirectory);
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
        if (!carrier || !OSF::RE::CollectObjects(carrier, objects)) return;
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
        if (!OSF::RE::UpdateOwnedVisual(prop.get(), root.get(), &error)) {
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
        if (!m_actor && !request.fromHelmetHold && FirstPersonHelmet::Available(equip) && EquippedHelmetFitted() &&
            FirstPersonHelmet::HasModelSlot(*ResolveStandaloneHelmet())) {
            const auto alignment = AlignHelmetPlacement(ProxyAttachment{}, ResolveEquippedModelFit());
            return FirstPersonHelmet::Start(equip, ResolveStandaloneHelmet(), m_equippedHelmetInstance.get(),
                TransformFromPlacement(alignment));
        }
        Grip::Select(GetActor(), ResolveStandaloneHelmet(), !equip);
        if (equip) {
            const auto actor = ActorFormID();
            const auto now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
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
        const auto* extra = source && source->extraDataList ? source->extraDataList->GetByType(RE::ExtraDataType::kTeleport) : nullptr;
        std::uintptr_t data{};
        std::uint32_t rawHandle{};
        // 1.16.244 GetTeleportCell (RVA 2075100 -> 2CDFD0) reads
        // ExtraTeleport+18 -> data+8 ObjectRefHandle. Verified live against the
        // Cydonia door pair. Papyrus returns null when the target is unloaded.
        if (!extra || !Read::Pointer(reinterpret_cast<std::uintptr_t>(extra) + 0x18, data) || !data ||
            !Read::U32(data + 8, rawHandle) || !rawHandle) return {};
        RE::BSPointerHandle<RE::TESObjectREFR> handle;
        static_assert(sizeof(handle) == sizeof(rawHandle));
        std::memcpy(std::addressof(handle), std::addressof(rawHandle), sizeof(rawHandle));
        const auto reference = handle.get();
        if (!reference) return {};
        return ClassifyDepartureReference(reference.get());
    }

    StarfieldRuntime::DepartureDestination StarfieldRuntime::ProbeCockpitDestination() const
    {
        auto* actor = GetActor();
        if (!actor || !actor->parentCell || !actor->parentCell->IsInterior()) return {};
        const auto destination = CockpitExit::Destination(actor->GetSpaceship(true));
        return destination ? ClassifyDepartureReference(destination.get()) : DepartureDestination{};
    }

    StarfieldRuntime::DepartureDestination StarfieldRuntime::ClassifyDepartureReference(RE::TESObjectREFR* reference) const
    {
        auto* cell = reference->parentCell;
        if (!cell && reference->extraDataList) {
            // Native persistent-cell fallback (RVA 512F00): extra type 0B,
            // cell pointer at +18. Never load a destination just to inspect it.
            const auto* persistent = reference->extraDataList->GetByType(RE::ExtraDataType::kPersistentCell);
            std::uintptr_t pointer{};
            std::uint32_t form{};
            if (persistent && Read::Pointer(reinterpret_cast<std::uintptr_t>(persistent) + 0x18, pointer) && pointer &&
                Read::U32(pointer + 0x28, form)) {
                auto* resolved = LookupForm<RE::TESObjectCELL>(form);
                if (reinterpret_cast<std::uintptr_t>(resolved) == pointer) cell = resolved;
            }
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
            // The non-playable 0022856E is the one without ManufacturerStarborn.
            if (m_spacesuitHelmetKeyword && armor->HasKeyword(m_spacesuitHelmetKeyword) &&
                m_spacesuitBodyKeyword && armor->HasKeyword(m_spacesuitBodyKeyword) &&
                ((m_starbornManufacturer && armor->HasKeyword(m_starbornManufacturer)) || armor->formID == 0x22856E)) {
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

    bool StarfieldRuntime::StudioCanAlign() const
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
        const auto ownerAddress = reinterpret_cast<std::uintptr_t>(owner);
        if (!m_hideValueFastPath) {
            // Trust the offsets only where vslot 1 is the verified function.
            static const REL::Relocation<std::uintptr_t> getActorValueFn{ REL::ID(101589) };
            std::uintptr_t vtable{}, function{};
            m_hideValueFastPath = m_gameVersionVerified && Read::Pointer(ownerAddress, vtable) &&
                Read::Pointer(vtable + sizeof(void*), function) && function == getActorValueFn.address();
            REX::INFO("[Runtime] guarded hide-value read {}", *m_hideValueFastPath ? "verified" : "unavailable; using the engine accessor");
        }
        if (*m_hideValueFastPath) {
            float cached{};
            switch (ReadCachedActorValue(ownerAddress, reinterpret_cast<std::uintptr_t>(&value), cached)) {
            case CacheRead::Hit: return cached;
            case CacheRead::Fault:
                if (m_hideValueFaults++ == 0) REX::WARN("[Runtime] hide-helmet value cache was being rebuilt; kept the last presentation state");
                return std::nullopt;
            case CacheRead::Miss: break;
            }
        }
        return owner->GetActorValue(value);
    }

    void StarfieldRuntime::RefreshHelmetPresentation()
    {
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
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

    void StarfieldRuntime::LoadHelmetProfiles()
    {
        if (!m_sceneGraphProxySupported) {
            REX::WARN("[Proxy] helmet proxy support is unavailable on this runtime");
            return;
        }
        // No profiles.json ships; its absence is the normal built-in placement.
        const std::filesystem::path file{ kHelmetProfilesFile };
        if (std::error_code ec; !std::filesystem::exists(file, ec)) {
            REX::INFO("[Proxy] no '{}'; using the built-in placement", kHelmetProfilesFile);
            return;
        }
        std::string error;
        if (!s_profiles.Load(file, error)) {
            REX::WARN("[Proxy] profile file '{}' was not loaded: {}; using the built-in placement", kHelmetProfilesFile, error);
            return;
        }
        ResolveHelmetProfiles();
    }

    void StarfieldRuntime::ResolveHelmetProfiles()
    {
        m_equippedModelFit.reset();
        s_resolvedProfiles.clear();
        for (const auto& profile : s_profiles.Profiles()) {
            const auto formID = ResolveProfileForm(profile.form);
            if (!formID) {
                REX::WARN("[Proxy] profile form '{}' could not be resolved", profile.form);
                continue;
            }
            if (s_resolvedProfiles.contains(*formID)) REX::WARN("[Proxy] multiple entries resolve to {:08X}; last profile wins", *formID);
            s_resolvedProfiles[*formID] = &profile;
            REX::INFO("[Proxy] profile '{}' ({}) -> {:08X}", profile.form, HelmetProfileSet::KindName(profile.kind), *formID);
        }
        REX::INFO("[Proxy] loaded {} profile(s), resolved {}", s_profiles.Profiles().size(), s_resolvedProfiles.size());
        LogAttachment("fallback stow", s_profiles.Fallback().stow);
    }

    std::optional<std::uint32_t> StarfieldRuntime::ResolveProfileForm(std::string_view form) const
    {
        const auto isArmor = [](std::uint32_t formID) { return RE::TESForm::LookupByID<RE::TESObjectARMO>(formID) != nullptr; };
        if (const auto separator = form.find('|'); separator != std::string_view::npos) {
            const auto plugin = form.substr(0, separator);
            const auto localID = ParseHex(form.substr(separator + 1));
            auto* dataHandler = RE::TESDataHandler::GetSingleton();
            if (!localID || plugin.empty() || !dataHandler) return std::nullopt;
            for (auto* file : dataHandler->files) {
                if (!file || !EqualNoCase(file->fileName, plugin)) continue;
                // The current CommonLibSF TESFile layout exposes only the regular
                // compile index. Medium/light plugin sub-indices need a later layout.
                if (file->compileIndex >= 0xFE) {
                    REX::WARN("[Proxy] profile '{}' uses a medium/light plugin; use an editor ID or full runtime FormID", form);
                    return std::nullopt;
                }
                const std::uint32_t formID = (static_cast<std::uint32_t>(file->compileIndex) << 24U) | (*localID & 0x00FFFFFFU);
                return isArmor(formID) ? std::optional{ formID } : std::nullopt;
            }
            return std::nullopt;
        }
        if (const auto formID = ParseHex(form); formID && isArmor(*formID)) return formID;
        if (auto* armor = LookupEditorID<RE::TESObjectARMO>(form)) return armor->formID;
        return std::nullopt;
    }

    const HelmetProfile& StarfieldRuntime::ResolveProfile(std::uint32_t formID) const
    {
        // Fallback(), not Default(): the loaded file's `default` block is what
        // every helmet without its own entry uses, and on a stock install that
        // is every helmet.
        const auto it = s_resolvedProfiles.find(formID);
        return it != s_resolvedProfiles.end() ? *it->second : s_profiles.Fallback();
    }

    void StarfieldRuntime::ApplyProxyTransform(const ProxyAttachment& attachment)
    {
        // Explicit per-form profiles contain final, user-fitted hip placements.
        // Only inherited Constellation placements receive the built-in delta.
        const auto* fit = !s_resolvedProfiles.contains(m_proxyHelmetForm) &&
            m_proxyHelmetForm == EquippedHelmetForm() ? ResolveEquippedModelFit() : nullptr;
        ApplyTransform(*m_proxy, attachment, fit);
    }

    bool StarfieldRuntime::EnsureProxy(bool loading)
    {
        if (!m_settings.helmetProxyEnabled || !m_sceneGraphProxySupported) return false;
        auto* helmet = ResolveStandaloneHelmet();
        if (!helmet) return false;
        if (m_proxy && m_proxyHelmetForm == helmet->formID && m_proxyHelmetInstance.get() == m_equippedHelmetInstance.get()) return true;
        if (m_proxyFailures >= kMaxProxyFailures && m_proxyFailedForm == helmet->formID &&
            m_proxyFailedInstance.get() == m_equippedHelmetInstance.get()) return false;
        DestroyProxy();
        if (m_proxy) {
            REX::ERROR("[Proxy] previous proxy could not be released; refusing to replace it");
            return false;
        }
        const auto& profile = ResolveProfile(helmet->formID);
        if (!profile.SupportsProxy()) {
            REX::INFO("[Proxy] helmet {:08X} profile '{}' does not create a proxy", helmet->formID, HelmetProfileSet::KindName(profile.kind));
            return false;
        }

        RE::NiPointer<RE::NiAVObject> clone;
        std::string error;
        bool cloned{};
        auto& profiler = FrameProfiler::Get();
        const FrameProfiler::ZoneDelta cloneTime{ profiler, PerfZone::ProxyClone };
        const FrameProfiler::ZoneDelta nativeTime{ profiler, PerfZone::ProxyCloneNative };
        {
            // Clone3D can synchronously touch model data, making it the prime
            // hitch suspect on the seal/unseal edge.
            FrameProfiler::Scope scope{ PerfZone::ProxyClone };
            cloned = OSF::RE::CreateEquippedHelmetVisual(helmet, clone, &error);
        }
        if (!cloned) {
            REX::WARN("[Proxy] helmet {:08X} visual creation failed: {}", helmet->formID, error);
            NoteProxyFailure(helmet->formID, loading);
            return false;
        }
        clone->name = "SuitProtocol_HelmetProxy";
        if (ResolveEquippedModelFit() && !ApplyHelmetAppearance(clone.get(), helmet, m_equippedHelmetInstance.get())) {
            NoteProxyFailure(helmet->formID, loading);
            return false;
        }
        // Failures are forgotten only once AttachProxy places the clone.
        m_proxy = std::move(clone);
        m_proxyHelmetForm = helmet->formID;
        m_proxyHelmetInstance = m_equippedHelmetInstance;
        // Clone3D(nullptr, ...) is independent of the actor's current 3D. Keep
        // the owned clone unbound until a live root is available for attachment.
        ClearProxyBinding();
        REX::INFO("[Proxy] cloned helmet {:08X} '{}' using {} profile during {} (total {:.3f} ms, native {:.3f} ms)", helmet->formID,
            helmet->GetFormEditorID(), HelmetProfileSet::KindName(profile.kind), loading ? "loading" : "gameplay",
            cloneTime.Milliseconds(), nativeTime.Milliseconds());
        return true;
    }

    // Each attempt can be a synchronous Clone3D plus topology work. Clone and
    // attach failures share one count, cleared only once the helmet is placed
    // on the hip: a clone that succeeds but never attaches would otherwise be
    // re-cloned forever. A helmet that keeps failing in gameplay stops being
    // retried until a different helmet is equipped, the profiles reload, or
    // the game loads. Returns true when this failure reached the cap.
    bool StarfieldRuntime::NoteProxyFailure(std::uint32_t helmetForm, bool loading)
    {
        // Loading can expose the form before its model or skeleton is ready.
        if (loading) return false;
        if (m_proxyFailedForm != helmetForm || m_proxyFailedInstance.get() != m_equippedHelmetInstance.get()) {
            m_proxyFailedForm = helmetForm;
            m_proxyFailedInstance = m_equippedHelmetInstance;
            m_proxyFailures = 0;
        }
        if (++m_proxyFailures != kMaxProxyFailures) return false;
        REX::WARN("[Proxy] helmet {:08X} failed to clone or attach {} times; no stowed helmet until another helmet is equipped, "
            "profiles reload or the game loads", helmetForm, kMaxProxyFailures);
        return true;
    }

    void StarfieldRuntime::ForgetProxyFailures()
    {
        m_proxyFailedForm = 0;
        m_proxyFailedInstance.reset();
        m_proxyFailures = 0;
    }

    bool StarfieldRuntime::RefreshProxyVisual()
    {
        FrameProfiler::Scope scope{ PerfZone::ProxyTransformUpdate };
        std::string error;
        if (OSF::RE::UpdateOwnedVisual(m_proxy.get(), m_proxyActorRoot.get(), &error)) return true;
        REX::ERROR("[Proxy] visual update failed: {}", error);
        return false;
    }

    bool StarfieldRuntime::DetachProxy()
    {
        auto* parent = m_proxy ? OSF::RE::GetParent(m_proxy.get()) : nullptr;
        if (!parent) return true;
        FrameProfiler::Scope scope{ PerfZone::ProxyDetach };
        std::string error;
        if (OSF::RE::DetachChild(parent, m_proxy.get(), &error)) return true;
        REX::ERROR("[Proxy] DetachChild failed: {}", error);
        return false;
    }

    void StarfieldRuntime::ClearProxyBinding()
    {
        m_proxyActorRoot.reset();
        m_proxyTarget.reset();
        m_proxyTargetName.clear();
        m_proxyLocation = ProxyLocation::Detached;
    }

    bool StarfieldRuntime::DetachProxyForRebind()
    {
        if (!m_proxy) return true;
        if (!DetachProxy()) return false;
        // Suit Protocol still owns the unparented clone. Only the attachment
        // belongs to the retired actor 3D, so a same-helmet regeneration does
        // not need another synchronous Clone3D call.
        ClearProxyBinding();
        if (m_stowHandoffPhase == StowHandoffPhase::Active) m_stowHandoffPhase = StowHandoffPhase::Pending;
        return true;
    }

    RE::NiNode* StarfieldRuntime::ResolveProxyTarget(const RE::NiPointer<RE::NiAVObject>& root, std::string_view node)
    {
        if (!root) return nullptr;
        if (m_proxyTarget && m_proxyTargetName == node) return m_proxyTarget->GetAsNiNode();

        FrameProfiler::Scope scope{ PerfZone::ProxyTargetLookup };
        RE::NiNode* target{};
        if (node == "$ActorRoot") {
            target = root->GetAsNiNode();
        } else {
            const std::string name{ node };
            auto* object = root->GetObjectByName(RE::BSFixedString(name.c_str()));
            target = object ? object->GetAsNiNode() : nullptr;
        }
        m_proxyTarget = RE::NiPointer<RE::NiAVObject>{ target };
        m_proxyTargetName = target ? std::string{ node } : std::string{};
        return target;
    }

    bool StarfieldRuntime::AttachProxy(const ProxyAttachment& attachment, bool loading)
    {
        if (!m_proxy && !EnsureProxy(loading)) return false;
        const auto root = ResolveActorRoot();
        if (!root) {
            REX::WARN("[Proxy] actor 3D unavailable before attachment");
            DetachProxyForRebind();
            return false;
        }
        if (m_proxyActorRoot && root.get() != m_proxyActorRoot.get()) {
            REX::INFO("[Proxy] rebinding owned helmet clone to regenerated actor 3D");
            if (!DetachProxyForRebind()) return false;
        }
        m_proxyActorRoot = root;

        auto* target = ResolveProxyTarget(root, attachment.node);
        if (!target) {
            REX::WARN("[Proxy] target node '{}' was not found or is not attachable", attachment.node);
            return false;
        }
        ApplyProxyTransform(attachment);
        auto* currentParent = OSF::RE::GetParent(m_proxy.get());
        if (currentParent != target) {
            auto& profiler = FrameProfiler::Get();
            const FrameProfiler::ZoneDelta attachTime{ profiler, PerfZone::ProxyAttach };
            const FrameProfiler::ZoneDelta nativeTime{ profiler, PerfZone::ProxyAttachNative, PerfZone::ProxyDetachNative };
            std::string error;
            bool attached{};
            {
                FrameProfiler::Scope scope{ PerfZone::ProxyAttach };
                attached = currentParent ? OSF::RE::Reparent(m_proxy.get(), target, &error) : OSF::RE::AttachChild(target, m_proxy.get(), &error);
            }
            if (attached && OSF::RE::GetParent(m_proxy.get()) != target) {
                attached = false;
                error = "the attachment did not retain the expected parent";
            }
            if (!attached) {
                REX::ERROR("[Proxy] {}('{}') failed: {}", currentParent ? "Reparent" : "AttachChild", attachment.node, error);
                // Do not retain a detached or ambiguously parented clone. A null
                // proxy makes maintenance recreate and retry it on a later frame,
                // until the shared failure cap stops re-cloning this helmet.
                const auto form = m_proxyHelmetForm;
                DestroyProxy();
                NoteProxyFailure(form, loading);
                return false;
            }
            REX::INFO("[Proxy] topology attached helmet {:08X} to '{}' during {} (total {:.3f} ms, native {:.3f} ms)", m_proxyHelmetForm,
                attachment.node, loading ? "loading" : "gameplay", attachTime.Milliseconds(),
                nativeTime.Milliseconds());
        }
        if (!RefreshProxyVisual()) {
            // The clone stays parented but unplaced. Retry on a throttle, not
            // every frame; at the cap, give the hip up rather than show it wrong.
            if (NoteProxyFailure(m_proxyHelmetForm, loading)) DestroyProxy();
            else m_stowedRetryFrames = 60;
            return false;
        }
        ForgetProxyFailures();
        m_proxyLocation = ProxyLocation::Stow;
        REX::DEBUG("[Proxy] helmet {:08X} placed on '{}' at ({:.3f}, {:.3f}, {:.3f}), scale {:.3f}", m_proxyHelmetForm, attachment.node,
            attachment.position[0], attachment.position[1], attachment.position[2], attachment.scale);
        return true;
    }

    void StarfieldRuntime::AttachStowedProxy(bool loading)
    {
        if (EnsureProxy(loading)) AttachProxy(ResolveProfile(m_proxyHelmetForm).stow, loading);
    }

    // Hides the stow without touching scene-graph topology. Detach looked like
    // the natural hide lever, but its guarded wrapper measured as a hitch
    // (2026-07-30: DetachChild 35-45 ms, reattach 145 ms; every topology
    // operation on this subtree was expensive, not just the first). Those
    // timings included per-field VirtualQuery validation; native-only profiling
    // now separates the two. Keep the accepted behavior: attached with a
    // sub-pixel, nonzero scale. Showing again is AttachProxy's same-parent
    // path, which rewrites the full profile transform. Equipment changes
    // destroy it; actor-3D regeneration detaches and rebinds the same clone.
    void StarfieldRuntime::StashProxy()
    {
        // A clone that never attached is not in the scene graph; there is nothing to hide.
        if (!m_proxy || m_proxyLocation != ProxyLocation::Stow) return;
        m_proxy->local.scale = kStashedProxyScale;
        RefreshProxyVisual();
        m_proxyLocation = ProxyLocation::Stashed;
        REX::DEBUG("[Proxy] stashed helmet {:08X} in place (scale {})", m_proxyHelmetForm, kStashedProxyScale);
    }

    void StarfieldRuntime::DestroyProxy()
    {
        CancelStowHandoff();
        if (m_proxy) {
            if (!DetachProxy()) {
                REX::ERROR("[Proxy] retaining ownership because detach failed");
                return;
            }
            REX::DEBUG("[Proxy] destroying owned helmet proxy {:08X}", m_proxyHelmetForm);
        }
        DiscardProxy();
    }

    void StarfieldRuntime::ResetProxyForLoad()
    {
        // A failed load can keep the original skeleton alive. Only detach
        // from that skeleton if it still belongs to the player.
        if (m_proxyActorRoot && ResolveActorRoot() == m_proxyActorRoot) DestroyProxy();
        else DiscardProxy();
        ForgetProxyFailures();
    }

    void StarfieldRuntime::DiscardProxy()
    {
        CancelStowHandoff();
        m_proxy.reset();
        m_proxyHelmetInstance.reset();
        ClearProxyBinding();
        m_proxyHelmetForm = 0;
    }

    void StarfieldRuntime::SetStowedHelmetVisible(bool visible)
    {
        if (visible && HelmetPresentationExcluded()) visible = false;
        const bool alreadyResolved = visible ? m_proxy && m_proxyLocation == ProxyLocation::Stow :
            !m_proxy || m_proxyLocation != ProxyLocation::Stow;
        if (m_stowedHelmetDesired == visible && alreadyResolved) return;
        m_stowedHelmetDesired = visible;
        m_stowedRetryFrames = 0;
        if (m_actor && !ActorLoaded()) {
            CancelStowHandoff();
            return;
        }
        if (!visible) {
            StashProxy();
            CancelStowHandoff();
            return;
        }
        // A parentless clone is completed by staged maintenance. A normal
        // stashed show stays synchronous so the authored cue remains exact,
        // but it is only a transform write on the already-cached parent.
        if (m_proxy && m_proxyLocation == ProxyLocation::Stashed) AttachStowedProxy();
    }

    void StarfieldRuntime::BeginStowedHelmetHandoff()
    {
        m_stowedHelmetDesired = true;
        m_stowedRetryFrames = 0;
        m_stowHandoffPhase = StowHandoffPhase::Pending;
        TickStowHandoff();
    }

    void StarfieldRuntime::TickStowHandoff(bool loading)
    {
        if (m_stowHandoffPhase == StowHandoffPhase::Inactive || !m_stowedHelmetDesired) return;
        if (!m_proxy && !EnsureProxy(loading)) return;
        const auto& profile = ResolveProfile(m_proxyHelmetForm);
        if (!profile.HasHandoff()) {
            CancelStowHandoff();
            AttachProxy(profile.stow, loading);
            return;
        }
        if (m_stowHandoffPhase == StowHandoffPhase::Pending) {
            // Capture the rendered source before attaching/rebuilding the rig.
            // The authored pose is only a fallback: rightArm leaves the live
            // torso untouched, so its exact release varies with the idle pose.
            std::optional<RE::NiTransform> source;
            auto* actor = GetActor();
            const auto root = ResolveActorRoot();
            auto* carrier = root ? root->GetObjectByName(RE::BSFixedString("R_AnimObject1")) : nullptr;
            auto* target = root ? ResolveProxyTarget(root, profile.stow.node) : nullptr;
            if (actor && m_osf && m_sceneOwnership.Owns(m_osf->GetSceneForActor(actor)) &&
                m_appearanceSceneProp && carrier && target &&
                OSF::RE::GetParent(m_appearanceSceneProp.get()) == carrier) {
                // Convert both native matrices before doing world-to-local
                // math. Treating engine rows as column-vector rows can mirror
                // the below-hip offset upward and reverse rotation order.
                const auto local = RelativeHelmetPlacement(PlacementFromTransform(m_appearanceSceneProp->world),
                    PlacementFromTransform(target->world));
                if (local) source = TransformFromPlacement(*local);
            }
            if (!AttachProxy(profile.stow, loading)) return;
            if (source) {
                m_proxy->local = *source; // Includes the model fit; never apply it twice.
                if (!RefreshProxyVisual()) return;
            }
            m_stowHandoffOrigin = m_proxy->local;
            m_stowHandoffStarted = std::chrono::steady_clock::now();
            m_stowHandoffPhase = StowHandoffPhase::Active;
            return;
        }
        if (m_proxyLocation != ProxyLocation::Stow) {
            m_stowHandoffPhase = StowHandoffPhase::Pending;
            return;
        }

        const float elapsedMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - m_stowHandoffStarted).count();
        const auto holdMs = static_cast<float>(profile.handoffHoldMs);
        const auto settleMs = static_cast<float>(profile.handoffSettleMs);
        if (elapsedMs < holdMs) return;
        if (settleMs <= 0.0F || elapsedMs >= holdMs + settleMs) {
            CancelStowHandoff();
            AttachProxy(profile.stow, loading);
            return;
        }
        const float linear = (elapsedMs - holdMs) / settleMs;
        ApplyProxyTransform(profile.stow);
        m_proxy->local = InterpolateTransform(m_stowHandoffOrigin, m_proxy->local, linear * linear * (3.0F - 2.0F * linear));
        RefreshProxyVisual();
    }

    void StarfieldRuntime::TickProxyMaintenance(bool loading)
    {
        if constexpr (kTestHooks) {
            if (!m_actor) PollHelmetProfilesFile();
            if (m_appliedProfileRevision != s_profileRevision) {
                m_appliedProfileRevision = s_profileRevision;
                m_equippedModelFit.reset();
                ReapplyProxyPlacement();
            }
        }
        if (loading) ForgetProxyFailures();
        if ((m_proxy || m_settings.helmetProxyEnabled) && HelmetPresentationExcluded()) {
            m_stowedHelmetDesired = false;
            if (m_proxy) DestroyProxy();
            return;
        }
        if (!m_proxy) {
            // Clone independently of actor 3D so loading can pay this cost as soon
            // as inventory is ready. Target lookup and topology attachment remain
            // staged on later game-thread ticks when a live root exists.
            if (!m_settings.helmetProxyEnabled || !m_sceneGraphProxySupported) return;
            const auto helmetForm = EquippedHelmetForm();
            if (helmetForm != m_stowedRetryHelmetForm) {
                ResetStowRetry(helmetForm);
            }
            if (!helmetForm || !ResolveProfile(helmetForm).SupportsProxy()) return;
            if (m_stowedRetryFrames > 0) {
                --m_stowedRetryFrames;
                return;
            }
            // Loading can expose the form before its model is ready. Retry there
            // soon enough to keep the work behind the loading screen; throttle
            // ordinary gameplay failures more heavily to avoid log spam.
            if (!EnsureProxy(loading)) m_stowedRetryFrames = loading ? 30 : 300;
            return;
        }

        const auto root = ResolveActorRoot();
        const auto helmetForm = EquippedHelmetForm();
        if (helmetForm != m_proxyHelmetForm || m_proxyHelmetInstance.get() != m_equippedHelmetInstance.get()) {
            REX::INFO("[Proxy] invalidated by equipment change");
            DestroyProxy();
            ResetStowRetry(helmetForm);
            return;
        }
        if (m_proxyActorRoot && root.get() != m_proxyActorRoot.get()) {
            REX::INFO("[Proxy] invalidated by actor 3D change; retaining owned clone");
            // Never compound detach with lookup/attach in this frame. The same
            // clone resumes its preparation pipeline on a later game-thread tick.
            if (DetachProxyForRebind()) {
                ResetStowRetry(helmetForm);
            }
            return;
        }
        // A loading tick may already have cloned the inventory model while the
        // replacement actor root is not ready. Retain it until that root exists.
        if (!root) return;
        // Bind the target cache to this exact root before skeleton lookup.
        if (!m_proxyActorRoot) m_proxyActorRoot = root;

        if (m_proxyLocation == ProxyLocation::Detached) {
            if (m_stowedRetryFrames > 0) {
                --m_stowedRetryFrames;
                return;
            }
            const auto& profile = ResolveProfile(m_proxyHelmetForm);
            const auto& node = profile.stow.node;
            if (!m_proxyTarget || m_proxyTargetName != node) {
                if (!ResolveProxyTarget(root, node)) {
                    REX::WARN("[Proxy] stow target '{}' was not found or is not attachable", node);
                    m_stowedRetryFrames = 60;
                }
                return;
            }
            if (m_stowHandoffPhase != StowHandoffPhase::Inactive) TickStowHandoff(loading);
            else AttachStowedProxy(loading);
            if (!m_proxy) m_stowedRetryFrames = 60;
            else if (!m_stowedHelmetDesired) StashProxy();
            return;
        }

        // Stable show/hide requests are idempotent. In particular, Finish()
        // reasserting the stow after the authored resume cue does no work.
        // A failed placement throttles its own retry instead of repeating
        // every frame.
        if (!m_stowedHelmetDesired) StashProxy();
        else if (m_stowedRetryFrames > 0) --m_stowedRetryFrames;
        else if (m_stowHandoffPhase != StowHandoffPhase::Inactive) TickStowHandoff(loading);
        else if (m_proxyLocation != ProxyLocation::Stow) AttachStowedProxy(loading);
    }

    void StarfieldRuntime::LogHelmetDiagnostics() const
    {
        REX::INFO("[Presentation {:08X}] visual={} showSuit={} suitAllowed={} externalSuitChange={} ownership={:#x}",
            ActorFormID(), SealedName(VisualSealed()), m_presentationValues.showSuit,
            m_companionSuitAllowed, m_suitOverrideChanged, m_presentation.Snapshot());
        REX::INFO("[Hair] diagnostic: fade alpha={:.2f} scalp targets={}", m_hairVisibility.Alpha(), m_hairVisibility.TargetCount());
        std::size_t equippedArmorCount{};
        if (auto* actor = GetActor()) {
            if (auto* process = actor->currentProcess; process && process->middleHigh) {
                auto& middle = *process->middleHigh;
                const auto current = middle.currentFurniture.get();
                const auto occupied = middle.occupiedFurniture.get();
                REX::INFO("[Availability {:08X}] state2={:#x} currentFurniture={:08X} ref={:08X} base='{}' occupiedFurniture={:08X} ref={:08X} base='{}'",
                    actor->formID, actor->actorState2, middle.currentFurniture.get_handle(), current ? current->formID : 0,
                    current && current->GetBaseObject() ? current->GetBaseObject()->GetFormEditorID() : "",
                    middle.occupiedFurniture.get_handle(), occupied ? occupied->formID : 0,
                    occupied && occupied->GetBaseObject() ? occupied->GetBaseObject()->GetFormEditorID() : "");
            }
            actor->ForEachEquippedItem([&](const RE::BGSInventoryItem& item) {
                if (auto* armor = item.object ? item.object->As<RE::TESObjectARMO>() : nullptr) {
                    ++equippedArmorCount;
                    REX::INFO("[Proxy] diagnostic: equipped ARMO {:08X} '{}', base slots {:#010x}, addon slots {:#010x}, helmet keyword {}",
                        armor->formID, armor->GetFormEditorID(), armor->bipedModelData.bipedObjectSlots, AddonSlots(*armor), HasHelmetKeyword(*armor));
                }
                return RE::BSContainer::ForEachResult::kContinue;
            });
        }
        if (!equippedArmorCount) REX::INFO("[Proxy] diagnostic: no equipped ARMO records were found");

        auto* helmet = ResolveEquippedHelmet();
        if (!helmet) {
            REX::INFO("[Proxy] diagnostic: no equipped helmet matched slots or keywords");
            return;
        }
        const auto& profile = ResolveProfile(helmet->formID);
        REX::INFO("[Proxy] diagnostic: helmet {:08X} '{}', slots {:#010x}, {} {} profile", helmet->formID, helmet->GetFormEditorID(),
            helmet->bipedModelData.bipedObjectSlots, s_resolvedProfiles.contains(helmet->formID) ? "custom" : "fallback",
            HelmetProfileSet::KindName(profile.kind));
        LogAttachment("stow node", profile.stow);
        const auto* fit = ResolveEquippedModelFit();
        REX::INFO("[Proxy] model alignment: {}; ground='{}'; explicit hip placement={}",
            fit ? fit->id : "none (profile placement)", helmet->worldModels[0].model.c_str(),
            s_resolvedProfiles.contains(helmet->formID));
        for (const auto& entry : helmet->modelArray) {
            if (const auto* addon = entry.armorAddon) {
                REX::INFO("[Proxy] ARMA {:08X} '{}' slots {:#010x}; model[0]='{}', model[1]='{}'", addon->formID, addon->GetFormEditorID(),
                    addon->bipedModelData.bipedObjectSlots, addon->bipedModel[0].model.c_str(), addon->bipedModel[1].model.c_str());
                const auto* actor = GetActor();
                const auto* npc = actor ? actor->GetNPC() : nullptr;
                const auto* selected = npc ? ResolveHelmetWornModel(addon, npc->IsFemale()) : nullptr;
                REX::INFO("[HelmetModel] ARMA {:08X} sex={} selected='{}' source={}", addon->formID,
                    npc && npc->IsFemale() ? "female" : "male", selected ? selected->model.c_str() : "<unavailable>",
                    selected == &addon->bipedModel[0] ? "model[0]" : selected == &addon->bipedModel[1] ? "model[1]" : "unknown");
            }
        }
        constexpr std::array kLocationNames{ "detached", "stow", "stashed" };
        REX::INFO("[Proxy] diagnostic: proxy={} location={} desiredVisible={} cachedTarget='{}'", m_proxy ? "present" : "absent",
            kLocationNames[static_cast<std::size_t>(m_proxyLocation)], m_stowedHelmetDesired, m_proxyTargetName);
        if (!m_proxy) return;

        auto* parent = OSF::RE::GetParent(m_proxy.get());
        if (!parent || !m_proxyActorRoot) {
            REX::WARN("[Proxy] transform diagnostic could not resolve parent/root");
            return;
        }
        const auto rootInverse = m_proxyActorRoot->world.Inverse();
        const auto parentFromRoot = rootInverse * parent->world;
        LogTransform("actor root world", m_proxyActorRoot->world);
        LogTransform("attachment parent local", parent->local);
        LogTransform("attachment parent from root", parentFromRoot);
        LogTransform("proxy local", m_proxy->local);
        LogTransform("proxy world", m_proxy->world);
        LogTransform("proxy from root", rootInverse * m_proxy->world);
        LogTransform("computed proxy from root", parentFromRoot * m_proxy->local);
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
