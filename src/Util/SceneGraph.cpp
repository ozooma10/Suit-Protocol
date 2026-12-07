#include "Util/SceneGraph.h"
#include "Util/FrameProfiler.h"

#include "RE/N/NiSmartPointer.h"
#include "RE/N/NiUpdateData.h"
#include "RE/B/BGSModelNode.h"
#include "RE/B/BSFadeNode.h"
#include "RE/T/TESBoundObject.h"

#include <cmath>

namespace SuitProtocol::Util
{
    namespace
    {
        bool Fail(std::string* err, const char* message)
        {
            if (err) *err = message;
            return false;
        }

        bool WouldCreateCycle(const ::RE::NiNode* parent, const ::RE::NiAVObject* child)
        {
            for (const ::RE::NiAVObject* node = parent; node; node = node->parent) {
                if (node == child) return true;
            }
            return false;
        }
    }

    void CollectObjects(::RE::NiAVObject* root, std::vector<::RE::NiPointer<::RE::NiAVObject>>& objects)
    {
        objects.clear();
        if (!root) return;
        objects.emplace_back(root);
        for (std::size_t i = 0; i < objects.size(); ++i) {
            const auto* node = objects[i]->GetAsNiNode();
            if (!node) continue;
            for (std::uint16_t slot = 0; slot < node->childrenSize; ++slot) {
                // The array keeps null holes below its used size.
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

    bool AttachChild(::RE::NiNode* parent, ::RE::NiAVObject* child, std::string* err)
    {
        if (!parent || !child) return Fail(err, "null parent/child");
        if (child->parent) return Fail(err, "child already has a parent (use Reparent)");
        if (WouldCreateCycle(parent, child)) return Fail(err, "attach would create a cycle");
        {
            SuitProtocol::FrameProfiler::Scope scope{ SuitProtocol::PerfZone::ProxyAttachNative };
            parent->AttachChild(child, true);
        }
        return child->parent == parent || Fail(err, "AttachChild did not attach the child");
    }

    bool DetachChild(::RE::NiNode* parent, ::RE::NiAVObject* child, std::string* err)
    {
        if (!parent || !child) return Fail(err, "null parent/child");
        if (child->parent != parent) return Fail(err, "child does not belong to this parent");
        // Holds the array's reference so the child survives until return.
        ::RE::NiPointer<::RE::NiAVObject> transferred;
        {
            SuitProtocol::FrameProfiler::Scope scope{ SuitProtocol::PerfZone::ProxyDetachNative };
            parent->DetachChild(child, transferred);
        }
        return !child->parent || Fail(err, "DetachChild did not detach the child");
    }

    bool Reparent(::RE::NiAVObject* child, ::RE::NiNode* newParent, std::string* err)
    {
        if (!child || !newParent) return Fail(err, "null child/newParent");
        if (child->parent == newParent) return Fail(err, "child already attached to newParent");
        if (WouldCreateCycle(newParent, child)) return Fail(err, "reparent would create a cycle");
        // AttachChild detaches from the old parent first, which may drop the last reference.
        const ::RE::NiPointer<::RE::NiAVObject> keepAlive{ child };
        {
            SuitProtocol::FrameProfiler::Scope scope{ SuitProtocol::PerfZone::ProxyAttachNative };
            newParent->AttachChild(child, true);
        }
        return child->parent == newParent || Fail(err, "AttachChild did not reparent the child");
    }

    bool UpdateOwnedVisual(::RE::NiAVObject* root, ::RE::NiAVObject* actorRoot, std::string* err)
    {
        if (!root) return Fail(err, "owned visual unavailable");
        // The actor rig adopts attached nodes and later stamps their world
        // transforms from its own local buffer. Keep only this owned node's
        // entry in sync; a scene-node-only update is overwritten next frame.
        // Re-resolve on each change: attaching scene props can rebuild the map.
        auto* fadeRoot = actorRoot ? actorRoot->GetAsFadeNode() : nullptr;
        if (auto* model = fadeRoot ? fadeRoot->bgsModelNode.get() : nullptr) {
            SuitProtocol::FrameProfiler::Scope scope{ SuitProtocol::PerfZone::OwnedRigSync };
            const ::RE::BGSModelNode::NodeEntry* match{};
            for (const auto& entry : model->nodes) {
                if (entry.node != root) continue;
                if (match) return Fail(err, "ambiguous owned rig entry");
                match = &entry;
            }
            // Without an entry, the next rig rebuild imports the current node local.
            if (match) {
                const auto* rig = model->rig;
                if (match->rigIndex >= model->rigBoneCount || !rig || !rig->local || !rig->local->data) {
                    return Fail(err, "owned rig transform unavailable");
                }
                auto& local = rig->local->data[match->rigIndex];
                if (std::abs(local.scale - root->local.scale) > 0.00001F) {
                    REX::INFO("[Proxy] synchronized owned rig entry {}/{} scale {:.6f} -> {:.6f}",
                        match->rigIndex, model->rigBoneCount, local.scale, root->local.scale);
                }
                local = root->local;
            }
        }
        // Full Update recomputes world/bounds recursively. The normal BSFadeNode
        // rig update can preserve the previous tiny world scale after a direct
        // local write. flags=0 bypasses that cached rig/controller path.
        ::RE::NiUpdateData data{};
        data.flags = data.flags2 = data.flags3 = 0;
        root->Update(&data);
        return true;
    }

    bool CreateEquippedHelmetVisual(::RE::TESBoundObject* helmet, ::RE::NiPointer<::RE::NiAVObject>& out, std::string* err)
    {
        out.reset();
        if (!helmet) return Fail(err, "null helmet");
        {
            SuitProtocol::FrameProfiler::Scope scope{ SuitProtocol::PerfZone::ProxyCloneNative };
            helmet->Clone3D(nullptr, out);
        }
        if (!out) return Fail(err, "Clone3D produced no visual (model not loadable for this form?)");
        // An empty root has nothing to show.
        if (const auto* node = out->GetAsNiNode(); node && !node->childrenSize) {
            out.reset();
            return Fail(err, "Clone3D result has no children (no geometry?)");
        }
        if (out->parent) {
            out.reset();
            return Fail(err, "Clone3D result is already parented");
        }
        return true;
    }
}
