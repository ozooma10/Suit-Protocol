#include "Integration/StarfieldRuntime.h"
#include "Integration/StarfieldRuntimeDetail.h"
#include "Profiling/Profile.h"
#include "Integration/HelmetGripRuntime.h"
#include "Integration/HipFitStore.h"
#include "Core/HelmetScenes.h"
#include "Integration/PluginPaths.h"
#include "Integration/PapyrusDispatch.h"
#include "Integration/HelmetAppearance.h"
#include "Integration/HelmetModelSelection.h"
#include "Integration/OSFEngineAPI.h"
#include "Integration/PoseTelemetry.h"
#include "Core/DiagnosticNames.h"
#include "Core/HapticPatterns.h"
#include "Core/Protocol.h"
#include "Integration/ControllerHaptics.h"

#include "RE/B/BSScriptUtil.h"
#include "RE/M/Main.h"
#include "RE/S/Script.h"
#include "RE/T/TESObjectCELL.h"
#include "RE/T/TESObjectREFR.h"
#include "Util/Clock.h"
#include "Util/FrameProfiler.h"
#include "Util/SceneGraph.h"

#include <bit>
#include <numbers>
#include "Core/Types.h"

namespace SuitProtocol
{
    namespace
    {
        using namespace RuntimeDetail;

        // Hidden-stow scale: sub-pixel at any distance, but far enough from
        // zero that nothing in the engine divides by a degenerate scale.
        constexpr float kStashedProxyScale = 0.0001F;
        // Balanced Guided Catch fly-through stow clips onto the carabiner IN MOTION at F16
        // (1-frame moving overlap until osf.prop.destroy at F17) with ZERO freeze frame, inheriting
        // live carried angular velocity directly into TetherPendulum!
        constexpr float kTetherReleaseHoldMs = 0.0F;
        constexpr float kTetherReleaseSeatMs = 60.0F;
        constexpr float kPickupBlendMs = 75.0F;
        constexpr float kDegToRad = std::numbers::pi_v<float> / 180.0F;
        constexpr float kDefaultStowClipStrapOutRad = 22.0F * kDegToRad;
        constexpr float kDefaultStowClipStrapTanRad = 38.0F * kDegToRad;
        constexpr float kDefaultStowClipOutRad = 78.0F * kDegToRad;
        constexpr float kDefaultStowClipTanRad = -20.0F * kDegToRad;
        constexpr float kDefaultStowClipTwistRad = 25.0F * kDegToRad;

        TetherEnvironment SampleTetherEnvironment(RE::Actor* actor) noexcept
        {
            TetherEnvironment env{};
            if (!actor) return env;

            if (actor->parentCell) {
                // Verified 1.16.244 virtual TESObjectREFR::GetGravityScale() (vtable slot 0x98):
                // works uniformly for player and companions (1.0 = 1g, 0.0 = zero-G).
                // Never read RE::PlayerCharacter::playerGravity (+0x10D0), which is stale on 1.16.244.
                const float rawG = actor->GetGravityScale();
                if (std::isfinite(rawG)) {
                    env.gravityG = std::clamp(rawG, 0.0F, 3.0F);
                }
            }
            return env;
        }

        bool PlacementsClose(const ModelPlacement& a, const ModelPlacement& b, float posEps = 3e-4F, float rotEps = 6e-4F) noexcept
        {
            for (std::size_t i = 0; i < 3; ++i) {
                if (std::abs(a.translation[i] - b.translation[i]) > posEps) return false;
            }
            for (std::size_t i = 0; i < 9; ++i) {
                if (std::abs(a.rotation[i] - b.rotation[i]) > rotEps) return false;
            }
            return std::abs(a.scale - b.scale) <= posEps;
        }

        bool PosesClose(const TetherPose& a, const TetherPose& b, float radEps = 8e-4F) noexcept
        {
            return std::abs(a.strapOutRad - b.strapOutRad) <= radEps &&
                   std::abs(a.strapTanRad - b.strapTanRad) <= radEps &&
                   std::abs(a.helmOutRad - b.helmOutRad) <= radEps &&
                   std::abs(a.helmTanRad - b.helmTanRad) <= radEps &&
                   std::abs(a.helmTwistRad - b.helmTwistRad) <= radEps;
        }

        bool RotationsClose(const std::array<float, 9>& a, const std::array<float, 9>& b, float eps) noexcept
        {
            for (std::size_t i = 0; i < 9; ++i) {
                if (std::abs(a[i] - b[i]) > eps) return false;
            }
            return true;
        }

        float DistSq3(const std::array<float, 3>& a, const std::array<float, 3>& b) noexcept
        {
            const float dx = a[0] - b[0];
            const float dy = a[1] - b[1];
            const float dz = a[2] - b[2];
            return dx * dx + dy * dy + dz * dz;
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

        const char* SafeStr(const char* value) noexcept
        {
            return value ? value : "";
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

    void StarfieldRuntime::LoadHelmetProfiles()
    {
        // No profiles.json ships; its absence is the normal built-in placement.
        const auto file = PluginPaths::HelmetProfiles();
        if (std::error_code ec; !std::filesystem::exists(file, ec)) {
            REX::DEBUG("[Proxy] no '{}'; using the built-in placement", file.string());
            return;
        }
        std::string error;
        if (!s_profiles.Load(file, error)) {
            REX::WARN("[Proxy] profile file '{}' was not loaded: {}; using the built-in placement", file.string(), error);
            return;
        }
        ResolveHelmetProfiles();
    }

    void StarfieldRuntime::ResolveHelmetProfiles()
    {
        InvalidateEquippedHelmet();
        s_resolvedProfiles.clear();
        for (const auto& profile : s_profiles.Profiles()) {
            const auto formID = ResolveProfileForm(profile.form);
            if (!formID) {
                REX::WARN("[Proxy] profile form '{}' could not be resolved", profile.form);
                continue;
            }
            if (s_resolvedProfiles.contains(*formID)) REX::WARN("[Proxy] multiple entries resolve to {:08X}; last profile wins", *formID);
            s_resolvedProfiles[*formID] = &profile;
            REX::DEBUG("[Proxy] profile '{}' ({}) -> {:08X}", profile.form, HelmetProfileSet::KindName(profile.kind), *formID);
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
            const auto find = [&](const auto& files) -> const RE::TESFile* {
                for (const auto* file : files) {
                    if (file && EqualNoCase(file->fileName, plugin)) return file;
                }
                return nullptr;
            };
            // Full, medium and small plugins occupy FormID ranges XX......, FDXX.... and FEXXX....
            const auto& loaded = dataHandler->compiledFileCollection;
            std::uint32_t formID{};
            if (const auto* file = find(loaded.files)) {
                formID = (static_cast<std::uint32_t>(file->compileIndex) << 24U) | (*localID & 0x00FFFFFFU);
            } else if (const auto* medium = find(loaded.mediumFiles)) {
                formID = 0xFD000000U | (static_cast<std::uint32_t>(medium->fileIndex.mediumIndex) << 16U) | (*localID & 0x0000FFFFU);
            } else if (const auto* small = find(loaded.smallFiles)) {
                formID = 0xFE000000U | (static_cast<std::uint32_t>(small->fileIndex.smallIndex) << 12U) | (*localID & 0x00000FFFU);
            } else {
                return std::nullopt;
            }
            return isArmor(formID) ? std::optional{ formID } : std::nullopt;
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
        if (s_resolvedProfiles.empty()) return s_profiles.Fallback();
        const auto it = s_resolvedProfiles.find(formID);
        return it != s_resolvedProfiles.end() ? *it->second : s_profiles.Fallback();
    }

    bool StarfieldRuntime::UseBeltTetherFor(std::uint32_t helmetForm) const
    {
        if (!m_settings.UseBeltClip() || !helmetForm || s_resolvedProfiles.contains(helmetForm)) return false;
        const auto& profile = ResolveProfile(helmetForm);
        return profile.SupportsProxy() && profile.stow.node == "C_Hips";
    }

    bool StarfieldRuntime::UseBeltClipRoutes() const
    {
        const auto* helmet = ResolveStandaloneHelmet();
        return helmet && UseBeltTetherFor(helmet->formID);
    }

    std::array<float, 3> StarfieldRuntime::ResolveBeltTetherReachDelta()
    {
        const auto* helmet = ResolveStandaloneHelmet();
        if (!helmet || !m_settings.UseBeltClip() || HelmetPresentationExcluded() ||
            !UseBeltTetherFor(helmet->formID)) {
            return { 0.0F, 0.0F, 0.0F };
        }
        RefreshTetherLayout();
        return SolveBeltTetherReachDeltaActor(m_tetherLayout);
    }

    void StarfieldRuntime::RefreshTetherLayout(bool force)
    {
        if (!force && m_tetherLayoutReady && !m_tetherSuitDirty && !m_waitingForSuitMeasure &&
            m_equippedHelmetForm && *m_equippedHelmetForm == m_tetherHelmetForm &&
            m_equippedModelFitForm != 0) {
            return;
        }
        SP_PROFILE_SCOPE("Tether.RefreshLayout");
        auto* helmet = ResolveStandaloneHelmet();
        const std::uint32_t helmetForm = helmet ? helmet->formID : 0U;
        const auto* fit = helmetForm ? ResolveEquippedModelFit() : nullptr;
        const std::string_view fitId = fit ? std::string_view{ fit->id } : std::string_view{};
        const bool suitMeasureReady = m_waitingForSuitMeasure &&
            m_completedSuitMeasures != Grip::CompletedSuitMeasures();
        if (!force && m_tetherLayoutReady && !m_tetherSuitDirty && !suitMeasureReady &&
            m_tetherHelmetForm == helmetForm && m_tetherFitId == fitId) {
            return;
        }
        auto* actor = GetActor();
        const auto* suit = Grip::EquippedSuit(actor);
        const auto suitForm = suit ? suit->formID : 0U;
        bool suitPending{};
        const auto suitProfile = Grip::ResolveSuitHipProfile(actor, suit, &suitPending);
        const auto* helmetProfile = helmet ? Grip::CachedProfileForHelmet(helmet, fit) : nullptr;
        auto next = SolveBeltTetherLayout(suitProfile, helmetProfile);
        ApplyBeltFit(next, HipFitStore::Placement(suitForm, helmetForm));
        if (next.leftClip != m_tetherLayout.leftClip) {
            EndTetherStrapTracking();
            m_tetherReleaseActive = false;
            m_tetherHasTick = false;
            m_tetherSleepRefValid = false;
            m_tetherProxySynced = false;
        }
        bool anchorChanged = !m_tetherLayoutReady ||
            m_tetherSuitForm != suitForm ||
            std::abs(next.anchorInHips.translation[0] - m_tetherLayout.anchorInHips.translation[0]) > 1e-4F ||
            std::abs(next.anchorInHips.translation[1] - m_tetherLayout.anchorInHips.translation[1]) > 1e-4F ||
            std::abs(next.anchorInHips.translation[2] - m_tetherLayout.anchorInHips.translation[2]) > 1e-4F;
        if (!anchorChanged) {
            for (std::size_t i = 0; i < 9; ++i) {
                if (std::abs(next.anchorInHips.rotation[i] - m_tetherLayout.anchorInHips.rotation[i]) > 1e-4F) {
                    anchorChanged = true;
                    break;
                }
            }
        }
        if (!anchorChanged) {
            for (std::size_t i = 0; i < kBeltSkinBoneCount; ++i) {
                if (std::abs(next.beltSkinWeights[i] - m_tetherLayout.beltSkinWeights[i]) > 1e-3F) {
                    anchorChanged = true;
                    break;
                }
            }
        }
        m_tetherLayout = next;
        m_tetherLayoutReady = true;
        m_tetherSuitDirty = false;
        m_waitingForSuitMeasure = suitPending;
        m_completedSuitMeasures = Grip::CompletedSuitMeasures();
        m_tetherSuitForm = suitForm;
        m_tetherHelmetForm = helmetForm;
        m_tetherFitId = std::string{ fitId };
        if (anchorChanged) m_tetherAnchorDirty = true;
        if (!m_tetherHasTick) {
            m_tetherPendulum.Reset(m_stowedHelmetDesired ? m_tetherLayout.loadedRestOutRad : m_tetherLayout.emptyRestOutRad);
        }
    }

    RE::NiAVObject* StarfieldRuntime::ResolveTetherBone(RE::NiAVObject& root, BeltSkinBone bone)
    {
        const auto i = static_cast<std::size_t>(bone);
        if (!m_tetherSkinBoneLookedUp[i]) {
            const std::string name{ BeltSkinBoneName(bone) };
            m_tetherSkinBones[i].reset(root.GetObjectByName(RE::BSFixedString{ name.c_str() }));
            m_tetherSkinBoneLookedUp[i] = true;
        }
        return m_tetherSkinBones[i].get();
    }

    BeltTetherLayout StarfieldRuntime::ResolveLiveTetherLayout(
        const RE::NiPointer<RE::NiAVObject>& root, RE::NiAVObject* hipsNode)
    {
        SP_PROFILE_SCOPE("Tether.LiveLBS");
        BeltTetherLayout live = m_tetherLayout;
        bool hasNonHips = false;
        for (std::size_t i = 1; i < kBeltSkinBoneCount; ++i) {
            if (live.beltSkinWeights[i] > 1e-4F) {
                hasNonHips = true;
                break;
            }
        }
        if (!hasNonHips || !root) return live;

        auto* hips = hipsNode ? hipsNode : ResolveProxyTarget(root, "C_Hips");
        if (!hips) return live;

        std::array<BeltSkinBoneWorld, kBeltSkinBoneCount> bones{};
        bones[static_cast<std::size_t>(BeltSkinBone::Hips)] = {
            PlacementFromTransform(hips->world),
            true,
        };
        for (std::size_t i = 1; i < kBeltSkinBoneCount; ++i) {
            if (live.beltSkinWeights[i] <= 1e-4F) continue;
            if (const auto* bone = ResolveTetherBone(*root, static_cast<BeltSkinBone>(i))) {
                bones[i] = { PlacementFromTransform(bone->world), true };
            }
        }
        live.anchorInHips = EvaluateLiveBeltAnchorInHips(m_tetherLayout, bones);
        return live;
    }

    bool StarfieldRuntime::EnsureTether(bool loading)
    {
        if (m_tether) return true;
        if (m_tetherLoadFailed) return false;
        RE::NiPointer<RE::NiAVObject> clone;
        if (!Util::CreateLooseModelVisual(kBeltTetherMeshPath, clone)) {
            if (!loading) {
                m_tetherLoadFailed = true;
                REX::WARN("[Proxy] belt carabiner NIF '{}' could not be loaded; using bare suit-aware hang", kBeltTetherMeshPath);
            }
            return false;
        }
        clone->name = "SuitProtocol_BeltTether";
        static const RE::BSFixedString kPivotName{ "TetherPivot" };
        auto* pivotObj = clone->GetObjectByName(kPivotName);
        auto* pivotNode = pivotObj ? pivotObj->GetAsNiNode() : nullptr;
        if (!pivotNode) {
            if (!loading) {
                m_tetherLoadFailed = true;
                REX::WARN("[Proxy] belt carabiner NIF '{}' is missing TetherPivot node; using bare suit-aware hang", kBeltTetherMeshPath);
            }
            return false;
        }
        m_tether = std::move(clone);
        m_tetherPivot = RE::NiPointer<RE::NiAVObject>{ pivotNode };
        m_tetherLocation = ProxyLocation::Detached;
        m_tetherAnchorDirty = true;
        REX::DEBUG("[Proxy] loaded belt carabiner '{}' for actor {:08X}", kBeltTetherMeshPath, ActorFormID());
        return true;
    }

    bool StarfieldRuntime::SyncTetherVisualSubtree(const RE::NiPointer<RE::NiAVObject>& root,
                                                   const BeltTetherLayout& layout,
                                                   float strapOutRad,
                                                   float strapTanRad)
    {
        if (!m_tether || !root) return false;
        m_tether->local = TransformFromPlacement(layout.anchorInHips);
        if (m_tetherPivot) {
            m_tetherPivot->local = TransformFromPlacement(
                BuildTetherPivotPlacement(layout.pivotOriginInAnchor, strapOutRad, strapTanRad));
        }
        const std::array<RE::NiAVObject*, 1> rigChildren{ m_tetherPivot.get() };
        return Util::UpdateOwnedVisualSubtree(m_tether.get(), rigChildren, root.get(), &m_tetherRigCache);
    }

    bool StarfieldRuntime::AttachTether(const RE::NiPointer<RE::NiAVObject>& root, bool loading)
    {
        if (!root) return false;
        if (!m_tether && !EnsureTether(loading)) return false;
        auto* target = ResolveProxyTarget(root, "C_Hips");
        if (!target) return false;
        const auto liveLayout = ResolveLiveTetherLayout(root, target);
        m_tether->local = TransformFromPlacement(liveLayout.anchorInHips);
        if (m_tether->parent != target) {
            m_tetherRigCache.Reset();
            if (!Util::AttachChild(target, m_tether.get())) {
                REX::ERROR("[Proxy] AttachChild('C_Hips') failed for belt carabiner");
                DestroyTether();
                m_tetherLoadFailed = !loading;
                return false;
            }
        }
        if (!SyncTetherVisualSubtree(root, liveLayout, m_tetherPendulum.OutTiltRad(), m_tetherPendulum.TanSwayRad())) {
            return false;
        }
        m_tetherLocation = ProxyLocation::Stow;
        m_tetherAnchorDirty = false;
        m_tetherVisualSynced = true;
        m_tetherLastWrittenAnchor = liveLayout.anchorInHips;
        m_tetherLastStrapOut = m_tetherPendulum.OutTiltRad();
        m_tetherLastStrapTan = m_tetherPendulum.TanSwayRad();
        return true;
    }

    void StarfieldRuntime::StashTether()
    {
        m_tetherStrapTrack = TetherStrapTrackMode::None;
        m_tetherApproachPrev = {};
        m_tetherApproachCurr = {};
        m_tetherVisualSynced = false;
        m_tetherSleepRefValid = false;
        if (!m_tether || m_tetherLocation != ProxyLocation::Stow) return;
        m_tether->local.scale = kStashedProxyScale;
        Util::UpdateOwnedVisual(m_tether.get(), m_proxyActorRoot.get(), &m_tetherRigCache);
        m_tetherLocation = ProxyLocation::Stashed;
    }

    bool StarfieldRuntime::DetachTether()
    {
        auto* parent = m_tether ? m_tether->parent : nullptr;
        if (!parent) return true;
        return Util::DetachChild(parent, m_tether.get());
    }

    void StarfieldRuntime::ClearTetherBinding()
    {
        m_tetherLocation = ProxyLocation::Detached;
        m_tetherAnchorDirty = true;
        m_tetherHasTick = false;
        m_tetherVisualSynced = false;
        m_tetherProxySynced = false;
        m_tetherSleepRefValid = false;
        m_tetherEnvValid = false;
        m_tetherRigCache.Reset();
        m_tetherLastSkinValid.fill(false);
        m_tetherLastThighAxisValid = false;
        for (auto& bone : m_tetherSkinBones) bone.reset();
        m_tetherSkinBoneLookedUp.fill(false);
    }

    bool StarfieldRuntime::DestroyTether()
    {
        if (m_tether && !DetachTether()) {
            REX::ERROR("[Proxy] retaining belt carabiner because detach failed");
            return false;
        }
        DiscardTether();
        return true;
    }

    void StarfieldRuntime::DiscardTether()
    {
        m_tether.reset();
        m_tetherPivot.reset();
        ClearTetherBinding();
        m_tetherWasLoaded = false;
        m_tetherReleaseActive = false;
        m_tetherStrapTrack = TetherStrapTrackMode::None;
        m_tetherApproachPrev = {};
        m_tetherApproachCurr = {};
        m_tetherReleaseOffsetInHips = {};
    }

    void StarfieldRuntime::BeginTetherUnstowPull()
    {
        if (m_activeFirstPersonScene || m_tetherLayout.leftClip != m_leftHand || !UseBeltTetherFor(m_proxyHelmetForm)) return;
        m_tetherStrapTrack = TetherStrapTrackMode::UnstowPull;
    }

    void StarfieldRuntime::HandleTetherUnclipCue()
    {
        if (m_activeFirstPersonScene || !UseBeltTetherFor(m_proxyHelmetForm)) return;
        if (!m_actor) ControllerHaptics::TriggerPlayerCue(HapticCue::CarabinerSnap);
        if (m_tetherLayout.leftClip != m_leftHand) return;
        m_tetherStrapTrack = TetherStrapTrackMode::PostUnclip;
        const auto pose = m_tetherPendulum.Pose();
        const float outRad = std::abs(pose.strapTanRad) > 0.15F ? pose.strapOutRad : kDefaultStowClipStrapOutRad;
        const float tanRad = std::abs(pose.strapTanRad) > 0.15F ? pose.strapTanRad :
            m_tetherLayout.SideSign() * kDefaultStowClipStrapTanRad;
        m_tetherPendulum.BeginEmptyRelease(outRad, tanRad, m_tetherLayout.leftClip);
        REX::DEBUG("[Proxy] tether unclip spring-back from strap=({:+.1f},{:+.1f})deg",
            outRad * (180.0F / std::numbers::pi_v<float>),
            tanRad * (180.0F / std::numbers::pi_v<float>));
    }

    void StarfieldRuntime::EndTetherStrapTracking()
    {
        if (m_tetherStrapTrack == TetherStrapTrackMode::UnstowPull) {
            const auto pose = m_tetherPendulum.Pose();
            m_tetherPendulum.BeginEmptyRelease(pose.strapOutRad, pose.strapTanRad, m_tetherLayout.leftClip);
        }
        m_tetherStrapTrack = TetherStrapTrackMode::None;
        m_tetherApproachPrev = {};
        m_tetherApproachCurr = {};
    }

    void StarfieldRuntime::ApplyProxyTransform(const ProxyAttachment& attachment)
    {
        // Explicit per-form profiles contain final, user-fitted hip placements.
        // Inherited placements use the suit-aware Candidate B belt-carabiner layout.
        const bool inherited = !s_resolvedProfiles.contains(m_proxyHelmetForm) && m_proxyHelmetForm == EquippedHelmetForm();
        const auto* fit = inherited ? ResolveEquippedModelFit() : nullptr;
        if (inherited && UseBeltTetherFor(m_proxyHelmetForm)) {
            RefreshTetherLayout();
            const auto liveLayout = ResolveLiveTetherLayout(ResolveActorRoot());
            const float restOut = liveLayout.loadedRestOutRad;
            m_proxy->local = TransformFromPlacement(EvaluateTetheredHelmetInHips(liveLayout, restOut, 0.0F, fit));
            return;
        }
        ProxyAttachment adjusted = attachment;
        if (inherited) {
            if (const auto shift = Grip::HipClearanceOffset(ResolveStandaloneHelmet(), fit)) {
                for (std::size_t i = 0; i < 3; ++i) adjusted.position[i] += (*shift)[i];
            }
        }
        if (adjusted.node == "C_Hips") {
            const auto* suit = Grip::EquippedSuit(GetActor());
            const auto placement = HipFitStore::Placement(suit ? suit->formID : 0U, m_proxyHelmetForm);
            ApplyHipOffset(adjusted.position, HipOffsetCm(placement.mm));
        }
        ApplyTransform(*m_proxy, adjusted, fit);
    }

    bool StarfieldRuntime::EnsureProxy(bool loading)
    {
        SP_PROFILE_SCOPE("Proxy.EnsureProxy");
        if (!m_settings.ShowStowedHelmet() || m_releasingPresentation) return false;
        if (!EquippedHelmetCarriable()) return false;
        auto* helmet = ResolveStandaloneHelmet();
        const auto* actor = GetActor();
        if (!helmet || !actor) return false;
        if (m_proxy && m_proxyHelmetForm == helmet->formID && m_proxyHelmetInstance.get() == m_equippedHelmetInstance.get() &&
            (m_helmetModel.worn ? m_proxyWornPath == m_helmetModel.worn->path : m_proxyWornPath.empty())) return true;
        if (m_proxyFailures >= kMaxProxyFailures && m_proxyFailedForm == helmet->formID &&
            m_proxyFailedInstance.get() == m_equippedHelmetInstance.get()) return false;
        DestroyProxy();
        if (m_proxy || m_tether) {
            REX::ERROR("[Proxy] previous helmet or belt carabiner still attached; refusing to replace it");
            return false;
        }
        const auto& profile = ResolveProfile(helmet->formID);
        if (!profile.SupportsProxy()) {
            REX::DEBUG("[Proxy] helmet {:08X} profile '{}' does not create a proxy", helmet->formID, HelmetProfileSet::KindName(profile.kind));
            return false;
        }

        RE::NiPointer<RE::NiAVObject> clone;
        bool cloned{};
        auto& profiler = FrameProfiler::Get();
        const FrameProfiler::ZoneDelta cloneTime{ profiler, PerfZone::ProxyClone };
        const FrameProfiler::ZoneDelta nativeTime{ profiler, PerfZone::ProxyCloneNative };
        {
            // Clone3D can synchronously touch model data, making it the prime
            // hitch suspect on the seal/unseal edge.
            FrameProfiler::Scope scope{ PerfZone::ProxyClone };
            if (m_helmetModel.worn) {
                clone = TakeWornShell();
                cloned = clone != nullptr;
            } else cloned = Util::CreateEquippedHelmetVisual(helmet, clone);
        }
        if (!cloned) {
            REX::WARN("[Proxy] helmet {:08X} produced no visual", helmet->formID);
            NoteProxyFailure(helmet->formID, loading);
            return false;
        }
        clone->name = "SuitProtocol_HelmetProxy";
        (void)ResolveEquippedModelFit();
        if (!m_helmetModel.disabled) {
            ApplyHelmetAppearance(clone, *helmet, m_equippedHelmetInstance.get(), *actor,
                m_helmetModel.worn ? m_helmetModel.worn->addonID : 0);
        }
        // Failures are forgotten only once AttachProxy places the clone.
        m_proxy = std::move(clone);
        m_proxyHelmetForm = helmet->formID;
        if (m_helmetModel.worn) m_proxyWornPath = m_helmetModel.worn->path;
        else m_proxyWornPath.clear();
        m_proxyHelmetInstance = m_equippedHelmetInstance;
        // Clone3D(nullptr, ...) is independent of the actor's current 3D. Keep
        // the owned clone unbound until a live root is available for attachment.
        ClearProxyBinding();
        REX::DEBUG("[Proxy] cloned helmet {:08X} '{}' using {} profile during {} (total {:.3f} ms, native {:.3f} ms)", helmet->formID,
            SafeStr(helmet->GetFormEditorID()), HelmetProfileSet::KindName(profile.kind), loading ? "loading" : "gameplay",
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
        if (Util::UpdateOwnedVisual(m_proxy.get(), m_proxyActorRoot.get(), &m_proxyRigCache)) return true;
        REX::ERROR("[Proxy] visual update failed");
        return false;
    }

    bool StarfieldRuntime::DetachProxy()
    {
        auto* parent = m_proxy ? m_proxy->parent : nullptr;
        if (!parent) return true;
        FrameProfiler::Scope scope{ PerfZone::ProxyDetach };
        if (Util::DetachChild(parent, m_proxy.get())) return true;
        REX::ERROR("[Proxy] DetachChild failed");
        return false;
    }

    void StarfieldRuntime::ClearProxyBinding()
    {
        m_proxyActorRoot.reset();
        m_proxyTarget.reset();
        m_proxyTargetName.clear();
        m_proxyLocation = ProxyLocation::Detached;
        m_proxyRigCache.Reset();
    }

    bool StarfieldRuntime::DetachProxyForRebind()
    {
        if (m_tether && !DetachTether()) {
            REX::ERROR("[Proxy] retaining belt carabiner binding because rebind detach failed");
            return false;
        }
        // Always release cached LBS skin/thigh bone pointers even when the visual
        // carabiner failed to load, so a regenerated skeleton never mixes old bones.
        ClearTetherBinding();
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
        const bool matchesBoundRoot = m_proxyActorRoot && m_proxyActorRoot.get() == root.get();
        if (matchesBoundRoot && m_proxyTarget && m_proxyTargetName == node) return m_proxyTarget->GetAsNiNode();

        FrameProfiler::Scope scope{ PerfZone::ProxyTargetLookup };
        RE::NiNode* target{};
        if (node == "$ActorRoot") {
            target = root->GetAsNiNode();
        } else {
            const std::string name{ node };
            auto* object = root->GetObjectByName(RE::BSFixedString(name.c_str()));
            target = object ? object->GetAsNiNode() : nullptr;
        }
        if (matchesBoundRoot) {
            m_proxyTarget = RE::NiPointer<RE::NiAVObject>{ target };
            m_proxyTargetName = target ? std::string{ node } : std::string{};
        }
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
            REX::DEBUG("[Proxy] rebinding owned helmet clone to regenerated actor 3D");
            if (!DetachProxyForRebind()) return false;
        }
        m_proxyActorRoot = root;

        auto* target = ResolveProxyTarget(root, attachment.node);
        if (!target) {
            REX::WARN("[Proxy] target node '{}' was not found or is not attachable", attachment.node);
            return false;
        }
        ApplyProxyTransform(attachment);
        auto* currentParent = m_proxy->parent;
        if (currentParent != target) {
            m_proxyRigCache.Reset();
            auto& profiler = FrameProfiler::Get();
            const FrameProfiler::ZoneDelta attachTime{ profiler, PerfZone::ProxyAttach };
            const FrameProfiler::ZoneDelta nativeTime{ profiler, PerfZone::ProxyAttachNative, PerfZone::ProxyDetachNative };
            bool attached{};
            {
                FrameProfiler::Scope scope{ PerfZone::ProxyAttach };
                attached = Util::AttachChild(target, m_proxy.get());
            }
            if (!attached) {
                REX::ERROR("[Proxy] AttachChild('{}') failed", attachment.node);
                // Do not retain a detached or ambiguously parented clone. A null
                // proxy makes maintenance recreate and retry it on a later frame,
                // until the shared failure cap stops re-cloning this helmet.
                const auto form = m_proxyHelmetForm;
                DestroyProxy();
                NoteProxyFailure(form, loading);
                return false;
            }
            REX::DEBUG("[Proxy] topology attached helmet {:08X} to '{}' during {} (total {:.3f} ms, native {:.3f} ms)", m_proxyHelmetForm,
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
        m_tetherProxySynced = false;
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
        m_tetherProxySynced = false;
        REX::DEBUG("[Proxy] stashed helmet {:08X} in place (scale {})", m_proxyHelmetForm, kStashedProxyScale);
    }

    void StarfieldRuntime::DestroyProxy()
    {
        CancelStowHandoff();
        CancelPickupBlend();
        const bool tetherDestroyed = DestroyTether();
        if (m_proxy) {
            if (!DetachProxy()) {
                REX::ERROR("[Proxy] retaining ownership because detach failed");
                return;
            }
            REX::DEBUG("[Proxy] destroying owned helmet proxy {:08X}", m_proxyHelmetForm);
        }
        if (!tetherDestroyed) {
            // Release only the detached helmet proxy; keep m_tether and m_proxyActorRoot
            // alive so subsequent cleanup or world teardown still owns the attached carabiner.
            m_proxy.reset();
            m_proxyHelmetInstance.reset();
            m_proxyTarget.reset();
            m_proxyTargetName.clear();
            m_proxyLocation = ProxyLocation::Detached;
            m_proxyHelmetForm = 0;
            return;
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
        m_tetherLoadFailed = false;
        m_tetherSuitDirty = true;
    }

    void StarfieldRuntime::DiscardProxy()
    {
        CancelStowHandoff();
        CancelPickupBlend();
        DiscardTether();
        m_proxy.reset();
        m_proxyHelmetInstance.reset();
        ClearProxyBinding();
        m_proxyHelmetForm = 0;
    }

    void StarfieldRuntime::SetStowedHelmetVisible(bool visible)
    {
        if (visible && (HelmetPresentationExcluded() || m_releasingPresentation)) visible = false;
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
        if (HelmetPresentationExcluded() || m_releasingPresentation) return;
        m_stowedHelmetDesired = true;
        m_stowedRetryFrames = 0;
        m_stowHandoffPhase = StowHandoffPhase::Pending;
        TickStowHandoff(Util::NowSeconds());
        ReleaseWornHand();
    }

    void StarfieldRuntime::TickStowHandoff(double nowSeconds, bool loading)
    {
        SP_PROFILE_SCOPE("Proxy.StowHandoff");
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
            // Blending with the actor's idle can change the exact release pose.
            std::optional<RE::NiTransform> source;
            auto* actor = GetActor();
            const auto root = ResolveActorRoot();
            auto* carrier = ThirdPersonCarrier(root);
            auto* target = root ? ResolveProxyTarget(root, profile.stow.node) : nullptr;
            const bool tethered = UseBeltTetherFor(m_proxyHelmetForm);
            if (actor && m_osf && m_sceneOwnership.Owns(m_osf->GetSceneForActor(actor)) &&
                m_appearanceSceneProp && carrier && target &&
                m_appearanceSceneProp->parent == carrier) {
                // The F16 handoff overlaps OSF's hand copy until F17. On the
                // opposite hip, keep the handoff pending until that copy detaches.
                // BeginStowedHelmetHandoff releases a worn copy right after this.
                // Attach now so the helmet never misses a frame.
                if (tethered) {
                    RefreshTetherLayout();
                    if (m_tetherLayout.leftClip != m_leftHand && !m_wornHandRoot) return;
                }
                // Convert both native matrices before doing world-to-local
                // math. Treating engine rows as column-vector rows can mirror
                // the below-hip offset upward and reverse rotation order.
                const auto local = RelativeHelmetPlacement(PlacementFromTransform(m_appearanceSceneProp->world),
                    PlacementFromTransform(target->world));
                if (local) source = TransformFromPlacement(*local);
            }
            if (!AttachProxy(profile.stow, loading)) return;
            if (tethered) {
                // Inherit the active hand's release pose and velocity.
                const auto liveLayout = ResolveLiveTetherLayout(root, target);
                const auto* fit = ResolveEquippedModelFit();
                BeltTetherReleaseState rel{
                    .strapOutRad = kDefaultStowClipStrapOutRad,
                    .strapTanRad = liveLayout.SideSign() * kDefaultStowClipStrapTanRad,
                    .helmOutRad = kDefaultStowClipOutRad,
                    .helmTanRad = liveLayout.SideSign() * kDefaultStowClipTanRad,
                    .helmTwistRad = liveLayout.SideSign() * kDefaultStowClipTwistRad,
                };
                std::optional<TetherVelocity> measuredVel;
                if (liveLayout.leftClip != m_leftHand) {
                    // A side change during the scene must not drag the shell through the suit.
                    rel = { .strapOutRad = liveLayout.loadedRestOutRad };
                } else if (source) {
                    rel = DecomposeBeltTetherRelease(liveLayout, PlacementFromTransform(*source), fit);
                    // Derive true C1 angular velocity from the live carried-helmet approach history.
                    const TetherApproachSample* refSample = nullptr;
                    auto dtOf = [&](const TetherApproachSample& s) {
                        return static_cast<float>(nowSeconds - s.time);
                    };
                    if (m_tetherApproachCurr.valid && dtOf(m_tetherApproachCurr) >= 0.012F && dtOf(m_tetherApproachCurr) <= 0.120F) {
                        refSample = &m_tetherApproachCurr;
                    } else if (m_tetherApproachPrev.valid && dtOf(m_tetherApproachPrev) >= 0.012F && dtOf(m_tetherApproachPrev) <= 0.140F) {
                        refSample = &m_tetherApproachPrev;
                    }
                    if (refSample) {
                        const float invDt = 1.0F / dtOf(*refSample);
                        measuredVel = TetherVelocity{
                            .strapOut = (rel.strapOutRad - refSample->pose.strapOutRad) * invDt,
                            .strapTan = (rel.strapTanRad - refSample->pose.strapTanRad) * invDt,
                            .helmOut = (rel.helmOutRad - refSample->pose.helmOutRad) * invDt,
                            .helmTan = (rel.helmTanRad - refSample->pose.helmTanRad) * invDt,
                            .helmTwist = (rel.helmTwistRad - refSample->pose.helmTwistRad) * invDt,
                        };
                    }
                }
                m_tetherStrapTrack = TetherStrapTrackMode::None;
                m_tetherApproachPrev = {};
                m_tetherApproachCurr = {};
                m_tetherPendulum.BeginReleaseDrop(
                    rel.strapOutRad, rel.strapTanRad, rel.helmOutRad, rel.helmTanRad, rel.helmTwistRad,
                    measuredVel ? &*measuredVel : nullptr, liveLayout.leftClip);
                if (!m_actor) {
                    ControllerHaptics::TriggerPlayerCue(HapticCue::CarabinerSnap);
                }
                m_tetherReleaseOffsetInHips = rel.residualOffsetInHips;
                m_tetherReleaseStarted = nowSeconds;
                m_tetherReleaseActive = true;
                m_tetherWasLoaded = true;
                const auto pose = m_tetherPendulum.Pose();
                if (m_tether && m_tetherPivot && m_tetherLocation == ProxyLocation::Stow && root) {
                    (void)SyncTetherVisualSubtree(root, liveLayout, pose.strapOutRad, pose.strapTanRad);
                    m_tetherAnchorDirty = false;
                    m_tetherVisualSynced = false;
                }
                auto placement = EvaluateTetheredHelmetInHips(liveLayout, pose, fit);
                for (std::size_t i = 0; i < 3; ++i) placement.translation[i] += m_tetherReleaseOffsetInHips[i];
                m_proxy->local = TransformFromPlacement(placement);
                (void)RefreshProxyVisual();
                m_tetherProxySynced = false;
                m_tetherSleepRefValid = false;
                CancelStowHandoff();
                REX::DEBUG("[Proxy] tether C1 catch strap=({:+.1f},{:+.1f})deg helm=({:+.1f},{:+.1f},{:+.1f})deg vel={} res=({:+.1f},{:+.1f},{:+.1f})mm",
                    rel.strapOutRad * (180.0F / std::numbers::pi_v<float>),
                    rel.strapTanRad * (180.0F / std::numbers::pi_v<float>),
                    rel.helmOutRad * (180.0F / std::numbers::pi_v<float>),
                    rel.helmTanRad * (180.0F / std::numbers::pi_v<float>),
                    rel.helmTwistRad * (180.0F / std::numbers::pi_v<float>),
                    measuredVel ? "live" : "authored",
                    rel.residualOffsetInHips[0] * 1000.0F,
                    rel.residualOffsetInHips[1] * 1000.0F,
                    rel.residualOffsetInHips[2] * 1000.0F);
                return;
            }
            const auto targetTransform = m_proxy->local;
            if (source) {
                m_proxy->local = *source; // Includes the model fit; never apply it twice.
                if (!RefreshProxyVisual()) return;
            }
            const auto& origin = m_proxy->local;
            m_stowHandoffLerp = {
                .fromPos = origin.translate,
                .toPos = targetTransform.translate,
                .fromRot = RE::NiQuaternion{ origin.rotate }.Normalize(),
                .toRot = RE::NiQuaternion{ targetTransform.rotate }.Normalize(),
                .fromScale = origin.scale,
                .toScale = targetTransform.scale
            };
            m_stowHandoffStarted = nowSeconds;
            m_stowHandoffPhase = StowHandoffPhase::Active;
            return;
        }
        if (m_proxyLocation != ProxyLocation::Stow) {
            m_stowHandoffPhase = StowHandoffPhase::Pending;
            return;
        }

        const float elapsedMs = static_cast<float>((nowSeconds - m_stowHandoffStarted) * 1000.0);
        const float holdMs = static_cast<float>(profile.handoffHoldMs);
        const float settleMs = static_cast<float>(profile.handoffSettleMs);
        if (elapsedMs < holdMs) return;
        if (settleMs <= 0.0F || elapsedMs >= holdMs + settleMs) {
            CancelStowHandoff();
            AttachProxy(profile.stow, loading);
            return;
        }
        const float linear = (elapsedMs - holdMs) / settleMs;
        const float t = linear * linear * (3.0F - 2.0F * linear);
        auto& local = m_proxy->local;
        local.translate = m_stowHandoffLerp.fromPos * (1.0F - t) + m_stowHandoffLerp.toPos * t;
        RE::NiQuaternion::Slerp(m_stowHandoffLerp.fromRot, m_stowHandoffLerp.toRot, t).Normalize().ToMatrix(local.rotate);
        local.scale = std::lerp(m_stowHandoffLerp.fromScale, m_stowHandoffLerp.toScale, t);
        RefreshProxyVisual();
    }

    void StarfieldRuntime::CancelPickupBlend()
    {
        m_pickupBlend = {};
        m_pickupBlendRigCache.Reset();
    }

    void StarfieldRuntime::BeginPickupBlend(const RE::NiPointer<RE::NiAVObject>& prop,
                                            const RE::NiPointer<RE::NiAVObject>& root,
                                            const RE::NiTransform& targetLocal)
    {
        if (!prop || !root || !prop->parent || !m_proxy || m_proxyLocation != ProxyLocation::Stow ||
            !m_stowedHelmetDesired || m_tetherLayout.leftClip != m_leftHand || !UseBeltTetherFor(m_proxyHelmetForm)) {
            return;
        }
        const auto captured = RelativeHelmetPlacement(
            PlacementFromTransform(m_proxy->world),
            PlacementFromTransform(prop->parent->world));
        if (!captured) return;
        const auto from = TransformFromPlacement(*captured);
        const float dx = from.translate.x - targetLocal.translate.x;
        const float dy = from.translate.y - targetLocal.translate.y;
        const float dz = from.translate.z - targetLocal.translate.z;
        const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (!std::isfinite(dist) || dist <= 0.002F || dist >= 0.20F) return;

        m_pickupBlend = PickupBlend{
            .prop = prop,
            .parent = RE::NiPointer<RE::NiAVObject>{ prop->parent },
            .lerp = {
                .fromPos = from.translate,
                .toPos = targetLocal.translate,
                .fromRot = RE::NiQuaternion{ from.rotate }.Normalize(),
                .toRot = RE::NiQuaternion{ targetLocal.rotate }.Normalize(),
                .fromScale = from.scale,
                .toScale = targetLocal.scale
            },
            .started = Util::NowSeconds(),
            .active = true
        };
        m_pickupBlendRigCache.Reset();
        prop->local = from;
        (void)Util::UpdateOwnedVisual(prop.get(), root.get(), &m_pickupBlendRigCache);
    }

    void StarfieldRuntime::TickPickupBlend(double nowSeconds, bool loading)
    {
        if (!m_pickupBlend.active) return;
        SP_PROFILE_SCOPE("Proxy.PickupBlend");
        if (loading || !m_sceneOwnership.Active() || !m_pickupBlend.prop || !m_pickupBlend.parent ||
            m_pickupBlend.prop->parent != m_pickupBlend.parent.get()) {
            CancelPickupBlend();
            return;
        }
        const auto root = ResolveActorRoot();
        if (!root) {
            CancelPickupBlend();
            return;
        }
        const float elapsedMs = static_cast<float>((nowSeconds - m_pickupBlend.started) * 1000.0);
        auto& local = m_pickupBlend.prop->local;
        if (elapsedMs >= kPickupBlendMs) {
            local.translate = m_pickupBlend.lerp.toPos;
            m_pickupBlend.lerp.toRot.ToMatrix(local.rotate);
            local.scale = m_pickupBlend.lerp.toScale;
            (void)Util::UpdateOwnedVisual(m_pickupBlend.prop.get(), root.get(), &m_pickupBlendRigCache);
            CancelPickupBlend();
            return;
        }
        const float u = std::clamp(elapsedMs / kPickupBlendMs, 0.0F, 1.0F);
        const float t = u * u * (3.0F - 2.0F * u);
        local.translate = m_pickupBlend.lerp.fromPos * (1.0F - t) + m_pickupBlend.lerp.toPos * t;
        RE::NiQuaternion::Slerp(m_pickupBlend.lerp.fromRot, m_pickupBlend.lerp.toRot, t).Normalize().ToMatrix(local.rotate);
        local.scale = std::lerp(m_pickupBlend.lerp.fromScale, m_pickupBlend.lerp.toScale, t);
        (void)Util::UpdateOwnedVisual(m_pickupBlend.prop.get(), root.get(), &m_pickupBlendRigCache);
    }

    void StarfieldRuntime::TickProxyMaintenance(double nowSeconds, bool loading)
    {
        TickPickupBlend(nowSeconds, loading);
        if (loading) ForgetProxyFailures();
        if ((m_proxy || m_tether || m_settings.ShowStowedHelmet()) && HelmetPresentationExcluded()) {
            m_stowedHelmetDesired = false;
            if (m_proxy || m_tether) DestroyProxy();
            return;
        }
        if (!m_proxy) {
            // Clone independently of actor 3D so loading can pay this cost as soon
            // as inventory is ready. Target lookup and topology attachment remain
            // staged on later game-thread ticks when a live root exists.
            if (m_tether && (!m_settings.ShowStowedHelmet() || !m_settings.UseBeltClip() || !EquippedHelmetCarriable())) {
                (void)DestroyTether();
            }
            if (!m_settings.ShowStowedHelmet()) return;
            const auto* standalone = ResolveStandaloneHelmet();
            const auto helmetForm = standalone ? standalone->formID : 0U;
            if (helmetForm != m_stowedRetryHelmetForm) {
                ResetStowRetry(helmetForm);
            }
            if (!helmetForm || !EquippedHelmetCarriable()) return;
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
        const auto helmetForm = StandaloneHelmetForm();
        if (helmetForm != m_proxyHelmetForm || m_proxyHelmetInstance.get() != m_equippedHelmetInstance.get()) {
            REX::DEBUG("[Proxy] invalidated by equipment change");
            DestroyProxy();
            ResetStowRetry(helmetForm);
            return;
        }
        if (m_proxyActorRoot && root.get() != m_proxyActorRoot.get()) {
            REX::DEBUG("[Proxy] invalidated by actor 3D change; retaining owned clone");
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
            if (m_stowHandoffPhase != StowHandoffPhase::Inactive) TickStowHandoff(nowSeconds, loading);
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
        else if (m_stowHandoffPhase != StowHandoffPhase::Inactive) TickStowHandoff(nowSeconds, loading);
        else if (m_proxyLocation != ProxyLocation::Stow) AttachStowedProxy(loading);
        else if (!loading && !m_sceneOwnership.Active()) {
            if (m_helmetModel.pending && m_completedFits != Grip::CompletedFits()) (void)ResolveEquippedModelFit();
            if (std::exchange(m_stowFitChanged, false) ||
                (m_tetherSuitDirty && !UseBeltTetherFor(m_proxyHelmetForm))) {
                // Tucked placements don't run RefreshTetherLayout on suit changes.
                m_tetherSuitDirty = UseBeltTetherFor(m_proxyHelmetForm);
                ApplyProxyTransform(ResolveProfile(m_proxyHelmetForm).stow);
                RefreshProxyVisual();
            }
        }

        TickBeltTether(root, nowSeconds, loading);
    }

    void StarfieldRuntime::TickBeltTether(const RE::NiPointer<RE::NiAVObject>& root, double nowSeconds, bool loading)
    {
        SP_PROFILE_SCOPE("Tether.Tick");
        const bool companionSuitHidden = m_actor && !m_suitShown;
        if (!root || !m_settings.UseBeltClip() || HelmetPresentationExcluded() || companionSuitHidden ||
            !UseBeltTetherFor(m_proxyHelmetForm)) {
            StashTether();
            m_tetherWasLoaded = false;
            return;
        }

        RefreshTetherLayout();
        if (m_tetherLocation != ProxyLocation::Stow) {
            (void)AttachTether(root, loading);
        }

        if (loading) {
            if (m_tetherAnchorDirty && m_tether && m_tetherLocation == ProxyLocation::Stow) {
                m_tether->local = TransformFromPlacement(m_tetherLayout.anchorInHips);
                Util::UpdateOwnedVisual(m_tether.get(), root.get(), &m_tetherRigCache);
                m_tetherAnchorDirty = false;
                m_tetherVisualSynced = false;
            }
            m_tetherHasTick = false;
            m_tetherSleepRefValid = false;
            return;
        }

        const bool handoffActive = m_stowHandoffPhase == StowHandoffPhase::Active && m_stowedHelmetDesired;
        const bool loaded = m_stowedHelmetDesired && m_proxyLocation == ProxyLocation::Stow && !handoffActive;
        auto* actor = GetActor();
        // Player's 3P belt carabiner is invisible in first-person view; pause simulation until 3P returns.
        if (!m_actor && actor && !handoffActive && m_tetherStrapTrack == TetherStrapTrackMode::None &&
            IsPlayerInFirstPersonView(actor)) {
            m_tetherHasTick = false;
            m_tetherAnchorDirty = true;
            m_tetherVisualSynced = false;
            m_tetherProxySynced = false;
            m_tetherSleepRefValid = false;
            m_tetherWasLoaded = loaded;
            return;
        }

        auto* hipsNode = ResolveProxyTarget(root, "C_Hips");
        if (!hipsNode) return;

        const auto actorLocPt = actor ? actor->data.location : RE::NiPoint3{};
        const std::array<float, 3> actorLocArr{ actorLocPt.x, actorLocPt.y, actorLocPt.z };
        const std::uint32_t envCell = (actor && actor->parentCell) ? actor->parentCell->formID : 0U;
        if (!m_tetherEnvValid || envCell != m_tetherEnvCell ||
            (nowSeconds - m_tetherEnvSampledAt) >= 0.50) {
            m_tetherEnvCache = SP_PROFILE_CALL("Tether.Environment", SampleTetherEnvironment(actor));
            m_tetherEnvCell = envCell;
            m_tetherEnvSampledAt = nowSeconds;
            m_tetherEnvValid = true;
        }
        const auto tetherEnv = m_tetherEnvCache;
        const auto hipsWorld = PlacementFromTransform(hipsNode->world);

        // Standing-idle fast-path (empty carabiner and settled stowed helmet): while the actor
        // stands still with a settled pendulum in gravity, skip LBS, pendulum stepping, and
        // scene-graph writes until real movement, posture/breathing drift, rotation, or a scene begins.
        if (!handoffActive && !m_tetherReleaseActive && !m_tetherLastReleaseActive && !m_tetherAnchorDirty &&
            m_tetherVisualSynced && (!loaded || m_tetherProxySynced) && m_tetherSleepRefValid &&
            m_tetherWasLoaded == loaded && m_tetherStrapTrack == TetherStrapTrackMode::None &&
            !m_appearanceSceneProp && tetherEnv.gravityG >= 0.05F && m_tetherPendulum.IsSettled() &&
            std::abs(tetherEnv.gravityG - m_tetherLastGravityG) <= 1e-2F) {
            const float locEpsSq = loaded ? (4e-3F * 4e-3F) : (8e-3F * 8e-3F);
            const float hipsPosEpsSq = loaded ? (5e-3F * 5e-3F) : (1.2e-2F * 1.2e-2F);
            const float hipsRotEps = loaded ? 4e-3F : 1.5e-2F;
            bool idle =
                DistSq3(actorLocArr, m_tetherLastActorLoc) <= locEpsSq &&
                DistSq3(hipsWorld.translation, m_tetherLastHipsPos) <= hipsPosEpsSq &&
                RotationsClose(hipsWorld.rotation, m_tetherLastHipsRot, hipsRotEps);
            if (idle && loaded) {
                for (std::size_t i = 1; i < kBeltSkinBoneCount; ++i) {
                    if (m_tetherLayout.beltSkinWeights[i] <= 1e-4F) continue;
                    const auto* bone = ResolveTetherBone(*root, static_cast<BeltSkinBone>(i));
                    if (!bone) {
                        if (m_tetherLastSkinValid[i]) {
                            idle = false;
                            break;
                        }
                        continue;
                    }
                    const auto boneWorld = PlacementFromTransform(bone->world);
                    if (!m_tetherLastSkinValid[i] ||
                        DistSq3(boneWorld.translation, m_tetherLastSkinPos[i]) > hipsPosEpsSq ||
                        !RotationsClose(boneWorld.rotation, m_tetherLastSkinRot[i], hipsRotEps)) {
                        idle = false;
                        break;
                    }
                }
                if (idle) {
                    if (const auto* thigh = ResolveTetherBone(*root, m_tetherLayout.StrideBone())) {
                        const auto thighWorld = PlacementFromTransform(thigh->world);
                        const std::array<float, 3> axis{ thighWorld.rotation[0], thighWorld.rotation[3], thighWorld.rotation[6] };
                        if (!m_tetherLastThighAxisValid || DistSq3(axis, m_tetherLastThighAxis) > (6e-3F * 6e-3F)) {
                            idle = false;
                        }
                    } else if (m_tetherLastThighAxisValid) {
                        idle = false;
                    }
                }
            }
            if (idle) {
                m_tetherLastTick = nowSeconds;
                m_tetherHasTick = true;
                return;
            }
        }

        // Evaluate live multi-bone LBS belt anchor in C_Hips local space so SP_BeltClip stays
        // riveted to the deforming spacesuit belt while C_Hips and C_Spine move independently.
        const auto liveLayout = ResolveLiveTetherLayout(root, hipsNode);

        float dt = 1.0F / 60.0F;
        if (m_tetherHasTick) {
            dt = static_cast<float>(nowSeconds - m_tetherLastTick);
        }
        m_tetherLastTick = nowSeconds;
        m_tetherHasTick = true;

        const auto anchorWorld = ComposePlacement(hipsWorld, liveLayout.anchorInHips);
        const auto& ar = anchorWorld.rotation;
        const auto& po = liveLayout.pivotOriginInAnchor;
        // Combine actor->data.location (true world meters, immune to Starfield's camera-relative
        // floating origin) with the bone's actor-local offset from root so running, stopping,
        // jumping and landing all drive true inertial acceleration.
        const auto actorLoc = actorLocPt;
        const std::array<float, 3> hipsRelRoot{
            hipsNode->world.translate.x - root->world.translate.x,
            hipsNode->world.translate.y - root->world.translate.y,
            hipsNode->world.translate.z - root->world.translate.z,
        };
        const std::array<float, 3> anchorOffsetInHips = {
            anchorWorld.translation[0] - hipsWorld.translation[0],
            anchorWorld.translation[1] - hipsWorld.translation[1],
            anchorWorld.translation[2] - hipsWorld.translation[2],
        };
        const std::array<float, 3> pivotWorldPos{
            actorLoc.x + hipsRelRoot[0] + anchorOffsetInHips[0] + anchorWorld.scale * (ar[0] * po[0] + ar[1] * po[1] + ar[2] * po[2]),
            actorLoc.y + hipsRelRoot[1] + anchorOffsetInHips[1] + anchorWorld.scale * (ar[3] * po[0] + ar[4] * po[1] + ar[5] * po[2]),
            actorLoc.z + hipsRelRoot[2] + anchorOffsetInHips[2] + anchorWorld.scale * (ar[6] * po[0] + ar[7] * po[1] + ar[8] * po[2]),
        };

        // The stride impulse comes from the leg directly beneath the clip.
        float thighRearward = 0.0F;
        float thighForward = 0.0F;
        if (const auto* thigh = ResolveTetherBone(*root, liveLayout.StrideBone())) {
            const auto thighWorld = PlacementFromTransform(thigh->world);
            // Both thigh bones point down to the knee along their +X axis.
            const float tx = thighWorld.rotation[0];
            const float ty = thighWorld.rotation[3];
            const float tz = thighWorld.rotation[6];
            // Project into the clip's outward and tangent axes.
            const float dotOut = tx * ar[0] + ty * ar[3] + tz * ar[6];
            const float dotTan = tx * ar[1] + ty * ar[4] + tz * ar[7];
            thighRearward = std::clamp(dotOut - 0.06F, 0.0F, 0.70F);
            thighForward = std::clamp(dotTan, -0.70F, 0.70F);
        }

        if (!loaded) m_tetherReleaseActive = false;

        TetherPose pose = m_tetherPendulum.Pose();
        bool holdingRelease = false;
        float releaseSeatWeight = 0.0F;
        if (loaded && m_tetherReleaseActive) {
            const float relMs = static_cast<float>((nowSeconds - m_tetherReleaseStarted) * 1000.0);
            if (relMs < kTetherReleaseHoldMs) {
                holdingRelease = true;
                releaseSeatWeight = 1.0F;
            } else if (relMs < kTetherReleaseHoldMs + kTetherReleaseSeatMs) {
                const float u = std::clamp((relMs - kTetherReleaseHoldMs) / kTetherReleaseSeatMs, 0.0F, 1.0F);
                releaseSeatWeight = 1.0F - u * u * (3.0F - 2.0F * u);
            } else {
                m_tetherReleaseActive = false;
            }
        }

        struct LiveCarriedSample
        {
            ModelPlacement localInHips{};
            BeltTetherStrapSolve strap{};
            const HelmetModelFit* fit{};
        };
        const auto sampleLiveCarried = [&]() -> std::optional<LiveCarriedSample> {
            if (liveLayout.leftClip != m_leftHand || !actor || !m_osf || !m_sceneOwnership.Owns(m_osf->GetSceneForActor(const_cast<RE::Actor*>(actor))) ||
                m_activeFirstPersonScene || !m_appearanceSceneProp) {
                return std::nullopt;
            }
            auto* carrier = ThirdPersonCarrier(root);
            if (!carrier || m_appearanceSceneProp->parent != carrier) return std::nullopt;
            const auto local = RelativeHelmetPlacement(
                PlacementFromTransform(m_appearanceSceneProp->world),
                PlacementFromTransform(hipsNode->world));
            if (!local) return std::nullopt;
            const auto* fit = ResolveEquippedModelFit();
            const float minOut = m_tetherStrapTrack == TetherStrapTrackMode::UnstowPull
                ? liveLayout.loadedRestOutRad
                : liveLayout.emptyRestOutRad;
            const auto solved = SolveBeltTetherStrapToHook(liveLayout, *local, fit, minOut);
            if (!solved.valid) return std::nullopt;
            return LiveCarriedSample{ *local, solved, fit };
        };

        if (handoffActive) {
            const auto& profile = ResolveProfile(m_proxyHelmetForm);
            const float elapsedMs = static_cast<float>((nowSeconds - m_stowHandoffStarted) * 1000.0);
            const float totalMs = std::max(1.0F, static_cast<float>(profile.handoffHoldMs + profile.handoffSettleMs));
            const float u = std::clamp(elapsedMs / totalMs, 0.0F, 1.0F);
            const float s = u * u * (3.0F - 2.0F * u);
            pose = {};
            pose.strapOutRad = std::lerp(liveLayout.emptyRestOutRad, liveLayout.loadedRestOutRad, s);
            m_tetherPendulum.Reset(pose.strapOutRad);
            m_tetherSleepRefValid = false;
        } else if (holdingRelease) {
            pose = m_tetherPendulum.Pose();
            m_tetherSleepRefValid = false;
        } else if (!loaded && m_tetherStrapTrack == TetherStrapTrackMode::UnstowPull) {
            // Unstow F11..F21: keep the carabiner locked to the moving helmet's chin-collar hook
            // as the player pulls it forward-outward before fly-through unclip at F21.
            if (const auto carried = sampleLiveCarried()) {
                m_tetherPendulum.SetDrivenStrap(carried->strap.strapOutRad, carried->strap.strapTanRad, liveLayout.leftClip);
            }
            pose = m_tetherPendulum.Pose();
            m_tetherSleepRefValid = false;
        } else {
            if (loaded) {
                m_tetherStrapTrack = TetherStrapTrackMode::None;
                m_tetherApproachPrev = {};
                m_tetherApproachCurr = {};
                if (!m_tetherWasLoaded) {
                    m_tetherPendulum.Reset(liveLayout.loadedRestOutRad);
                    m_tetherPendulum.KickReleaseImpulse();
                    m_tetherSleepRefValid = false;
                }
            } else if (m_tetherWasLoaded) {
                const auto cur = m_tetherPendulum.Pose();
                m_tetherPendulum.BeginEmptyRelease(cur.strapOutRad, cur.strapTanRad, liveLayout.leftClip);
                m_tetherSleepRefValid = false;
            }
            const float minOut = loaded ? liveLayout.loadedRestOutRad : liveLayout.emptyRestOutRad;
            bool skipPendulum = false;
            if (m_tetherSleepRefValid && m_tetherPendulum.IsSettled() && tetherEnv.gravityG >= 0.05F &&
                m_tetherWasLoaded == loaded && (loaded || !m_appearanceSceneProp)) {
                const float locEpsSq = loaded ? (4e-3F * 4e-3F) : (8e-3F * 8e-3F);
                const float pivotEpsSq = loaded ? (5e-3F * 5e-3F) : (1.2e-2F * 1.2e-2F);
                const float rotEps = loaded ? 4e-3F : 1.5e-2F;
                if (DistSq3(actorLocArr, m_tetherLastActorLoc) <= locEpsSq &&
                    DistSq3(pivotWorldPos, m_tetherLastPivotPos) <= pivotEpsSq &&
                    std::abs(thighRearward - m_tetherLastThighRear) <= 6e-3F &&
                    std::abs(thighForward - m_tetherLastThighFwd) <= 6e-3F &&
                    std::abs(minOut - m_tetherLastMinOut) <= 1e-3F &&
                    std::abs(tetherEnv.gravityG - m_tetherLastGravityG) <= 1e-2F &&
                    RotationsClose(anchorWorld.rotation, m_tetherLastAnchorRot, rotEps)) {
                    skipPendulum = true;
                }
            }
            if (!skipPendulum) {
                SP_PROFILE_CALL("Tether.PendulumStep",
                    m_tetherPendulum.Step(dt, anchorWorld.rotation, pivotWorldPos, minOut, loaded, thighRearward, {}, thighForward, tetherEnv));
                m_tetherLastActorLoc = actorLocArr;
                m_tetherLastHipsPos = hipsWorld.translation;
                m_tetherLastHipsRot = hipsWorld.rotation;
                m_tetherLastPivotPos = pivotWorldPos;
                m_tetherLastAnchorRot = anchorWorld.rotation;
                m_tetherLastThighRear = thighRearward;
                m_tetherLastThighFwd = thighForward;
                m_tetherLastMinOut = minOut;
                m_tetherLastGravityG = tetherEnv.gravityG;
                m_tetherLastSkinValid.fill(false);
                for (std::size_t i = 1; i < kBeltSkinBoneCount; ++i) {
                    if (m_tetherLayout.beltSkinWeights[i] <= 1e-4F) continue;
                    if (const auto* bone = ResolveTetherBone(*root, static_cast<BeltSkinBone>(i))) {
                        const auto boneWorld = PlacementFromTransform(bone->world);
                        m_tetherLastSkinPos[i] = boneWorld.translation;
                        m_tetherLastSkinRot[i] = boneWorld.rotation;
                        m_tetherLastSkinValid[i] = true;
                    }
                }
                if (const auto* thigh = ResolveTetherBone(*root, liveLayout.StrideBone())) {
                    const auto thighWorld = PlacementFromTransform(thigh->world);
                    m_tetherLastThighAxis = { thighWorld.rotation[0], thighWorld.rotation[3], thighWorld.rotation[6] };
                    m_tetherLastThighAxisValid = true;
                } else {
                    m_tetherLastThighAxisValid = false;
                }
                m_tetherSleepRefValid = true;
            }
            pose = m_tetherPendulum.Pose();

            if (!loaded && (m_appearanceSceneProp || m_tetherStrapTrack != TetherStrapTrackMode::None || m_tetherApproachCurr.valid)) {
                const auto carried = sampleLiveCarried();
                if (m_tetherStrapTrack == TetherStrapTrackMode::PostUnclip) {
                    if (!carried || carried->strap.cradleGapM > 0.140F) {
                        m_tetherStrapTrack = TetherStrapTrackMode::None;
                    }
                } else if (carried && carried->strap.cradleGapM < 0.090F) {
                    // Record live carried 2-link pose on final approach so F16 stow.handoff
                    // inherits exact C1 linear & angular momentum into TetherPendulum.
                    const bool pushSample = !m_tetherApproachCurr.valid ||
                        (nowSeconds - m_tetherApproachCurr.time) >= 0.010;
                    if (pushSample) {
                        m_tetherApproachPrev = m_tetherApproachCurr;
                        m_tetherApproachCurr = {
                            DecomposeBeltTetherRelease(liveLayout, carried->localInHips, carried->fit),
                            nowSeconds,
                            true,
                        };
                    }
                    // Contact-driven carabiner deflection: hangs completely still at rest until
                    // the chin-collar rim physically reaches the carabiner gate (< 48 mm).
                    if (carried->strap.cradleGapM < 0.048F) {
                        const float u = std::clamp((0.048F - carried->strap.cradleGapM) / 0.046F, 0.0F, 1.0F);
                        const float w = u * u * (3.0F - 2.0F * u);
                        pose.strapOutRad = std::lerp(pose.strapOutRad, carried->strap.strapOutRad, w);
                        pose.strapTanRad = std::lerp(pose.strapTanRad, carried->strap.strapTanRad, w);
                        m_tetherSleepRefValid = false;
                    }
                } else {
                    m_tetherApproachPrev = {};
                    m_tetherApproachCurr = {};
                }
            }
        }
        m_tetherWasLoaded = loaded;

        const float anchorPosEps = loaded ? 3e-4F : 1.5e-3F;
        const float anchorRotEps = loaded ? 6e-4F : 4e-3F;
        const float strapEps = loaded ? 8e-4F : 3e-3F;
        const bool anchorChanged = !m_tetherVisualSynced || m_tetherAnchorDirty ||
            !PlacementsClose(liveLayout.anchorInHips, m_tetherLastWrittenAnchor, anchorPosEps, anchorRotEps);
        if (m_tether && m_tetherPivot && m_tetherLocation == ProxyLocation::Stow) {
            const bool strapChanged = !m_tetherVisualSynced ||
                std::abs(pose.strapOutRad - m_tetherLastStrapOut) > strapEps ||
                std::abs(pose.strapTanRad - m_tetherLastStrapTan) > strapEps;
            if (anchorChanged || strapChanged) {
                SP_PROFILE_SCOPE("Tether.SceneGraphWrite");
                if (SyncTetherVisualSubtree(root, liveLayout, pose.strapOutRad, pose.strapTanRad)) {
                    m_tetherVisualSynced = true;
                    m_tetherLastWrittenAnchor = liveLayout.anchorInHips;
                    m_tetherLastStrapOut = pose.strapOutRad;
                    m_tetherLastStrapTan = pose.strapTanRad;
                }
                m_tetherAnchorDirty = false;
            }
        }

        if (loaded && m_proxy) {
            const bool releaseChanging = releaseSeatWeight > 0.0F || m_tetherLastReleaseActive;
            const bool proxyDirty = !m_tetherProxySynced || anchorChanged || releaseChanging ||
                !PosesClose(pose, m_tetherLastWrittenPose);
            if (proxyDirty) {
                SP_PROFILE_SCOPE("Tether.HelmetTransform");
                const auto* fit = ResolveEquippedModelFit();
                auto placement = EvaluateTetheredHelmetInHips(liveLayout, pose, fit);
                if (releaseSeatWeight > 0.0F) {
                    for (std::size_t i = 0; i < 3; ++i) {
                        placement.translation[i] += releaseSeatWeight * m_tetherReleaseOffsetInHips[i];
                    }
                }
                m_proxy->local = TransformFromPlacement(placement);
                if (RefreshProxyVisual()) {
                    m_tetherProxySynced = true;
                    m_tetherLastWrittenPose = pose;
                    m_tetherLastReleaseActive = releaseSeatWeight > 0.0F;
                }
            }
        } else {
            m_tetherProxySynced = false;
            m_tetherLastReleaseActive = false;
        }
    }

    void StarfieldRuntime::LogHelmetDiagnostics() const
    {
        REX::INFO("[Presentation {:08X}] visual={} vanillaMask={:#x} override={} suitShown={} vanillaSealed={} canHide={} atmosphereSafe={} airlockInterior={} excluded={} integrated={}",
            ActorFormID(), SealedName(VisualSealed()), m_vanillaMask, HelmetMaskOverrideName(m_activeOverride),
            m_suitShown, m_vanillaSealed.value_or(true), CanHideHelmet(), AtmosphereSafe(), HasAirlockInteriorKeyword(),
            HelmetPresentationExcluded(), EquippedIntegratedSuit());
        REX::INFO("[Hair] diagnostic: fade alpha={:.2f} scalp targets={}", m_hairVisibility.Alpha(), m_hairVisibility.TargetCount());
        std::size_t equippedArmorCount{};
        if (auto* actor = GetActor()) {
            if (auto* process = actor->currentProcess; process && process->middleHigh) {
                auto& middle = *process->middleHigh;
                const auto current = middle.currentFurniture.get();
                const auto occupied = middle.occupiedFurniture.get();
                REX::INFO("[Availability {:08X}] state2={:#x} currentFurniture={:08X} ref={:08X} base='{}' occupiedFurniture={:08X} ref={:08X} base='{}'",
                    actor->formID, actor->actorState2, middle.currentFurniture.get_handle(), current ? current->formID : 0,
                    current && current->GetBaseObject() ? SafeStr(current->GetBaseObject()->GetFormEditorID()) : "",
                    middle.occupiedFurniture.get_handle(), occupied ? occupied->formID : 0,
                    occupied && occupied->GetBaseObject() ? SafeStr(occupied->GetBaseObject()->GetFormEditorID()) : "");
            }
            actor->ForEachEquippedItem([&](const RE::BGSInventoryItem& item) {
                if (auto* armor = item.object ? item.object->As<RE::TESObjectARMO>() : nullptr) {
                    ++equippedArmorCount;
                    REX::INFO("[Proxy] diagnostic: equipped ARMO {:08X} '{}', base slots {:#010x}, addon slots {:#010x}, helmet keyword {}, body keyword {}, ground='{}'",
                        armor->formID, SafeStr(armor->GetFormEditorID()), armor->bipedModelData.bipedObjectSlots, AddonSlots(*armor),
                        HasHelmetKeyword(*armor), HasSpacesuitBodyKeyword(*armor), SafeStr(armor->worldModels[0].model.c_str()));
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
        REX::INFO("[Proxy] diagnostic: helmet {:08X} '{}', slots {:#010x}, {} {} profile", helmet->formID, SafeStr(helmet->GetFormEditorID()),
            helmet->bipedModelData.bipedObjectSlots, s_resolvedProfiles.contains(helmet->formID) ? "custom" : "fallback",
            HelmetProfileSet::KindName(profile.kind));
        LogAttachment("stow node", profile.stow);
        const auto* fit = ResolveEquippedModelFit();
        const std::string_view alignmentLabel = fit ? fit->id
            : m_helmetModel.worn ? std::string_view{ "worn shell" }
            : m_equippedSkinnedGround ? std::string_view{ "none (skinned ground model)" }
            : std::string_view{ "none (profile placement)" };
        REX::INFO("[Proxy] model alignment: {}; ground='{}'; explicit hip placement={}",
            alignmentLabel, helmet->worldModels[0].model.c_str(),
            s_resolvedProfiles.contains(helmet->formID));
        for (const auto& entry : helmet->modelArray) {
            if (const auto* addon = entry.armorAddon) {
                REX::INFO("[Proxy] ARMA {:08X} '{}' slots {:#010x}; model[0]='{}', model[1]='{}'", addon->formID, SafeStr(addon->GetFormEditorID()),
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
        REX::INFO("[Proxy] diagnostic: proxy={} location={} desiredVisible={} cachedTarget='{}' collision={}",
            m_proxy ? "present" : "absent",
            kLocationNames[static_cast<std::size_t>(m_proxyLocation)], m_stowedHelmetDesired, m_proxyTargetName,
            (m_proxy && m_proxy->collisionObject) ? "present" : "absent");
        if (UseBeltTetherFor(helmet->formID)) {
            constexpr float kRadToDeg = 180.0F / 3.14159265F;
            const auto p = m_tetherPendulum.Pose();
            const auto env = SampleTetherEnvironment(GetActor());
            REX::INFO("[Proxy] belt tether: visual={} location={} suit={:08X} loadedRest={:.1f}deg strap=({:.1f},{:.1f})deg helm=({:.1f},{:.1f},{:.1f})deg g={:.3f}",
                m_tether ? "present" : (m_tetherLoadFailed ? "failed" : "absent"),
                kLocationNames[static_cast<std::size_t>(m_tetherLocation)], m_tetherSuitForm,
                m_tetherLayout.loadedRestOutRad * kRadToDeg,
                p.strapOutRad * kRadToDeg, p.strapTanRad * kRadToDeg,
                p.helmOutRad * kRadToDeg, p.helmTanRad * kRadToDeg, p.helmTwistRad * kRadToDeg,
                env.gravityG);
        }
        if (!m_proxy) return;

        auto* parent = m_proxy->parent;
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

    void StarfieldRuntime::FillTelemetrySnapshot(
        const Status& status, Telemetry::RuntimeSnapshot& out, const RE::BGSModelNode*& outModel) const
    {
        out = {};
        outModel = nullptr;
        out.phase = EnumName(status.phase, kPhaseNames);
        constexpr std::array kCarrierNames{ "Head", "Hand", "Hip" };
        const auto carrierIdx = static_cast<std::size_t>(status.carrier);
        out.carrier = carrierIdx < kCarrierNames.size() ? kCarrierNames[carrierIdx] : "?";
        out.holding = status.holdingHelmet;
        out.redirecting = status.redirecting;
        const std::int32_t handle = status.OwnedSceneHandle();
        out.sceneHandle = handle;
        out.nodeId = m_activeNodeId;
        out.visualSealed = VisualSealed();

        constexpr std::array kLocationNames{ "detached", "stow", "stashed" };
        out.proxyLoc = kLocationNames[static_cast<std::size_t>(m_proxyLocation)];
        constexpr std::array kTetherTrackNames{ "none", "unstow_pull", "post_unclip" };
        out.tetherTrack = kTetherTrackNames[static_cast<std::size_t>(m_tetherStrapTrack)];
        out.pickupBlend = m_pickupBlend.active;
        constexpr std::array kHandoffNames{ "inactive", "pending", "active" };
        out.stowHandoff = kHandoffNames[static_cast<std::size_t>(m_stowHandoffPhase)];
        out.camera1P = m_activeFirstPersonScene;

        constexpr float kRadToDeg = 180.0F / std::numbers::pi_v<float>;
        const auto tpose = m_tetherPendulum.Pose();
        out.tetherStrapOutDeg = tpose.strapOutRad * kRadToDeg;
        out.tetherStrapTanDeg = tpose.strapTanRad * kRadToDeg;
        out.tetherHelmOutDeg = tpose.helmOutRad * kRadToDeg;
        out.tetherHelmTanDeg = tpose.helmTanRad * kRadToDeg;
        out.tetherHelmTwistDeg = tpose.helmTwistRad * kRadToDeg;

        if (handle) {
            if (const auto* engine = EngineAPI(); engine && engine->ReadScenePlayback) {
                OSF::API::ScenePlaybackTime pb{};
                if (engine->ReadScenePlayback(handle, &pb)) {
                    out.clipTimeSec = pb.time;
                    out.clipFrame = pb.time * 30.0F;
                    out.clipDurationSec = pb.duration;
                    out.clipSpeed = pb.speed;
                }
            }
        }

        const auto root = ResolveActorRoot();
        if (auto* fade = root ? root->GetAsFadeNode() : nullptr) {
            outModel = fade->bgsModelNode.get();
        }
        static_assert(sizeof(RE::NiTransform) == 16 * sizeof(float));

        // Check the active carrier directly so attach/destroy is exact.
        if (root) {
            if (auto* carrier = ThirdPersonCarrier(root)) {
                RE::NiAVObject* liveProp = nullptr;
                if (m_appearanceSceneProp && m_appearanceSceneProp->parent == carrier) {
                    liveProp = m_appearanceSceneProp.get();
                } else if (auto* carrierNode = carrier->GetAsNiNode(); carrierNode && carrierNode->children) {
                    for (std::uint16_t i = 0; i < carrierNode->childrenSize; ++i) {
                        auto* child = carrierNode->children[i];
                        if (!child) continue;
                        const char* n = child->name.c_str();
                        if (n && std::string_view{ n } == "OSF_SceneProp") {
                            liveProp = child;
                            break;
                        }
                    }
                }
                if (liveProp && (liveProp->flags & 1ULL) == 0ULL && liveProp->local.scale > 0.01F) {
                    out.propVisible = true;
                    out.propScale = liveProp->local.scale;
                    std::memcpy(out.propLocal.data(), &liveProp->local, sizeof(RE::NiTransform));
                }
            }
        }

        if (m_proxy && m_proxyLocation == ProxyLocation::Stow && m_proxy->parent &&
            (m_proxy->flags & 1ULL) == 0ULL && m_proxy->local.scale > 0.01F) {
            out.proxyVisible = true;
            out.proxyScale = m_proxy->local.scale;
            std::memcpy(out.proxyLocal.data(), &m_proxy->local, sizeof(RE::NiTransform));
        }

        if (m_tether && m_tetherPivot && m_tetherLocation == ProxyLocation::Stow && m_tether->parent &&
            (m_tether->flags & 1ULL) == 0ULL && m_tether->local.scale > 0.01F) {
            out.tetherVisible = true;
            std::memcpy(out.tetherLocal.data(), &m_tether->local, sizeof(RE::NiTransform));
            std::memcpy(out.tetherPivotLocal.data(), &m_tetherPivot->local, sizeof(RE::NiTransform));
            out.tetherCradleInPivot = {
                m_tetherLayout.cradleInPivot[0],
                m_tetherLayout.cradleInPivot[1],
                m_tetherLayout.cradleInPivot[2]
            };
        }
    }
}
