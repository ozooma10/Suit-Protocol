#include <RE/Starfield.h>
#include <SFSE/SFSE.h>
#include "OSFEngineAPI.h"
#include "OSFSceneAPI.h"
#include "GripEditor.h"
#include <fstream>
#include <nlohmann/json.hpp>

namespace HelmetStudio {
    namespace {
        constexpr float contactFrame = 62.0f;  // last fully worn frame before the F63 prop handoff
        struct Playback {
            int handle{};
            std::string node;
            float time{};
            float speed{};
        };
        struct Watch {
            uint32_t studio{};
            bool carried{};
            int handle{};
            float originalSpeed{};
            std::chrono::steady_clock::time_point deadline;
        };
        void read(const char* text, void* out) {
            const auto items = nlohmann::json::parse(text, nullptr, false);
            if (!items.is_array()) return;
            for (const auto& item : items) {
                if (!item.contains("time") || !item.contains("participants")) continue;
                auto node = item.value("node", std::string{});
                if (!node.starts_with("suitprotocol.route.helmet.head_to_") || node.contains('/')) continue;
                const auto& actors = item.at("participants");
                if (std::find(actors.begin(), actors.end(), 0x14) == actors.end()) continue;
                *static_cast<Playback*>(out) = {item.at("handle").get<int>(), std::move(node),
                                                item.at("time").get<float>(), item.at("speed").get<float>()};
                return;
            }
        }
        // Accessed only on OSF's game-thread frame drain.
        std::unique_ptr<Watch> pending;
        std::uintptr_t generation{};
        int held{};
        int preview{};
        float resumeSpeed{1.0f};
        void tick(void* token, bool execute) {
            if (!pending || reinterpret_cast<std::uintptr_t>(token) != generation) return;
            auto* api = OSF::API::RequestEngineAPI();
            if (!execute || !api) { pending.reset(); return; }
            auto* player = RE::PlayerCharacter::GetSingleton();
            // Once the real removal is held, only its ownership and cell matter.
            // Avoid serializing the scene registry while the author moves the prop.
            if (held && held == pending->handle && pending->carried) {
                auto* osf = OSF::API::RequestSceneAPI();
                const bool owns = player && osf && osf->GetSceneForActor(player) == held;
                if (owns && player->parentCell && player->parentCell->formID == pending->studio &&
                    api->Post(tick, token)) return;
                if (owns) api->SetSceneSpeed(held, pending->originalSpeed);
                pending.reset();
                held = 0;
                return;
            }
            Playback p;
            api->ReadActiveScenes(read, &p);
            if (pending->carried && p.node != "suitprotocol.route.helmet.head_to_held") p = {};
            if (!player || !player->parentCell || player->parentCell->GetFormID() != pending->studio ||
                ((!held || held != pending->handle) && std::chrono::steady_clock::now() > pending->deadline) ||
                (pending->handle && p.handle != pending->handle)) {
                if (p.handle && p.handle == pending->handle) api->SetSceneSpeed(p.handle, pending->originalSpeed);
                pending.reset();
                return;
            }
            if (p.handle) {
                const float targetFrame = pending->carried ? 72.0f : contactFrame;
                if (!pending->handle) {
                    pending->handle = p.handle;
                    pending->originalSpeed = p.speed;
                }
                const float frame = p.time * 30.0f;
                if (frame >= targetFrame && p.speed == 0.0f) {
                    if (held != p.handle) {
                        held = p.handle;
                        resumeSpeed = pending->originalSpeed;
                        REX::INFO("Contact held: node={} frame={:.5f} speed={} handle={}", p.node, frame, p.speed, held);
                    }
                    if (!pending->carried) { pending.reset(); return; }
                }
                else if (frame >= targetFrame) api->SetSceneSpeed(p.handle, 0.0f);
                else if (frame >= targetFrame - 0.08f && p.speed > 0.002f) api->SetSceneSpeed(p.handle, 0.002f);
                else if (frame >= targetFrame - 1.5f && p.speed > 0.04f) api->SetSceneSpeed(p.handle, 0.04f);
                else if (frame >= targetFrame - 9.0f && p.speed > 0.20f) api->SetSceneSpeed(p.handle, 0.20f);
            }
            if (!api->Post(tick, token)) {
                if (p.handle) api->SetSceneSpeed(p.handle, pending->originalSpeed);
                pending.reset();
            }
        }
    }
    void Contact(uint32_t studio, bool resume) {
        auto* api = OSF::API::RequestEngineAPI();
        if (!api) return;
        if (resume) {
            Playback p;
            api->ReadActiveScenes(read, &p);
            if (held && p.handle == held) api->SetSceneSpeed(held, resumeSpeed);
            if (pending && pending->carried) pending.reset();
            held = 0;
        } else if (!pending) {
            pending = std::make_unique<Watch>();
            pending->studio = studio;
            pending->deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
            if (!api->Post(tick, reinterpret_cast<void*>(++generation))) pending.reset();
        }
    }

    void WatchCarried(unsigned studio) {
        Contact(studio, false);
        if (pending) pending->carried = true;
    }

    bool InspectingCarried() { return pending && pending->carried; }

    void StopPreview() {
        auto* osf = OSF::API::RequestSceneAPI();
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!osf || !player) return;
        if (pending && pending->carried && pending->handle && osf->GetSceneForActor(player) == pending->handle) {
            if (auto* api = OSF::API::RequestEngineAPI()) api->SetSceneSpeed(pending->handle, pending->originalSpeed);
        }
        if (preview && osf->GetSceneForActor(player) == preview) osf->StopScene(preview);
        pending.reset();
        held = 0;
        preview = 0;
    }
    void Review(uint32_t studio, int mode) {
        StopPreview();
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) return;
        if (mode == 6) { GripCommand(studio,{{"op","clear"}}); return; }
        const int index = (mode - 1000) / 2;
        std::ifstream file("Data/OSF/SuitProtocol/helmet-review-forms.json");
        const auto forms = nlohmann::json::parse(file, nullptr, false);
        if (!forms.is_array() || index >= forms.size()) return;
        const auto expected = forms[index].get<uint32_t>();
        bool worn = false;
        {
            const auto inventory = player->inventoryList.LockRead();
            if (*inventory) for (const auto& item : (*inventory)->data) {
                if (item.object && item.object->GetFormID() == expected && item.IsEquipped()) worn = true;
            }
        }
        REX::INFO("Studio review equipment index={} form={:08X} equipped={}", index, expected, worn);
        if (!worn) return;
        const auto state=GripCommand(studio,{{"op",(mode%2)?"begin":"clear"}});
        if(state.contains("error"))return;
        const auto node = std::format("suitprotocol.route.helmet.head_to_held.review.h{:02}.{}",
            index, (mode % 2) ? "after" : "before");
        StartPreview(studio,node);
    }
    bool StartPreview(unsigned studio,const std::string& node) {
        auto* osf=OSF::API::RequestSceneAPI();
        auto* player=RE::PlayerCharacter::GetSingleton();
        if(!osf||!player)return false;
        const auto active=osf->GetSceneForActor(player);
        if(active)return active==preview && (held==preview || pending);
        OSF::API::OSFStartOptions options;
        options.followActorMode = 1;
        options.fadeMode = 0;
        options.sceneControlsMode = 0;
        options.playerInputLockMode = 0;
        std::copy_n("none", 5, options.camera);
        options.speed = 2.0f;
        options.blendIn = 0.25f;
        RE::Actor* actors[] = {player};
        preview = osf->StartScene(actors, 1, node.c_str(), options);
        REX::INFO("Studio review start node={} handle={}", node, preview);
        if (preview) Contact(studio, false);
        return preview!=0;
    }
}
