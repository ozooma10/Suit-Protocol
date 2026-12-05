#include "Util/SceneGraph.h"
#include "Util/BoundedPointerSet.h"
#include "Util/FrameProfiler.h"
#include "Util/SceneGraphRead.h"

#include "RE/N/NiSmartPointer.h"
#include "RE/N/NiUpdateData.h"
#include "RE/B/BGSModelNode.h"
#include "RE/B/BSFadeNode.h"
#include "RE/T/TESBoundObject.h"

#include <excpt.h>

#include <array>
#include <cstring>
#include <format>

// Implementation notes live in SceneGraph.h and the module note
// engine.scene_graph_attach. Engine calls use CommonLibSF's NiNode/NiAVObject
// declarations. Reads of graph state that another owner may be changing go
// through SEH (GraphRead) at the header's member offsets.
namespace SuitProtocol::Util
{
    namespace
    {
        constexpr std::ptrdiff_t kRefCount = offsetof(::RE::NiRefObject, refCount);
        // NiAVObject's u16 child index sits in NiRefObject's tail padding, so
        // CommonLibSF documents it on NiNode instead of declaring a member.
        constexpr std::ptrdiff_t kChildIndex = 0x0C;
        constexpr std::ptrdiff_t kParent = offsetof(::RE::NiAVObject, parent);
        constexpr std::ptrdiff_t kChildrenBase = offsetof(::RE::NiNode, children);
        constexpr std::ptrdiff_t kChildrenMax = offsetof(::RE::NiNode, childrenMaxSize);
        constexpr std::ptrdiff_t kChildrenSize = offsetof(::RE::NiNode, childrenSize);

        // Vtable slot byte offsets: NiRefObject::DeleteThis, NiObject::GetRTTI.
        constexpr std::ptrdiff_t kSlotDeleteThis = 1 * sizeof(void*);
        constexpr std::ptrdiff_t kSlotGetRtti = 2 * sizeof(void*);

        constexpr std::uint16_t kDetachedIndex = 0xFFFF;
        constexpr int kMaxAncestorHops = 128;
        constexpr int kMaxRttiDepth = 32;
        constexpr std::size_t kMaxSnapshotObjects = 512;

        using DeleteThisFn = void (*)(void* object);
        using GetRttiFn = void* (*)(void* object);

        struct Resolved
        {
            bool ok{};
            std::string detail;
            std::uintptr_t niNodeRtti{}; // Canonical NiRTTI for the chain walk.
            std::uintptr_t imageBegin{};
            std::uintptr_t imageEnd{};

            bool InImage(std::uintptr_t address) const noexcept { return address >= imageBegin && address < imageEnd; }
        };

        std::uintptr_t Addr(const void* object) noexcept { return reinterpret_cast<std::uintptr_t>(object); }

        bool Fail(std::string* err, std::string message)
        {
            if (err) *err = std::move(message);
            return false;
        }

        Resolved ResolveContract()
        {
            Resolved r;
            // Code pointers we dispatch through must land inside the module.
            const auto base = REX::FModule::GetExecutingModule().GetBaseAddress();
            const auto* dos = reinterpret_cast<const REX::W32::IMAGE_DOS_HEADER*>(base);
            const auto* nt = reinterpret_cast<const REX::W32::IMAGE_NT_HEADERS64*>(base + dos->lfanew);
            r.imageBegin = base;
            r.imageEnd = base + nt->optionalHeader.imageSize;
            const auto niNodeVtbl = ::REL::Relocation<std::uintptr_t>{ ::RE::NiNode::VTABLE[0] }.address();

            // Canonical NiNode NiRTTI: slot 2 GetRTTI is `lea rax,[rip+X]; ret`
            // (no this-use); call it once to anchor the IsNiNode chain walk.
            std::uintptr_t getRtti{};
            if (!GraphRead::Pointer(niNodeVtbl + kSlotGetRtti, getRtti) || !r.InImage(getRtti)) {
                r.detail = "NiNode GetRTTI slot unreadable";
                return r;
            }
            r.niNodeRtti = Addr(reinterpret_cast<GetRttiFn>(getRtti)(nullptr));
            if (!r.niNodeRtti) {
                r.detail = "NiNode GetRTTI returned null";
                return r;
            }

            r.ok = true;
            r.detail = "ok";
            return r;
        }

        const Resolved& Resolve()
        {
            static const Resolved resolved = ResolveContract();
            return resolved;
        }

        // Live, retained graph reads run in the engine frame drain. Keep SEH
        // guards and image/RTTI checks, but never call VirtualQuery per field:
        // that diagnostic path stalled the game for 160-804 ms per hair tick.
        // SEH helpers contain only POD, never owning C++ objects.

        struct ChildArray
        {
            std::uintptr_t base{};
            std::uint16_t size{};
        };

        // Called only inside an SEH boundary. Snapshot header and memcpy share
        // one boundary; mutation validation uses the guarded wrapper below.
        bool ReadChildHeaderUnchecked(const void* node, ChildArray& out)
        {
            const auto address = Addr(node);
            const auto base = *reinterpret_cast<const std::uintptr_t*>(address + kChildrenBase);
            const auto size = *reinterpret_cast<const std::uint16_t*>(address + kChildrenSize);
            const auto maxSize = *reinterpret_cast<const std::uint16_t*>(address + kChildrenMax);
            if (size > maxSize || (size && !base)) return false;
            out = { base, size };
            return true;
        }

        bool ReadChildArray(const void* node, ChildArray& out)
        {
            __try {
                return ReadChildHeaderUnchecked(node, out);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }

        // Engine NiRTTI chain walk, as in helper ID 147225: rtti = vtbl[2](object),
        // then rtti = rtti->base (+8) until null.
        bool ReadObjectType(const Resolved& r, const void* object, bool& isNode)
        {
            isNode = false;
            if (!object) return false;
            __try {
                const auto vtbl = *reinterpret_cast<const std::uintptr_t*>(object);
                if (!r.InImage(vtbl)) return false;
                const auto getRtti = *reinterpret_cast<const std::uintptr_t*>(vtbl + kSlotGetRtti);
                if (!r.InImage(getRtti)) return false;
                auto rtti = Addr(reinterpret_cast<GetRttiFn>(getRtti)(const_cast<void*>(object)));
                for (int i = 0; i < kMaxRttiDepth && rtti; ++i) {
                    if (!r.InImage(rtti)) return false;
                    if (rtti == r.niNodeRtti) {
                        isNode = true;
                        return true;
                    }
                    rtti = *reinterpret_cast<const std::uintptr_t*>(rtti + 8);
                }
                return rtti == 0;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }

        bool ReadChildren(const void* node, std::array<std::uintptr_t, kMaxSnapshotObjects>& children, std::uint16_t& count)
        {
            __try {
                ChildArray header{};
                if (!ReadChildHeaderUnchecked(node, header) || header.size > children.size()) return false;
                if (header.size) std::memcpy(children.data(), reinterpret_cast<const void*>(header.base), header.size * sizeof(void*));
                count = header.size;
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }

        // Occurrences of child in parent's array, or -1 when unreadable.
        int CountEntries(const ChildArray& children, const void* child)
        {
            int hits = 0;
            for (std::uint16_t i = 0; i < children.size; ++i) {
                std::uintptr_t entry{};
                if (!GraphRead::Pointer(children.base + i * sizeof(void*), entry)) return -1;
                if (entry == Addr(child)) ++hits;
            }
            return hits;
        }

        int CountEntries(const void* parent, const void* child)
        {
            ChildArray children{};
            return ReadChildArray(parent, children) ? CountEntries(children, child) : -1;
        }

        std::uint16_t GetChildIndex(::RE::NiAVObject* object)
        {
            std::uint16_t index = kDetachedIndex;
            if (object) GraphRead::U16(Addr(object) + kChildIndex, index);
            return index;
        }

        enum class Ancestry { No, Yes, Unknown };

        // Is node, or any of its ancestors, the candidate? Bounded against cycles.
        Ancestry IsSelfOrAncestor(const void* node, const void* candidate)
        {
            auto cursor = Addr(node);
            for (int i = 0; i < kMaxAncestorHops && cursor; ++i) {
                if (cursor == Addr(candidate)) return Ancestry::Yes;
                if (!GraphRead::Pointer(cursor + kParent, cursor)) return Ancestry::Unknown;
            }
            return cursor ? Ancestry::Unknown : Ancestry::No;
        }

        void RawIncRef(const void* object) noexcept
        {
            REX::W32::InterlockedIncrement(reinterpret_cast<volatile std::uint32_t*>(Addr(object) + kRefCount));
        }

        // Engine-exact release: on 1 -> 0 call vtbl[1] DeleteThis.
        void RawDecRef(const Resolved& r, const void* object) noexcept
        {
            if (REX::W32::InterlockedDecrement(reinterpret_cast<volatile std::uint32_t*>(Addr(object) + kRefCount)) != 0) return;
            std::uintptr_t vtbl{}, deleter{};
            if (GraphRead::Pointer(Addr(object), vtbl) && GraphRead::Pointer(vtbl + kSlotDeleteThis, deleter) && r.InImage(deleter)) {
                reinterpret_cast<DeleteThisFn>(deleter)(const_cast<void*>(object));
            }
        }

        // Shared pre-flight for the mutating ops.
        bool ValidateNodePair(const Resolved& r, ::RE::NiNode* parent, ::RE::NiAVObject* child, ChildArray& children, std::string* err)
        {
            if (!r.ok) return Fail(err, r.detail);
            if (!parent || !child) return Fail(err, "null parent/child");
            if (Addr(parent) == Addr(child)) return Fail(err, "parent == child");
            bool isNode{};
            if (!ReadObjectType(r, parent, isNode) || !isNode) return Fail(err, "parent is not a NiNode (engine NiRTTI chain)");
            if (!ReadChildArray(parent, children)) return Fail(err, "parent child-array invalid/unreadable");
            return true;
        }
    }

    bool EnsureResolved(std::string* status)
    {
        const auto& r = Resolve();
        if (status) *status = r.detail;
        return r.ok;
    }

    ::RE::NiNode* GetParent(::RE::NiAVObject* object)
    {
        std::uintptr_t parent{};
        if (!object || !GraphRead::Pointer(Addr(object) + kParent, parent)) return nullptr;
        return reinterpret_cast<::RE::NiNode*>(parent);
    }

    bool CollectObjects(::RE::NiAVObject* root, std::vector<::RE::NiPointer<::RE::NiAVObject>>& objects)
    {
        objects.clear();
        const auto& r = Resolve();
        bool rootIsNode{};
        if (!r.ok || !root || !ReadObjectType(r, root, rootIsNode)) return false;

        struct Pending
        {
            ::RE::NiPointer<::RE::NiAVObject> object;
            bool isNode;
        };
        std::vector<Pending> pending;
        Util::BoundedPointerSet<kMaxSnapshotObjects * 2> visited;
        pending.push_back({ ::RE::NiPointer<::RE::NiAVObject>{ root }, rootIsNode });
        std::array<std::uintptr_t, kMaxSnapshotObjects> children{};
        const auto abandon = [&] {
            objects.clear();
            return false;
        };
        while (!pending.empty()) {
            auto entry = std::move(pending.back());
            pending.pop_back();
            // Also refuses cycles/duplicate children in a malformed subtree.
            if (objects.size() >= kMaxSnapshotObjects || !visited.Insert(Addr(entry.object.get()))) return abandon();
            objects.push_back(entry.object);
            if (!entry.isNode) continue;
            std::uint16_t childCount{};
            if (!ReadChildren(entry.object.get(), children, childCount)) return abandon();
            for (std::uint16_t i = 0; i < childCount; ++i) {
                if (!children[i]) continue;
                auto* child = reinterpret_cast<::RE::NiAVObject*>(children[i]);
                bool isNode{};
                if (!ReadObjectType(r, child, isNode) || pending.size() + objects.size() >= kMaxSnapshotObjects) return abandon();
                pending.push_back({ ::RE::NiPointer<::RE::NiAVObject>{ child }, isNode });
            }
        }
        return true;
    }

    bool IsInSubtree(::RE::NiAVObject* object, ::RE::NiAVObject* root)
    {
        const auto& r = Resolve();
        if (!r.ok || !object || !root) return false;
        __try {
            auto current = Addr(object);
            for (int i = 0; current && i < kMaxAncestorHops; ++i) {
                if (current == Addr(root)) return true;
                if (!r.InImage(*reinterpret_cast<const std::uintptr_t*>(current))) return false;
                current = *reinterpret_cast<const std::uintptr_t*>(current + kParent);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
        return false;
    }

    bool AttachChild(::RE::NiNode* parent, ::RE::NiAVObject* child, std::string* err)
    {
        const auto& r = Resolve();
        ChildArray children{};
        if (!ValidateNodePair(r, parent, child, children, err)) return false;
        const auto currentParent = GetParent(child);
        if (currentParent == parent) return Fail(err, "child already attached to this parent");
        if (currentParent) return Fail(err, "child already has a parent (use Reparent)");
        if (const auto ancestry = IsSelfOrAncestor(parent, child); ancestry != Ancestry::No) {
            return Fail(err, ancestry == Ancestry::Yes ? "attach would create a cycle (child is an ancestor of parent)" :
                "could not prove attach cycle safety");
        }
        if (CountEntries(children, child) != 0) return Fail(err, "child already present in parent's child array");
        {
            SuitProtocol::FrameProfiler::Scope scope{ SuitProtocol::PerfZone::ProxyAttachNative };
            parent->AttachChild(child, true);
        }

        if (GetParent(child) != parent) return Fail(err, "post: child->parent != parent after AttachChild");
        const auto index = GetChildIndex(child);
        const auto hits = CountEntries(parent, child);
        if (index == kDetachedIndex || hits != 1) {
            return Fail(err, std::format("post: childIndex=0x{:X} entries={} after AttachChild", index, hits));
        }
        return true;
    }

    bool DetachChild(::RE::NiNode* parent, ::RE::NiAVObject* child, std::string* err)
    {
        const auto& r = Resolve();
        ChildArray children{};
        if (!ValidateNodePair(r, parent, child, children, err)) return false;
        if (GetParent(child) != parent) return Fail(err, "child->parent != parent (refusing detach)");
        const auto index = GetChildIndex(child);
        if (index == kDetachedIndex || index >= children.size) {
            return Fail(err, std::format("childIndex 0x{:X} invalid for parent's array", index));
        }
        std::uintptr_t slotValue{};
        if (!GraphRead::Pointer(children.base + index * sizeof(void*), slotValue) || slotValue != Addr(child)) {
            return Fail(err, "parent's array slot does not hold the child");
        }

        // Strong guard so the child cannot be destroyed mid-operation; the
        // out-pointer variant transfers the array's reference to us and we
        // release it after verification.
        RawIncRef(child);
        ::RE::NiPointer<::RE::NiAVObject> transferred;
        {
            SuitProtocol::FrameProfiler::Scope scope{ SuitProtocol::PerfZone::ProxyDetachNative };
            parent->DetachChild(child, transferred);
        }
        bool ok = true;
        if (GetParent(child)) ok = Fail(err, "post: child->parent still set after DetachChild");
        else if (GetChildIndex(child) != kDetachedIndex) ok = Fail(err, "post: childIndex not 0xFFFF after DetachChild");
        else if (CountEntries(parent, child) != 0) ok = Fail(err, "post: child still present in parent's array");
        else if (transferred.get() != child) ok = Fail(err, "post: DetachChild out-pointer did not return the child");
        transferred.reset(); // The array's transferred reference.
        RawDecRef(r, child); // Our guard.
        return ok;
    }

    bool Reparent(::RE::NiAVObject* child, ::RE::NiNode* newParent, std::string* err)
    {
        const auto& r = Resolve();
        if (!r.ok) return Fail(err, r.detail);
        if (!child || !newParent) return Fail(err, "null child/newParent");
        if (const auto ancestry = IsSelfOrAncestor(newParent, child); ancestry != Ancestry::No) {
            return Fail(err, ancestry == Ancestry::Yes ? "reparent would create a cycle" : "could not prove reparent cycle safety");
        }

        RawIncRef(child); // Survive the detach window.
        auto* oldParent = GetParent(child);
        std::string error;
        bool ok = false;
        if (oldParent == newParent) error = "child already attached to newParent";
        else ok = (!oldParent || DetachChild(oldParent, child, &error)) && AttachChild(newParent, child, &error);
        if (!ok && oldParent && !GetParent(child)) {
            std::string rollbackError;
            Fail(err, AttachChild(oldParent, child, &rollbackError) ? std::format("{}; restored old parent", error) :
                std::format("{}; rollback to old parent failed: {}", error, rollbackError));
        } else if (!ok) {
            Fail(err, error);
        }
        RawDecRef(r, child);
        return ok;
    }

    namespace
    {
        struct OwnedRigSync
        {
            std::uint16_t index{}, count{};
            float before{}, after{};
            bool matched{};
        };

        // Retained actor/clone in the permitted frame drain. Guard the actual
        // bounded access, not page permissions: VirtualQuery here measured
        // 7-40 ms per update. POD only, with no C++ unwinding through SEH.
        const char* SyncOwnedRigLocal(std::uintptr_t address, std::uintptr_t expectedVtable,
            ::RE::NiAVObject* owned, OwnedRigSync& result) noexcept
        {
            __try {
                if (*reinterpret_cast<const std::uintptr_t*>(address) != expectedVtable) return "actor rig contract rejected";
                auto* model = reinterpret_cast<::RE::BGSModelNode*>(address);
                const auto count = model->nodes.size();
                if (count > 16384 || (count && !model->nodes.data())) return "actor rig map invalid";
                const ::RE::BGSModelNode::NodeEntry* match{};
                for (const auto& entry : model->nodes) {
                    if (entry.node != owned) continue;
                    if (match) return "ambiguous owned rig entry";
                    match = &entry;
                }
                if (!match) return nullptr; // Next rig rebuild imports the current node local.
                const auto boneCount = model->rigBoneCount;
                auto* rig = model->rig;
                if (!boneCount || match->rigIndex >= boneCount || !rig || !rig->local || !rig->local->data) {
                    return "owned rig transform unavailable";
                }
                auto& local = rig->local->data[match->rigIndex];
                result = { match->rigIndex, boneCount, local.scale, owned->local.scale, true };
                local = owned->local;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return "owned rig transform inaccessible";
            }
            return nullptr;
        }
    }

    bool UpdateOwnedVisual(::RE::NiAVObject* root, ::RE::NiAVObject* actorRoot, std::string* err)
    {
        const auto& r = Resolve();
        if (!r.ok || !root) return Fail(err, "owned visual unavailable");
        // Full Update recomputes world/bounds recursively. The normal BSFadeNode
        // rig update can preserve the previous tiny world scale after a direct
        // local write. flags=0 bypasses that cached rig/controller path.
        static const auto modelVtable = ::REL::Relocation<std::uintptr_t>{ ::RE::BGSModelNode::VTABLE[0] }.address();
        // The actor rig adopts attached nodes and later stamps their world
        // transforms from its own local buffer. Keep only this owned node's
        // entry in sync; a scene-node-only update is overwritten next frame.
        // Re-resolve on each change: attaching scene props can rebuild the map.
        if (auto* fadeRoot = actorRoot ? actorRoot->GetAsFadeNode() : nullptr) {
            if (const auto modelAddress = Addr(fadeRoot->bgsModelNode.get())) {
                SuitProtocol::FrameProfiler::Scope scope{ SuitProtocol::PerfZone::OwnedRigSync };
                OwnedRigSync sync;
                if (const auto* error = SyncOwnedRigLocal(modelAddress, modelVtable, root, sync)) return Fail(err, error);
                if (sync.matched && std::abs(sync.before - sync.after) > 0.00001F) {
                    REX::INFO("[Proxy] synchronized owned rig entry {}/{} scale {:.6f} -> {:.6f}",
                        sync.index, sync.count, sync.before, sync.after);
                }
            }
        }
        ::RE::NiUpdateData data{};
        data.flags = data.flags2 = data.flags3 = 0;
        root->Update(&data);
        return true;
    }

    bool CreateEquippedHelmetVisual(::RE::TESBoundObject* helmet, ::RE::NiPointer<::RE::NiAVObject>& out, std::string* err)
    {
        const auto& r = Resolve();
        if (!r.ok) return Fail(err, r.detail);
        if (!helmet) return Fail(err, "null helmet");
        out.reset();
        // NULL requester selects the world-model path. Passing an actor routes
        // ARMO clones into a bare skeleton without geometry.
        {
            SuitProtocol::FrameProfiler::Scope scope{ SuitProtocol::PerfZone::ProxyCloneNative };
            helmet->Clone3D(nullptr, out);
        }
        if (!out) return Fail(err, "Clone3D produced no visual (model not loadable for this form?)");
        std::uint16_t children{};
        if (!GraphRead::U16(Addr(out.get()) + kChildrenSize, children) || !children) {
            out.reset();
            return Fail(err, "Clone3D result has no children (no geometry?)");
        }
        if (GetParent(out.get()) || GetChildIndex(out.get()) != kDetachedIndex) {
            out.reset();
            return Fail(err, "Clone3D result unexpectedly parented; refusing to hand it out");
        }
        return true;
    }
}
