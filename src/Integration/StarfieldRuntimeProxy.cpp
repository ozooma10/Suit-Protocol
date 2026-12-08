#include "Integration/StarfieldRuntime.h"
#include "Integration/StarfieldRuntimeDetail.h"
#include "Integration/HelmetGripRuntime.h"
#include "Core/HelmetScenes.h"
#include "Integration/PluginPaths.h"
#include "Integration/PapyrusDispatch.h"
#include "Integration/PresentationPersistence.h"
#include "Integration/HelmetAppearance.h"
#include "Integration/HelmetModelSelection.h"
#include "Integration/CompanionApparel.h"
#include "Integration/OSFEngineAPI.h"

#include "RE/B/BSScriptUtil.h"
#include "RE/S/Script.h"
#include "Util/FrameProfiler.h"
#include "Util/SceneGraph.h"

#include <bit>
#include "Core/Types.h"

namespace SuitProtocol
{
    namespace
    {
        using namespace RuntimeDetail;

        // Hidden-stow scale: sub-pixel at any distance, but far enough from
        // zero that nothing in the engine divides by a degenerate scale.
        constexpr float kStashedProxyScale = 0.0001F;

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

        ModelPlacement PlacementFromTransform(const RE::NiTransform& transform)
        {
            const auto& r = transform.rotate;
            const auto& t = transform.translate;
            // Engine storage is transposed relative to column-vector math.
            // Read it with the exact inverse mapping of TransformFromPlacement.
            return { { r[0].x, r[1].x, r[2].x, r[0].y, r[1].y, r[2].y, r[0].z, r[1].z, r[2].z },
                { t.x, t.y, t.z }, transform.scale };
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
            REX::INFO("[Proxy] no '{}'; using the built-in placement", file.string());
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
        m_equippedHelmetForm.reset();
        m_equippedProfile = nullptr;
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

    void StarfieldRuntime::ApplyProxyTransform(const ProxyAttachment& attachment)
    {
        // Explicit per-form profiles contain final, user-fitted hip placements.
        // Only inherited Constellation placements receive the built-in delta
        // and automatic bulky-helmet hip clearance.
        const bool inherited = !s_resolvedProfiles.contains(m_proxyHelmetForm) && m_proxyHelmetForm == EquippedHelmetForm();
        const auto* fit = inherited ? ResolveEquippedModelFit() : nullptr;
        ProxyAttachment adjusted = attachment;
        if (inherited) {
            if (const auto shift = Grip::HipClearanceOffset(ResolveStandaloneHelmet(), fit)) {
                for (std::size_t i = 0; i < 3; ++i) adjusted.position[i] += (*shift)[i];
            }
        }
        ApplyTransform(*m_proxy, adjusted, fit);
    }

    bool StarfieldRuntime::EnsureProxy(bool loading)
    {
        if (!m_settings.helmetProxyEnabled) return false;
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
        bool cloned{};
        auto& profiler = FrameProfiler::Get();
        const FrameProfiler::ZoneDelta cloneTime{ profiler, PerfZone::ProxyClone };
        const FrameProfiler::ZoneDelta nativeTime{ profiler, PerfZone::ProxyCloneNative };
        {
            // Clone3D can synchronously touch model data, making it the prime
            // hitch suspect on the seal/unseal edge.
            FrameProfiler::Scope scope{ PerfZone::ProxyClone };
            cloned = Util::CreateEquippedHelmetVisual(helmet, clone);
        }
        if (!cloned) {
            REX::WARN("[Proxy] helmet {:08X} Clone3D produced no visual", helmet->formID);
            NoteProxyFailure(helmet->formID, loading);
            return false;
        }
        clone->name = "SuitProtocol_HelmetProxy";
        (void)ResolveEquippedModelFit();
        if (!m_equippedModelFitDisabled && !ApplyHelmetAppearance(clone.get(), helmet, m_equippedHelmetInstance.get())) {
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
        if (Util::UpdateOwnedVisual(m_proxy.get(), m_proxyActorRoot.get())) return true;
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
        auto* currentParent = m_proxy->parent;
        if (currentParent != target) {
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
            static const RE::BSFixedString kCarrier{ "R_AnimObject1" };
            auto* carrier = root ? root->GetObjectByName(kCarrier) : nullptr;
            auto* target = root ? ResolveProxyTarget(root, profile.stow.node) : nullptr;
            if (actor && m_osf && m_sceneOwnership.Owns(m_osf->GetSceneForActor(actor)) &&
                m_appearanceSceneProp && carrier && target &&
                m_appearanceSceneProp->parent == carrier) {
                // Convert both native matrices before doing world-to-local
                // math. Treating engine rows as column-vector rows can mirror
                // the below-hip offset upward and reverse rotation order.
                const auto local = RelativeHelmetPlacement(PlacementFromTransform(m_appearanceSceneProp->world),
                    PlacementFromTransform(target->world));
                if (local) source = TransformFromPlacement(*local);
            }
            if (!AttachProxy(profile.stow, loading)) return;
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
        const float t = linear * linear * (3.0F - 2.0F * linear);
        auto& local = m_proxy->local;
        local.translate = m_stowHandoffLerp.fromPos * (1.0F - t) + m_stowHandoffLerp.toPos * t;
        RE::NiQuaternion::Slerp(m_stowHandoffLerp.fromRot, m_stowHandoffLerp.toRot, t).Normalize().ToMatrix(local.rotate);
        local.scale = std::lerp(m_stowHandoffLerp.fromScale, m_stowHandoffLerp.toScale, t);
        RefreshProxyVisual();
    }

    void StarfieldRuntime::TickProxyMaintenance(bool loading)
    {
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
            if (!m_settings.helmetProxyEnabled) return;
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
        else if (!loading && !m_sceneOwnership.Active()) {
            if ((m_fitMemo.Pending() && m_fitMemo.completed != Grip::CompletedFits()) ||
                m_fitMemo.profileEpoch != Grip::ProfileCacheEpoch()) (void)ResolveEquippedModelFit();
            if (std::exchange(m_stowFitChanged, false)) {
                ApplyProxyTransform(ResolveProfile(m_proxyHelmetForm).stow);
                RefreshProxyVisual();
            }
        }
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
                    current && current->GetBaseObject() ? SafeStr(current->GetBaseObject()->GetFormEditorID()) : "",
                    middle.occupiedFurniture.get_handle(), occupied ? occupied->formID : 0,
                    occupied && occupied->GetBaseObject() ? SafeStr(occupied->GetBaseObject()->GetFormEditorID()) : "");
            }
            actor->ForEachEquippedItem([&](const RE::BGSInventoryItem& item) {
                if (auto* armor = item.object ? item.object->As<RE::TESObjectARMO>() : nullptr) {
                    ++equippedArmorCount;
                    REX::INFO("[Proxy] diagnostic: equipped ARMO {:08X} '{}', base slots {:#010x}, addon slots {:#010x}, helmet keyword {}",
                        armor->formID, SafeStr(armor->GetFormEditorID()), armor->bipedModelData.bipedObjectSlots, AddonSlots(*armor), HasHelmetKeyword(*armor));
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
        REX::INFO("[Proxy] model alignment: {}; ground='{}'; explicit hip placement={}",
            fit ? fit->id : "none (profile placement)", helmet->worldModels[0].model.c_str(),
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
        REX::INFO("[Proxy] diagnostic: proxy={} location={} desiredVisible={} cachedTarget='{}'", m_proxy ? "present" : "absent",
            kLocationNames[static_cast<std::size_t>(m_proxyLocation)], m_stowedHelmetDesired, m_proxyTargetName);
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
}
