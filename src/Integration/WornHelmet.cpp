#include "Integration/WornHelmet.h"
#include "Integration/StarfieldRuntimeDetail.h"
#include "Util/SceneGraph.h"
#include "RE/B/BSFadeNode.h"

#include <cstring>

namespace SuitProtocol
{
    namespace
    {
        // Steam 1.16.244 only. CommonLibSF d5abe4e exposes GetAsBSGeometry
        // but no BSSkin::Instance. See OSF RE gameplay.severed_limb_copy.
        // Neither array owns the nodes. The private root retains the anchor.
        struct Skin
        {
            std::byte header[0x10];
            std::uint32_t boneCount;
            RE::NiAVObject** bones;
            std::uint32_t transformCount;
            const RE::NiTransform** transforms;
            const void* boneData;
            RE::NiAVObject* root;
        };
        static_assert(offsetof(Skin, bones) == 0x18 && offsetof(Skin, transforms) == 0x28 &&
                      offsetof(Skin, root) == 0x38);

        struct FixedAnchor
        {
            ModelPlacement placement;
            RE::NiAVObject* node; // Owned by the private root during binding.
        };

        bool BindHead(RE::NiAVObject& geometry, const Grip::HeadPiece& piece, RE::NiNode& root, RE::NiNode& head,
            std::vector<FixedAnchor>& fixedAnchors)
        {
            const auto count = piece.boneCount;
            const Skin* shared{};
            std::memcpy(&shared, reinterpret_cast<const std::byte*>(&geometry) + 0x1B0, sizeof(shared));
            if (!shared || !shared->boneData || shared->transformCount != count ||
                shared->boneCount != count || !shared->bones || !shared->transforms) return false;

            std::vector<RE::NiAVObject*> anchors(count, &head);
            for (const auto& fixed : piece.fixed) {
                // Multi-part shells often repeat the entire bone table for every shape.
                const auto found = std::ranges::find(fixedAnchors, fixed.placement, &FixedAnchor::placement);
                if (found != fixedAnchors.end()) {
                    anchors[fixed.index] = found->node;
                    continue;
                }
                if (fixedAnchors.size() >= Grip::kMaxFixedAnchors) return false;
                const auto anchor = Util::CloneVisual(head);
                if (!anchor || anchor->parent || !anchor->GetAsNiNode()) return false;
                anchor->name = "";
                anchor->local = RuntimeDetail::TransformFromPlacement(fixed.placement);
                if (!Util::AttachChild(&root, anchor.get())) return false;
                fixedAnchors.push_back({ fixed.placement, anchor.get() });
                anchors[fixed.index] = anchor.get();
            }
            // NiObject::Clone may share the original skin. Only ever edit a
            // separate instance, installed with the engine's ref-counted setter.
            using Copy = Skin* (*)(const Skin*, void*);
            using Set = void (*)(RE::NiAVObject*, Skin*);
            static const REL::Relocation<Copy> copy{ REL::ID(147611) };
            static const REL::Relocation<Set> set{ REL::ID(147262) };
            alignas(16) std::byte noClonedBones[0x80]{};
            auto* own = copy(shared, noClonedBones);
            if (!own) return false;
            own->root = &root;
            for (std::uint32_t i = 0; i < count; ++i) {
                own->bones[i] = anchors[i];
                own->transforms[i] = &anchors[i]->world;
            }
            set(&geometry, own);
            return true;
        }

        RE::NiPointer<RE::BSFadeNode> NewVisualRoot()
        {
            using Allocate = void* (*)(std::size_t);
            using Construct = RE::BSFadeNode* (*)(void*);
            static const REL::Relocation<Allocate> allocate{ REL::ID(37205) };
            static const REL::Relocation<Construct> construct{ REL::ID(126934) };
            auto* memory = allocate(sizeof(RE::BSFadeNode));
            return RE::NiPointer<RE::BSFadeNode>{ memory ? construct(memory) : nullptr };
        }
    }

    RE::NiPointer<RE::NiAVObject> CreateWornHelmet(const WornHelmet& helmet)
    {
        RE::NiPointer<RE::NiAVObject> source;
        if (!Util::CreateLooseModelVisual(helmet.path.c_str(), source)) {
            REX::WARN("[Proxy] failed to load worn model '{}'", helmet.path);
            return {};
        }
        auto* head = source->GetAsNiNode();
        if (!head) return {};
        const auto root = NewVisualRoot();
        if (!root) return {};
        root->local.MakeIdentity();

        // Keep only approved shapes from the detached clone. Reuse its empty
        // export node as a private C_Head, ahead of the meshes in update order.
        std::vector<RE::NiPointer<RE::NiAVObject>> objects;
        Util::CollectObjects(head, objects);
        for (const auto& object : objects) {
            if (object->parent == head && !Util::DetachChild(head, object.get())) return {};
        }
        head->name = "SuitProtocol_PropHead";
        head->local = RuntimeDetail::TransformFromPlacement(Grip::HeadInPropSpace());
        if (!Util::AttachChild(root.get(), head)) return {};
        std::vector<FixedAnchor> fixedAnchors;
        for (const auto& piece : helmet.pieces) {
            RE::NiAVObject* geometry{};
            for (const auto& object : objects) {
                if (!object->GetAsBSGeometry() || object->name != piece.shape) continue;
                if (geometry) return {};
                geometry = object.get();
            }
            if (!geometry || !BindHead(*geometry, piece, *root, *head, fixedAnchors)) {
                REX::WARN("[Proxy] worn model '{}' failed to bind '{}' (shape found={}, expected bones={})",
                    helmet.path, piece.shape, geometry != nullptr, piece.boneCount);
                return {};
            }
            if (!Util::AttachChild(root.get(), geometry)) return {};
        }
        return root;
    }

    bool ReplaceHelmetVisual(RE::NiAVObject& sceneProp, RE::NiAVObject& shell)
    {
        auto* target = sceneProp.GetAsNiNode();
        if (!target || shell.parent) return false;
        std::vector<RE::NiPointer<RE::NiAVObject>> originals;
        for (std::uint16_t i = 0; i < target->childrenSize; ++i) {
            if (auto* child = target->children[i]) originals.emplace_back(child);
        }
        if (!Util::AttachChild(target, &shell)) return false;
        for (const auto& original : originals) {
            if (Util::DetachChild(target, original.get())) continue;
            (void)Util::DetachChild(target, &shell);
            for (const auto& restore : originals)
                if (!restore->parent) (void)Util::AttachChild(target, restore.get());
            return false;
        }
        return true;
    }

    void SetFirstPersonHelmetLayer(RE::NiAVObject& object)
    {
        // Same 1P flags and registration as OSF Animation's PropService,
        // restricted to a freshly attached private model.
        using SetGeometry = void (*)(RE::NiAVObject*, std::uint16_t, bool);
        using SetModel = void (*)(RE::BSFadeNode*, std::uint16_t, bool);
        static const REL::Relocation<SetGeometry> setGeometry{ REL::ID(147296) };
        static const REL::Relocation<SetModel> setModel{ REL::ID(126965) };
        static const REL::Relocation<void (*)(RE::BSFadeNode*)> registerModel{ REL::ID(126963) };
        auto* root = object.GetAsFadeNode();
        if (!root) return;
        for (const auto flag : std::array<std::uint16_t, 2>{ 0x0008, 0x1000 }) {
            setModel(root, flag, true);
            for (std::uint16_t i = 0; i < root->childrenSize; ++i) {
                auto* child = root->children[i];
                if (child && child->GetAsBSGeometry()) setGeometry(child, flag, true);
            }
        }
        for (RE::NiAVObject* parent = root->parent; parent; parent = parent->parent) {
            if (auto* fade = parent->GetAsFadeNode()) {
                registerModel(fade);
                break;
            }
        }
    }
}
