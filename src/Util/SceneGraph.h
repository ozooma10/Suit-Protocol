#pragma once

#include <cstdint>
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
//   ref). DetachChild(out&) transfers that ref to the caller; the no-out
//   variant releases it (may destroy the child). AttachChild auto-detaches
//   the child from any previous parent. DetachChild clears child->parent and
//   sets its childIndex (NiAVObject+0x0C) to 0xFFFF.
//
//   Threading: the ops take no locks (only the refcounts are atomic). They
//   must run on the game's main thread while the scene-graph update /
//   render-visibility jobs are not walking the tree — i.e. exactly where the
//   engine's own equip pipeline mutates node children. Suit Protocol uses
//   OSF Animation's verified frame drain; an arbitrary main-thread task alone
//   does not establish that context.
//
// All argument graphs are checked with guarded reads before any engine call.
namespace SuitProtocol::Util
{
    // Idempotent; resolves the NiNode RTTI anchor used by the type checks.
    // status receives the one-line resolution summary.
    bool EnsureResolved(std::string* status = nullptr);

    // Raw-layout readbacks (guarded; retained object in the frame drain).
    ::RE::NiNode* GetParent(::RE::NiAVObject* object);

    // Bounded, retained snapshot using the verified NiTObjectArray layout.
    // Does not use CommonLibSF's incorrect NiNode::children declaration.
    // Main-thread frame drain only; returns false rather than a partial tree.
    // Caller retains a live root. SEH/image/RTTI/bounds guards avoid per-field
    // VirtualQuery on this hot path. Attach/detach also guard their reads without
    // per-field VirtualQuery, preserving type, topology, and ownership checks.
    bool CollectObjects(::RE::NiAVObject* root, std::vector<::RE::NiPointer<::RE::NiAVObject>>& objects);

    // Bounded, guarded parent-chain check for cached retained objects. Frame
    // drain only; no per-field VirtualQuery and no mutation or reparenting.
    bool IsInSubtree(::RE::NiAVObject* object, ::RE::NiAVObject* root);

    // Attach a parentless child to a node. Rejects null/self/cycles, a child
    // that already has a parent (use Reparent), and duplicate entries.
    // Verifies child->parent == parent afterwards. Main thread only.
    bool AttachChild(::RE::NiNode* parent, ::RE::NiAVObject* child, std::string* err = nullptr);

    // Detach a child from its (verified) current parent. Holds a strong ref
    // across the engine call so the child survives even if the parent's array
    // held the last reference. Verifies child->parent == null afterwards.
    // Main thread only.
    bool DetachChild(::RE::NiNode* parent, ::RE::NiAVObject* child, std::string* err = nullptr);

    // Move a child to a new parent (detach if currently parented + attach),
    // holding a strong ref across the whole move. Main thread only.
    bool Reparent(::RE::NiAVObject* child, ::RE::NiNode* newParent, std::string* err = nullptr);

    // Clone the item's WORLD-MODEL visual for helmet (any TESBoundObject)
    // via the engine's real TESBoundObject::Clone3D (vtable slot 0x78 =
    // vt+0x3C0, thunk ID 59627 -> impl slot 0x66 ID 61025 -> core ID 61026;
    // runtime-proven 2026-07-30: populates the out NiPointer with a FRESH,
    // unparented, rc=1 BSFadeNode unique per call, and does NOT mutate the
    // ARMO base form — the earlier contrary static claim was a hex/decimal
    // slot confusion and is retracted). IMPORTANT requester semantics: the
    // engine is called with a NULL requester, which yields the item's ground
    // model ('<Model>_GO' root + BSGeometry children) — passing an actor
    // instead routes ARMO clones into a bare-skeleton rig path with NO
    // geometry (the original Suit Protocol mistake). Uses normal Clone3D
    // virtual dispatch and checks for a usable, unparented result. NiPointer
    // owns the returned reference; no exact refcount or base-form audit.
    // Main thread only.
    bool CreateEquippedHelmetVisual(::RE::TESBoundObject* helmet, ::RE::NiPointer<::RE::NiAVObject>& out, std::string* err = nullptr);

    // Refresh only an owned clone after local placement/scale changes. Performs
    // a full zero-time subtree update and synchronizes only the owned node's
    // local entry when the actor rig has adopted it. No body bone writes.
    bool UpdateOwnedVisual(::RE::NiAVObject* root, ::RE::NiAVObject* actorRoot, std::string* err = nullptr);
}
