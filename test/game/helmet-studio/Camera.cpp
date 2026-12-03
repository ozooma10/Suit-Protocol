#include <RE/Starfield.h>
#include <SFSE/SFSE.h>
#include "OSFEngineAPI.h"
#include "GripEditor.h"
#include <cmath>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <numbers>

namespace HelmetStudio { void Contact(uint32_t studio, bool resume); }
namespace HelmetStudio { void Review(uint32_t studio, int mode); }

// Starfield 1.16.244 FreeFlyCameraState, shared with OSF CameraService.
// This layout is used only while the player is in the studio and tfc 9 is active.
namespace {
    struct Pose {
        RE::NiPoint3 position;
        RE::NiQuaternion rotation;
    };
    static_assert(sizeof(Pose) == 7 * sizeof(float));
    static_assert(offsetof(Pose, rotation) == 0x0c);
    struct Request { int mode; std::uint32_t studio; };

    RE::NiQuaternion zRotation(float angle) {
        return RE::NiQuaternion::AngleAxis(angle, {0, 0, 1});
    }
    bool valid(const Pose& p) {
        const float distance = p.position.Length();
        const float norm = p.rotation.Dot(p.rotation);
        return std::isfinite(distance) && distance < 40 && std::abs(norm - 1) < 0.02f;
    }
    bool writeBookmark(const std::filesystem::path& file, const Pose& p) {
        auto tmp = file;
        tmp += ".tmp";
        std::ofstream out(tmp, std::ios::trunc);
        out << "HelmetStudioView1\n" << std::setprecision(std::numeric_limits<float>::max_digits10)
            << p.position.x << ' ' << p.position.y << ' ' << p.position.z << '\n'
            << p.rotation.w << ' ' << p.rotation.x << ' ' << p.rotation.y << ' ' << p.rotation.z << '\n';
        out.close();
        if (!out) return false;
        std::error_code ec;
        std::filesystem::rename(tmp, file, ec);
        return !ec;
    }
    bool readBookmark(const std::filesystem::path& file, Pose& p) {
        std::ifstream in(file);
        std::string magic;
        return (in >> magic && magic == "HelmetStudioView1" &&
            in >> p.position.x >> p.position.y >> p.position.z >>
                p.rotation.w >> p.rotation.x >> p.rotation.y >> p.rotation.z) && valid(p);
    }
    void apply(const Request& request) {
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* camera = RE::PlayerCamera::GetSingleton();
        if (!player || !player->parentCell || player->parentCell->GetFormID() != request.studio || !camera) return;
        if (request.mode >= 7 && request.mode <= 17) {
            HelmetStudio::EditorMode(request.studio,request.mode);
            return;
        }
        if (request.mode == 6 || request.mode >= 1000) {
            HelmetStudio::Review(request.studio, request.mode);
            return;
        }
        if (request.mode == 4 || request.mode == 5) {
            HelmetStudio::Contact(request.studio, request.mode == 5);
            return;
        }
        // OSF CameraService's 1.16.244 native TFC handback clears these two
        // latches. The game may keep them while loading a normal POV from disk.
        if (request.mode == 3) {
            if (!camera->IsInThirdPerson() && !camera->IsInFirstPerson() &&
                !camera->QCameraEquals(RE::CameraState::kFreeWalk) &&
                !camera->QCameraEquals(RE::CameraState::kFreeFly)) return;
            auto* cameraBytes = reinterpret_cast<std::byte*>(camera);
            auto& gate = cameraBytes[0x2dd];
            auto& entered = cameraBytes[0x2e5];
            REX::INFO("Starting studio view (previous free camera gate {}, entered {})",
                std::to_integer<int>(gate), std::to_integer<int>(entered));
            gate = std::byte{0};
            entered = std::byte{0};
            camera->ForceThirdPerson();
            camera->ToggleFreeCameraMode(RE::CameraState::kFreeWalk, false);
            camera->SetCameraState(RE::CameraState::kFreeFly);
        }
        if (!camera->QCameraEquals(RE::CameraState::kFreeFly)) {
            REX::WARN("Enter tfc 9 from third person before setting a studio view");
            return;
        }
        const auto logs = SFSE::log::log_directory();
        if (!logs) return;
        const auto path = logs->parent_path() / "HelmetStudioView.txt";
        auto* transform = static_cast<std::byte*>(camera->currentState) + 0x70;
        const auto anchor = player->GetPosition();
        const float heading = player->GetAngleZ();
        const auto toWorld = zRotation(-heading);
        const auto toActor = zRotation(heading);
        Pose pose{};
        if (request.mode == 1) {
            std::memcpy(&pose, transform, sizeof pose);
            pose.position = toActor * (pose.position - anchor);
            pose.rotation = toActor * pose.rotation;
            if (valid(pose) && writeBookmark(path, pose)) REX::INFO("Saved studio view to {}", path.string());
            else REX::WARN("Studio view could not be saved");
            return;
        }
        if (request.mode == 0 || !readBookmark(path, pose)) {
            // Face-on at the two-hand reach in the stock Constellation removal.
            pose = {{0.8183055f, 0.4658338f, 1.67f},
                    {0.4770509f, -0.01014543f, -0.01868555f, 0.8786184f}};
        }
        pose.position = anchor + toWorld * pose.position;
        pose.rotation = toWorld * pose.rotation;
        std::memcpy(transform, &pose, sizeof pose);
        REX::INFO("Applied mode {} at ({:.5f}, {:.5f}, {:.5f}), q ({:.5f}, {:.5f}, {:.5f}, {:.5f})",
            request.mode, pose.position.x, pose.position.y, pose.position.z, pose.rotation.w, pose.rotation.x, pose.rotation.y, pose.rotation.z);
    }
    void run(void* context, bool execute) noexcept {
        std::unique_ptr<Request> request(static_cast<Request*>(context));
        try { if (execute) apply(*request); }
        catch (const std::exception& e) { REX::WARN("Studio camera: {}", e.what()); }
    }
    void queue(RE::BSScript::IVirtualMachine&, std::uint32_t, std::monostate, int mode, std::int32_t studio) {
        const auto* api = OSF::API::RequestEngineAPI(0x00010000);
        if (!api || mode < 0 || (mode > 17 && (mode < 1000 || mode >= 1200))) return;
        auto* request = new Request{mode, static_cast<std::uint32_t>(studio)};
        if (!api->Post(run, request)) delete request;
    }
    void message(SFSE::MessagingInterface::Message* msg) {
        if (msg && msg->type == SFSE::MessagingInterface::kPostDataLoad) {
            HelmetStudio::InstallEditor();
            const auto* game = RE::GameVM::GetSingleton();
            if (game && game->GetVM()) game->GetVM()->BindNativeMethod("SPHelmetView", "Apply", &queue, false, false);
        }
    }
}

namespace HelmetStudio {
    void EnsureStudioCamera(unsigned studio) {
        auto* camera=RE::PlayerCamera::GetSingleton();
        if(camera && !camera->QCameraEquals(RE::CameraState::kFreeFly))
            apply(Request{3,studio});
    }
}

SFSE_PLUGIN_VERSION = []{
    SFSE::PluginVersionData data{};
    data.PluginVersion({1,0,0,0});
    data.PluginName("HelmetStudioView");
    data.AuthorName("Suit Protocol");
    data.UsesAddressLibrary(true);
    data.CompatibleVersions({{1,16,244,0}});
    return data;
}();
SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* sfse) {
    if (sfse->RuntimeVersion() != REL::Version{1,16,244,0}) return false;
    SFSE::Init(sfse);
    SFSE::GetMessagingInterface()->RegisterListener(message);
    return true;
}
