#include "Integration/HairVisibility.h"

#include "Core/HairGeometryNames.h"
#include "Util/FrameProfiler.h"
#include "Util/SceneGraph.h"
#include "RE/B/BGSHeadPart.h"
#include "RE/T/TESNPC.h"

namespace SuitProtocol
{
    namespace
    {
        // 1.16.244 NiAVObject::flags +0x118, APP_CULLED.
        constexpr std::uint64_t kAppCulled = 1ULL;
        static_assert(offsetof(RE::NiAVObject, flags) == 0x118);
        constexpr auto kNativeCoverWait = std::chrono::milliseconds(1000);
        constexpr std::size_t kMaxHeadParts = 128;

        bool IsScalpPart(RE::BGSHeadPart::HeadPartType type)
        {
            return type == RE::BGSHeadPart::HeadPartType::kHair || type == RE::BGSHeadPart::HeadPartType::kExtraHair;
        }
    }

    void HairVisibility::SetFade(float target, float seconds, bool holdWhileCovered)
    {
        target = std::isfinite(target) ? std::clamp(target, 0.0F, 1.0F) : 1.0F;
        const double duration = std::isfinite(seconds) ? std::clamp<double>(seconds, 0.0, 5.0) : 0.0;
        if (target == m_target && (duration > 0.0 || target == m_alpha)) return;
        if (target < 1.0F && !GeometryModelFade::Supported()) {
            REX::WARN("[HairFade] renderer fade unavailable on this runtime; hair stays visible");
            return;
        }
        m_from = m_alpha;
        m_target = target;
        m_seconds = duration;
        m_start = std::chrono::steady_clock::now();
        m_reportedTarget = false;
        // Restoring under a just-sealed helmet: wait for the native helmet to
        // hide the hair (then restore invisibly), or fade after a short bound.
        m_holdForNative = target >= 1.0F && holdWhileCovered && m_alpha < 1.0F;
        if (duration <= 0.0 && !m_holdForNative) m_alpha = target;
        REX::INFO("[HairFade] fade {:.2f} -> {:.2f} over {:.3f} s{}", m_from, target, duration,
            m_holdForNative ? " after native helmet cover" : "");
    }

    void HairVisibility::Advance()
    {
        if (m_alpha == m_target) return;
        const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_start).count();
        const double t = m_seconds > 0.0 ? std::clamp(elapsed / m_seconds, 0.0, 1.0) : 1.0;
        const double eased = t * t * (3.0 - 2.0 * t); // smoothstep
        m_alpha = t >= 1.0 ? m_target : static_cast<float>(m_from + (m_target - m_from) * eased);
    }

    bool HairVisibility::NativelyHidden(const RE::NiPointer<RE::NiAVObject>& object) const
    {
        if (!object || !OSF::RE::IsInSubtree(object.get(), m_root.get())) return true;
        // Native helmet presentation culls the hair or one of its containers.
        for (auto* node = object.get(); node; node = OSF::RE::GetParent(node)) {
            if (node->flags & kAppCulled) return true;
            if (node == m_root.get()) break;
        }
        return false;
    }

    void HairVisibility::ResetForLoad()
    {
        m_from = m_target = m_alpha = 1.0F;
        m_seconds = 0.0;
        m_holdForNative = false;
        m_resetPending = true;
        m_readModels = false;
        m_reportedMatch = false;
    }

    void HairVisibility::Restore()
    {
        m_fade.Restore();
        Forget();
    }

    void HairVisibility::Forget()
    {
        m_targets.clear();
        m_objects.clear();
        m_snapshot.clear();
        m_face.reset();
        m_root.reset();
    }

    void HairVisibility::Release(bool retiredWorld)
    {
        ResetForLoad();
        if (retiredWorld) m_fade.Discard();
        else m_fade.Restore();
        Forget();
        m_resetPending = false;
    }

    void HairVisibility::ReadHairModels(RE::TESNPC* npc)
    {
        m_modelStems.clear();
        m_readModels = true;
        auto* faceNPC = npc ? npc->GetRootFaceNPC() : nullptr;
        if (!faceNPC) return;
        std::vector<RE::BGSHeadPart*> pending;
        {
            const auto parts = faceNPC->headParts.Lock();
            for (auto* part : *parts) {
                if (part && IsScalpPart(part->type.get())) pending.push_back(part);
            }
        }
        std::vector<RE::BGSHeadPart*> seen;
        while (!pending.empty() && seen.size() < kMaxHeadParts) {
            auto* part = pending.back();
            pending.pop_back();
            if (!part || std::ranges::contains(seen, part)) continue;
            seen.push_back(part);
            // Extra parts can be typed Misc. Limit them to those reached from a
            // selected scalp part; never fade facial features through this path.
            const auto type = part->type.get();
            if (!IsScalpPart(type) && type != RE::BGSHeadPart::HeadPartType::kMisc) continue;
            for (const auto* path : { part->model.c_str(), part->chargenModel.model.c_str() }) {
                if (!path || !*path) continue;
                auto stem = HairModelStem(path);
                if (!stem.empty() && !std::ranges::contains(m_modelStems, stem)) m_modelStems.push_back(std::move(stem));
            }
            for (auto* extra : part->extraParts) {
                if (pending.size() < kMaxHeadParts) pending.push_back(extra);
            }
        }
    }

    void HairVisibility::MatchTargets(RE::NiAVObject* face)
    {
        FrameProfiler::Scope scope{ PerfZone::HairMatch };
        m_targets.clear();
        for (const auto& object : m_snapshot) {
            const char* name = object.get() != face ? object->name.c_str() : nullptr;
            if (!name) continue;
            const auto lowercase = ToLowerAscii(name);
            const auto matches = [&](const auto& stem) { return IsLowercaseScalpHairGeometry(lowercase, stem); };
            if (IsLowercaseScalpHairGeometry(lowercase) || std::ranges::any_of(m_modelStems, matches)) m_targets.push_back(object);
        }
        m_objects.swap(m_snapshot);
        // Replaced scalp geometry: re-key old objects home; Tick rebinds the current ones.
        m_fade.Restore();
        if (m_reportedMatch || m_targets.empty()) return;
        m_reportedMatch = true;
        REX::INFO("[Hair] matched {} scalp objects", m_targets.size());
        for (const auto& object : m_targets) REX::INFO("[Hair]   scalp '{}'", object->name.c_str());
    }

    void HairVisibility::Tick(const RE::NiPointer<RE::NiAVObject>& root, RE::TESNPC* npc)
    {
        // Caller must be in the verified engine frame drain, outside loading or
        // reset. A failed load may reuse the old root; a new world retires it.
        if (std::exchange(m_resetPending, false) && root != m_root) {
            m_fade.Discard(); // Releases only our renderer Model row.
            Forget();
        }
        if (!Fading()) {
            Restore();
            return;
        }
        if (m_root != root) {
            Restore();
            m_root = root;
            m_readModels = false;
        }
        if (!m_root) return;
        if (!m_readModels) {
            ReadHairModels(npc);
            m_objects.clear(); // Retry matching if head-part data arrived late.
        }

        {
            FrameProfiler::Scope scope{ PerfZone::HairLookup };
            static const RE::BSFixedString faceName{ "BSFaceGenNiNodeSkinned" };
            // Appearance edits may replace facegen under the same actor root.
            if (m_face && !OSF::RE::IsInSubtree(m_face.get(), m_root.get())) m_face.reset();
            if (!m_face) m_face.reset(m_root->GetObjectByName(faceName));
        }
        {
            FrameProfiler::Scope scope{ PerfZone::HairSnapshot };
            if (!m_face || !OSF::RE::CollectObjects(m_face.get(), m_snapshot)) return;
        }
        if (m_snapshot != m_objects) MatchTargets(m_face.get());
        m_snapshot.clear(); // Keep capacity, release stale scene objects.

        // Restoring natively hidden hair is invisible: finish immediately.
        const bool hidden = m_target >= 1.0F && m_alpha < 1.0F && !m_targets.empty() &&
            std::ranges::all_of(m_targets, [&](const auto& object) { return NativelyHidden(object); });
        if (hidden) {
            REX::INFO("[HairFade] scalp hair natively hidden; opacity restored without fade");
            m_alpha = 1.0F;
            m_holdForNative = false;
        } else if (m_holdForNative && std::chrono::steady_clock::now() - m_start >= kNativeCoverWait) {
            REX::INFO("[HairFade] native helmet did not hide the hair; fading back in");
            m_holdForNative = false;
            m_start = std::chrono::steady_clock::now();
        }
        if (!m_holdForNative) Advance();

        if (m_alpha >= 1.0F && m_target >= 1.0F) {
            if (!m_fade.Active() && !m_fade.Size()) return;
            m_fade.Restore();
            REX::INFO("[HairFade] opacity restored");
            return;
        }
        std::size_t applied = 0;
        for (const auto& object : m_targets) applied += m_fade.Apply(object, m_alpha);
        if (!m_reportedTarget && m_alpha == m_target) {
            REX::INFO("[HairFade] reached {:.2f} on {}/{} scalp objects", m_alpha, applied, m_targets.size());
            m_reportedTarget = true;
        }
    }
}
