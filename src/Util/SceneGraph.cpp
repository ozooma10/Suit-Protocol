#include "pch.h"

#include "Util/SceneGraph.h"
#include "Util/BoundedPointerSet.h"
#include "Util/FrameProfiler.h"
#include "Util/VerifiedNative.h"
#include "Util/SceneGraphRead.h"

#include "RE/N/NiSmartPointer.h"
#include "RE/N/NiUpdateData.h"
#include "RE/B/BGSModelNode.h"
#include "RE/T/TESBoundObject.h"

#include <Windows.h>

#include <array>
#include <cstring>
#include <format>

// Implementation notes live in SceneGraph.h and the module note
// engine.scene_graph_attach. Everything here works on RAW offsets: the CLSF
// NiNode/NiAVObject member and method declarations are not trusted (their
// vtable indices are provably wrong on 1.16.244 and caused the Suit Protocol
// crash this wrapper replaces).
namespace OSF::RE
{
    namespace
    {
        // Verified 1.16.244 layout.
        constexpr std::ptrdiff_t kRefCount = 0x08;
        constexpr std::ptrdiff_t kChildIndex = 0x0C; // u16; 0xFFFF = detached
        constexpr std::ptrdiff_t kParent = 0x38;
        constexpr std::ptrdiff_t kChildrenBase = 0x138; // NiAVObject** m_pBase
        constexpr std::ptrdiff_t kChildrenMax = 0x140; // u16 maxSize
        constexpr std::ptrdiff_t kChildrenSize = 0x142; // u16 size (used range)

        // Vtable slot byte offsets.
        constexpr std::ptrdiff_t kSlotDeleteThis = 0x08;
        constexpr std::ptrdiff_t kSlotGetRtti = 0x10;
        constexpr std::ptrdiff_t kSlotAttachChild = 0x2A0;
        constexpr std::ptrdiff_t kSlotSetAt = 0x2A8;
        constexpr std::ptrdiff_t kSlotDetachChildOut = 0x2B0;
        constexpr std::ptrdiff_t kSlotDetachChild = 0x2B8;

        // AddrLib IDs, all verified nonzero and unique on 1.16.244.
        constexpr std::uint64_t kIdNiNodeVtbl = 497979; // 0x4EEFB60
        constexpr std::uint64_t kIdAttachChild = 147173; // 0x2BD15E0
        constexpr std::uint64_t kIdSetAt = 147174; // 0x2BD1820
        constexpr std::uint64_t kIdDetachChildOut = 147178; // 0x2BD1B20
        constexpr std::uint64_t kIdDetachChild = 147177; // 0x2BD1AD0

        constexpr std::uint16_t kDetachedIndex = 0xFFFF;
        constexpr int kMaxAncestorHops = 128;
        constexpr int kMaxRttiDepth = 32;
        constexpr std::size_t kMaxSnapshotObjects = 512;

        using AttachChildFn = void (*)(void* node, void* child, bool firstAvail);
        using DetachChildOutFn = void (*)(void* node, void* child, void** out);
        using DeleteThisFn = void (*)(void* object);
        using GetRttiFn = void* (*)(void* object);

        struct Resolved
        {
            bool ok{};
            std::string detail;
            std::uintptr_t attachChild{};
            std::uintptr_t detachChildOut{};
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
            const auto base = Util::GetStarfieldBase();
            if (!base) {
                r.detail = "Starfield.exe module not found";
                return r;
            }
            // Code pointers we dispatch through must land inside the module.
            const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
            r.imageBegin = base;
            r.imageEnd = base + nt->OptionalHeader.SizeOfImage;

            const auto resolve = [](std::uint64_t id) { return ::REL::Relocation<std::uintptr_t>{ ::REL::ID(id) }.address(); };
            const auto niNodeVtbl = resolve(kIdNiNodeVtbl);
            r.attachChild = resolve(kIdAttachChild);
            r.detachChildOut = resolve(kIdDetachChildOut);
            if (!niNodeVtbl || !r.attachChild || !r.detachChildOut) {
                r.detail = "AddrLib ID resolution failed (wrong/missing versionlib?)";
                return r;
            }

            // The version contract: the canonical NiNode vtable's attach/detach
            // slots must contain exactly the functions the IDs name. If the
            // engine layout moved, this mismatches and we refuse to operate.
            struct SlotCheck
            {
                std::ptrdiff_t slot;
                std::uintptr_t expected;
                const char* name;
            };
            const SlotCheck checks[] = {
                { kSlotAttachChild, r.attachChild, "AttachChild" },
                { kSlotSetAt, resolve(kIdSetAt), "SetAt" },
                { kSlotDetachChildOut, r.detachChildOut, "DetachChild(out)" },
                { kSlotDetachChild, resolve(kIdDetachChild), "DetachChild" },
            };
            for (const auto& check : checks) {
                std::uintptr_t found{};
                if (!GraphRead::Pointer(niNodeVtbl + check.slot, found) || found != check.expected) {
                    r.detail = std::format("vtable contract mismatch: NiNode vtbl+0x{:X} ({}) = 0x{:X}, expected 0x{:X}",
                        static_cast<std::size_t>(check.slot), check.name, Util::ToRva(found), Util::ToRva(check.expected));
                    return r;
                }
            }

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
            r.detail = std::format("ok: NiNode vtbl=0x{:X} AttachChild=0x{:X} DetachChild(out)=0x{:X} rtti=0x{:X}",
                Util::ToRva(niNodeVtbl), Util::ToRva(r.attachChild), Util::ToRva(r.detachChildOut), Util::ToRva(r.niNodeRtti));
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

        // A dispatchable NiNode virtual from the object's OWN vtable (honors
        // subclass overrides), verified to land in the image.
        std::uintptr_t NodeVirtual(const Resolved& r, const void* node, std::ptrdiff_t slot)
        {
            std::uintptr_t vtbl{}, fn{};
            if (!node || !GraphRead::Pointer(Addr(node), vtbl) || !r.InImage(vtbl)) return 0;
            if (!GraphRead::Pointer(vtbl + slot, fn) || !r.InImage(fn)) return 0;
            return fn;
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
            ::InterlockedIncrement(reinterpret_cast<volatile LONG*>(Addr(object) + kRefCount));
        }

        // Engine-exact release: on 1 -> 0 call vtbl[1] DeleteThis.
        void RawDecRef(const Resolved& r, const void* object) noexcept
        {
            if (::InterlockedDecrement(reinterpret_cast<volatile LONG*>(Addr(object) + kRefCount)) != 0) return;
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
        const auto fn = NodeVirtual(r, parent, kSlotAttachChild);
        if (!fn) return Fail(err, "parent AttachChild slot unreadable/out of image");
        {
            SuitProtocol::FrameProfiler::Scope scope{ SuitProtocol::PerfZone::ProxyAttachNative };
            reinterpret_cast<AttachChildFn>(fn)(parent, child, true);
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
        const auto fn = NodeVirtual(r, parent, kSlotDetachChildOut);
        if (!fn) return Fail(err, "parent DetachChild slot unreadable/out of image");

        // Strong guard so the child cannot be destroyed mid-operation; the
        // out-pointer variant transfers the array's reference to us and we
        // release it after verification.
        RawIncRef(child);
        void* transferred = nullptr;
        {
            SuitProtocol::FrameProfiler::Scope scope{ SuitProtocol::PerfZone::ProxyDetachNative };
            reinterpret_cast<DetachChildOutFn>(fn)(parent, child, &transferred);
        }
        bool ok = true;
        if (GetParent(child)) ok = Fail(err, "post: child->parent still set after DetachChild");
        else if (GetChildIndex(child) != kDetachedIndex) ok = Fail(err, "post: childIndex not 0xFFFF after DetachChild");
        else if (CountEntries(parent, child) != 0) ok = Fail(err, "post: child still present in parent's array");
        else if (transferred != child) ok = Fail(err, "post: DetachChild out-pointer did not return the child");
        if (transferred) RawDecRef(r, transferred); // The array's transferred reference.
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
                const auto boneCount = *reinterpret_cast<const std::uint16_t*>(address + 0x78);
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
        // Full Update (slot 73) recomputes world/bounds recursively. The normal
        // BSFadeNode rig update can preserve the previous tiny world scale after
        // a direct local write. flags=0 bypasses that cached rig/controller path.
        // Current executable: BSFadeNode 126944 -> NiNode 147184 -> slot 79.
        static const auto nodeUpdate = ::REL::Relocation<std::uintptr_t>{ ::REL::ID(147184) }.address();
        static const auto fadeUpdate = ::REL::Relocation<std::uintptr_t>{ ::REL::ID(126944) }.address();
        static const auto worldUpdate = ::REL::Relocation<std::uintptr_t>{ ::REL::ID(147243) }.address();
        static const auto modelVtable = ::REL::Relocation<std::uintptr_t>{ ::REL::ID(400534) }.address();
        static const bool supported =
            Util::VerifiedNative("owned node update", nodeUpdate, 0x2BD21E0) &&
            Util::VerifiedNative("owned fade update", fadeUpdate, 0x2419B00,
                { 0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57,0x48,0x83,0xEC,0x60 }) &&
            Util::VerifiedNative("owned world update", worldUpdate, 0x2BD5000) &&
            Util::VerifiedNative("owned model vtable", modelVtable, 0x4B2F298);
        const auto update = NodeVirtual(r, root, 73 * sizeof(void*));
        if (!supported || (update != nodeUpdate && update != fadeUpdate) ||
            NodeVirtual(r, root, 79 * sizeof(void*)) != worldUpdate) {
            return Fail(err, "owned visual update contract rejected");
        }
        // The actor rig adopts attached nodes and later stamps their world
        // transforms from its own local buffer. Keep only this owned node's
        // entry in sync; a scene-node-only update is overwritten next frame.
        // Re-resolve on each change: attaching scene props can rebuild the map.
        if (actorRoot && NodeVirtual(r, actorRoot, 73 * sizeof(void*)) == fadeUpdate) {
            std::uintptr_t modelAddress{};
            if (!GraphRead::Pointer(Addr(actorRoot) + 0x180, modelAddress)) return Fail(err, "actor model unreadable");
            if (modelAddress) {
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
        using Update = void (*)(::RE::NiAVObject*, ::RE::NiUpdateData*);
        reinterpret_cast<Update>(update)(root, &data);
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
