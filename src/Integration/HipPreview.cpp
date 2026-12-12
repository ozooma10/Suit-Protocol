#include "Integration/HipPreview.h"
#include "Integration/HelmetAppearance.h"
#include "Integration/HelmetGripRuntime.h"
#include "Integration/HipFitStore.h"
#include "Integration/StarfieldRuntimeDetail.h"
#include "RuntimeService.h"
#include "Util/SceneGraph.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace SuitProtocol
{
    namespace
    {
        // Only the Settings menu tick owns the preview. Keep inventory IDs,
        // never gameplay skeletons or pointers into the inventory list.
        std::optional<HipPreview> preview;
        enum Command { Previous = 1, Next, Backward, Forward, Down, Up, Inward, Outward,
            SaveSuit, SavePair, Discard, Remove };

        struct Editor : HipFitDraft
        {
            std::vector<std::uint32_t> helmets;
            std::size_t selected{};
            std::string notice;
            bool confirming{};

            void Select(const HipFitKey& key)
            {
                Begin(HipFitStore::Resolve(key));
                confirming = false;
                notice.clear();
            }

            void Adjust(const OSFSettings::Preview::Input& input, float direction, float width)
            {
                if (input.command || input.dx || input.dy) {
                    notice.clear();
                    if (input.command != Remove) confirming = false;
                }
                if (input.command >= Backward && input.command <= Outward) {
                    const int i = input.command - Backward;
                    NudgeHipFit(draft, i / 2, (i % 2) ? 1 : -1);
                }
                if (input.dx || input.dy) {
                    const float mm = width * 1000.F / input.zoom;
                    Drag(input.dx * mm, input.dy * mm, direction);
                }
            }

            void Apply(int command, const HipFitKey& key, bool& saved)
            {
                if (command == Discard) { Select(key); return; }
                const bool remove = command == Remove;
                if (remove) {
                    if (Dirty() || baseline.scope == FitScope::Automatic) return;
                    if (!confirming) { confirming = true; notice = "Select again to remove the saved fit."; return; }
                } else if (!Dirty() || (command != SaveSuit && command != SavePair) ||
                    (command == SaveSuit && baseline.scope == FitScope::Pair)) return;
                const auto scope = remove ? baseline.scope : command == SavePair ? FitScope::Pair : FitScope::Suit;
                if (!HipFitStore::Save(key, scope, remove ? nullptr : &draft)) {
                    notice = "Save failed. Check HipFits.json and the plugin log.";
                    return;
                }
                saved = true;
                Select(key);
                notice = remove ? "Restored inherited fit." : scope == FitScope::Pair ?
                    "Saved for this pair." : "Suit default saved. Custom pairs preserved.";
            }
        };
        std::optional<Editor> editor;

        template <std::size_t N>
        void Label(char (&dst)[N], std::string_view text)
        {
            auto n = std::min(text.size(), N-1);
            while (n && n < text.size() && (static_cast<unsigned char>(text[n]) & 0xC0) == 0x80) --n;
            if (n) std::memcpy(dst, text.data(), n);
            dst[n] = 0;
        }

        void Describe(OSFSettings::Preview::Panel& panel, const Editor& state, const HipFitKey& key,
            const std::string& suit, const std::string& helmet, bool clipped, bool pending)
        {
            const bool pair = state.baseline.scope == FitScope::Pair;
            const bool automatic = state.baseline.scope == FitScope::Automatic;
            const bool dirty = state.Dirty();
            Label(panel.subject, suit);
            Label(panel.detail, helmet + (state.selected ? "  /  Preview only" : "  /  Equipped"));
            Label(panel.status, !key.Valid() ? "Equip a permanent suit and helmet to save." :
                !state.notice.empty() ? state.notice.c_str() : pending ? "Measuring equipment..." :
                dirty ? "Unsaved changes" : pair ? "Custom fit for this pair" :
                automatic ? "Automatic fit" : "Using suit default");
            Label(panel.help, clipped ? "Drag the ring to move the clip. Clearance moves it away from the suit." :
                "Drag the ring to move the helmet. Clearance moves it away from the suit.");
            auto add = [&](int index, std::string_view label, bool enabled, int primary, int secondary = 0,
                           std::string_view value = {}) {
                auto& item = panel.controls[index];
                Label(item.label, label);
                Label(item.value, value);
                item.enabled = enabled;
                item.primary = primary;
                item.secondary = secondary;
            };
            add(0, "Helmet", !dirty && state.helmets.size() > 1, Previous, Next,
                std::format("{} / {}", state.selected + 1, state.helmets.size()));
            constexpr const char* names[]{ "Along belt", "Height", "Clearance" };
            for (int i = 0; i < 3; ++i)
                add(i+1, names[i], true, Backward + 2*i, Forward + 2*i, std::format("{:+} mm", state.draft[i]));
            add(4, pair ? "Save for this pair" : "Save for this suit", dirty && key.Valid() && !pending, pair ? SavePair : SaveSuit);
            if (!pair) add(5, "Save for this pair only", dirty && key.Valid() && !pending, SavePair);
            add(pair ? 5 : 6, "Discard changes", dirty, Discard);
            add(pair ? 6 : 7, state.confirming ? "Confirm removal" : pair ? "Use suit default" : "Reset suit to automatic",
                !dirty && !automatic, Remove);
        }
    }

    void HipPreview::Close()
    {
        if (preview) preview->Detach();
        preview.reset();
        editor.reset();
    }

    bool HipPreview::Update(RE::NiAVObject* root, LiveSettings settings, const OSFSettings::Preview::Input& input,
        OSFSettings::Preview::View& view, OSFSettings::Preview::Panel& panel, bool& saved)
    {
        if (!settings.ShowStowedHelmet()) return false;
        auto* player = RuntimeService::Get().StudioPlayer();
        auto* actor = player ? player->GetActor() : nullptr;
        if (!actor) return false;
        if (preview && !Util::IsInSubtree(preview->m_bones[0].get(), root)) Close();
        if (!input.expanded) editor.reset();
        Grip::CollectRuntimeFit();
        const auto equip = player->StandaloneHelmetForm();
        if (!equip) return false;
        const auto replace = [&](std::uint32_t form) {
            HipPreview candidate;
            if (!candidate.Attach(*player, root, settings.UseBeltClip(), form)) {
                candidate.Detach();
                return false;
            }
            if (preview) preview->Detach();
            preview.emplace(std::move(candidate));
            return true;
        };
        const auto target = editor ? editor->helmets[editor->selected] : equip;
        if ((!preview || preview->m_form != target ||
             (preview->m_pendingMeasure && *preview->m_pendingMeasure != Grip::CompletedSuitMeasures()) ||
             (preview->m_pendingHelmet && *preview->m_pendingHelmet != Grip::CompletedFits())) && !replace(target))
            return false;
        if (input.expanded && !editor) {
            editor.emplace();
            auto& helmets = editor->helmets;
            helmets.push_back(equip);
            actor->ForEachInventoryItem([&](const RE::BGSInventoryItem& item) {
                auto* armor = item.object ? item.object->As<RE::TESObjectARMO>() : nullptr;
                if (armor && armor->formID != equip && player->HasHelmetKeyword(*armor) &&
                    !player->HasSpacesuitBodyKeyword(*armor)) {
                    const char* ground = armor->worldModels[0].model.c_str();
                    if (ground && *ground && !IsSuitContainerModel(ground) &&
                        !std::ranges::contains(helmets, armor->formID)) helmets.push_back(armor->formID);
                }
                return RE::BSContainer::ForEachResult::kContinue;
            });
            editor->Select(preview->m_key);
        }
        if (editor && !editor->Dirty() && (input.command == Previous || input.command == Next)) {
            auto& list = editor->helmets;
            while (list.size() > 1) {
                const auto i = (editor->selected + (input.command == Next ? 1 : list.size()-1)) % list.size();
                if (replace(list[i])) {
                    editor->selected = i;
                    editor->Select(preview->m_key);
                    break;
                }
                list.erase(list.begin()+i);
                if (i < editor->selected) --editor->selected;
            }
        }
        const auto& hips = preview->m_bones[0]->world;
        // Fixed framing relative to the body. Following the helmet would hide adjustments.
        const auto& right = hips.rotate[2]; // negative actor right
        const auto& back = hips.rotate[1];
        const float x = -0.13F * right.x + 0.18F * back.x;
        const float y = -0.13F * right.y + 0.18F * back.y;
        view = { hips.translate.x + x, hips.translate.y + y, hips.translate.z - 0.12F,
            std::atan2(y, x) + 0.45F, 0.66F };

        if (editor) {
            const auto& hip = hips.rotate;
            const auto tangent = AdjustedHipOffset({}, { 10, 0, 0 });
            const float az = view.azimuth + input.orbit;
            const float direction = (hip[2].x*tangent[0] + hip[1].x*tangent[1])*std::sin(az)
                                  - (hip[2].y*tangent[0] + hip[1].y*tangent[1])*std::cos(az);
            editor->Adjust(input, direction, view.width);
            const bool pending = preview->m_pendingMeasure || preview->m_pendingHelmet;
            if (!pending || input.command == Discard) editor->Apply(input.command, preview->m_key, saved);
            Describe(panel, *editor, preview->m_key, preview->m_suitName, preview->m_helmetName, bool(preview->m_clip), pending);
        }
        const auto mm = editor ? editor->draft : HipFitStore::Resolve(preview->m_key).mm;
        settings.hipOffsetCm = AdjustedHipOffset(settings.hipOffsetCm, mm);
        return preview->Place(root, settings, view);
    }

    bool HipPreview::Attach(StarfieldRuntime& player, RE::NiAVObject* root, bool clipped, std::uint32_t helmet)
    {
        using namespace RuntimeDetail;
        auto* actor = player.GetActor();
        auto* armor = RE::TESForm::LookupByID<RE::TESObjectARMO>(helmet);
        if (!actor || !armor) return false;
        const bool equipped = helmet == player.StandaloneHelmetForm();
        if (equipped && !player.EquippedHelmetCarriable()) return false;
        const auto* ground = armor->worldModels[0].model.c_str();
        if (!ground || !*ground || (!equipped && Grip::HasSkinnedGroundModel(ground))) return false;
        auto* suitArmor = Grip::EquippedSuit(actor);
        m_form = helmet;
        m_key = HipFitStore::Identify(suitArmor ? suitArmor->formID : 0, helmet);
        m_suitName = suitArmor && suitArmor->GetFullName() ? suitArmor->GetFullName() : "No spacesuit";
        m_helmetName = armor->GetFullName() ? armor->GetFullName() : "Helmet";
        const auto& profile = player.ResolveProfile(armor->formID);
        if (!profile.SupportsProxy() || profile.stow.node != "C_Hips") return false;
        auto* bone = root->GetObjectByName(RE::BSFixedString("C_Hips"));
        auto* hips = bone ? bone->GetAsNiNode() : nullptr;
        if (!hips) return false;
        m_bones[0].reset(hips);
        const bool inherited = !StarfieldRuntime::s_resolvedProfiles.contains(armor->formID);
        const auto* npc = actor->GetNPC();
        HelmetModelFit storage{};
        bool disabled{}, verified{}, pendingFit{}, solved{};
        const auto completedFits = Grip::CompletedFits();
        const auto* fit = inherited ? StarfieldRuntime::ResolveModelFit(actor, armor, npc && npc->IsFemale(),
            storage, disabled, verified, pendingFit, solved) : nullptr;
        if (disabled) return false;
        if (pendingFit) m_pendingHelmet = completedFits;
        if (fit) m_fit = *fit;
        RE::BSTSmartPointer<RE::TBO_InstanceData> instance;
        if (equipped) instance = player.m_equippedHelmetInstance;
        else {
            actor->ForEachInventoryItem([&](const RE::BGSInventoryItem& item) {
                if (item.object != armor) return RE::BSContainer::ForEachResult::kContinue;
                instance = item.instanceData;
                return RE::BSContainer::ForEachResult::kStop;
            });
        }
        if (!Util::CreateEquippedHelmetVisual(armor, m_helmet)) return false;
        if (!ApplyHelmetAppearance(m_helmet.get(), armor, instance.get())) return false;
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
        const auto& marker = (m_clip ? m_clip : m_helmet)->world.translate;
        view.marker = true;
        view.markerX = marker.x; view.markerY = marker.y; view.markerZ = marker.z;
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
