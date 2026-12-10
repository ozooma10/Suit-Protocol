#include "Integration/CollarVaporVfx.h"
#include "Integration/StarfieldRuntime.h"
#include "Integration/StarfieldRuntimeDetail.h"
#include "Profiling/Profile.h"
#include "Util/SceneGraph.h"

#include <algorithm>
#include <array>

namespace SuitProtocol
{
    namespace
    {
        // BSModelDB::Demand resolves paths relative to Data\Meshes\ (matching helmet_carabiner.nif).
        constexpr char kCollarVaporMeshPath[] = "SuitProtocol\\collar_vapor_puff.nif";
        constexpr float kBaseCollarOffsetAlongNeckMeters = 0.015F;
        constexpr float kUnregisteredScaleGuard = 0.0001F;

        // Exact right-handed alignment from Z-up collar vapor NIF local space into Starfield's
        // human C_Neck bone local basis (+X up along neck, +Y forward, +Z left):
        //   vapor +X (right)   -> C_Neck -Z
        //   vapor +Y (forward) -> C_Neck +Y
        //   vapor +Z (up)      -> C_Neck +X
        constexpr std::array<float, 9> kNeckFromVaporRotation{
            0.0F, 0.0F, 1.0F,
            0.0F, 1.0F, 0.0F,
            -1.0F, 0.0F, 0.0F
        };

        const RE::BSFixedString& NeckNodeName()
        {
            static const RE::BSFixedString kNeck{ "C_Neck" };
            return kNeck;
        }

        void CollectVaporGeometries(RE::NiAVObject* root, std::vector<RE::NiPointer<RE::NiAVObject>>& out)
        {
            out.clear();
            if (!root) return;
            Util::CollectObjects(root, out);
            std::erase_if(out, [](const auto& object) { return !object || !object->GetAsBSGeometry(); });
        }
    } // namespace

    void CollarVaporVfx::ApplySampleTransform(const CollarVaporSample& sample, bool scaleGuarded) noexcept
    {
        if (!m_visual) return;
        const float scale = scaleGuarded ? kUnregisteredScaleGuard : std::max(kUnregisteredScaleGuard, sample.scale);
        const ModelPlacement placement{
            .rotation = kNeckFromVaporRotation,
            .translation = { kBaseCollarOffsetAlongNeckMeters + sample.upwardDrift, 0.0F, 0.0F },
            .scale = scale
        };
        m_visual->local = RuntimeDetail::TransformFromPlacement(placement);
    }

    void CollarVaporVfx::ReleaseVisual(const RE::NiPointer<RE::NiAVObject>& currentActorRoot, bool retiredWorld)
    {
        const bool sameLiveSkeleton = !retiredWorld && !EngineMutationBlocked() && m_visual && m_actorRoot &&
            currentActorRoot && currentActorRoot.get() == m_actorRoot.get();
        if (sameLiveSkeleton) {
            m_fade.Restore();
            if (auto* parent = m_visual->parent) {
                (void)Util::DetachChild(parent, m_visual.get());
            }
        } else {
            m_fade.Discard();
        }
        m_visual.reset();
        m_actorRoot.reset();
        m_geometries.clear();
    }

    bool CollarVaporVfx::Trigger(const RE::NiPointer<RE::NiAVObject>& actorRoot, double nowSeconds, bool firstPerson, std::uint32_t actorFormID)
    {
        SP_PROFILE_SCOPE("Vfx.CollarVaporTrigger");
        if (EngineMutationBlocked()) return false;
        if (!m_effect.TryTrigger(nowSeconds)) return false;

        // Release any previous puff before attaching a fresh one.
        ReleaseVisual(actorRoot, false);

        // In first-person view the third-person skeleton is culled; the exposure token
        // was already consumed above so casual indoor toggles never replay a stale puff.
        if (firstPerson || !actorRoot || m_loadFailed) {
            m_effect.Cancel();
            return false;
        }

        auto* neckObj = actorRoot->GetObjectByName(NeckNodeName());
        auto* neckNode = neckObj ? neckObj->GetAsNiNode() : nullptr;
        if (!neckNode) {
            REX::DEBUG("[CollarVapor] actor {:08X} missing C_Neck node; skipping", actorFormID);
            m_effect.Cancel();
            return false;
        }

        RE::NiPointer<RE::NiAVObject> clone;
        if (!Util::CreateLooseModelVisual(kCollarVaporMeshPath, clone)) {
            m_loadFailed = true;
            REX::WARN("[CollarVapor] loose NIF '{}' could not be loaded; collar vapor disabled", kCollarVaporMeshPath);
            m_effect.Cancel();
            return false;
        }

        clone->name = "SuitProtocol_CollarVapor";
        std::vector<RE::NiPointer<RE::NiAVObject>> geometries;
        CollectVaporGeometries(clone.get(), geometries);
        if (geometries.empty()) {
            m_loadFailed = true;
            REX::WARN("[CollarVapor] loose NIF '{}' contains no BSGeometry; collar vapor disabled", kCollarVaporMeshPath);
            m_effect.Cancel();
            return false;
        }

        m_visual = std::move(clone);
        m_actorRoot = actorRoot;
        m_geometries = std::move(geometries);

        const auto sample = m_effect.Evaluate(nowSeconds);
        // Start scale-guarded until GeometryModelFade binds all newly attached BSGeometry handles
        // to the private MaterialAlpha Model so the puff never pops in opaque on frame 0.
        ApplySampleTransform(sample, true);
        if (!Util::AttachChild(neckNode, m_visual.get())) {
            REX::WARN("[CollarVapor] AttachChild('C_Neck') failed for actor {:08X}", actorFormID);
            ReleaseVisual(actorRoot, false);
            m_effect.Cancel();
            return false;
        }
        (void)Util::UpdateOwnedVisual(m_visual.get(), actorRoot.get());

        const auto applied = m_fade.Apply(m_geometries, sample.opacity);
        if (applied == m_geometries.size()) {
            ApplySampleTransform(sample, false);
            (void)Util::UpdateOwnedVisual(m_visual.get(), actorRoot.get());
        }
        REX::INFO("[CollarVapor] triggered collar depressurization puff for actor {:08X} ({} geometries)",
            actorFormID, m_geometries.size());
        return true;
    }

    void CollarVaporVfx::Tick(const RE::NiPointer<RE::NiAVObject>& actorRoot, double nowSeconds, bool loading)
    {
        if (!Active()) return;
        SP_PROFILE_SCOPE("Vfx.CollarVaporTick");

        if (loading || EngineMutationBlocked() || !m_visual || !actorRoot ||
            (m_actorRoot && actorRoot.get() != m_actorRoot.get())) {
            Stop(loading ? RE::NiPointer<RE::NiAVObject>{} : actorRoot, loading || EngineMutationBlocked());
            return;
        }

        const auto sample = m_effect.Evaluate(nowSeconds);
        if (!sample.active) {
            Stop(actorRoot, false);
            return;
        }

        const auto applied = m_fade.Apply(m_geometries, sample.opacity);
        const bool scaleGuarded = applied < m_geometries.size();
        ApplySampleTransform(sample, scaleGuarded);
        (void)Util::UpdateOwnedVisual(m_visual.get(), actorRoot.get());
    }

    void CollarVaporVfx::Stop(const RE::NiPointer<RE::NiAVObject>& currentActorRoot, bool retiredWorld)
    {
        m_effect.Cancel();
        ReleaseVisual(currentActorRoot, retiredWorld);
    }

    void CollarVaporVfx::ResetForLoad(const RE::NiPointer<RE::NiAVObject>& currentActorRoot, bool retiredWorld)
    {
        Stop(currentActorRoot, retiredWorld);
        m_effect.Reset();
        m_loadFailed = false;
    }
}
