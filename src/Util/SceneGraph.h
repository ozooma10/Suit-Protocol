#pragma once

#include <string>
#include <vector>

namespace RE
{
    class NiAVObject;
    class NiNode;
    class TESBoundObject;

    template <class T>
    class NiPointer;
}

// Scene-graph attach/detach/reparent wrappers over CommonLibSF's NiNode
// virtuals. NiNode.h carries the runtime-proven 1.16.244 slot list, layout and
// semantics (module note engine.scene_graph_attach).
//
//   Ownership: AttachChild increfs the child (the parent's array holds one
//   ref) and first detaches it from any previous parent. DetachChild(out&)
//   transfers the array's ref to the caller.
//
//   Threading: the ops take no locks (only the refcounts are atomic). They
//   must run on the game's main thread while the scene-graph update /
//   render-visibility jobs are not walking the tree — i.e. exactly where the
//   engine's own equip pipeline mutates node children. Suit Protocol uses
//   OSF Animation's verified frame drain; an arbitrary main-thread task alone
//   does not establish that context.
namespace SuitProtocol::Util
{
    // root and every object below it, parents before their children.
    void CollectObjects(::RE::NiAVObject* root, std::vector<::RE::NiPointer<::RE::NiAVObject>>& objects);
    void CollectObjects(::RE::NiAVObject* root, std::vector<::RE::NiAVObject*>& objects);

    // Is object the root or one of its descendants?
    bool IsInSubtree(::RE::NiAVObject* object, ::RE::NiAVObject* root);

    // Attach a parentless child to a node. Rejects null, cycles and a child
    // that already has a parent (use Reparent).
    bool AttachChild(::RE::NiNode* parent, ::RE::NiAVObject* child, std::string* err = nullptr);

    // Detach a child from its current parent. The child survives the call even
    // if the parent's array held the last reference.
    bool DetachChild(::RE::NiNode* parent, ::RE::NiAVObject* child, std::string* err = nullptr);

    // Move a parented child to a new parent, holding a reference across the move.
    bool Reparent(::RE::NiAVObject* child, ::RE::NiNode* newParent, std::string* err = nullptr);

    // Clone the helmet's WORLD-MODEL visual with TESBoundObject::Clone3D. The
    // requester is NULL, which yields the item's ground model ('<Model>_GO'
    // root + BSGeometry children); passing an actor routes ARMO clones into a
    // bare-skeleton rig path with no geometry. Each call returns a fresh,
    // unparented clone and leaves the base form untouched.
    bool CreateEquippedHelmetVisual(::RE::TESBoundObject* helmet, ::RE::NiPointer<::RE::NiAVObject>& out, std::string* err = nullptr);

    // Refresh only an owned clone after local placement/scale changes. Performs
    // a full zero-time subtree update and synchronizes only the owned node's
    // local entry when the actor rig has adopted it. No body bone writes.
    bool UpdateOwnedVisual(::RE::NiAVObject* root, ::RE::NiAVObject* actorRoot, std::string* err = nullptr);
}
