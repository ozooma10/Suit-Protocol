#include "Integration/HipPreview.h"
#include "Integration/HelmetAppearance.h"
#include "Integration/HelmetGripRuntime.h"
#include "Integration/StarfieldRuntimeDetail.h"
#include "RuntimeService.h"
#include "Util/SceneGraph.h"

#include <cmath>

namespace SuitProtocol
{
    namespace
    {
        // Only the Settings menu tick owns these objects. No live proxy, physics
        // state or gameplay skeleton references are borrowed across frames.
        std::optional<HipPreview> preview;
    }

    void HipPreview::Close()
    {
        if (preview) preview->Detach();
        preview.reset();
    }

    bool HipPreview::Update(RE::NiAVObject* root, const LiveSettings& draft, OSFSettings::Preview::View& view)
    {
        if (!draft.ShowStowedHelmet()) return false;
        if (preview && (!Util::IsInSubtree(preview->m_bones[0].get(), root) ||
            (preview->m_pendingMeasure && *preview->m_pendingMeasure != Grip::CompletedSuitMeasures()))) Close();
        if (!preview) {
            auto* player = RuntimeService::Get().StudioPlayer();
            if (!player || !preview.emplace().Attach(*player, root, draft.UseBeltClip())) {
                Close();
                return false;
            }
        }
        return preview->Place(root, draft, view);
    }

    bool HipPreview::Attach(StarfieldRuntime& player, RE::NiAVObject* root, bool clipped)
    {
        using namespace RuntimeDetail;
        if (!player.EquippedHelmetCarriable()) return false;
        auto* armor = player.ResolveStandaloneHelmet();
        if (!armor) return false;
        const auto& profile = player.ResolveProfile(armor->formID);
        if (profile.stow.node != "C_Hips") return false;
        auto* bone = root->GetObjectByName(RE::BSFixedString("C_Hips"));
        auto* hips = bone ? bone->GetAsNiNode() : nullptr;
        if (!hips) return false;
        m_bones[0].reset(hips);
        const bool inherited = !StarfieldRuntime::s_resolvedProfiles.contains(armor->formID);
        const auto* fit = inherited ? player.ResolveEquippedModelFit() : nullptr;
        if (fit) m_fit = *fit;
        if (!Util::CreateEquippedHelmetVisual(armor, m_helmet)) return false;
        if (!player.m_equippedModelFitDisabled &&
            !ApplyHelmetAppearance(m_helmet.get(), armor, player.m_equippedHelmetInstance.get())) return false;
        m_helmet->name = "SuitProtocol_PreviewHelmet";
        if (clipped && inherited) {
            if (!Util::CreateLooseModelVisual(kBeltTetherMeshPath, m_clip)) return false;
            m_clip->name = "SuitProtocol_PreviewClip";
            m_pivot.reset(m_clip->GetObjectByName(RE::BSFixedString("TetherPivot")));
            if (!m_pivot) return false;
            std::uint32_t suit{};
            bool pending{};
            const auto completed = Grip::CompletedSuitMeasures();
            const auto shape = Grip::ResolveSuitHipProfile(player.GetActor(), &suit, &pending);
            if (pending) m_pendingMeasure = completed;
            m_base = SolveBeltTetherLayout(shape, Grip::CachedProfileForHelmet(armor, fit));
            for (std::size_t i = 1; i < m_bones.size(); ++i) {
                if (m_base.beltSkinWeights[i] <= 1e-4F) continue;
                const std::string name{ BeltSkinBoneName(static_cast<BeltSkinBone>(i)) };
                m_bones[i].reset(root->GetObjectByName(RE::BSFixedString(name.c_str())));
            }
            if (!Util::AttachChild(hips, m_clip.get())) return false;
            REX::INFO("[HipPreview] suit={:08X} pending={} helmet={:08X}", suit, pending, armor->formID);
        } else {
            auto attachment = profile.stow;
            if (inherited) {
                if (const auto shift = Grip::HipClearanceOffset(armor, fit)) {
                    for (std::size_t i = 0; i < 3; ++i) attachment.position[i] += (*shift)[i];
                }
            }
            m_tucked = AlignHelmetPlacement(attachment, fit);
        }
        return Util::AttachChild(hips, m_helmet.get());
    }

    void HipPreview::Detach()
    {
        for (auto* model : { m_helmet.get(), m_clip.get() }) {
            if (model && model->parent) Util::DetachChild(model->parent, model);
        }
    }

    bool HipPreview::Place(RE::NiAVObject* root, const LiveSettings& draft, OSFSettings::Preview::View& view)
    {
        using namespace RuntimeDetail;
        const auto& hips = m_bones[0]->world;
        // Fixed framing relative to the body. Following the helmet would hide adjustments.
        const auto& right = hips.rotate[2]; // negative actor right
        const auto& back = hips.rotate[1];
        const float x = -0.13F * right.x + 0.18F * back.x;
        const float y = -0.13F * right.y + 0.18F * back.y;
        view = { hips.translate.x + x, hips.translate.y + y, hips.translate.z - 0.12F,
            std::atan2(y, x) + 0.45F, 0.66F };

        ModelPlacement helmet = m_tucked;
        if (m_clip) {
            std::array<BeltSkinBoneWorld, kBeltSkinBoneCount> bones{};
            for (std::size_t i = 0; i < m_bones.size(); ++i) {
                if (m_bones[i]) bones[i] = { PlacementFromTransform(m_bones[i]->world), true };
            }
            const auto pose = EvaluateHipPreview(m_base, bones, draft.hipOffsetCm, m_fit ? &*m_fit : nullptr);
            m_clip->local = TransformFromPlacement(pose.clipInHips);
            m_pivot->local = TransformFromPlacement(pose.pivotInClip);
            const std::array<RE::NiAVObject*, 1> children{ m_pivot.get() };
            if (!Util::UpdateOwnedVisualSubtree(m_clip.get(), children, root)) return false;
            helmet = pose.helmetInHips;
        } else {
            ApplyHipOffset(helmet.translation, draft.hipOffsetCm);
        }
        m_helmet->local = TransformFromPlacement(helmet);
        if (!Util::UpdateOwnedVisual(m_helmet.get(), root)) return false;
        if (m_lastOffset != draft.hipOffsetCm) {
            m_lastOffset = draft.hipOffsetCm;
            const auto& cm = draft.hipOffsetCm;
            const auto& p = helmet.translation;
            REX::DEBUG("[HipPreview] cm=({:.1f},{:.1f},{:.1f}) clipped={} helmetInHips=({:.4f},{:.4f},{:.4f})",
                cm[0], cm[1], cm[2], bool(m_clip), p[0], p[1], p[2]);
        }
        return true;
    }
}
