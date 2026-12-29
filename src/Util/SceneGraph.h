#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace RE
{
    class NiAVObject;
    class NiNode;
    class TESBoundObject;

    template <class T>
    class NiPointer;
}

// Scene-graph helpers over CommonLibSF's NiNode virtuals (called only on the
// main thread inside OSF Animation's verified frame drain).
namespace SuitProtocol::Util
{
    // root and every object below it, parents before their children.
    void CollectObjects(::RE::NiAVObject* root, std::vector<::RE::NiPointer<::RE::NiAVObject>>& objects);
    void CollectObjects(::RE::NiAVObject* root, std::vector<::RE::NiAVObject*>& objects);

    // Is object the root or one of its descendants?
    bool IsInSubtree(::RE::NiAVObject* object, ::RE::NiAVObject* root);

    // Attach (or reparent) child to parent while retaining a reference across the move.
    bool AttachChild(::RE::NiNode* parent, ::RE::NiAVObject* child);

    // Detach child from its current parent while keeping it alive until return.
    bool DetachChild(::RE::NiNode* parent, ::RE::NiAVObject* child);

    // Remove cloned NiCollisionObject instances (e.g. dynamic bhkNPCollisionObject
    // rigid bodies from ground-model NIFs) across root and its descendants so
    // actor scene-graph collision passes never add an attached visual to Havok.
    std::size_t StripCollision(::RE::NiAVObject* root);

    // Clone the helmet's world-model visual with TESBoundObject::Clone3D(nullptr, out)
    // and strip any ground-object Havok collision before actor attachment.
    bool CreateEquippedHelmetVisual(::RE::TESBoundObject* helmet, ::RE::NiPointer<::RE::NiAVObject>& out);

    // Load and clone a Starfield NIF directly from VFS (Data\Meshes\<meshPath> or BA2)
    // via BSModelDB::Demand + NiObject::Clone, requiring no ESM form.
    bool CreateLooseModelVisual(const char* meshPath, ::RE::NiPointer<::RE::NiAVObject>& out);
    ::RE::NiPointer<::RE::NiAVObject> CloneVisual(::RE::NiAVObject& source);

    // Verified cache of BGSModelNode::nodes slot indices for a fixed set of owned visuals.
    // Checked in O(targets) against the live rig/array identity and node pointers; falls back
    // to a single linear scan whenever the actor rig rebuilds or reallocates.
    struct OwnedRigCache
    {
        static constexpr std::size_t kMaxTargets = 4;
        static constexpr std::uint32_t kInvalidSlot = 0xFFFFFFFFU;

        const void* model{};
        const void* rig{};
        const void* nodesData{};
        std::uint32_t nodesSize{};
        std::uint16_t rigBoneCount{};
        std::uint8_t targetCount{};
        std::array<const ::RE::NiAVObject*, kMaxTargets> targets{};
        std::array<std::uint32_t, kMaxTargets> nodeSlots{ kInvalidSlot, kInvalidSlot, kInvalidSlot, kInvalidSlot };

        void Reset() noexcept { *this = {}; }
    };

    // Refresh an owned clone after local placement/scale changes and sync its
    // BGSModelNode rig local entry when the actor rig has adopted it.
    bool UpdateOwnedVisual(::RE::NiAVObject* root, ::RE::NiAVObject* actorRoot, OwnedRigCache* cache = nullptr);

    // Refresh an owned subtree root once while syncing BGSModelNode rig local entries for
    // root plus any articulated child nodes using the verified slot cache (or one scan on miss).
    bool UpdateOwnedVisualSubtree(::RE::NiAVObject* root,
                                  std::span<::RE::NiAVObject* const> rigSyncChildren,
                                  ::RE::NiAVObject* actorRoot,
                                  OwnedRigCache* cache = nullptr);
}
