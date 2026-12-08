#include <RE/Starfield.h>
#include <SFSE/SFSE.h>
#include "GripEditor.h"
#include "OSFUI.h"
#include "OSFEngineAPI.h"

namespace HelmetStudio
{
namespace
{
constexpr char view[] = "suitprotocol/grips";
constexpr char editorNode[] = "suitprotocol.route.helmet.head_to_held.studio.grip";
OSFUI::API::Client ui;
std::atomic<unsigned> menuGeneration{};
unsigned room()
{
    auto *actor = RE::PlayerCharacter::GetSingleton();
    auto *cell = RE::TESForm::LookupByEditorID<RE::TESObjectCELL>(RE::BSFixedString("SPHelmetStudio"));
    return actor && cell && actor->parentCell == cell ? cell->formID : 0;
}
Json handle(unsigned studio, Json cmd)
{
    const auto op = cmd.at("op").get<std::string>();
    if (op == "reload") return GripCommand(studio, std::move(cmd));
    if (op == "carried" && InspectingCarried()) return GripCommand(studio, {{"op", "state"}});
    if (op == "begin" || op == "resumeBegin")
    {
        Json r;
        const bool preview = op == "begin" || cmd.value("preview", false);
        if (op == "resumeBegin") r = GripCommand(studio, std::move(cmd));
        else {
            EnsureStudioCamera(studio);
            r = GripCommand(studio, {{"op", "state"}});
            if (r.contains("error")) r = GripCommand(studio, {{"op", "begin"}});
        }
        if (r.contains("error"))
            return r;
        if (preview && !StartPreview(studio, editorNode))
            throw std::runtime_error("Another animation is playing. End it, then inspect frame 62.");
        return r;
    }
    if (op == "play" || op == "seal" || op == "hip" || op == "carried")
        StopPreview();
    if (op == "carried") {
        auto result = GripCommand(studio, std::move(cmd));
        if (!result.contains("error")) WatchCarried(studio);
        return result;
    }
    if (op == "close")
    {
        StopPreview();
        return GripCommand(studio, {{"op", "endEdit"}});
    }
    return GripCommand(studio, std::move(cmd));
}
struct Call
{
    OSFUI::API::Request reply;
    Json cmd;
    unsigned generation{menuGeneration.load()};
    std::chrono::steady_clock::time_point deadline{std::chrono::steady_clock::now() + std::chrono::seconds{10}};
};
void run(void *opaque, bool execute) noexcept
{
    std::unique_ptr<Call> call(static_cast<Call *>(opaque));
    try
    {
        const auto studio = execute && call->generation == menuGeneration.load() ? room() : 0;
        if (!studio)
            throw std::runtime_error("Load the Helmet Inspection Studio save first.");
        const bool preview = call->cmd.at("op") == "begin" || call->cmd.value("preview", false);
        auto response = handle(studio, std::move(call->cmd));
        if (response.contains("preparation") && std::chrono::steady_clock::now() < call->deadline) {
            call->cmd = {{"op", "resumeBegin"}, {"preparation", response.at("preparation")}, {"preview", preview}};
            auto* api = OSF::API::RequestEngineAPI();
            if (api && api->Post(run, call.get())) {
                call.release();
                return;
            }
        }
        if (response.contains("error"))
            throw std::runtime_error(response.at("error").get<std::string>());
        call->reply.Reply(response.dump().c_str());
    }
    catch (const std::exception &e)
    {
        call->reply.Reject("studio", e.what());
    }
}
void onRequest(const OSFUI::API::Request &req, void *) noexcept
{
    try
    {
        if (!req.sourceViewId || std::string_view(req.sourceViewId) != view)
            throw std::runtime_error("Unexpected source view.");
        auto data = Json::parse(req.payloadJson);
        // OSF UI passes a single object directly; positional arguments are wrapped.
        if (!data.contains("op") && data.contains("args"))
        {
            auto first = data.at("args").at(0);
            data = std::move(first);
        }
        auto call = std::make_unique<Call>(Call{req, std::move(data)});
        auto *api = OSF::API::RequestEngineAPI();
        if (!api || !api->Post(run, call.get()))
            throw std::runtime_error("Game frame service unavailable.");
        call.release();
    }
    catch (const std::exception &e)
    {
        req.Reject("studio", e.what());
    }
}
} // namespace
Json GripCommand(unsigned studio, Json cmd)
{
    using Service = void (*)(const char *, void (*)(const char *, void *), void *);
    auto module = REX::W32::GetModuleHandleW(L"Suit Protocol.dll");
    auto fn =
        module ? reinterpret_cast<Service>(REX::W32::GetProcAddress(module, "SuitProtocol_StudioGripV1")) : nullptr;
    if (!fn)
        return {{"error", "Install the shared-grip build of Suit Protocol."}};
    cmd["studio"] = studio;
    Json result;
    fn(
        cmd.dump().c_str(),
        [](const char *data, void *out) { *static_cast<Json *>(out) = Json::parse(data, nullptr, false); }, &result);
    return result;
}
namespace
{
void onLifecycle(const char *, OSFUI::API::ViewLifecyclePhase phase, void *) noexcept
{
    if (phase == OSFUI::API::ViewLifecyclePhase::kShown)
    {
        ++menuGeneration;
        return;
    }
    if (phase != OSFUI::API::ViewLifecyclePhase::kHidden)
        return;
    const auto generation = ++menuGeneration;
    auto api = OSF::API::RequestEngineAPI();
    if (!api)
        return;
    api->Post(
        [](void *token, bool execute) noexcept {
            if (!execute || reinterpret_cast<uintptr_t>(token) != menuGeneration.load())
                return;
            try
            {
                if (auto studio = room())
                {
                    StopPreview();
                    GripCommand(studio, {{"op", "endEdit"}});
                }
            }
            catch (const std::exception &e)
            {
                REX::WARN("Grip editor close: {}", e.what());
            }
        },
        reinterpret_cast<void *>(static_cast<uintptr_t>(generation)));
}
} // namespace
void InstallEditor()
{
    const bool available = ui.Init() && ui.RegisterView(view) &&
                           ui.RegisterRequest("suitprotocol.grip", onRequest, nullptr) &&
                           ui.RegisterViewLifecycle(view, onLifecycle, nullptr);
    REX::INFO("Grip editor menu registered={}", available);
}
void EditorMode(unsigned studio, int mode)
{
    if (!room())
        return;
    if (mode == 7)
    {
        REX::INFO("Grip editor open={}", ui.RequestMenu(view, true));
        return;
    }
    static const std::array<const char *, 10> operations{"begin", "export", "reload", "left",
                                                        "right", "play", "seal", "state", "carried", "hip"};
    auto op = std::string(operations.at(mode - 8));
    Json cmd = {{"op", op}};
    if (op == "left" || op == "right")
    {
        auto s = GripCommand(studio, {{"op", "state"}});
        if (!s.contains("profile"))
            return;
        auto profile = s["profile"];
        const char *hand = op == "left" ? "leftHand" : "rightHand";
        if (!profile.contains(hand))
            profile[hand] = Json::object();
        profile[hand]["inwardMm"] = profile[hand].value("inwardMm", 0.) + 1.;
        cmd = {{"op", "set"}, {"offsets", profile}};
    }
    auto result = handle(studio, std::move(cmd));
    REX::INFO("Grip editor {} {}", op, result.dump());
}
} // namespace HelmetStudio
