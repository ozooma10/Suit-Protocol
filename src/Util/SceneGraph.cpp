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

    bool UpdateOwnedVisual(::RE::NiAVObject* root, ::RE::NiAVObject* actorRoot)
    {
        if (!root) return false;
        // Keep the actor rig's local buffer entry in sync when it has adopted this node;
        // a scene-node-only update is overwritten on the next rig compose.
        auto* fadeRoot = actorRoot ? actorRoot->GetAsFadeNode() : nullptr;
        if (auto* model = fadeRoot ? fadeRoot->bgsModelNode.get() : nullptr) {
            SuitProtocol::FrameProfiler::Scope scope{ SuitProtocol::PerfZone::OwnedRigSync };
            const ::RE::BGSModelNode::NodeEntry* match{};
            for (const auto& entry : model->nodes) {
                if (entry.node != root) continue;
                if (match) return false;
                match = &entry;
            }
            if (match) {
                const auto* rig = model->rig;
                if (match->rigIndex >= model->rigBoneCount || !rig || !rig->local || !rig->local->data) {
                    return false;
                }
                auto& local = rig->local->data[match->rigIndex];
                if (std::abs(local.scale - root->local.scale) > 0.00001F) {
                    REX::INFO("[Proxy] synchronized owned rig entry {}/{} scale {:.6f} -> {:.6f}",
                        match->rigIndex, model->rigBoneCount, local.scale, root->local.scale);
                }
                local = root->local;
            }
        }
        ::RE::NiUpdateData data{};
        data.flags = data.flags2 = data.flags3 = 0;
        root->Update(&data);
        return true;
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
        return true;
    }
}
