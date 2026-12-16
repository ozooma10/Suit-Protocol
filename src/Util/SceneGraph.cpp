#include "Util/SceneGraph.h"
#include "Util/FrameProfiler.h"

#include "RE/N/NiSmartPointer.h"
#include "RE/N/NiUpdateData.h"
#include "RE/B/BGSModelNode.h"
#include "RE/B/BSFadeNode.h"
#include "RE/T/TESBoundObject.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>

namespace SuitProtocol::Util
{
    void CollectObjects(::RE::NiAVObject* root, std::vector<::RE::NiPointer<::RE::NiAVObject>>& objects)
    {
        objects.clear();
        if (!root) return;
        objects.emplace_back(root);
        for (std::size_t i = 0; i < objects.size(); ++i) {
            const auto* node = objects[i]->GetAsNiNode();
            if (!node) continue;
            for (std::uint16_t slot = 0; slot < node->childrenSize; ++slot) {
                if (auto* child = node->children[slot]) objects.emplace_back(child);
            }
        }
    }

    void CollectObjects(::RE::NiAVObject* root, std::vector<::RE::NiAVObject*>& objects)
    {
        objects.clear();
        if (!root) return;
        objects.push_back(root);
        for (std::size_t i = 0; i < objects.size(); ++i) {
            const auto* node = objects[i]->GetAsNiNode();
            if (!node) continue;
            for (std::uint16_t slot = 0; slot < node->childrenSize; ++slot) {
                if (auto* child = node->children[slot]) objects.push_back(child);
            }
        }
    }

    bool IsInSubtree(::RE::NiAVObject* object, ::RE::NiAVObject* root)
    {
        if (!root) return false;
        for (auto* node = object; node; node = node->parent) {
            if (node == root) return true;
        }
        return false;
    }

    bool AttachChild(::RE::NiNode* parent, ::RE::NiAVObject* child)
    {
        if (!parent || !child || child->parent == parent) return false;
        // AttachChild detaches from any previous parent first, which may drop the last ref.
        const ::RE::NiPointer<::RE::NiAVObject> keepAlive{ child };
        {
            SuitProtocol::FrameProfiler::Scope scope{ SuitProtocol::PerfZone::ProxyAttachNative };
            parent->AttachChild(child, true);
        }
        return child->parent == parent;
    }

    bool DetachChild(::RE::NiNode* parent, ::RE::NiAVObject* child)
    {
        if (!parent || !child || child->parent != parent) return false;
        ::RE::NiPointer<::RE::NiAVObject> transferred;
        {
            SuitProtocol::FrameProfiler::Scope scope{ SuitProtocol::PerfZone::ProxyDetachNative };
            parent->DetachChild(child, transferred);
        }
        return !child->parent;
    }

    bool UpdateOwnedVisualSubtree(::RE::NiAVObject* root,
                                  std::span<::RE::NiAVObject* const> rigSyncChildren,
                                  ::RE::NiAVObject* actorRoot,
                                  OwnedRigCache* cache)
    {
        if (!root) return false;
        // Keep the actor rig's local buffer entries in sync for root and any articulated children
        // using the verified slot cache (falling back to one linear pass over model->nodes on miss),
        // then issue a single top-down NiAVObject::Update.
        auto* fadeRoot = actorRoot ? actorRoot->GetAsFadeNode() : nullptr;
        if (auto* model = fadeRoot ? fadeRoot->bgsModelNode.get() : nullptr) {
            SuitProtocol::FrameProfiler::Scope scope{ SuitProtocol::PerfZone::OwnedRigSync };
            constexpr std::size_t kMaxTargets = OwnedRigCache::kMaxTargets;
            std::array<::RE::NiAVObject*, kMaxTargets> targets{};
            std::array<const ::RE::BGSModelNode::NodeEntry*, kMaxTargets> matches{};
            std::size_t targetCount = 0;
            targets[targetCount++] = root;
            for (auto* child : rigSyncChildren) {
                if (child && child != root && targetCount < kMaxTargets) {
                    targets[targetCount++] = child;
                }
            }

            const auto* nodesData = model->nodes.data();
            const auto nodesSize = model->nodes.size();
            bool cacheHit = false;
            if (cache &&
                cache->model == model &&
                cache->rig == model->rig &&
                cache->nodesData == nodesData &&
                cache->nodesSize == nodesSize &&
                cache->rigBoneCount == model->rigBoneCount &&
                cache->targetCount == targetCount) {
                cacheHit = true;
                for (std::size_t i = 0; i < targetCount; ++i) {
                    if (cache->targets[i] != targets[i]) {
                        cacheHit = false;
                        break;
                    }
                    const auto slot = cache->nodeSlots[i];
                    if (slot == OwnedRigCache::kInvalidSlot) continue;
                    if (slot >= nodesSize || !nodesData || nodesData[slot].node != targets[i]) {
                        cacheHit = false;
                        break;
                    }
                    matches[i] = &nodesData[slot];
                }
            }

            if (!cacheHit) {
                matches.fill(nullptr);
                std::array<std::uint32_t, kMaxTargets> foundSlots{};
                foundSlots.fill(OwnedRigCache::kInvalidSlot);
                for (std::uint32_t slot = 0; slot < nodesSize; ++slot) {
                    const auto& entry = nodesData[slot];
                    auto* node = entry.node;
                    if (!node) continue;
                    for (std::size_t i = 0; i < targetCount; ++i) {
                        if (node != targets[i]) continue;
                        if (matches[i]) {
                            if (cache) cache->Reset();
                            return false;
                        }
                        matches[i] = &entry;
                        foundSlots[i] = slot;
                    }
                }
                if (cache) {
                    cache->model = model;
                    cache->rig = model->rig;
                    cache->nodesData = nodesData;
                    cache->nodesSize = nodesSize;
                    cache->rigBoneCount = model->rigBoneCount;
                    cache->targetCount = static_cast<std::uint8_t>(targetCount);
                    cache->targets.fill(nullptr);
                    for (std::size_t i = 0; i < targetCount; ++i) {
                        cache->targets[i] = targets[i];
                    }
                    cache->nodeSlots = foundSlots;
                }
            }

            const auto* rig = model->rig;
            auto* localData = (rig && rig->local) ? rig->local->data : nullptr;
            for (std::size_t i = 0; i < targetCount; ++i) {
                const auto* match = matches[i];
                if (!match) continue;
                if (match->rigIndex >= model->rigBoneCount || !localData) {
                    if (cache) cache->Reset();
                    return false;
                }
                auto& local = localData[match->rigIndex];
                auto* target = targets[i];
                if (i == 0 && std::abs(local.scale - target->local.scale) > 0.00001F) {
                    REX::DEBUG("[Proxy] synchronized owned rig entry {}/{} scale {:.6f} -> {:.6f}",
                        match->rigIndex, model->rigBoneCount, local.scale, target->local.scale);
                }
                local = target->local;
            }
        }
        ::RE::NiUpdateData data{};
        data.flags = data.flags2 = data.flags3 = 0;
        root->Update(&data);
        return true;
    }

    bool UpdateOwnedVisual(::RE::NiAVObject* root, ::RE::NiAVObject* actorRoot, OwnedRigCache* cache)
    {
        return UpdateOwnedVisualSubtree(root, {}, actorRoot, cache);
    }

    std::size_t StripCollision(::RE::NiAVObject* root)
    {
        if (!root) return 0;
        // Ground-object NIFs (*_go.nif) carry a dynamic bhkNPCollisionObject +
        // bhkPhysicsSystem. While unattached to a bhkWorld it sits dormant, but
        // actor scene-graph collision passes (furniture entry, ship/cell physics
        // attach) call bhkNPCollisionObject::AddToWorld on every descendant
        // collisionObject, spawning a live Havok rigid body that falls under
        // gravity and overrides NiAVObject::UpdateWorldData.
        // Verified 1.16.244 Address Library ID for NiAVObject::SetCollisionObject:
        //   REL::ID(42124) (RVA 0x459230).
        using SetCollisionFn = void (*)(::RE::NiAVObject*, ::RE::NiCollisionObject*);
        static const REL::Relocation<SetCollisionFn> setCollision{ REL::ID(42124) };
        static_assert(offsetof(::RE::NiAVObject, collisionObject) == 0x110);

        std::vector<::RE::NiAVObject*> objects;
        CollectObjects(root, objects);
        std::size_t stripped{};
        for (auto* object : objects) {
            if (!object || !object->collisionObject) continue;
            setCollision(object, nullptr);
            ++stripped;
        }
        return stripped;
    }

    bool CreateEquippedHelmetVisual(::RE::TESBoundObject* helmet, ::RE::NiPointer<::RE::NiAVObject>& out)
    {
        out.reset();
        if (!helmet) return false;
        {
            SuitProtocol::FrameProfiler::Scope scope{ SuitProtocol::PerfZone::ProxyCloneNative };
            helmet->Clone3D(nullptr, out);
        }
        if (!out) return false;
        if (const auto* node = out->GetAsNiNode(); node && !node->childrenSize) {
            out.reset();
            return false;
        }
        const auto stripped = StripCollision(out.get());
        if (stripped) {
            REX::DEBUG("[Proxy] stripped {} collision object(s) from cloned helmet {:08X}", stripped, helmet->formID);
        }
        return true;
    }

    namespace
    {
        struct ModelDbDemandArgs
        {
            std::uint32_t lodFlags{};
            std::uint8_t flags{ 0x2D };
            std::uint8_t pad1{};
            std::uint16_t pad2{};
        };
        static_assert(sizeof(ModelDbDemandArgs) == 8);

        // BSModelDB::Demand
        std::uint32_t DemandModel(const char* path, void** outEntry, const ModelDbDemandArgs* args)
        {
            using Demand = std::uint32_t (*)(const char*, void**, const ModelDbDemandArgs*);
            static const REL::Relocation<Demand> demand{ REL::ID(127172) };
            return demand(path, outEntry, args);
        }

        // NiObject::Clone
        ::RE::NiObject* CloneObject(::RE::NiObject* proto)
        {
            using Clone = ::RE::NiObject* (*)(::RE::NiObject*);
            static const REL::Relocation<Clone> clone{ REL::ID(147157) };
            return clone(proto);
        }
    } // namespace

    bool CreateLooseModelVisual(const char* meshPath, ::RE::NiPointer<::RE::NiAVObject>& out)
    {
        out.reset();
        if (!meshPath || !*meshPath) return false;

        void* entry{};
        const ModelDbDemandArgs args{};
        const std::uint32_t err = DemandModel(meshPath, &entry, &args);
        if (err != 0 || !entry) return false;

        // BSModelDB entry layout verified in Clone3D_Build (0x140A71A2D / 0x140A71B8E):
        //   entry+0x20 = cached prototype NiAVObject*
        //   entry->vtable[+0x08](entry) = release entry reference
        auto* proto = *reinterpret_cast<::RE::NiAVObject* const*>(reinterpret_cast<const std::byte*>(entry) + 0x20);
        ::RE::NiPointer<::RE::NiAVObject> cloned;
        if (proto) {
            // NiObject::Clone returns a fresh refcount-0 clone; NiPointer construction bumps 0 -> 1.
            if (auto* raw = CloneObject(proto)) {
                cloned = ::RE::NiPointer<::RE::NiAVObject>{ static_cast<::RE::NiAVObject*>(raw) };
            }
        }
        using ReleaseEntryFn = void (*)(void*);
        const auto vtbl = *reinterpret_cast<const std::uintptr_t* const*>(entry);
        reinterpret_cast<ReleaseEntryFn>(vtbl[1])(entry);

        if (!cloned || cloned->parent) return false;
        if (const auto* node = cloned->GetAsNiNode(); node && !node->childrenSize) return false;
        (void)StripCollision(cloned.get());
        out = std::move(cloned);
        return true;
    }
}
