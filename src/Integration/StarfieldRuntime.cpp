#include "Integration/StarfieldRuntime.h"
#include "Integration/StarfieldRuntimeDetail.h"
#include "Profiling/Profile.h"
#include "Core/ConditionEval.h"
#include "Core/EquippedArmorSelection.h"
#include "Core/GripMotion.h"
#include "Core/HapticPatterns.h"
#include "Core/RedirectMotion.h"
#include "Integration/ControllerHaptics.h"
#include "Integration/HelmetAcoustics.h"
#include "Integration/HelmetGripRuntime.h"
#include "Integration/HelmetVisorHUD.h"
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
#include "RE/S/Script.h"
#include "RE/T/TESGlobal.h"
#include "Util/Clock.h"
#include "Util/FrameProfiler.h"
#include "Util/SceneGraph.h"
#include "Util/SceneGraphRead.h"

#include <bit>
#include <span>
#include "Core/Types.h"

namespace SuitProtocol
{
    namespace
    {
        using namespace RuntimeDetail;
        namespace Read = Util::GraphRead;

        constexpr RE::TESFormID kVanillaHideHelmetActorValueFormID = 0x000B120B;
        constexpr RE::TESFormID kHideSuitSettlementActorValueFormID = 0x000B120C;
        constexpr RE::TESFormID kForceHideHelmetActorValueFormID = 0x000B120D;
        // Evaluate ActorShouldHideSpacesuitHelmetCosmetic (000B1209), which in vanilla
        // delegates to 000B1208 (breathable + non-hazard) and in auto-hide mods may
        // carry extra ship/settlement/companion branches directly.
        constexpr RE::TESFormID kHelmetHideConditionFormID = 0x000B1209;
        constexpr RE::TESFormID kBreathableAtmosphereConditionFormID = 0x0020E1D9;
        // Spacesuit visibility preferences and native condition forms.
        constexpr RE::TESFormID kShowSuitActorValueFormID = 0x000A73F8;
        constexpr RE::TESFormID kForceHideSuitActorValueFormID = 0x000B120E;
        constexpr RE::TESFormID kSuitCosmeticConditionFormID = 0x000E55E4;
        constexpr RE::TESFormID kShowSuitConditionFormID = 0x00194ABF;
        constexpr RE::TESFormID kAirlockInsideActorsKeywordFormID = 0x00046614; // SQ_Airlock InsideActors alias keyword.

        static_assert(offsetof(RE::BGSConditionForm, conditions) == 0x38);
        static_assert(offsetof(RE::TESGlobal, value) == 0x48);
        constexpr float kFirstPersonScaleGuard = 0.0001F;
        constexpr float kFirstPersonBlendInSeconds = 0.15F;
        constexpr char kFirstPersonEquipSound[] = "event:QSTMQ10108LinPutOnHelmetOneshot";
        constexpr char kFirstPersonRemoveSound[] = "Sound/OSF/SuitProtocol/helmet_unequip_foley_1p.wav";
        constexpr char kHellerEquipSound[] = "event:QSTMQ10106HellerPutOnHelmetOneshot";
        constexpr char kUnstowFoleySound[] = "Sound/OSF/SuitProtocol/helmet_unstow_foley.wav";
        constexpr char kUnstowFoleyTuckedSound[] = "Sound/OSF/SuitProtocol/helmet_unstow_foley_tucked.wav";
        constexpr char kStowFoleySound[] = "Sound/OSF/SuitProtocol/helmet_stow_foley.wav";
        constexpr char kStowFoleyTuckedSound[] = "Sound/OSF/SuitProtocol/helmet_stow_foley_tucked.wav";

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

        struct ActorValueOverride
        {
            const RE::ActorValueInfo* info{};
            float value{};
        };

        // Verified 1.16.244 TESConditionItem layout (TESCondition::IsTrue RVA 0xE466F0,
        // TESConditionItem::IsTrue RVA 0xE46D70):
        // +0x08 next, +0x10 comparisonValue/TESGlobal*, +0x18 reference handle (runOn == 2),
        // +0x20 functionID, +0x28 param1, +0x38 flags (bit 0 = OR, bit 1 = useAliases,
        // bit 2 = useGlobal, bit 4 = swapTarget, bits 5..7 = op), +0x39 runOn (0 = Subject, 2 = Reference).
        struct ConditionItemLayout
        {
            void* unk00;
            RE::TESConditionItem* next;
            union
            {
                float value;
                const RE::TESGlobal* global;
            } comparison;
            RE::BSPointerHandle<RE::TESObjectREFR> reference;
            std::uint32_t param3;
            std::uint16_t functionID;
            std::uint16_t pad22;
            std::uint32_t pad24;
            const void* param1;
            const void* param2;
            std::uint8_t flags;
            std::uint8_t runOn;
        };
        static_assert(sizeof(RE::BSPointerHandle<RE::TESObjectREFR>) == 4);
        static_assert(offsetof(ConditionItemLayout, next) == 0x08);
        static_assert(offsetof(ConditionItemLayout, comparison) == 0x10);
        static_assert(offsetof(ConditionItemLayout, reference) == 0x18);
        static_assert(offsetof(ConditionItemLayout, functionID) == 0x20);
        static_assert(offsetof(ConditionItemLayout, param1) == 0x28);
        static_assert(offsetof(ConditionItemLayout, flags) == 0x38);
        static_assert(offsetof(ConditionItemLayout, runOn) == 0x39);

        struct ConditionFunctionIDs
        {
            std::uint16_t getValue{ 14 };
            std::uint16_t getBaseValue{ 277 };
            std::uint16_t getPermanentValue{ 0xFFFFU };
            std::uint16_t isTrueForConditionForm{ 837 };

            [[nodiscard]] bool IsActorValueGetter(std::uint16_t id) const noexcept
            {
                return id == getValue || id == getBaseValue ||
                    (getPermanentValue != 0xFFFFU && id == getPermanentValue);
            }
        };

        const ConditionFunctionIDs& ResolveConditionFunctionIDs() noexcept
        {
            static const ConditionFunctionIDs ids = [] {
                ConditionFunctionIDs resolved{};
                const auto commands = RE::Script::GetScriptCommands();
                const auto findID = [&](std::string_view name, std::uint16_t fallback) -> std::uint16_t {
                    if (const auto* cmd = RE::Script::LocateScriptCommand(name)) {
                        const auto offset = static_cast<std::size_t>(cmd - commands.data());
                        if (offset < commands.size() && offset < 0xFFFFU) {
                            return static_cast<std::uint16_t>(offset);
                        }
                    }
                    return fallback;
                };
                resolved.getValue = findID("GetValue", resolved.getValue);
                resolved.getBaseValue = findID("GetBaseValue", resolved.getBaseValue);
                resolved.getPermanentValue = findID("GetPermanentValue", resolved.getPermanentValue);
                resolved.isTrueForConditionForm = findID("IsTrueForConditionForm", resolved.isTrueForConditionForm);
                return resolved;
            }();
            return ids;
        }

        // Evaluates any vanilla or modded BGSConditionForm using Starfield's own
        // TESCondition::IsTrue (1.16.244 RVA 0xE466F0, AddrLib 71422), or mirrors
        // that exact AND/OR state machine when substituting virtual Subject or
        // Reference(PlayerRef) GetValue(AV) overrides without mutating actor values.
        bool EvaluateConditionFormImpl(const RE::BGSConditionForm* form, RE::TESObjectREFR* actor,
            std::span<const ActorValueOverride> overrides,
            RE::TESObjectREFR* player, std::span<const ActorValueOverride> playerOverrides, int depth)
        {
            if (!form || !actor) return false;
            if ((overrides.empty() && playerOverrides.empty()) || depth > 16) {
                using IsTrue_t = bool (*)(const RE::TESCondition*, RE::ConditionCheckParams*);
                static const REL::Relocation<IsTrue_t> isTrue{ REL::ID(71422) };
                RE::ConditionCheckParams params{};
                params.actionRef.reset(actor);
                params.targetRef.reset(actor);
                params.scopeQuest = form->quest;
                return isTrue(&form->conditions, &params);
            }

            const auto& fnIDs = ResolveConditionFunctionIDs();

            RE::ConditionCheckParams params{};
            params.actionRef.reset(actor);
            params.targetRef.reset(actor);
            params.scopeQuest = form->quest;

            const auto layoutOf = [](const RE::TESConditionItem* item) {
                return reinterpret_cast<const ConditionItemLayout*>(item);
            };

            return EvaluateConditionChain(
                form->conditions.head,
                [](RE::TESConditionItem* item) { return NextCondition(item); },
                [&](const RE::TESConditionItem* item) { return DecodeConditionFlags(layoutOf(item)->flags).isOr; },
                [&](RE::TESConditionItem* item) -> bool {
                    const auto* raw = layoutOf(item);
                    const auto flags = DecodeConditionFlags(raw->flags);

                    const auto readRhs = [&](float& out) -> bool {
                        if (flags.useGlobal) {
                            if (!raw->comparison.global) return false;
                            out = raw->comparison.global->value;
                            return true;
                        }
                        out = raw->comparison.value;
                        return true;
                    };

                    RE::TESObjectREFR* evalActor = actor;
                    std::span<const ActorValueOverride> evalOverrides = overrides;
                    RE::NiPointer<RE::TESObjectREFR> resolvedRef;
                    bool refIsSubject = false;
                    bool refIsPlayer = false;
                    if (raw->runOn == 2U && flags.CanInterceptParams() && raw->reference) {
                        resolvedRef = raw->reference.get();
                        refIsSubject = resolvedRef.get() == actor;
                        refIsPlayer = player && resolvedRef.get() == player;
                    }
                    const auto target = SelectConditionOverrideTarget(raw->runOn, flags, refIsSubject, refIsPlayer);
                    if (target == ConditionOverrideTarget::Player) {
                        evalActor = player;
                        evalOverrides = playerOverrides;
                    }
                    if (target != ConditionOverrideTarget::None) {
                        if (fnIDs.IsActorValueGetter(raw->functionID)) {
                            const auto* av = static_cast<const RE::ActorValueInfo*>(raw->param1);
                            for (const auto& ov : evalOverrides) {
                                if (ov.info && ov.info == av) {
                                    float rhs{};
                                    if (readRhs(rhs)) return CompareConditionValue(flags.op, ov.value, rhs);
                                    break;
                                }
                            }
                        } else if (raw->functionID == fnIDs.isTrueForConditionForm && raw->param1) {
                            const auto* subForm = static_cast<const RE::BGSConditionForm*>(raw->param1);
                            if (subForm->GetFormType() == RE::FormType::kCNDF) {
                                float rhs{};
                                if (readRhs(rhs)) {
                                    const bool sub = EvaluateConditionFormImpl(
                                        subForm, evalActor, evalOverrides, player, playerOverrides, depth + 1);
                                    return CompareConditionValue(flags.op, sub ? 1.0F : 0.0F, rhs);
                                }
                            }
                        }
                    }
                    return item->IsTrue(params);
                });
        }

        bool EvaluateConditionForm(const RE::BGSConditionForm* form, RE::TESObjectREFR* actor,
            std::span<const ActorValueOverride> overrides = {},
            RE::TESObjectREFR* player = nullptr, std::span<const ActorValueOverride> playerOverrides = {})
        {
            return EvaluateConditionFormImpl(form, actor, overrides, player, playerOverrides, 0);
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
            bool suitReady{};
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

        bool HasEquippedKeyword(RE::Actor& actor, RE::BGSKeyword* keyword)
        {
            if (!keyword) return false;
            bool found = false;
            actor.ForEachEquippedItem([&](const RE::BGSInventoryItem& item) {
                const auto* armor = item.object ? item.object->As<RE::TESObjectARMO>() : nullptr;
                if (armor && armor->HasKeyword(keyword)) {
                    found = true;
                    return RE::BSContainer::ForEachResult::kStop;
                }
                return RE::BSContainer::ForEachResult::kContinue;
            });
            return found;
        }

        ActorPlace ReadActorPlace(RE::Actor* actor, const ActorPlace* previous = nullptr)
        {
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

        std::optional<float> ReadActorValueGuarded(RE::Actor& actor, RE::ActorValueInfo& value, std::uint32_t* faultCounter = nullptr)
        {
            auto* owner = static_cast<RE::ActorValueOwner*>(&actor);
            float cached{};
            switch (ReadCachedActorValue(actor, value, cached)) {
            case CacheRead::Hit: return cached;
            case CacheRead::Fault:
                if (faultCounter && (*faultCounter)++ == 0) {
                    REX::WARN("[Runtime] hide-helmet value cache was being rebuilt; kept the last presentation state");
                }
                return std::nullopt;
            case CacheRead::Miss: break;
            }
            return owner->GetActorValue(value);
        }

        struct CompanionSuitForms
        {
            const RE::ActorValueInfo* hideHelmetAV{};
            const RE::ActorValueInfo* showSuitAV{};
            const RE::ActorValueInfo* hideSuitSettlementAV{};
            const RE::BGSConditionForm* showSuitCondition{};
            const RE::BGSConditionForm* suitCosmeticCondition{};
        };

        struct LiveActorValueSample
        {
            float hideHelmet{};
            float showSuit{};
            float hideSuitSettlement{};
        };

        // Only emit overrides that differ from the actor's live AV so unmutated
        // evaluations take Starfield's fast native TESCondition::IsTrue path directly.
        template <std::size_t N>
        std::size_t AppendOverrideIfDifferent(std::array<ActorValueOverride, N>& out, std::size_t count,
            const RE::ActorValueInfo* info, float liveValue, float targetValue) noexcept
        {
            if (info && liveValue != targetValue && count < N) {
                out[count++] = { info, targetValue };
            }
            return count;
        }

        CompanionSuitDecision EvaluateCompanionSuitDecision(RE::Actor& actor,
            const CompanionSuitPolicyInput& input, const CompanionSuitForms& forms,
            const LiveActorValueSample& live,
            RE::TESObjectREFR* playerActor, std::optional<float> playerLiveHideHelmet)
        {
            const auto eval = PlanCompanionSuitEvaluation(input);
            std::array<ActorValueOverride, 1> playerOv{};
            std::size_t playerOvCount = 0;
            if (playerActor && playerLiveHideHelmet && input.player.valid) {
                playerOvCount = AppendOverrideIfDifferent(playerOv, 0,
                    forms.hideHelmetAV, *playerLiveHideHelmet,
                    input.player.hideHelmetInBreathable ? 1.0F : 0.0F);
            }
            const std::span playerOverrides{ playerOv.data(), playerOvCount };

            std::array<ActorValueOverride, 2> nativeOverrides{};
            std::size_t nativeCount = 0;
            nativeCount = AppendOverrideIfDifferent(nativeOverrides, nativeCount,
                forms.showSuitAV, live.showSuit, input.companionBaselineShowSuit ? 1.0F : 0.0F);
            nativeCount = AppendOverrideIfDifferent(nativeOverrides, nativeCount,
                forms.hideHelmetAV, live.hideHelmet, input.companionBaselineHideHelmet ? 1.0F : 0.0F);
            const bool suitShownNatively = EvaluateConditionForm(
                forms.showSuitCondition, &actor, std::span{ nativeOverrides.data(), nativeCount },
                playerActor, playerOverrides);
            bool suitShownWithPolicy = suitShownNatively;
            bool cosmeticAllowedOnCompanion = false;
            if (eval.allowCosmeticPromotion) {
                if (eval.effectiveShowSuit != input.companionBaselineShowSuit ||
                    eval.effectiveHideSettlement != input.companionHideSettlement ||
                    eval.effectiveHideHelmet != input.companionBaselineHideHelmet) {
                    std::array<ActorValueOverride, 3> policyOverrides{};
                    std::size_t policyCount = 0;
                    policyCount = AppendOverrideIfDifferent(policyOverrides, policyCount,
                        forms.showSuitAV, live.showSuit, eval.effectiveShowSuit ? 1.0F : 0.0F);
                    policyCount = AppendOverrideIfDifferent(policyOverrides, policyCount,
                        forms.hideSuitSettlementAV, live.hideSuitSettlement, eval.effectiveHideSettlement ? 1.0F : 0.0F);
                    policyCount = AppendOverrideIfDifferent(policyOverrides, policyCount,
                        forms.hideHelmetAV, live.hideHelmet, eval.effectiveHideHelmet ? 1.0F : 0.0F);
                    suitShownWithPolicy = EvaluateConditionForm(
                        forms.showSuitCondition, &actor, std::span{ policyOverrides.data(), policyCount },
                        playerActor, playerOverrides);
                }
                if (suitShownWithPolicy && !(input.companionCanHideHelmet && suitShownNatively)) {
                    std::array<ActorValueOverride, 3> cosmeticOverrides{};
                    std::size_t cosmeticCount = 0;
                    cosmeticCount = AppendOverrideIfDifferent(cosmeticOverrides, cosmeticCount,
                        forms.showSuitAV, live.showSuit, 1.0F);
                    cosmeticCount = AppendOverrideIfDifferent(cosmeticOverrides, cosmeticCount,
                        forms.hideSuitSettlementAV, live.hideSuitSettlement, eval.effectiveHideSettlement ? 1.0F : 0.0F);
                    cosmeticCount = AppendOverrideIfDifferent(cosmeticOverrides, cosmeticCount,
                        forms.hideHelmetAV, live.hideHelmet, eval.effectiveHideHelmet ? 1.0F : 0.0F);
                    cosmeticAllowedOnCompanion = EvaluateConditionForm(
                        forms.suitCosmeticCondition, &actor, std::span{ cosmeticOverrides.data(), cosmeticCount },
                        playerActor, playerOverrides);
                }
            }
            return DecideCompanionSuit(input, eval, suitShownWithPolicy, suitShownNatively, cosmeticAllowedOnCompanion);
        }

        bool EnsureVanillaForms(bool companion)
        {
            if (!g_formsValidated.baseReady) {
                const auto* hideHelmetAV = LookupForm<RE::ActorValueInfo>(kVanillaHideHelmetActorValueFormID);
                const auto* forceHideHelmetAV = LookupForm<RE::ActorValueInfo>(kForceHideHelmetActorValueFormID);
                const auto* helmetHideCondition = LookupForm<RE::BGSConditionForm>(kHelmetHideConditionFormID);
                if (!hideHelmetAV || !forceHideHelmetAV || !helmetHideCondition) {
                    REX::ERROR("[Runtime] vanilla helmet presentation forms missing");
                    return false;
                }

                const auto* spacesuitHelmetKeyword = LookupForm<RE::BGSKeyword>(kArmorTypeSpacesuitHelmetFormID);
                const auto* helmetKeyword = LookupEditorID<RE::BGSKeyword>("ArmorTypeHelmet");
                if (!spacesuitHelmetKeyword && !helmetKeyword) {
                    REX::WARN("[Runtime] helmet keywords were not found; equipped-helmet detection will use biped slots only");
                } else {
                    REX::DEBUG("[Runtime] helmet keywords resolved: spacesuit={}, generic={}",
                        spacesuitHelmetKeyword != nullptr, helmetKeyword != nullptr);
                }

                const auto* notSealedEnvironmentKeyword = LookupEditorID<RE::BGSKeyword>("ENV_Loc_NotSealedEnvironment");
                const auto* breathableAtmosphereCondition = LookupBreathableAtmosphereCondition();
                if (!notSealedEnvironmentKeyword || !breathableAtmosphereCondition) {
                    REX::WARN("[Environment] vanilla forms incomplete: not-sealed keyword={} atmosphere condition={}",
                        notSealedEnvironmentKeyword != nullptr, breathableAtmosphereCondition != nullptr);
                } else {
                    REX::DEBUG("[Environment] vanilla not-sealed keyword {:08X} and atmosphere condition {:08X} resolved",
                        notSealedEnvironmentKeyword->formID, breathableAtmosphereCondition->formID);
                }
                REX::DEBUG("[Runtime] render-only helmet actor value resolved to {:08X}", hideHelmetAV->formID);
                g_formsValidated.baseReady = true;
            }
            if (!g_formsValidated.suitReady) {
                const auto avs = StarfieldRuntime::ResolvePresentationActorValues();
                const auto* showSuitCondition = LookupForm<RE::BGSConditionForm>(kShowSuitConditionFormID);
                const auto* suitCosmeticCondition = LookupForm<RE::BGSConditionForm>(kSuitCosmeticConditionFormID);
                if (!avs.showSuit || !avs.hideSuitSettlement || !avs.forceHideSuit || !showSuitCondition || !suitCosmeticCondition) {
                    REX::ERROR("[Runtime] {}", companion
                        ? "NPC suit visibility forms missing; companion disabled"
                        : "vanilla spacesuit visibility forms missing; presentation disabled");
                    return false;
                }
                g_formsValidated.suitReady = true;
            }
            return true;
        }

    }

    bool EngineMutationBlocked() noexcept
    {
        auto* main = RE::Main::GetSingleton();
        return !main || main->quitGame || main->resetGame;
    }

    namespace
    {
        enum MenuBit : std::uint32_t
        {
            kMenuLoading = 1U << 0,
            kMenuMain = 1U << 1,
            kMenuFader = 1U << 2,
            kMenuConsole = 1U << 3,
            kMenuPhotoMode = 1U << 4,
            kMenuDialogue = 1U << 5,
            kMenuOSFSettings = 1U << 6,
            kMenuInventory = 1U << 7,
            kMenuContainer = 1U << 8,
            kMenuChargen = 1U << 9,
            kMenuWorkshop = 1U << 10,
            kMenuSpaceshipEditor = 1U << 11,
            kMenuLoadingMask = kMenuLoading | kMenuMain,
            kMenuBlockingMask = kMenuConsole | kMenuOSFSettings | kMenuInventory |
                kMenuContainer | kMenuChargen | kMenuWorkshop | kMenuSpaceshipEditor
        };

        struct MenuEntry
        {
            const char* name;
            std::uint32_t bit;
        };

        constexpr std::array<MenuEntry, 12> kTrackedMenus{{
            { "LoadingMenu", kMenuLoading },
            { "MainMenu", kMenuMain },
            { "FaderMenu", kMenuFader },
            { "Console", kMenuConsole },
            { "PhotoModeMenu", kMenuPhotoMode },
            { "DialogueMenu", kMenuDialogue },
            { "OSFSettingsMenu", kMenuOSFSettings },
            { "InventoryMenu", kMenuInventory },
            { "ContainerMenu", kMenuContainer },
            { "ChargenMenu", kMenuChargen },
            { "WorkshopMenu", kMenuWorkshop },
            { "SpaceshipEditorMenu", kMenuSpaceshipEditor }
        }};

        class MenuStateTracker final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
        {
        public:
            static MenuStateTracker& Get() noexcept
            {
                static MenuStateTracker instance;
                return instance;
            }

            void InitNames() noexcept
            {
                if (m_namesReady) return;
                for (std::size_t i = 0; i < kTrackedMenus.size(); ++i) {
                    m_names[i] = kTrackedMenus[i].name;
                }
                m_hudMenuName = "HUDMenu";
                m_monocleMenuName = "MonocleMenu";
                m_namesReady = true;
            }

            void SeedFromUI(const RE::UI* ui) noexcept
            {
                if (!ui) return;
                InitNames();
                std::uint32_t bits = 0;
                for (std::size_t i = 0; i < kTrackedMenus.size(); ++i) {
                    if (ui->IsMenuOpen(m_names[i])) bits |= kTrackedMenus[i].bit;
                }
                m_mask.store(bits, std::memory_order_release);
                HelmetVisorHUD::SeedMenuOpenState(ui->IsMenuOpen(m_hudMenuName), ui->IsMenuOpen(m_monocleMenuName));
            }

            void Install() noexcept
            {
                if (m_installed.load(std::memory_order_acquire)) return;
                auto* ui = RE::UI::GetSingleton();
                if (!ui) return;
                InitNames();
                ui->RegisterSink<RE::MenuOpenCloseEvent>(this);
                SeedFromUI(ui);
                m_installed.store(true, std::memory_order_release);
            }

            void Resync() noexcept
            {
                if (!m_installed.load(std::memory_order_acquire)) return;
                SeedFromUI(RE::UI::GetSingleton());
            }

            [[nodiscard]] bool Installed() const noexcept
            {
                return m_installed.load(std::memory_order_acquire);
            }

            [[nodiscard]] std::uint32_t Mask() const noexcept
            {
                return m_mask.load(std::memory_order_acquire);
            }

            RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent& event,
                RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
            {
                for (std::size_t i = 0; i < kTrackedMenus.size(); ++i) {
                    if (event.menuName == m_names[i]) {
                        if (event.opening) m_mask.fetch_or(kTrackedMenus[i].bit, std::memory_order_acq_rel);
                        else m_mask.fetch_and(~kTrackedMenus[i].bit, std::memory_order_acq_rel);
                        break;
                    }
                }
                if (event.menuName == m_hudMenuName) {
                    HelmetVisorHUD::NotifyMenuOpenClose(true, event.opening);
                } else if (event.menuName == m_monocleMenuName) {
                    HelmetVisorHUD::NotifyMenuOpenClose(false, event.opening);
                }
                return RE::BSEventNotifyControl::kContinue;
            }

        private:
            std::array<RE::BSFixedString, kTrackedMenus.size()> m_names{};
            RE::BSFixedString m_hudMenuName{};
            RE::BSFixedString m_monocleMenuName{};
            bool m_namesReady{};
            std::atomic<std::uint32_t> m_mask{};
            std::atomic_bool m_installed{};
        };
    }

    void InstallMenuStateSink() noexcept
    {
        MenuStateTracker::Get().Install();
    }

    void ResyncMenuStateMask() noexcept
    {
        MenuStateTracker::Get().Resync();
    }

    FrameUIState SampleFrameUI() noexcept
    {
        auto* main = RE::Main::GetSingleton();
        if (!main || main->quitGame || main->resetGame) {
            return { .loading = true };
        }
        auto* ui = RE::UI::GetSingleton();
        const auto* camera = RE::PlayerCamera::GetSingleton();
        const bool photoCamera = camera && camera->QCameraEquals(RE::CameraState::kPhotoMode);
        auto& tracker = MenuStateTracker::Get();
        if (!tracker.Installed() && ui) {
            tracker.Install();
        }
        const std::uint32_t open = tracker.Installed() ? tracker.Mask() : 0U;
        return ClassifyFrameUI({
            .loading = (open & kMenuLoadingMask) != 0U,
            .fading = (open & kMenuFader) != 0U,
            .blockingMenu = (open & kMenuBlockingMask) != 0U,
            .photoModeMenu = (open & kMenuPhotoMode) != 0U,
            .photoCamera = photoCamera,
            .dialogueMenu = (open & kMenuDialogue) != 0U,
            .hasUIPauseCount = ui != nullptr,
            .uiPauseRequestCount = ui ? ui->pauseRequestCount : 0U,
            .mainGameMenuPaused = main->isGameMenuPaused
        });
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
        if (*m_vanillaSealed && m_headlampPolicy.SuppressedByProtocol()) {
            OnUnsealAbortedStayedSealed();
        }
        m_headlampPolicy.Reset();
        m_hairVisibility.Release(false);
        StopActorAudioChannel(false);
        SetStowedHelmetVisible(false);
        DestroyProxy();
        if (m_proxy || m_apparelRefreshPending || m_presentation.Snapshot()) return false;
        Grip::Clear(ActorFormID());
        return true;
    }

    void StarfieldRuntime::DiscardRetiredWorld(DetachedActorVisuals* outVisuals)
    {
        if (outVisuals && m_proxyActorRoot && (m_proxy || m_tether)) {
            outVisuals->actorFormID = ActorFormID();
            outVisuals->expectedRootAddr = reinterpret_cast<std::uintptr_t>(m_proxyActorRoot.get());
            outVisuals->proxy = std::move(m_proxy);
            outVisuals->tether = std::move(m_tether);
        }
        // No traversal, detach or AV restoration in a replaced world.
        if (!m_actor) HelmetVisorHUD::ResetCachedState();
        Grip::Clear(ActorFormID());
        m_frameRoot.reset();
        ResetFirstPersonForLoad(true);
        ResetHelmetSceneAppearance();
        m_exposureTracker.Reset();
        m_headlampPolicy.Reset();
        m_hairVisibility.Release(true);
        m_apparelRefreshPending = false;
        m_adoptPlayerForceHide = false;
        m_liveHideHelmet.reset();
        m_lastPlayerSuit = {};
        m_companionDecision = { .allowed = true, .holdShowSuit = true, .nativelyShown = false };
        m_companionSuitAllowed = true;
        DiscardProxy();
        ForgetProxyFailures();
        InvalidateEquippedHelmet();
        m_equippedHelmetInstance.reset();
    }

    void StarfieldRuntime::CleanupDetachedVisuals(std::vector<DetachedActorVisuals>& visuals, bool retiredWorld)
    {
        if (visuals.empty()) return;
        if (!retiredWorld && !EngineMutationBlocked()) {
            for (auto& entry : visuals) {
                if (!entry.actorFormID || !entry.expectedRootAddr || entry.Empty()) continue;
                auto* actor = LookupForm<RE::Actor>(entry.actorFormID);
                if (!actor || !actor->parentCell || !actor->parentCell->IsAttached()) continue;
                RE::NiPointer<RE::NiAVObject> liveRoot;
                {
                    const auto loaded = actor->loadedData.LockRead();
                    if (*loaded) liveRoot = (*loaded)->data3D;
                }
                if (!liveRoot || reinterpret_cast<std::uintptr_t>(liveRoot.get()) != entry.expectedRootAddr) continue;
                const auto detachIfLive = [&](const RE::NiPointer<RE::NiAVObject>& object) {
                    if (object && object->parent && Util::IsInSubtree(object.get(), liveRoot.get())) {
                        (void)Util::DetachChild(object->parent, object.get());
                    }
                };
                detachIfLive(entry.tether);
                detachIfLive(entry.proxy);
            }
        }
        visuals.clear();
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

    void StarfieldRuntime::StopTransitionAudio()
    {
        if (m_activeFirstPersonScene) StopFirstPersonAudio();
        else StopActorAudioChannel(false);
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

    void StarfieldRuntime::ResetFirstPersonForLoad(bool retiredWorld)
    {
        StopFirstPersonAudio();
        EndFirstPersonFade(retiredWorld);
        m_activeFirstPersonScene = false;
        m_pendingFirstPersonFadeOut = false;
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
        m_pendingRedirectCommit = {};
        m_pendingFirstPersonFadeOut = false;
        m_firstPersonRedirectAudio = false;
        m_thirdPersonRedirectAudio = false;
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
        m_pendingRedirectCommit = {};
        m_pendingFirstPersonFadeOut = false;
        m_firstPersonRedirectAudio = false;
        m_thirdPersonRedirectAudio = false;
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
                    if (eventNode == m_pendingRedirectCommit.targetNode) {
                        ApplyPendingRedirectCommit(event.sceneHandle, eventNode);
                    } else {
                        m_pendingRedirectCommit = {};
                    }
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
            ResetHelmetSceneAppearance();
        } else if (event.eventType == OSF::API::SceneEventType::kNodeTransition) {
            if (event.node && event.node[0]) {
                const bool wasFirstPerson = m_activeFirstPersonScene;
                m_activeNodeId = event.node;
                m_activeFirstPersonScene = !m_actor && FirstPerson::IsFirstPersonNode(m_activeNodeId);
                if (wasFirstPerson && !m_activeFirstPersonScene) {
                    EndFirstPersonFade(false);
                    m_pendingFirstPersonFadeOut = false;
                }
            }
            ApplyPendingRedirectCommit(event.sceneHandle, m_activeNodeId);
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
                    m_pendingFirstPersonFadeOut = false;
                }
            }
            const std::string_view cue{ event.cue };
            if (cue == "suitprotocol.helmet.apply_appearance") {
                ApplySceneHelmetAppearance(actor, event.sceneHandle);
            } else if (cue == "suitprotocol.helmet.show_head") {
                if (!VisualSealed() && !m_actor) {
                    ControllerHaptics::TriggerPlayerCue(HapticCue::CollarLock);
                }
                if (m_activeFirstPersonScene) EndFirstPersonFade(false);
            } else if (cue == "suitprotocol.helmet.hide_head") {
                if (VisualSealed()) {
                    const bool recentlyExposed = m_exposureTracker.ConsumeUnsealPressureState(Util::NowSeconds());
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
                HandleTetherUnclipCue();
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
        Grip::Select(actor, helmet, !equip, fit, ResolveBeltTetherReachDelta());

        if (!m_actor && !request.fromHelmetHold && EquippedHelmetCarriable() && CanStartFirstPerson(actor)) {
            m_activeEquipStyle = HelmetEquip::Lin;
            return StartActorScene(equip ? HelmetScenes::Equip1P : HelmetScenes::Remove1P,
                kFirstPersonBlendInSeconds, true);
        }
        if (equip) {
            const auto actorID = ActorFormID();
            const auto now = Util::NowSeconds();
            const auto choice = m_variation.ChooseEquip(actorID, now);
            m_activeEquipStyle = choice;
            const auto* scene = HelmetScenes::Equip(choice, request.fromHelmetHold, UseBeltClipRoutes());
            const auto handle = StartActorScene(scene, 0.25F, false);
            if (handle) {
                try {
                    m_variation.CommitEquip(actorID, choice, now);
                } catch (const std::bad_alloc&) {
                    // Variation history is optional. Preserve the live handle.
                    REX::WARN("[Runtime] could not record equip variation for actor {:08X}", actorID);
                }
            }
            return handle;
        }
        return StartActorScene(HelmetScenes::Remove(request.kind == RequestKind::Manual, UseBeltClipRoutes()),
            0.25F, false);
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
        return StartActorScene(HelmetScenes::HoldRoute(UseBeltClipRoutes()), 0.25F, false);
    }

    bool StarfieldRuntime::AdvanceHelmetHold(std::int32_t handle)
    {
        auto* actor = GetActor();
        if (!handle || !actor || !m_osf || !m_sceneOwnership.Owns(handle) ||
            m_osf->GetSceneForActor(actor) != handle) {
            return false;
        }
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
                m_pendingRedirectCommit = {};
                REX::INFO("[Runtime] helmet carry stowing scene {:#010x} -> '{}' (blend=0.14s)", handle, stowNode);
                return true;
            }
        }
        if (m_osf->Navigate(handle, "stow")) {
            REX::INFO("[Runtime] helmet carry stowing scene {:#010x}", handle);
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
        } else if (owned) {
            StopActorAudioChannel(false);
        }
        FrameProfiler::Scope scope{ PerfZone::SceneStop };
        m_frameRoot.reset();
        m_osf->StopScene(handle);
        m_frameRoot.reset();
        if (owned || m_sceneOwnership.Owns(handle)) ResetHelmetSceneAppearance();
    }

    void StarfieldRuntime::ApplyPendingRedirectCommit(std::int32_t handle, std::string_view activeNode)
    {
        if (!m_pendingRedirectCommit.active) return;
        const auto commit = std::exchange(m_pendingRedirectCommit, {});
        if (commit.handle != handle) return;
        if (!activeNode.empty() && !commit.targetNode.empty() && activeNode != commit.targetNode) return;
        auto* actor = GetActor();
        auto* helmet = ResolveStandaloneHelmet();
        if (actor && helmet) {
            Grip::Select(actor, helmet, commit.removeGrip, ResolveEquippedModelFit(), ResolveBeltTetherReachDelta());
        }
        if (commit.applySpeed) {
            if (const auto* engine = EngineAPI(); engine && engine->SetSceneSpeed) {
                (void)engine->SetSceneSpeed(handle, commit.scaledSpeed);
            }
        }
    }

    bool StarfieldRuntime::RedirectTransition(std::int32_t handle, const RedirectPlan& plan)
    {
        SP_PROFILE_SCOPE("Scene.Redirect");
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
        const double now = Util::NowSeconds();
        const bool handPropAlive = !firstPerson && plan.kind == RedirectKind::QuickPickupFromHip &&
            FindSceneProp(ResolveActorRoot()) != nullptr;

        const auto motion = PlanRedirectMotion({
            .kind = plan.kind,
            .activeNode = m_activeNodeId,
            .currentFrame = currentFrame,
            .progress = progress,
            .firstPerson = firstPerson,
            .beltClip = UseBeltClipRoutes(),
            .manualRequest = plan.request.kind == RequestKind::Manual,
            .urgent = plan.urgent,
            .handPropAlive = handPropAlive,
            .chosenStyle = m_variation.ChooseEquip(ActorFormID(), now)
        });
        if (!motion.targetNode) return false;

        OSF::API::OSFTransitionOptions opts{};
        opts.blendIn = motion.blendInSec;
        opts.startTime = motion.targetFrame / 30.0F;
        if (!engine->ReplaceNode(handle, motion.targetNode, nullptr, 0, &opts)) {
            REX::WARN("[Runtime] redirect aborted: ReplaceNode({:#010x} -> '{}' @{:.1f}f) failed (opts.size={})",
                handle, motion.targetNode, motion.targetFrame, opts.size);
            return false;
        }

        m_pendingRedirectNode = motion.targetNode;
        EndTetherStrapTracking();
        // Defer Grip::Select and SetSceneSpeed until kNodeTransition commits the replacement
        // so the outgoing clip never twitches during OSF's ~2-frame async preparation window.
        m_pendingRedirectCommit = {
            .handle = handle,
            .targetNode = motion.targetNode,
            .removeGrip = !IsSealed(plan.request.target),
            .applySpeed = true,
            .scaledSpeed = motion.speed,
            .active = true
        };
        if (motion.commitVariationChoice) {
            m_activeEquipStyle = motion.committedStyle;
            try {
                m_variation.CommitEquip(ActorFormID(), motion.committedStyle, now);
            } catch (const std::bad_alloc&) {
                REX::WARN("[Runtime] could not record equip variation for actor {:08X}", ActorFormID());
            }
        }
        const char* manualAudio = nullptr;
        switch (motion.audioCue) {
        case RedirectAudioCue::FirstPersonEquip: manualAudio = kFirstPersonEquipSound; break;
        case RedirectAudioCue::FirstPersonRemove: manualAudio = kFirstPersonRemoveSound; break;
        case RedirectAudioCue::HellerEquip: manualAudio = kHellerEquipSound; break;
        case RedirectAudioCue::None: break;
        }
        if (firstPerson) {
            StopFirstPersonAudio();
            m_firstPersonRedirectAudio = motion.armFirstPersonStowAudio;
            if (motion.recoverFirstPersonFade && m_firstPersonFadeMode == FirstPersonFadeMode::FadeOut) {
                BeginFirstPersonFade(true);
            }
            if (manualAudio) PlayFirstPersonAudio(manualAudio);
        } else {
            StopActorAudioChannel(true, actor);
            m_thirdPersonRedirectAudio = motion.armThirdPersonHoldAudioCut;
            if (manualAudio) PlayActorAudio(actor, manualAudio);
        }
        REX::INFO("[Runtime] redirected scene {:#010x} ({} @{:.1f}f -> '{}' @{:.1f}f blend={:.2f}s speed={:.2f}x gap~{:.0f}mm{})",
            handle, m_activeNodeId, currentFrame, motion.targetNode, motion.targetFrame,
            motion.blendInSec, motion.speed, motion.estimatedGapMm, firstPerson ? " 1P" : "");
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
                REX::DEBUG("[Runtime] 1P->3P perspective handoff skipped: unsupported camera state");
                return false;
            }
            const auto root3P = ResolveActorRoot();
            auto* carrier3P = root3P ? root3P->GetObjectByName(CarrierNodeName()) : nullptr;
            if (!carrier3P || !carrier3P->GetAsNiNode()) {
                REX::DEBUG("[Runtime] 1P->3P perspective handoff skipped: 3P carrier '{}' unavailable", CarrierNodeName());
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
        m_pendingRedirectCommit = {
            .handle = handle,
            .targetNode = plan->targetNode,
            .removeGrip = !IsSealed(activeRequest.target),
            .applySpeed = false,
            .scaledSpeed = 1.0F,
            .active = true
        };

        if (toFirstPerson) {
            StopActorAudioChannel(false);
            m_firstPersonRedirectAudio =
                std::string_view{ plan->targetNode } == HelmetScenes::Remove1P && plan->startTimeSec > 0.0F;
            m_pendingFirstPersonFadeOut = plan->missedFirstPersonFadeOut;
            m_pendingFirstPersonFadeDuration = plan->remainingToCommitSec;
        } else {
            // Release any private 1P renderer fade Model before OSF reparents the prop to 3P.
            EndFirstPersonFade(false);
            StopFirstPersonAudio();
            StopActorAudioChannel(true, actor);
            m_firstPersonRedirectAudio = false;
            m_thirdPersonRedirectAudio = false;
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
        if (ui.blockingMenu) return InterruptReason::Menu;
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
                m_pendingRedirectCommit = {};
            }
            const bool effectiveFirstPerson = !m_pendingRedirectNode.empty()
                ? FirstPerson::IsFirstPersonNode(m_pendingRedirectNode)
                : m_activeFirstPersonScene;
            if (effectiveFirstPerson && !IsPlayerInFirstPersonView(actor)) {
                return InterruptReason::CameraChanged;
            }
        }
        // Non-blocking pausing menus and Photo Mode freeze active third-person
        // motion and holds; hard blockers and first-person camera switches still
        // take precedence above.
        if (ui.pauseFrozen) return InterruptReason::PhotoMode;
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
        return ReadActorPlace(GetActor(), previous);
    }

    bool StarfieldRuntime::HasAirlockInteriorKeyword() const
    {
        auto* actor = GetActor();
        auto* airlockInteriorKeyword = LookupForm<RE::BGSKeyword>(kAirlockInsideActorsKeywordFormID);
        return actor && airlockInteriorKeyword && actor->HasKeyword(airlockInteriorKeyword);
    }

    bool StarfieldRuntime::InSafeAirlockInterior() const
    {
        return CanHideHelmet() && HasAirlockInteriorKeyword();
    }

    namespace
    {
        bool IsExteriorReferenceExposed(RE::TESObjectREFR* reference, RE::TESObjectCELL* cell)
        {
            auto* breathableCondition = LookupBreathableAtmosphereCondition();
            if (!reference || !cell || !cell->IsExterior() || !breathableCondition) return false;
            auto* notSealedEnvironmentKeyword = LookupEditorID<RE::BGSKeyword>("ENV_Loc_NotSealedEnvironment");
            if (HasKeywordInLocationHierarchy(ResolveCurrentLocation(reference), notSealedEnvironmentKeyword)) return true;
            return !EvaluateConditionForm(breathableCondition, reference);
        }
    }

    bool StarfieldRuntime::IsAirlockExteriorExposed(std::uint32_t doorID) const
    {
        auto* door = LookupForm<RE::TESObjectREFR>(doorID);
        return IsExteriorReferenceExposed(door, door ? door->parentCell : nullptr);
    }

    bool StarfieldRuntime::IsLoadDoorDestinationExposed(const RE::TESObjectREFR& door) const
    {
        const auto* extra = door.extraDataList ? door.extraDataList->GetByType<RE::ExtraTeleport>() : nullptr;
        if (!extra || !extra->teleportData) return false;
        const auto destination = extra->teleportData->linkedDoor.get();
        if (!destination || destination->IsDeleted()) return false;
        auto* cell = destination->parentCell;
        if (!cell && destination->extraDataList) {
            if (const auto* persistent = destination->extraDataList->GetByType<RE::ExtraPersistentCell>()) {
                cell = persistent->persistentCell;
            }
        }
        return IsExteriorReferenceExposed(destination.get(), cell);
    }

    bool StarfieldRuntime::HasHelmetKeyword(const RE::TESObjectARMO& armor) const
    {
        auto* spacesuitHelmetKeyword = LookupForm<RE::BGSKeyword>(kArmorTypeSpacesuitHelmetFormID);
        auto* helmetKeyword = LookupEditorID<RE::BGSKeyword>("ArmorTypeHelmet");
        return (spacesuitHelmetKeyword && armor.HasKeyword(spacesuitHelmetKeyword)) ||
            (helmetKeyword && armor.HasKeyword(helmetKeyword));
    }

    bool StarfieldRuntime::HasSpacesuitBodyKeyword(const RE::TESObjectARMO& armor) const
    {
        auto* spacesuitBodyKeyword = LookupForm<RE::BGSKeyword>(kArmorTypeSpacesuitBodyFormID);
        return spacesuitBodyKeyword && armor.HasKeyword(spacesuitBodyKeyword);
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
        const auto hasWornModel = [](const RE::TESObjectARMO& armor) {
            for (const auto& entry : armor.modelArray) {
                const auto* addon = entry.armorAddon;
                if (!addon) continue;
                const char* male = addon->bipedModel[0].model.c_str();
                const char* female = addon->bipedModel[1].model.c_str();
                if ((male && *male) || (female && *female)) return true;
            }
            return false;
        };
        RE::TESObjectARMO* helmet{};
        int bestRank = -1;
        m_equippedSpacesuitBody = false;
        m_equippedIntegratedSuit = false;
        m_equippedHelmetInstance.reset();
        actor->ForEachEquippedItem([&](const RE::BGSInventoryItem& item) {
            auto* armor = item.object ? item.object->As<RE::TESObjectARMO>() : nullptr;
            if (!armor) return RE::BSContainer::ForEachResult::kContinue;
            const bool hasBody = spacesuitBodyKeyword && armor->HasKeyword(spacesuitBodyKeyword);
            if (hasBody) m_equippedSpacesuitBody = true;
            if (bestRank >= kMaxHelmetCandidateRank) {
                return m_equippedSpacesuitBody
                    ? RE::BSContainer::ForEachResult::kStop
                    : RE::BSContainer::ForEachResult::kContinue;
            }
            if (!HasHelmetSlotOrKeyword(*armor, spacesuitHelmetKeyword, helmetKeyword)) {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            // A real integrated suit (Starborn, Apollo, powered rigs) occupies
            // the helmet slot so no standalone helmet can be worn with it.
            // Scan all equipped items so a dual-keyword overlay/shield item
            // (e.g. N12 Energy Shields) cannot shadow a real standalone helmet.
            const char* armorGround = armor->worldModels[0].model.c_str();
            const bool hasGround = armorGround && *armorGround;
            const int rank = HelmetCandidateRank({
                .hasHelmet = true,
                .hasBody = hasBody,
                .hasGroundModel = hasGround,
                .isSuitContainer = hasGround && IsSuitContainerModel(armorGround),
                .hasWornModel = !hasBody && hasWornModel(*armor)
            });
            if (rank > bestRank) {
                bestRank = rank;
                helmet = armor;
                m_equippedHelmetInstance = item.instanceData;
            }
            return (bestRank >= kMaxHelmetCandidateRank && m_equippedSpacesuitBody)
                ? RE::BSContainer::ForEachResult::kStop
                : RE::BSContainer::ForEachResult::kContinue;
        });
        m_equippedIntegratedSuit = IsIntegratedHelmetRank(bestRank);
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

    bool StarfieldRuntime::HasEquippedSpacesuitBody() const
    {
        if (!m_equippedHelmetForm) (void)ResolveEquippedHelmet();
        return m_equippedSpacesuitBody;
    }

    PresentationActorValues StarfieldRuntime::ResolvePresentationActorValues() noexcept
    {
        return {
            .hideHelmet = LookupForm<RE::ActorValueInfo>(kVanillaHideHelmetActorValueFormID),
            .forceHideHelmet = LookupForm<RE::ActorValueInfo>(kForceHideHelmetActorValueFormID),
            .showSuit = LookupForm<RE::ActorValueInfo>(kShowSuitActorValueFormID),
            .hideSuitSettlement = LookupForm<RE::ActorValueInfo>(kHideSuitSettlementActorValueFormID),
            .forceHideSuit = LookupForm<RE::ActorValueInfo>(kForceHideSuitActorValueFormID)
        };
    }

    CompanionSuitBindCheck StarfieldRuntime::CheckCompanionSuitForBind(RE::Actor& actor, const PlayerSuitContext& player,
        const PresentationActorValues* actorValues)
    {
        if (EngineMutationBlocked() || !EnsureVanillaForms(true)) return CompanionSuitBindCheck::Unavailable;
        auto* spacesuitBodyKeyword = LookupForm<RE::BGSKeyword>(kArmorTypeSpacesuitBodyFormID);
        if (!spacesuitBodyKeyword) return CompanionSuitBindCheck::Unavailable;
        if (!HasEquippedKeyword(actor, spacesuitBodyKeyword)) return CompanionSuitBindCheck::NoSpacesuitBody;

        const PresentationActorValues avs = actorValues ? *actorValues : ResolvePresentationActorValues();
        const auto* helmetHideCondition = LookupForm<RE::BGSConditionForm>(kHelmetHideConditionFormID);
        const auto* showSuitCondition = LookupForm<RE::BGSConditionForm>(kShowSuitConditionFormID);
        const auto* suitCosmeticCondition = LookupForm<RE::BGSConditionForm>(kSuitCosmeticConditionFormID);
        if (!avs.Valid() || !helmetHideCondition || !showSuitCondition || !suitCosmeticCondition) {
            return CompanionSuitBindCheck::Unavailable;
        }
        const auto hideHelmet = ReadActorValueGuarded(actor, *avs.hideHelmet);
        const auto showSuit = ReadActorValueGuarded(actor, *avs.showSuit);
        const auto hideSettlement = ReadActorValueGuarded(actor, *avs.hideSuitSettlement);
        const auto forceHideSuit = ReadActorValueGuarded(actor, *avs.forceHideSuit);
        if (!hideHelmet || !showSuit || !hideSettlement || !forceHideSuit) {
            return CompanionSuitBindCheck::Unavailable;
        }
        if (*forceHideSuit >= 0.5F) return CompanionSuitBindCheck::HiddenByPolicy;

        auto* playerActor = RE::PlayerCharacter::GetSingleton();
        const auto playerLiveHideHelmet = avs.playerLiveHideHelmet ? avs.playerLiveHideHelmet
            : (playerActor ? ReadActorValueGuarded(*playerActor, *avs.hideHelmet) : std::nullopt);
        std::array<ActorValueOverride, 1> helmetOv{};
        const auto helmetOvCount = AppendOverrideIfDifferent(helmetOv, 0, avs.hideHelmet, *hideHelmet, 1.0F);
        std::array<ActorValueOverride, 1> playerHelmetOv{};
        const auto playerHelmetOvCount = (playerActor && playerLiveHideHelmet)
            ? AppendOverrideIfDifferent(playerHelmetOv, 0, avs.hideHelmet, *playerLiveHideHelmet, 1.0F)
            : 0U;
        const bool canHideHelmet = EvaluateConditionForm(
            helmetHideCondition, &actor, std::span{ helmetOv.data(), helmetOvCount },
            playerActor, std::span{ playerHelmetOv.data(), playerHelmetOvCount });
        const CompanionSuitPolicyInput input{
            .hasWornSpacesuitBody = true,
            .companionForceHideSuit = false,
            .companionBaselineShowSuit = *showSuit >= 0.5F,
            .companionBaselineHideHelmet = *hideHelmet >= 0.5F,
            .companionHideSettlement = *hideSettlement >= 0.5F,
            .externalSuitOverride = false,
            .companionCanHideHelmet = canHideHelmet,
            .companionPlace = ReadActorPlace(&actor),
            .player = player
        };
        const CompanionSuitForms forms{
            .hideHelmetAV = avs.hideHelmet,
            .showSuitAV = avs.showSuit,
            .hideSuitSettlementAV = avs.hideSuitSettlement,
            .showSuitCondition = showSuitCondition,
            .suitCosmeticCondition = suitCosmeticCondition
        };
        const LiveActorValueSample live{ *hideHelmet, *showSuit, *hideSettlement };
        return EvaluateCompanionSuitDecision(actor, input, forms, live, playerActor, playerLiveHideHelmet).allowed
            ? CompanionSuitBindCheck::Allowed
            : CompanionSuitBindCheck::HiddenByPolicy;
    }

    PlayerSuitContext StarfieldRuntime::GetPlayerSuitContext(const ActorPlace& place) const
    {
        if (m_actor || !m_vanillaSealed) return {};
        return {
            .place = place,
            .valid = true,
            .canHideHelmet = m_canHideHelmet,
            .hideHelmetInBreathable = m_presentation.BaselineHideInBreathable(),
            .showSuitCosmetic = m_playerShowSuitCosmetic,
            .hideSuitInSettlements = m_hideSuitSettlement,
            .forceHideSuit = m_forceHideSuit,
            .cosmeticSuitAllowed = m_playerCosmeticAllowed,
            .suitShown = m_playerSuitShown
        };
    }

    std::uint32_t StarfieldRuntime::StandaloneHelmetForm() const
    {
        const auto form = EquippedHelmetForm();
        return (!form || m_equippedIntegratedSuit || m_equippedSuitContainer || m_equippedSkinnedGround) ? 0U : form;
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
                REX::DEBUG("[HelmetFit] auto-centered '{}' by ({:+.1f}, {:+.1f}, {:+.1f}) mm",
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
        if (m_equippedCarriableCache && !m_waitingForModelFit && m_equippedHelmetForm &&
            m_fitRevision == Grip::FitRevision(GetActor())) {
            return *m_equippedCarriableCache;
        }
        const auto* helmet = ResolveStandaloneHelmet();
        if (!helmet || !m_equippedProfile || !m_equippedProfile->SupportsProxy()) {
            m_equippedCarriableCache = false;
            return false;
        }
        const char* ground = helmet->worldModels[0].model.c_str();
        if (!ground || !*ground) {
            m_equippedCarriableCache = false;
            return false;
        }
        ResolveEquippedModelFit();
        const bool carriable = !m_equippedModelFitDisabled;
        if (!m_waitingForModelFit) m_equippedCarriableCache = carriable;
        return carriable;
    }

    void StarfieldRuntime::RefreshStudioAlignment()
    {
        m_equippedModelFit.reset();
        m_equippedCarriableCache.reset();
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
        return ReadActorValueGuarded(actor, value, &m_hideValueFaults);
    }

    void StarfieldRuntime::RefreshHelmetPresentation()
    {
        const double now = Util::NowSeconds();
        RefreshHelmetPresentation(now, true);
    }

    bool StarfieldRuntime::RefreshHelmetPresentation(double now, bool forceConditions, const Status* status,
        const PlayerSuitContext* playerSuit, const ActorPlace* actorPlace,
        const PresentationActorValues* actorValues)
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
        const PresentationActorValues avs = actorValues ? *actorValues : ResolvePresentationActorValues();
        if (!avs.Valid()) return false;
        const auto preference = ReadHideActorValue(*actor, *avs.hideHelmet);
        if (!preference) return false;
        const auto force = ReadHideActorValue(*actor, *avs.forceHideHelmet);
        if (!force) return false;
        const auto suit = ReadHideActorValue(*actor, *avs.showSuit);
        if (!suit) return false;
        const auto hideSettlement = ReadHideActorValue(*actor, *avs.hideSuitSettlement);
        if (!hideSettlement) return false;
        const auto forceSuit = ReadHideActorValue(*actor, *avs.forceHideSuit);
        if (!forceSuit) return false;

        // Observe writes from vanilla, mods and the user every frame, even
        // when the more expensive native conditions can reuse their result.
        HelmetPresentation::Values actual{ *preference >= 0.5F, *force >= 0.5F };
        const bool showSuitVal = *suit >= 0.5F;
        const bool hideSettlementVal = *hideSettlement >= 0.5F;
        const bool forceSuitVal = *forceSuit >= 0.5F;
        forceConditions |= m_forceHideSuit != forceSuitVal || m_hideSuitSettlement != hideSettlementVal;
        if (m_actor) {
            actual.showSuit = showSuitVal;
            if (playerSuit && playerSuit->valid && *playerSuit != m_lastPlayerSuit) {
                forceConditions = true;
                m_lastPlayerSuit = *playerSuit;
            }
        } else {
            forceConditions |= m_playerShowSuitCosmetic != showSuitVal;
        }
        const bool valuesChanged = actual != m_presentationValues;
        const bool visualSealed = m_lastVisualSealed && m_observedVisualSealed;
        const bool cadenceDue = status ? m_policyCadence.Due(now, visualSealed, *status)
                                       : m_policyCadence.Due(now, visualSealed);
        const bool needConditions = forceConditions || valuesChanged || cadenceDue;

        const RE::BGSConditionForm* helmetHideCondition{};
        const RE::BGSConditionForm* showSuitCondition{};
        const RE::BGSConditionForm* suitCosmeticCondition{};
        if (needConditions) {
            helmetHideCondition = LookupForm<RE::BGSConditionForm>(kHelmetHideConditionFormID);
            showSuitCondition = LookupForm<RE::BGSConditionForm>(kShowSuitConditionFormID);
            suitCosmeticCondition = LookupForm<RE::BGSConditionForm>(kSuitCosmeticConditionFormID);
            if (!helmetHideCondition || !showSuitCondition || !suitCosmeticCondition) {
                return false;
            }
        }

        m_liveHideHelmet = *preference;
        m_forceHideSuit = forceSuitVal;
        m_hideSuitSettlement = hideSettlementVal;
        if (m_actor) {
            m_suitOverrideChanged |= m_presentation.SuitOverrideChanged(actual.showSuit);
        } else {
            m_playerShowSuitCosmetic = showSuitVal;
        }
        m_presentationValues = actual;
        m_presentation.Observe(m_presentationValues);
        if (std::exchange(m_adoptPlayerForceHide, false) && m_presentation.AdoptForceHide()) {
            REX::INFO("[Presentation] adopted unowned player force-hide after load without saved record");
        }

        if (needConditions) {
            SP_PROFILE_SCOPE("Presentation.Conditions");
            FrameProfiler::Get().CountHelmetPolicyRead();

            auto* playerActor = m_actor ? RE::PlayerCharacter::GetSingleton() : actor;
            const auto playerLiveHideHelmet = m_actor
                ? (avs.playerLiveHideHelmet ? avs.playerLiveHideHelmet
                    : (playerActor ? ReadActorValueGuarded(*playerActor, *avs.hideHelmet) : std::nullopt))
                : std::optional<float>{ *preference };

            const float baselineForceHide = m_presentation.BaselineForceHide() ? 1.0F : 0.0F;
            std::array<ActorValueOverride, 2> helmetOv{};
            std::size_t helmetOvCount = 0;
            helmetOvCount = AppendOverrideIfDifferent(helmetOv, helmetOvCount, avs.hideHelmet, *preference, 1.0F);
            helmetOvCount = AppendOverrideIfDifferent(helmetOv, helmetOvCount, avs.forceHideHelmet, *force, baselineForceHide);
            std::array<ActorValueOverride, 2> playerHelmetOv{};
            std::size_t playerHelmetOvCount = 0;
            if (playerActor && playerLiveHideHelmet) {
                playerHelmetOvCount = AppendOverrideIfDifferent(
                    playerHelmetOv, playerHelmetOvCount, avs.hideHelmet, *playerLiveHideHelmet, 1.0F);
            }
            if (!m_actor) {
                playerHelmetOvCount = AppendOverrideIfDifferent(
                    playerHelmetOv, playerHelmetOvCount, avs.forceHideHelmet, *force, baselineForceHide);
            }
            m_canHideHelmet = EvaluateConditionForm(
                helmetHideCondition, actor, std::span{ helmetOv.data(), helmetOvCount },
                playerActor, std::span{ playerHelmetOv.data(), playerHelmetOvCount });
            if (m_actor) {
                const CompanionSuitPolicyInput input{
                    .hasWornSpacesuitBody = HasEquippedSpacesuitBody(),
                    .companionForceHideSuit = m_forceHideSuit,
                    .companionBaselineShowSuit = m_presentation.BaselineShowSuit(),
                    .companionBaselineHideHelmet = m_presentation.BaselineHideInBreathable(),
                    .companionHideSettlement = m_hideSuitSettlement,
                    .externalSuitOverride = m_suitOverrideChanged,
                    .companionCanHideHelmet = m_canHideHelmet,
                    .companionPlace = actorPlace ? *actorPlace : ReadPlace(),
                    .player = m_lastPlayerSuit
                };
                const CompanionSuitForms forms{
                    .hideHelmetAV = avs.hideHelmet,
                    .showSuitAV = avs.showSuit,
                    .hideSuitSettlementAV = avs.hideSuitSettlement,
                    .showSuitCondition = showSuitCondition,
                    .suitCosmeticCondition = suitCosmeticCondition
                };
                const LiveActorValueSample live{ *preference, *suit, *hideSettlement };
                m_companionDecision = EvaluateCompanionSuitDecision(
                    *actor, input, forms, live, playerActor, playerLiveHideHelmet);
                m_companionSuitAllowed = m_companionDecision.allowed;
                m_suitOverrideChanged = m_companionDecision.externalConflict;
            } else {
                // Evaluate player suit visibility against the player's real baseline B120B/B120D
                // so Suit Protocol's temporary helmet presentation writes never mask a mod that
                // reuses helmet conditions inside suit auto-hide checks.
                const float baselineHideHelmet = m_presentation.BaselineHideInBreathable() ? 1.0F : 0.0F;
                std::array<ActorValueOverride, 2> playerOv{};
                std::size_t playerOvCount = 0;
                playerOvCount = AppendOverrideIfDifferent(
                    playerOv, playerOvCount, avs.hideHelmet, *preference, baselineHideHelmet);
                playerOvCount = AppendOverrideIfDifferent(
                    playerOv, playerOvCount, avs.forceHideHelmet, *force, baselineForceHide);
                const std::span playerOverrides{ playerOv.data(), playerOvCount };
                m_playerCosmeticAllowed = EvaluateConditionForm(
                    suitCosmeticCondition, actor, playerOverrides, actor, playerOverrides);
                const bool checkPlayerSuit = HasEquippedHelmet() && !m_equippedIntegratedSuit;
                const bool evaluateSuit = checkPlayerSuit || HasEquippedSpacesuitBody();
                m_playerSuitShown = evaluateSuit && EvaluateConditionForm(
                    showSuitCondition, actor, playerOverrides, actor, playerOverrides);
                m_suitShown = checkPlayerSuit ? m_playerSuitShown : true;
            }
            m_policyCadence.Sampled(now);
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
        const bool equipped = HasEquippedHelmet();
        bool acousticSealed = false;
        if (!equipped) {
            acousticSealed = false;
        } else if (m_equippedIntegratedSuit) {
            acousticSealed = m_playerSuitShown && m_vanillaSealed.value_or(true);
        } else if (HelmetWithoutVisibleSuit()) {
            acousticSealed = false;
        } else {
            acousticSealed = VisualSealed();
        }
        (void)HelmetAcoustics::SetPlayerHelmetAcousticState(acousticSealed, force);
        HelmetVisorHUD::SyncPlayerHelmetState(equipped, acousticSealed, force);
    }

    void StarfieldRuntime::ObserveExposure(double nowSeconds, bool breathable, bool airlockActive)
    {
        m_exposureTracker.Observe(nowSeconds, breathable, airlockActive);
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
        if (!HelmetPresentation::Sealed(m_presentationValues, m_canHideHelmet)) return false;
        if (!m_actor) return true;
        return m_companionSuitAllowed && (m_companionDecision.nativelyShown || m_presentationValues.showSuit);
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
        const bool releasing = excluded || m_releasingPresentation;
        if (releasing) sealed = *m_vanillaSealed;
        const auto values = releasing ? m_presentation.Release() : m_presentation.Present(sealed, m_canHideHelmet,
            m_actor && CompanionPresentationAllowed() && m_companionDecision.holdShowSuit);
        const bool preferenceChanged = values.hideInBreathable != m_presentationValues.hideInBreathable;
        const bool forceChanged = values.forceHide != m_presentationValues.forceHide;
        const bool suitChanged = m_actor && values.showSuit != m_presentationValues.showSuit;
        // Maintenance reasserts the held state every frame. When nothing would
        // be written, published or refreshed, skip the save lock and redundant
        // acoustics/HUD sync (RefreshHelmetPresentation already synced this tick).
        if (!preferenceChanged && !forceChanged && !suitChanged && sealed == m_lastVisualSealed && !m_apparelRefreshPending &&
            m_presentation.Snapshot() == previousOwnership) {
            return;
        }
        RE::ActorValueInfo* hideHelmetAV = preferenceChanged ? LookupForm<RE::ActorValueInfo>(kVanillaHideHelmetActorValueFormID) : nullptr;
        RE::ActorValueInfo* forceHideHelmetAV = forceChanged ? LookupForm<RE::ActorValueInfo>(kForceHideHelmetActorValueFormID) : nullptr;
        RE::ActorValueInfo* showSuitAV = suitChanged ? LookupForm<RE::ActorValueInfo>(kShowSuitActorValueFormID) : nullptr;
        if ((preferenceChanged && !hideHelmetAV) || (forceChanged && !forceHideHelmetAV) || (suitChanged && !showSuitAV)) {
            m_presentation.Restore(previousOwnership);
            return;
        }
        // Publish before writes, so a save during the cue retains their ownership.
        const auto written = HelmetPresentation::WriteSnapshot(previousOwnership, m_presentation.Snapshot());
        if (!PublishPresentation(written)) {
            m_presentation.Restore(previousOwnership);
            return;
        }
        if (preferenceChanged || forceChanged || suitChanged) m_frameRoot.reset();
        // AV readback is not a rendered handoff. Refresh native worn apparel at
        // the same cue as the prop, including restoration when the session ends.
        m_apparelRefreshPending |= m_actor && (preferenceChanged || forceChanged || suitChanged || (!excluded && m_lastVisualSealed != sealed));
        if (preferenceChanged) actor->SetActorValue(*hideHelmetAV, values.hideInBreathable ? 1.0F : 0.0F);
        if (forceChanged) actor->SetActorValue(*forceHideHelmetAV, values.forceHide ? 1.0F : 0.0F);
        if (suitChanged) actor->SetActorValue(*showSuitAV, values.showSuit ? 1.0F : 0.0F);
        if (preferenceChanged || forceChanged || suitChanged) m_frameRoot.reset();
        if (preferenceChanged) m_liveHideHelmet = values.hideInBreathable ? 1.0F : 0.0F;
        m_presentationValues = values;
        PublishPresentation(m_presentation.Snapshot());
        m_observedVisualSealed = ObservedSealed();
        const bool changed = std::exchange(m_lastVisualSealed, sealed) != sealed;
        if (changed) {
            REX::DEBUG("[Runtime] helmet presentation -> {}", SealedName(sealed));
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

    void StarfieldRuntime::Notify(std::string_view message)
    {
        if (m_actor) {
            REX::INFO("[Companion {:08X}] {}", ActorFormID(), message);
            return;
        }
        DispatchStatic("Debug", "Notification", RE::BSFixedString(message));
    }
}
