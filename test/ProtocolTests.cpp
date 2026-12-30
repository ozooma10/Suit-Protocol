#include "Core/Protocol.h"
#include "Core/EquippedArmorSelection.h"
#include "Core/FavoriteHelmetPolicy.h"
#include "Core/HeadlampPolicy.h"
#include "Core/StarfieldNif.h"
#include "Core/DeferredHelmetFit.h"
#include "Core/DeferredSuitHipMeasure.h"
#include "Core/AutoPolicy.h"
#include "Core/DiagnosticNames.h"
#include "Core/PollToken.h"
#include "Core/AirlockCycle.h"
#include "Core/LoadDoorSeal.h"
#include "Core/ManualWeaponHolster.h"
#include "Core/HairGeometryNames.h"
#include "Core/GeometryFadeState.h"
#include "Core/BeltTether.h"
#include "Core/HipFits.h"
#include "Core/HelmetPicker.h"
#include "Core/HelmetThumbnail.h"
#include "Integration/HipPreviewPanel.h"
#include "Integration/HelmetFitMenu.h"
#include "Integration/ThumbnailCapture.h"
#include "Core/StarfieldNif.h"
#include "Core/GripMotion.h"
#include "Core/HelmetMirror.h"
#include "Core/HapticPatterns.h"
#include "Core/HelmetAudio.h"
#include "Core/ProceduralPoseJuice.h"
#include "Core/HelmetProfiles.h"
#include "Core/HelmetModelFits.h"
#include "Core/HelmetFitCatalog.h"
#include "Core/ModelPath.h"
#include "Core/HelmetScenes.h"
#include "Core/ApparelVisibility.h"
#include "Core/PapyrusHelmetVisibility.h"
#include "Core/HelmetPolicyCadence.h"
#include "Core/HelmetStateReport.h"
#include "Core/PresentationState.h"
#include "Integration/ManualHelmetRecord.h"
#include "Integration/RuntimeStartup.h"
#include "Core/FollowerDiscovery.h"
#include "Core/CompanionStagger.h"
#include "Core/PacingPolicy.h"
#include "Core/CompanionCleanup.h"
#include "Core/VisorHUDState.h"
#include "Core/SceneOwnership.h"
#include "Core/PlayerActivityTracker.h"
#include "Core/SettingsBridge.h"
#include "Core/PoseTelemetryMath.h"
#include "Core/FirstPersonJuice.h"
#include "Core/FrameUI.h"
#include "Core/RedirectMotion.h"
#include "FirstPersonPoseFixture.h"
#include "Util/FrameProfiler.h"
#include "Util/SceneGraphRead.h"

#include <Windows.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <utility>
#include <set>
#include <memory>
#include <limits>
#include <string>
#include <sstream>
#include <thread>
#include <vector>

namespace
{
    using namespace SuitProtocol;

    struct FakeRuntime final : IRuntime
    {
        bool excluded{};
        bool HelmetPresentationExcluded() const override { return excluded; }
        bool visualSealed{};
        std::int32_t nextHandle{ 100 };
        std::int32_t currentActorScene{};
        std::int32_t CurrentActorScene() override { return currentActorScene; }
        bool failStart{};
        bool failHoldStart{};
        bool failHoldAdvance{};
        bool stowedHelmetVisible{};
        std::vector<Request> startedTransitions;
        std::function<void(std::int32_t)> onStart;
        std::vector<std::string> events;
        std::function<void(std::int32_t)> onHoldStart;
        std::function<void(std::int32_t)> onHoldAdvance;
        std::function<void(std::int32_t)> onStop;
        float sceneSpeed{ 1.0F };
        bool failSpeedChange{};
        std::vector<std::pair<std::int32_t, float>> speedChanges;
        bool allowRedirect{};
        bool allowPerspectiveSwitch{};
        NodeTransitionState nodeTransitionState{ NodeTransitionState::Pending };
        struct RedirectRecord { std::int32_t handle{}; RedirectPlan plan; };
        struct PerspectiveSwitchRecord { std::int32_t handle{}; bool toFirstPerson{}; Request request; bool committed{}; };
        std::vector<RedirectRecord> redirects;
        std::vector<PerspectiveSwitchRecord> perspectiveSwitches;
        int audioStops{};
        int unsealStartedCount{};
        int unsealAbortedCount{};
        int sealSettledCount{};
        int sealFinishedCount{};

        bool RedirectTransition(std::int32_t handle, const RedirectPlan& plan) override
        {
            if (!allowRedirect) return false;
            redirects.push_back({ handle, plan });
            events.push_back("scene:redirect");
            return true;
        }
        bool SwitchPerspective(std::int32_t handle, bool toFirstPerson, const Request& activeRequest, bool committed = false) override
        {
            if (!allowPerspectiveSwitch) return false;
            perspectiveSwitches.push_back({ handle, toFirstPerson, activeRequest, committed });
            events.push_back(toFirstPerson ? "scene:switch:1p" : "scene:switch:3p");
            return true;
        }
        NodeTransitionState PollNodeTransition(std::int32_t) override { return nodeTransitionState; }
        void StopTransitionAudio() override
        {
            ++audioStops;
        }

        float SceneSpeed(std::int32_t) const override { return sceneSpeed; }
        bool SetSceneSpeed(std::int32_t handle, float speed) override
        {
            if (failSpeedChange) return false;
            speedChanges.emplace_back(handle, speed);
            sceneSpeed = speed;
            return true;
        }

        bool VisualSealed() const override { return visualSealed; }
        float hairFade{ 1.0F };
        void SetHairFade(float target, float seconds) override
        {
            if (hairFade == target) return;
            hairFade = target;
            events.push_back(std::string("hair:fade:") + (target <= 0.0F ? "out" : "in") +
                (seconds > 0.0F ? "" : ":now"));
        }
        void SetVisualSealed(bool value) override
        {
            visualSealed = value;
            events.push_back(value ? "visual:sealed" : "visual:unsealed");
        }
        std::int32_t StartTransition(const Request& request) override
        {
            startedTransitions.push_back(request);
            events.push_back(request.target == TargetState::Sealed ? "start:seal" : "start:unseal");
            if (failStart || currentActorScene) {
                return 0;
            }
            const auto handle = nextHandle++;
            if (onStart) {
                onStart(handle);
            }
            return handle;
        }
        std::int32_t StartHelmetHold() override
        {
            events.push_back("start:hold");
            if (failHoldStart) {
                return 0;
            }
            const auto handle = nextHandle++;
            if (onHoldStart) {
                onHoldStart(handle);
            }
            return handle;
        }
        bool AdvanceHelmetHold(std::int32_t handle) override
        {
            events.push_back("hold:advance");
            if (failHoldAdvance) {
                return false;
            }
            if (onHoldAdvance) {
                onHoldAdvance(handle);
            }
            return true;
        }
        void StopTransition(std::int32_t handle) override
        {
            events.push_back("scene:stop");
            if (onStop) {
                onStop(handle);
            }
        }
        void SetStowedHelmetVisible(bool value) override
        {
            stowedHelmetVisible = value;
            events.push_back(value ? "stow:visible" : "stow:hidden");
        }
        void BeginStowedHelmetHandoff() override
        {
            stowedHelmetVisible = true;
            events.push_back("stow:handoff");
        }
        void OnUnsealStarted() override { ++unsealStartedCount; }
        void OnUnsealAbortedStayedSealed() override { ++unsealAbortedCount; }
        void OnSealSettled() override { ++sealSettledCount; }
        void OnSealFinished() override { ++sealFinishedCount; }
        void Notify(std::string_view message) override
        {
            events.emplace_back(message);
        }
    };

    struct Rig
    {
        FakeRuntime runtime;
        Protocol protocol;
        explicit Rig(TargetState state) : protocol{ runtime }
        { protocol.Reconcile(state); }
        Rig(const Rig&) = delete;
        Rig& operator=(const Rig&) = delete;
    };

    // Deliberately NOT fatal. std::exit on the first failure meant one broken
    // assertion hid every later test in the file -- the schema/default parity
    // guards sit at the very end and never ran while an unrelated helmet-profile
    // check was red. A failing CHECK aborts its own test and the run still
    // exits nonzero, but the remaining tests report.
    int g_failures{};
    std::string g_case;
    struct CaseContext
    {
        explicit CaseContext(std::string label) { g_case = std::move(label); }
        ~CaseContext() { g_case.clear(); }
    };

    struct TestAborted
    {};

    [[noreturn]] void Fail(const char* expression, int line)
    {
        std::cerr << "FAIL line " << line << ": " << expression << '\n';
        if (!g_case.empty()) std::cerr << "  case: " << g_case << '\n';
        ++g_failures;
        throw TestAborted{};
    }

#define CHECK(expr) do { if (!(expr)) Fail(#expr, __LINE__); } while (false)

    void Run(const char* name, void (*test)())
    {
        try {
            test();
        } catch (const TestAborted&) {
            std::cerr << "  (aborted test " << name << ")\n";
        } catch (const std::exception& e) {
            std::cerr << "FAIL " << name << ": unexpected exception: "
                      << e.what() << '\n';
            ++g_failures;
        }
    }

    struct TestCase { const char* name; void (*run)(); };
    std::vector<TestCase>& Tests() { static std::vector<TestCase> tests; return tests; }
    struct RegisterTest
    {
        RegisterTest(const char* name, void (*run)()) { Tests().push_back({ name, run }); }
    };
#define TEST(name) void name(); const RegisterTest register_##name{ #name, name }; void name()

    // The test binary may be run from the project root or from its build output
    // directory, so locate the tree by the only file guaranteed to sit at its top.
    std::filesystem::path LocateProjectRoot()
    {
        auto directory = std::filesystem::current_path();
        for (int depth = 0; depth < 8; ++depth) {
            if (std::filesystem::exists(directory / "xmake.lua")) {
                return directory;
            }
            if (!directory.has_parent_path() || directory.parent_path() == directory) {
                break;
            }
            directory = directory.parent_path();
        }
        return {};
    }

    const std::filesystem::path& FindProjectRoot()
    {
        static const auto root = LocateProjectRoot();
        return root;
    }

    bool ReadFileText(const std::filesystem::path& path, std::string& text)
    {
        std::ifstream stream{ path };
        if (!stream) {
            return false;
        }
        std::ostringstream buffer;
        buffer << stream.rdbuf();
        text = buffer.str();
        return true;
    }

    const std::string& ProjectText(const std::filesystem::path& path)
    {
        static std::map<std::filesystem::path, std::string> texts;
        if (!texts.contains(path)) {
            std::string text;
            CHECK(ReadFileText(FindProjectRoot() / path, text));
            texts.emplace(path, std::move(text));
        }
        return texts.at(path);
    }

    const nlohmann::json& SceneDocument()
    {
        static const auto document = nlohmann::json::parse(ProjectText("dist/OSF/SuitProtocol/suitprotocol.osf.json"));
        return document;
    }

    // Follow the shipped global-node edges so the existing presentation tests
    // still exercise the complete routes, including every intermediate cue.
    const nlohmann::json& SceneRoutes()
    {
        static const auto routes = [] {
            const auto& document = SceneDocument();
            CHECK(document.at("schema") == 2);
            CHECK(!document.contains("scenes"));
            std::map<std::string, const nlohmann::json*> nodes;
            for (const auto& node : document.at("nodes")) {
                CHECK(nodes.emplace(node.at("id").get<std::string>(), &node).second);
            }
            nlohmann::json result = nlohmann::json::array();
            std::set<std::string> visited;
            for (const auto* entry : HelmetScenes::All) {
                auto route = *nodes.at(entry);
                route["stages"] = nlohmann::json::array();
                std::string current = entry;
                while (current != "$end") {
                    CHECK(visited.insert(current).second);
                    const auto& node = *nodes.at(current);
                    CHECK(node.at("stages").size() == 1);
                    auto stage = node.at("stages").at(0);
                    if (node.contains("loops")) stage["loops"] = node.at("loops");
                    for (const auto* lane : { "action", "cue", "sound", "camera" }) {
                        CHECK(!stage.contains(lane));
                        if (node.contains(lane)) stage[lane] = node.at(lane);
                    }
                    const auto edges = node.value("edges", nlohmann::json::array());
                    CHECK(edges.size() <= 1);
                    if (!edges.empty() && edges.at(0).at("when") == "advance") {
                        stage["advanceEdge"] = edges.at(0);
                    }
                    route["stages"].push_back(std::move(stage));
                    if (edges.empty()) current = "$end";
                    else {
                        const auto& when = edges.at(0).at("when");
                        CHECK(when == "end" || when == "advance");
                        current = edges.at(0).at("to").get<std::string>();
                    }
                }
                result.push_back(std::move(route));
            }
            // Validate every mirrored node against its original, including
            // all intermediate transitions, cue timings and prop lifetimes.
            const auto originalNodes = visited;
            for (const auto& id : originalNodes) {
                CHECK(HelmetScenes::PlaybackNode(id, false) == id);
                const auto target = HelmetScenes::PlaybackNode(id, true);
                CHECK(HelmetScenes::BaseNode(target) == id);
                if (id == HelmetScenes::Equip1P || id == HelmetScenes::Remove1P || id.contains(".tucked")) {
                    CHECK(target == id);
                    continue;
                }
                CHECK(visited.insert(target).second);
                auto expected = *nodes.at(id);
                expected["id"] = target;
                expected["name"] = expected.at("name").get<std::string>() + " - Left";
                if (expected.contains("edges")) {
                    for (auto& edge : expected["edges"]) {
                        const auto next = edge.at("to").get<std::string>();
                        edge["to"] = HelmetScenes::PlaybackNode(next, true);
                    }
                }
                for (auto& clip : expected["stages"][0]["clips"])
                    if (clip["mask"] == "rightArm") clip["mask"] = "leftArm";
                if (expected.contains("action")) {
                    for (auto& action : expected["action"])
                        if (action["type"] == "osf.prop.attach") action["attachmentNode"] = "L_AnimObject1";
                }
                CHECK(*nodes.at(target) == expected);
            }
            CHECK(visited.size() == nodes.size());
            return result;
        }();
        return routes;
    }

    const nlohmann::json& FindScene(std::string_view id)
    {
        for (const auto& scene : SceneRoutes()) {
            if (scene.at("id").get_ref<const std::string&>() == id) return scene;
        }
        CHECK(false);
        return SceneDocument();
    }

    std::size_t CountActions(const nlohmann::json& stage, std::string_view type)
    {
        const auto actions = stage.value("action", nlohmann::json::array());
        return std::ranges::count_if(actions, [&](const auto& action) {
            return action["type"].template get_ref<const std::string&>() == type;
        });
    }

    std::optional<std::int32_t> EntryFrame(const nlohmann::json& entry)
    {
        if (entry.contains("atFrame") && entry["atFrame"].is_number_integer()) {
            return entry["atFrame"].get<std::int32_t>();
        }
        if (entry.contains("at") && entry["at"] == "enter") {
            return 0;
        }
        return std::nullopt;
    }

    bool EntryMatchesFrame(const nlohmann::json& entry, std::int32_t frame)
    {
        const auto at = EntryFrame(entry);
        return at.has_value() && *at == frame;
    }

    bool HasCue(const nlohmann::json& stage, std::string_view id, std::int32_t frame)
    {
        for (const auto& cue : stage.value("cue", nlohmann::json::array())) {
            if (cue["id"].get_ref<const std::string&>() == id && EntryMatchesFrame(cue, frame)) return true;
        }
        return false;
    }

    bool HasEnterCue(const nlohmann::json& stage, std::string_view id)
    {
        for (const auto& cue : stage.value("cue", nlohmann::json::array())) {
            if (cue["id"].get_ref<const std::string&>() == id &&
                cue.contains("at") && cue["at"] == "enter") return true;
        }
        return false;
    }

    int ClipFrameCount(const nlohmann::json& stage)
    {
        const auto file = stage.at("clips").at(0).at("file").get<std::string>();
        std::ifstream stream{ FindProjectRoot() / "dist" / file, std::ios::binary };
        std::array<unsigned char, 6> header{};
        stream.seekg(40); // Native AF v5: version, bone count, frame count (u16 LE).
        stream.read(reinterpret_cast<char*>(header.data()), header.size());
        CHECK(stream.good());
        CHECK(header[0] == 5 && header[1] == 0);
        const int frames = header[4] | (header[5] << 8);
        CHECK(frames > 1);
        return frames;
    }

    Context Ctx(double = 0.0, bool = false, bool stable = true, bool animation = true)
    {
        return Context{
            .loading = false,
            .playerStable = stable,
            .animationAvailable = animation
        };
    }

    Request RequestFor(TargetState target, RequestKind kind, bool instant = false)
    {
        return { .target = target, .kind = kind, .instant = instant };
    }

    std::int32_t StartHeldRemoval(Protocol& protocol)
    {
        protocol.Reconcile(TargetState::Sealed);
        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
        protocol.Tick(Ctx());
        const auto handle = protocol.GetStatus().sceneHandle;
        CHECK(handle != 0);
        protocol.OnCue(handle, "suitprotocol.transition.commit");
        protocol.OnCue(handle, "suitprotocol.hold.enter");
        return handle;
    }

    bool Contains(const std::vector<std::string>& keys, std::string_view key)
    {
        return std::ranges::contains(keys, key);
    }

    bool Notified(const FakeRuntime& runtime)
    {
        return std::any_of(runtime.events.begin(), runtime.events.end(),
            [](const std::string& event) {
                return !event.empty() &&
                       std::isupper(static_cast<unsigned char>(event[0])) != 0;
            });
    }

    void FinishActiveScene(Protocol& protocol)
    {
        const auto handle = protocol.GetStatus().sceneHandle;
        CHECK(handle != 0);
        protocol.OnCue(handle, "suitprotocol.transition.commit");
        protocol.OnSceneEnd(handle, true);
    }

    struct StartupMessages
    {
        enum : std::uint32_t { kPostLoad, kPostPostLoad, kPostDataLoad, kPostPostDataLoad };
    };

    TEST(RuntimeWaitsForAnimationInEitherListenerOrder)
    {
        for (bool animationFirst : { false, true }) {
            CaseContext context{ animationFirst ? "Animation first" : "Suit Protocol first" };
            RuntimeStartup<StartupMessages> startup;
            int preparations{}, starts{};
            bool engineReady{};
            const auto prepare = [&] { ++preparations; return true; };
            const auto start = [&] {
                CHECK(engineReady);
                ++starts;
            };

            startup.OnMessage(StartupMessages::kPostPostLoad, prepare, start);
            CHECK(preparations == 0 && starts == 0);
            // Animation publishes its API during its own kPostDataLoad callback.
            if (animationFirst) engineReady = true;
            startup.OnMessage(StartupMessages::kPostDataLoad, prepare, start);
            if (!animationFirst) engineReady = true;
            CHECK(preparations == 1 && starts == 0);
            startup.OnMessage(StartupMessages::kPostPostDataLoad, prepare, start);
            CHECK(starts == 1);

            startup.OnMessage(StartupMessages::kPostDataLoad, prepare, start);
            startup.OnMessage(StartupMessages::kPostPostDataLoad, prepare, start);
            CHECK(preparations == 1 && starts == 1);
        }
    }

    TEST(RuntimeStaysDisabledWithoutSuccessfulPreparation)
    {
        RuntimeStartup<StartupMessages> startup;
        int starts{};
        const auto prepare = [] { return false; };
        const auto start = [&] { ++starts; };
        startup.OnMessage(StartupMessages::kPostPostDataLoad, prepare, start);
        CHECK(starts == 0);
        startup.OnMessage(StartupMessages::kPostDataLoad, prepare, start);
        startup.OnMessage(StartupMessages::kPostPostDataLoad, prepare, start);
        CHECK(starts == 0);
    }

    TEST(PartialNativeRosterSurvivesDelayedOrMissingPapyrus)
    {
        FollowerDiscovery roster;
        constexpr std::uint32_t nearby = 0x5986, distant = 0x59A9;
        roster.Observe(FollowerMembers{{nearby, FollowerState::Following}, {distant, FollowerState::Following}}, 0);
        for (int now = 2; now <= 12; now += 2) {
            roster.ObservePartial({{nearby, FollowerState::Following}}, now);
            CHECK(roster.StateFor(nearby, now) == FollowerState::Following);
            if (now > 3) CHECK(roster.StateFor(distant, now) == FollowerState::Unavailable);
        }
        roster.Observe(FollowerMembers{{nearby, FollowerState::Waiting}, {distant, FollowerState::Waiting}}, 12);
        CHECK(roster.StateFor(nearby, 12) == FollowerState::Following);
        CHECK(roster.StateFor(distant, 12) == FollowerState::Waiting);
        roster.Reset();
        CHECK(roster.StateFor(nearby, 12) == FollowerState::Unavailable);
    }

    FollowerSnapshot SingleFollower(std::uint32_t actor, FollowerState state)
    {
        if (state == FollowerState::Unavailable) return std::nullopt;
        if (state == FollowerState::None) return FollowerMembers{};
        return FollowerMembers{ { actor, state } };
    }

    TEST(TestManualCountermandCancelsBeforeCommit)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
        protocol.Tick(Ctx(1.0));
        CHECK(protocol.GetStatus().active);

        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
        const auto status = protocol.GetStatus();
        CHECK(!status.active);
        CHECK(!status.pending.has_value());
        CHECK(status.stable == TargetState::Unsealed);
        CHECK(status.desired == TargetState::Unsealed);
        CHECK(runtime.events.back() == "stow:visible");
        CHECK(std::ranges::contains(runtime.events, "scene:stop"));
    }

    TEST(TestManualCountermandReversesAfterCommitWithoutCooldown)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
        protocol.Tick(Ctx(1.0));
        const auto handle = protocol.GetStatus().sceneHandle;
        protocol.OnCue(handle, "suitprotocol.transition.commit");

        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
        CHECK(protocol.GetStatus().stable == TargetState::Sealed);
        CHECK(protocol.GetStatus().pending.has_value());

        protocol.Tick(Ctx(1.05));
        CHECK(protocol.GetStatus().active);
        CHECK(protocol.GetStatus().phase == Phase::Unsealing);
        CHECK(!protocol.GetStatus().active->instant);
    }

    TEST(TestCompanionManualRemovalWaitsForEquipSceneToReleaseActor)
    {
        FakeRuntime runtime;
        Protocol companion{ runtime };
        companion.Reconcile(TargetState::Unsealed);
        companion.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
        companion.Tick(Ctx(1.0));
        const auto equip = companion.GetStatus().sceneHandle;
        CHECK(equip != 0);
        companion.OnCue(equip, "suitprotocol.transition.commit");

        // OSF keeps the actor in the stopped equip scene until a later frame.
        runtime.currentActorScene = equip;
        companion.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
        CHECK(std::ranges::contains(runtime.events, "scene:stop"));
        companion.Tick(Ctx(1.01));
        companion.Tick(Ctx(1.02));
        const auto waiting = companion.GetStatus();
        CHECK(waiting.pending && waiting.pending->target == TargetState::Unsealed);
        CHECK(!waiting.active && runtime.visualSealed);
        CHECK(runtime.startedTransitions.size() == 1 && !Notified(runtime));

        runtime.currentActorScene = 0;
        companion.OnSceneEnd(equip, false);
        companion.Tick(Ctx(1.03));
        CHECK(companion.GetStatus().phase == Phase::Unsealing);
        FinishActiveScene(companion);
        companion.Tick(Ctx(1.04));
        CHECK(companion.GetStatus().phase == Phase::Unsealed && !runtime.visualSealed);
        CHECK(runtime.stowedHelmetVisible && runtime.startedTransitions.size() == 2);
    }

    TEST(TestPreCommitInterruptRollsBack)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
        protocol.Tick(Ctx(1.0));
        CHECK(protocol.GetStatus().active);
        const auto handle = protocol.GetStatus().sceneHandle;
        protocol.OnCue(handle, "suitprotocol.stow.suspend");
        CHECK(!runtime.stowedHelmetVisible);
        protocol.Interrupt(InterruptReason::Movement);
        CHECK(protocol.GetStatus().stable == TargetState::Unsealed);
        CHECK(!runtime.visualSealed);
        CHECK(runtime.stowedHelmetVisible);
        CHECK(!protocol.GetStatus().active);
    }

    TEST(TestPostCommitInterruptFinalizes)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
        protocol.Tick(Ctx(1.0));
        const auto handle = protocol.GetStatus().sceneHandle;
        protocol.OnCue(handle, "suitprotocol.transition.commit");
        protocol.OnCue(handle, "suitprotocol.transition.commit");
        protocol.Interrupt(InterruptReason::Hit);
        CHECK(protocol.GetStatus().stable == TargetState::Sealed);
        CHECK(runtime.visualSealed);
        CHECK(!runtime.stowedHelmetVisible);
    }

    TEST(TestTransientAvailabilityInterruptRetriesPreCommit)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
        protocol.Tick(Ctx(1.0));
        CHECK(protocol.GetStatus().active);
        protocol.Interrupt(InterruptReason::Menu, false);
        const auto interrupted = protocol.GetStatus();
        CHECK(!interrupted.active);
        CHECK(interrupted.stable == TargetState::Unsealed);
        CHECK(interrupted.pending.has_value());
        protocol.Tick(Context{ .playerStable = false });
        CHECK(!protocol.GetStatus().active);
        protocol.Tick(Ctx(1.5));
        CHECK(protocol.GetStatus().active);
        CHECK(protocol.GetStatus().phase == Phase::Sealing);
    }

    TEST(TestSceneFailureFallsBack)
    {
        FakeRuntime runtime;
        runtime.failStart = true;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
        protocol.Tick(Ctx(1.0));
        CHECK(protocol.GetStatus().stable == TargetState::Sealed);
        CHECK(runtime.visualSealed);
        CHECK(!runtime.stowedHelmetVisible);
    }

    TEST(TestFailedUnsealKeepsHelmetOnHead)
    {
        for (const bool available : { false, true }) {
            FakeRuntime runtime;
            runtime.failStart = true;
            Protocol protocol{ runtime };
            protocol.Reconcile(TargetState::Sealed);
            protocol.Submit(Request{ .target = TargetState::Unsealed, .kind = RequestKind::Manual });
            auto context = Ctx(1.0);
            context.animationAvailable = available;
            protocol.Tick(context);
            const auto status = protocol.GetStatus();
            CHECK(!status.active && !status.pending);
            CHECK(status.stable == TargetState::Sealed && status.desired == TargetState::Sealed);
            CHECK(runtime.visualSealed && !runtime.stowedHelmetVisible);
            CHECK(runtime.startedTransitions.size() == (available ? 1 : 0));
            CHECK(runtime.events.back() == (available ? "HELMET ANIMATION FAILED" : "HELMET ANIMATION UNAVAILABLE"));
        }
    }

    TEST(TestCountermandAfterHeldDwellUsesHipPickup)
    {
        for (const bool standalone : { false, true }) {
            auto [runtime, protocol] = Rig{ standalone ? TargetState::Unsealed : TargetState::Sealed };
            std::int32_t handle;
            if (standalone) {
                CHECK(protocol.ToggleHelmetHold());
                handle = protocol.GetStatus().helmetHoldSceneHandle;
            } else {
                protocol.Submit(Request{ .target = TargetState::Unsealed, .kind = RequestKind::Manual });
                protocol.Tick(Ctx(1.0));
                handle = protocol.GetStatus().sceneHandle;
                protocol.OnCue(handle, "suitprotocol.helmet.hide_head");
                protocol.OnCue(handle, "suitprotocol.transition.commit");
            }
            protocol.OnCue(handle, "suitprotocol.hold.enter");
            CHECK(protocol.GetStatus().holdingHelmet);
            protocol.OnCue(handle, "suitprotocol.hold.exit");
            CHECK(!protocol.GetStatus().holdingHelmet);
            protocol.Submit(Request{ .target = TargetState::Sealed, .kind = RequestKind::Manual });
            CHECK(runtime.stowedHelmetVisible);
            protocol.Tick(Ctx(1.1));
            CHECK(protocol.GetStatus().phase == Phase::Sealing);
            CHECK(!runtime.startedTransitions.back().fromHelmetHold);
        }
    }

    TEST(TestSynchronousStartEventsReplayAfterHandleBinding)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed };
        runtime.onStart = [&protocol](std::int32_t handle) {
            protocol.OnCue(handle, "suitprotocol.helmet.hide_head");
            protocol.OnCue(handle, "suitprotocol.transition.commit");
            protocol.OnSceneEnd(handle, true);
        };

        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
        protocol.Tick(Ctx(1.0));

        const auto status = protocol.GetStatus();
        CHECK(status.stable == TargetState::Unsealed);
        CHECK(!status.active);
        CHECK(!runtime.visualSealed);
        CHECK(runtime.stowedHelmetVisible);
    }

    TEST(TestDialogueKeepsHeldRemovalAndResumesOriginalSpeed)
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        const auto handle = StartHeldRemoval(protocol);
        runtime.sceneSpeed = 0.75F;
        protocol.Interrupt(InterruptReason::Dialogue);
        CHECK(protocol.GetStatus().dialogueHeld);
        CHECK(runtime.sceneSpeed == 0.0F);
        CHECK(!runtime.visualSealed && !runtime.stowedHelmetVisible);
        auto conversation = Context{ .playerStable = false, .dialogue = true };
        for (int i = 0; i < 5; ++i) {
            protocol.Interrupt(InterruptReason::Dialogue);
            protocol.Tick(conversation);
        }
        CHECK(runtime.speedChanges.size() == 1);
        CHECK(protocol.GetStatus().sceneHandle == handle);
        protocol.Tick(Ctx(21.0));
        CHECK(!protocol.GetStatus().dialogueHeld);
        CHECK(runtime.sceneSpeed == 0.75F);
        CHECK(runtime.speedChanges.size() == 2);
        protocol.OnCue(handle, "suitprotocol.hold.exit");
        protocol.OnCue(handle, "suitprotocol.stow.handoff");
        protocol.OnSceneEnd(handle, true);
        CHECK(protocol.GetStatus().phase == Phase::Unsealed);
        CHECK(runtime.stowedHelmetVisible);
    }

    TEST(TestDialogueDoesNotFreezeRemovalBeforeTheHeldPose)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed };
        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
        protocol.Tick(Ctx(1.0));
        protocol.Interrupt(InterruptReason::Dialogue);
        CHECK(!protocol.GetStatus().active);
        CHECK(protocol.GetStatus().pending);
        CHECK(runtime.visualSealed);
        CHECK(runtime.speedChanges.empty());
        auto conversation = Context{ .playerStable = false, .dialogue = true };
        protocol.Tick(conversation);
        CHECK(!protocol.GetStatus().active);
        protocol.Tick(Ctx(3.0));
        CHECK(protocol.GetStatus().active);
    }

    TEST(TestDialogueHoldIsIndependentPerActorAndSupportsTheGesture)
    {
        FakeRuntime playerRuntime, companionRuntime;
        Protocol player{ playerRuntime }, companion{ companionRuntime };
        StartHeldRemoval(companion);
        player.Reconcile(TargetState::Unsealed);
        CHECK(player.ToggleHelmetHold());
        player.OnCue(player.GetStatus().helmetHoldSceneHandle, "suitprotocol.hold.enter");
        player.Interrupt(InterruptReason::Dialogue);
        CHECK(player.GetStatus().dialogueHeld);
        CHECK(!companion.GetStatus().dialogueHeld);
        CHECK(companionRuntime.sceneSpeed == 1.0F);
        companion.Interrupt(InterruptReason::Dialogue);
        player.Interrupt(InterruptReason::Combat);
        CHECK(!player.GetStatus().dialogueHeld);
        CHECK(playerRuntime.stowedHelmetVisible);
        CHECK(companion.GetStatus().dialogueHeld);
    }

    TEST(TestHardInterruptionsAndLoadDiscardDialogueOwnership)
    {
        for (const auto reason : { InterruptReason::Combat, InterruptReason::Hit, InterruptReason::WeaponDrawn,
            InterruptReason::Furniture, InterruptReason::ExternalScene, InterruptReason::Menu,
            InterruptReason::EquipmentChanged, InterruptReason::Loading, InterruptReason::CellChanged }) {
            FakeRuntime runtime;
            Protocol protocol{ runtime };
            const auto handle = StartHeldRemoval(protocol);
            protocol.Interrupt(InterruptReason::Dialogue);
            protocol.Interrupt(reason);
            CHECK(!protocol.GetStatus().dialogueHeld);
            CHECK(!protocol.GetStatus().active);
            CHECK(runtime.stowedHelmetVisible);
            protocol.OnCue(handle, "suitprotocol.hold.enter");
            protocol.OnSceneEnd(handle, true);
            protocol.Tick(Ctx(3.0));
            CHECK(runtime.speedChanges.size() == 1); // Never resume an ended scene.
        }
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        const auto handle = StartHeldRemoval(protocol);
        protocol.Interrupt(InterruptReason::Dialogue);
        runtime.events.clear();
        protocol.ResetForLoad();
        protocol.OnSceneEnd(handle, true);
        protocol.OnCue(handle, "suitprotocol.hold.exit");
        CHECK(runtime.events.empty()); // No writes into the retired world.
        CHECK(!protocol.GetStatus().dialogueHeld);
    }

    TEST(TestDialoguePauseAndResumeFailuresSettleSafely)
    {
        for (bool failPause : { false, true }) {
            FakeRuntime runtime;
            Protocol protocol{ runtime };
            StartHeldRemoval(protocol);
            runtime.failSpeedChange = failPause;
            protocol.Interrupt(InterruptReason::Dialogue);
            if (!failPause) {
                CHECK(protocol.GetStatus().dialogueHeld);
                runtime.failSpeedChange = true;
                protocol.Tick(Ctx(2.0));
            }
            CHECK(!protocol.GetStatus().dialogueHeld);
            CHECK(!protocol.GetStatus().active);
            CHECK(runtime.stowedHelmetVisible);
            CHECK(!runtime.visualSealed);
        }
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        StartHeldRemoval(protocol);
        protocol.Interrupt(InterruptReason::Dialogue);
        runtime.sceneSpeed = 1.5F; // Another writer resumed it.
        protocol.Tick(Ctx(2.0));
        CHECK(runtime.sceneSpeed == 1.5F);
        CHECK(runtime.speedChanges.size() == 1);
    }

    TEST(TestDialogueHeldSealAndSnapTakePrecedence)
    {
        for (bool snap : { false, true }) {
            FakeRuntime runtime;
            Protocol protocol{ runtime };
            StartHeldRemoval(protocol);
            protocol.Interrupt(InterruptReason::Dialogue);
            if (snap) protocol.Snap(TargetState::Sealed);
            else {
                protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual, true));
                protocol.Tick(Ctx());
            }
            CHECK(!protocol.GetStatus().dialogueHeld);
            CHECK(protocol.GetStatus().phase == Phase::Sealed);
            CHECK(runtime.visualSealed && !runtime.stowedHelmetVisible);
        }
    }

    TEST(TestLateHeldExitAndSceneEndCannotLeaveDialoguePaused)
    {
        for (bool sceneEnd : { false, true }) {
            FakeRuntime runtime;
            Protocol protocol{ runtime };
            const auto handle = StartHeldRemoval(protocol);
            protocol.Interrupt(InterruptReason::Dialogue);
            if (sceneEnd) protocol.OnSceneEnd(handle, true);
            else protocol.OnCue(handle, "suitprotocol.hold.exit");
            CHECK(!protocol.GetStatus().dialogueHeld);
            CHECK(!protocol.GetStatus().active);
            CHECK(runtime.stowedHelmetVisible);
            protocol.Tick(Ctx(2.0));
            CHECK(runtime.speedChanges.size() == 1);
        }
    }

    TEST(TestHelmetHoldTogglesAndRestoresStow)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        runtime.events.clear();

        CHECK(protocol.ToggleHelmetHold());
        CHECK(protocol.GetStatus().helmetHoldSceneHandle == 100);
        CHECK(!protocol.GetStatus().holdingHelmet);
        CHECK(!protocol.GetStatus().helmetHoldReleasing);
        CHECK(runtime.stowedHelmetVisible);
        CHECK(runtime.events.size() == 1);
        CHECK(runtime.events[0] == "start:hold");

        protocol.OnCue(100, "suitprotocol.stow.suspend");
        CHECK(!runtime.stowedHelmetVisible);
        protocol.OnCue(100, "suitprotocol.hold.enter");
        CHECK(protocol.GetStatus().holdingHelmet);

        // Second press while carrying advances smoothly to the stow segment.
        runtime.events.clear();
        CHECK(protocol.ToggleHelmetHold());
        CHECK(protocol.GetStatus().helmetHoldSceneHandle == 100);
        CHECK(protocol.GetStatus().helmetHoldReleasing);
        CHECK(runtime.events.size() == 1);
        CHECK(runtime.events[0] == "hold:advance");

        // Redundant press while already stowing is ignored instead of snapping.
        CHECK(protocol.ToggleHelmetHold());
        CHECK(runtime.events.size() == 1);

        protocol.OnNodeTransition(100);
        protocol.OnCue(100, "suitprotocol.hold.exit");
        CHECK(!protocol.GetStatus().holdingHelmet);
        protocol.OnCue(100, "suitprotocol.stow.handoff");
        CHECK(runtime.stowedHelmetVisible);
        protocol.OnSceneEnd(100, true);
        CHECK(protocol.GetStatus().helmetHoldSceneHandle == 0);
        CHECK(!protocol.GetStatus().holdingHelmet);
        CHECK(!protocol.GetStatus().helmetHoldReleasing);
        CHECK(runtime.stowedHelmetVisible);
    }

    TEST(TestHelmetStateReportFollowsTheHelmet)
    {
        const HelmetStateReport notHandled{};
        CHECK(notHandled.state == -1 && notHandled.location == -1);
        CHECK(ReportHelmetState(Status{}, true) == notHandled); // Still reconciling.

        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        CHECK(ReportHelmetState(protocol.GetStatus(), false) == notHandled);
        CHECK((ReportHelmetState(protocol.GetStatus(), true) == HelmetStateReport{ 0, 2 }));

        // Carried under the arm: still off, but in the hand.
        CHECK(protocol.ToggleHelmetHold());
        protocol.OnCue(100, "suitprotocol.stow.suspend");
        protocol.OnCue(100, "suitprotocol.hold.enter");
        CHECK((ReportHelmetState(protocol.GetStatus(), true) == HelmetStateReport{ 0, 1 }));

        auto [sealedRuntime, sealed] = Rig{ TargetState::Sealed };
        CHECK((ReportHelmetState(sealed.GetStatus(), true) == HelmetStateReport{ 2, 0 }));
        sealed.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
        sealed.Tick(Ctx(1.0));
        CHECK(ReportHelmetState(sealed.GetStatus(), true).state == 3);
    }

    TEST(TestHelmetHoldFallbacksBeforeEnterAndOnFailedAdvance)
    {
        // Toggling off before entering carry cancels pickup cleanly.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.onStop = [&protocol](std::int32_t stopped) { protocol.OnSceneEnd(stopped, true); };
            CHECK(protocol.ToggleHelmetHold());
            protocol.OnCue(100, "suitprotocol.stow.suspend");
            runtime.events.clear();
            CHECK(protocol.ToggleHelmetHold());
            CHECK(protocol.GetStatus().helmetHoldSceneHandle == 0);
            CHECK(runtime.stowedHelmetVisible);
            CHECK((runtime.events == std::vector<std::string>{ "stow:visible", "scene:stop" }));
        }
        // Failed advance falls back to stopping the hold and restoring hip stow.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.failHoldAdvance = true;
            runtime.onStop = [&protocol](std::int32_t stopped) { protocol.OnSceneEnd(stopped, true); };
            CHECK(protocol.ToggleHelmetHold());
            protocol.OnCue(100, "suitprotocol.stow.suspend");
            protocol.OnCue(100, "suitprotocol.hold.enter");
            runtime.events.clear();
            CHECK(protocol.ToggleHelmetHold());
            CHECK(protocol.GetStatus().helmetHoldSceneHandle == 0);
            CHECK(!protocol.GetStatus().holdingHelmet);
            CHECK(!protocol.GetStatus().helmetHoldReleasing);
            CHECK(runtime.stowedHelmetVisible);
            CHECK((runtime.events == std::vector<std::string>{ "hold:advance", "stow:visible", "scene:stop" }));
        }
        // Toggling off while paused in dialogue drops cleanly instead of sticking at speed 0.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.onStop = [&protocol](std::int32_t stopped) { protocol.OnSceneEnd(stopped, true); };
            CHECK(protocol.ToggleHelmetHold());
            protocol.OnCue(100, "suitprotocol.hold.enter");
            protocol.Interrupt(InterruptReason::Dialogue);
            CHECK(protocol.GetStatus().dialogueHeld);
            runtime.events.clear();
            CHECK(protocol.ToggleHelmetHold());
            CHECK(protocol.GetStatus().helmetHoldSceneHandle == 0);
            CHECK(!protocol.GetStatus().dialogueHeld);
            CHECK(runtime.stowedHelmetVisible);
            CHECK((runtime.events == std::vector<std::string>{ "stow:visible", "scene:stop" }));
        }
    }

    TEST(TestHelmetHoldRejectsSealedStateAndFailedStart)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed };
        runtime.events.clear();
        CHECK(!protocol.ToggleHelmetHold());
        CHECK(runtime.events.back() == "UNSEAL HELMET FIRST");

        protocol.Reconcile(TargetState::Unsealed);
        runtime.failHoldStart = true;
        runtime.events.clear();
        CHECK(!protocol.ToggleHelmetHold());
        CHECK(protocol.GetStatus().helmetHoldSceneHandle == 0);
        CHECK(runtime.stowedHelmetVisible);
        CHECK(runtime.events[0] == "start:hold");
        CHECK(runtime.events[1] == "HELMET HOLD UNAVAILABLE");
    }

    TEST(TestHelmetHoldSynchronousEndReplaysAfterBinding)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        runtime.onHoldStart = [&protocol](std::int32_t handle) {
            protocol.OnCue(handle, "suitprotocol.hold.enter");
            protocol.OnCue(handle, "suitprotocol.stow.handoff");
            protocol.OnSceneEnd(handle, true);
        };

        CHECK(protocol.ToggleHelmetHold());
        CHECK(protocol.GetStatus().helmetHoldSceneHandle == 0);
        CHECK(!protocol.GetStatus().holdingHelmet);
        CHECK(runtime.stowedHelmetVisible);
    }

    TEST(TestThrowingSceneStartDiscardsEarlyCuesAndRecovers)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed };
        runtime.onStart = [&](std::int32_t handle) {
            protocol.OnCue(handle, "suitprotocol.transition.commit");
            throw std::runtime_error("transition start failed after a cue");
        };
        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
        protocol.Tick(Ctx(1));
        CHECK(protocol.GetStatus().desired == TargetState::Sealed);
        CHECK(!protocol.GetStatus().active && !protocol.GetStatus().pending);
        CHECK(runtime.visualSealed && !runtime.stowedHelmetVisible);
        CHECK(runtime.events.back() == "HELMET ANIMATION FAILED");
        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Automatic));
        protocol.Tick(Ctx(2));
        CHECK(protocol.GetStatus().stable == TargetState::Unsealed && runtime.stowedHelmetVisible);

        runtime.onHoldStart = [&](std::int32_t handle) {
            protocol.OnCue(handle, "suitprotocol.hold.enter");
            throw std::runtime_error("hold start failed after a cue");
        };
        CHECK(!protocol.ToggleHelmetHold());
        CHECK(!protocol.GetStatus().holdingHelmet && runtime.stowedHelmetVisible);
        CHECK(runtime.events.back() == "HELMET HOLD UNAVAILABLE");
        runtime.onHoldStart = [&](std::int32_t handle) { protocol.OnCue(handle, "suitprotocol.hold.enter"); };
        CHECK(protocol.ToggleHelmetHold());
        const auto handle = protocol.GetStatus().helmetHoldSceneHandle;
        CHECK(handle && protocol.GetStatus().holdingHelmet && !runtime.stowedHelmetVisible);
        protocol.OnSceneEnd(handle, true);
        CHECK(!protocol.GetStatus().holdingHelmet && runtime.stowedHelmetVisible);
    }

    TEST(TestSealBeforeHeldUsesStowedRoute)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        CHECK(protocol.ToggleHelmetHold());
        CHECK(!protocol.GetStatus().holdingHelmet);

        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
        CHECK(runtime.stowedHelmetVisible);
        protocol.Tick(Ctx(1.0));

        CHECK(protocol.GetStatus().active);
        CHECK(!runtime.startedTransitions.back().fromHelmetHold);
    }

    TEST(TestPendingEquipFromHandSurvivesRepeatAndRestoresStowOnCancellation)
    {
        for (const bool cancel : { false, true }) {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            CHECK(protocol.ToggleHelmetHold());
            protocol.OnCue(protocol.GetStatus().helmetHoldSceneHandle, "suitprotocol.hold.enter");
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            runtime.currentActorScene = 100; // OSF is still releasing the hold.
            protocol.Tick(Ctx(1.0));
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Automatic));
            CHECK(protocol.GetStatus().pending->fromHelmetHold);
            CHECK(protocol.GetStatus().pending->kind == RequestKind::Manual);
            CHECK(!runtime.stowedHelmetVisible);
            if (cancel) {
                protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            } else {
                runtime.currentActorScene = 0;
                auto context = Ctx(2.0);
                context.animationAvailable = false;
                protocol.Tick(context);
            }
            CHECK(!protocol.GetStatus().pending);
            CHECK(protocol.GetStatus().desired == TargetState::Unsealed);
            CHECK(runtime.stowedHelmetVisible);
        }
    }

    TEST(TestHelmetHoldCompletesThroughNativeStowHandoff)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        CHECK(protocol.ToggleHelmetHold());
        const auto handle = protocol.GetStatus().helmetHoldSceneHandle;

        protocol.OnCue(handle, "suitprotocol.hold.enter");
        CHECK(protocol.GetStatus().holdingHelmet);
        protocol.OnCue(handle, "suitprotocol.stow.handoff");
        CHECK(!protocol.GetStatus().holdingHelmet);
        CHECK(runtime.stowedHelmetVisible);
        CHECK(runtime.events.back() == "stow:handoff");
        protocol.OnSceneEnd(handle, true);

        CHECK(protocol.GetStatus().helmetHoldSceneHandle == 0);
        CHECK(!protocol.GetStatus().holdingHelmet);
        CHECK(runtime.stowedHelmetVisible);
    }

    TEST(TestHeldInterruptDoesNotResumeOrRetry)
    {
        constexpr std::array reasons{
            InterruptReason::EquipmentChanged,
            InterruptReason::WeaponDrawn,
            InterruptReason::Movement,
            InterruptReason::ExternalScene
        };
        for (const auto reason : reasons) {
            auto [runtime, protocol] = Rig{ TargetState::Sealed };
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            protocol.OnCue(handle, "suitprotocol.helmet.hide_head");
            protocol.OnCue(handle, "suitprotocol.transition.commit");
            protocol.OnCue(handle, "suitprotocol.hold.enter");
            CHECK(protocol.GetStatus().holdingHelmet);

            runtime.onStop = [&protocol](std::int32_t stopped) {
                protocol.OnSceneEnd(stopped, true);
            };
            protocol.Interrupt(reason, false);

            const auto status = protocol.GetStatus();
            CHECK(status.stable == TargetState::Unsealed);
            CHECK(!status.active);
            CHECK(!status.pending);
            CHECK(!status.holdingHelmet);
            CHECK(runtime.stowedHelmetVisible);
        }
    }

    TEST(TestSealRequestEndsHelmetHoldBeforeTransition)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        CHECK(protocol.ToggleHelmetHold());
        protocol.OnCue(100, "suitprotocol.hold.enter");
        CHECK(protocol.GetStatus().holdingHelmet);
        runtime.events.clear();

        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));

        CHECK(protocol.GetStatus().helmetHoldSceneHandle == 0);
        CHECK(!runtime.stowedHelmetVisible);
        CHECK(runtime.events.size() == 1);
        CHECK(runtime.events[0] == "scene:stop");

        protocol.Tick(Ctx(1.0));
        CHECK(protocol.GetStatus().active);
        CHECK(runtime.startedTransitions.size() == 1);
        CHECK(runtime.startedTransitions[0].target == TargetState::Sealed);
        CHECK(runtime.startedTransitions[0].fromHelmetHold);
    }

    TEST(TestManualHoldCountermandSealsDirectlyFromHand)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed };
        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
        protocol.Tick(Ctx(1.0));

        const auto unsealHandle = protocol.GetStatus().sceneHandle;
        CHECK(runtime.startedTransitions.size() == 1);
        CHECK(runtime.startedTransitions[0].kind == RequestKind::Manual);
        protocol.OnCue(unsealHandle, "suitprotocol.helmet.hide_head");
        protocol.OnCue(unsealHandle, "suitprotocol.transition.commit");
        protocol.OnCue(unsealHandle, "suitprotocol.hold.enter");
        CHECK(!runtime.stowedHelmetVisible);

        runtime.events.clear();
        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));

        const auto handoff = protocol.GetStatus();
        CHECK(handoff.stable == TargetState::Unsealed);
        CHECK(handoff.pending.has_value());
        CHECK(handoff.pending->fromHelmetHold);
        CHECK(!runtime.stowedHelmetVisible);
        CHECK(!std::ranges::contains(runtime.events, "stow:visible"));

        protocol.Tick(Ctx(1.05));
        CHECK(protocol.GetStatus().phase == Phase::Sealing);
        CHECK(runtime.startedTransitions.size() == 2);
        CHECK(runtime.startedTransitions[1].fromHelmetHold);
    }

    TEST(TestHelmetEquipVariationSeparatesActors)
    {
        HelmetVariation variation;
        auto previous = variation.ChooseEquip(0x14, 100.);
        for (int cycle = 0; cycle < 16; ++cycle) {
            const double now = 100. + cycle * 60.;
            const auto equip = variation.ChooseEquip(0x14, now);
            // Looking at a choice, including after a rejected start, consumes nothing.
            CHECK(equip == variation.ChooseEquip(0x14, now));
            if (cycle) CHECK(equip != previous);
            variation.CommitEquip(0x14, equip, now);
            const auto otherEquip = variation.ChooseEquip(0x123, now + 2);
            CHECK(otherEquip != equip);
            variation.CommitEquip(0x123, otherEquip, now + 2);
            previous = equip;
        }
        const HelmetVariation fresh;
        // A replacement companion and a world reset start independent sequences.
        CHECK(variation.ChooseEquip(0x999, 1100.) == fresh.ChooseEquip(0x999, 1100.));
        variation.CommitEquip(0x987, HelmetEquip::Lin, 1200.);
        variation.CommitEquip(0x123, HelmetEquip::Heller, 1201.);
        CHECK(variation.ChooseEquip(0x987, 1240.) == HelmetEquip::Heller);
        CHECK(variation.ChooseEquip(0x123, 1240.) == HelmetEquip::Lin);
        variation.Reset();
        CHECK(variation.ChooseEquip(0x14, 100.) == fresh.ChooseEquip(0x14, 100.));
        CHECK(variation.ChooseEquip(0x123, 100.) == fresh.ChooseEquip(0x123, 100.));
    }

    TEST(TestEveryHelmetVariantRetainsPresentation)
    {
        for (const auto& scene : SceneRoutes()) {
            const auto id = scene["id"].get<std::string>();
            const bool hold = id.starts_with(HelmetScenes::Hold);
            const bool remove = id.starts_with("suitprotocol.route.helmet.head_to_") ||
                id == HelmetScenes::Remove1P || id == HelmetScenes::AbortToStowed ||
                id == HelmetScenes::AbortToStowedTucked;
            auto [runtime, protocol] = Rig{ remove ? TargetState::Sealed : TargetState::Unsealed };
            if (hold) CHECK(protocol.ToggleHelmetHold());
            else {
                protocol.Submit(Request{ .target = remove ? TargetState::Unsealed : TargetState::Sealed, .kind = RequestKind::Manual });
                protocol.Tick(Ctx(1));
            }
            const auto handle = protocol.GetStatus().OwnedSceneHandle();
            CHECK(handle != 0);
            // Direct held seals receive the previous scene's carried prop pose.
            bool hand = id.starts_with("suitprotocol.route.helmet.held_to_head");
            for (const auto& stage : scene["stages"]) {
                for (int frame = 0; frame < ClipFrameCount(stage); ++frame) {
                    for (const auto& action : stage.value("action", nlohmann::json::array())) {
                        if (EntryMatchesFrame(action, frame)) hand = action.at("type") == "osf.prop.attach";
                    }
                    for (const auto& cue : stage.value("cue", nlohmann::json::array())) {
                        if (EntryMatchesFrame(cue, frame)) protocol.OnCue(handle, cue.at("id").get<std::string>());
                    }
                    CHECK(runtime.visualSealed || hand || runtime.stowedHelmetVisible);
                }
            }
            CHECK(!hand);
            protocol.OnSceneEnd(handle, true);
            CHECK(runtime.visualSealed == (!hold && !remove));
            CHECK(runtime.stowedHelmetVisible == (hold || remove));
        }
    }

    TEST(TestHelmetHoldReversalAndInterruption)
    {
        for (const auto* id : { HelmetScenes::Unseal, HelmetScenes::UnsealHold }) {
            for (const bool reverse : { false, true }) {
                auto [runtime, protocol] = Rig{ TargetState::Sealed };
                protocol.Submit(Request{ .target = TargetState::Unsealed, .kind = RequestKind::Manual });
                protocol.Tick(Ctx(1));
                const auto handle = protocol.GetStatus().sceneHandle;
                const auto& stages = FindScene(id)["stages"];
                for (std::size_t stage = 0; stage < 2; ++stage) {
                    for (const auto& cue : stages[stage].value("cue", nlohmann::json::array()))
                        protocol.OnCue(handle, cue["id"].get<std::string>());
                }
                CHECK(protocol.GetStatus().holdingHelmet);
                CHECK(!runtime.stowedHelmetVisible);
                if (reverse) {
                    protocol.Submit(Request{ .target = TargetState::Sealed, .kind = RequestKind::Manual });
                    CHECK(protocol.GetStatus().pending->fromHelmetHold);
                    protocol.Tick(Ctx(2));
                    CHECK(runtime.startedTransitions.back().fromHelmetHold);
                    CHECK(!runtime.stowedHelmetVisible);
                    for (const auto equip : { HelmetEquip::Lin, HelmetEquip::Heller }) {
                        const auto& scene = FindScene(HelmetScenes::Equip(equip, true));
                        CHECK(scene["stages"].size() == 1);
                        CHECK(scene["stages"][0]["clips"][0]["file"] == (equip == HelmetEquip::Lin ?
                            "OSF/SuitProtocol/Animations/helmet_held_to_head.af" :
                            "OSF/SuitProtocol/Animations/helmet_held_to_head_heller.af"));
                    }
                } else {
                    protocol.Interrupt(InterruptReason::WeaponDrawn);
                    CHECK(!protocol.GetStatus().OwnedSceneHandle());
                    CHECK(runtime.stowedHelmetVisible);
                    CHECK(runtime.hairFade == 1.0F);
                }
            }
        }
    }

    TEST(TestSceneDocumentShape)
    {
        const auto root = FindProjectRoot();
        CHECK(!root.empty());

        const auto& text = ProjectText("dist/OSF/SuitProtocol/suitprotocol.osf.json");
        const auto& document = SceneDocument();

        CHECK(document["schema"] == 2);
        CHECK(document["unlisted"] == true);
        CHECK(!document.contains("clipRoot"));
        CHECK(!document.contains("hideApparel"));
        CHECK(!document.contains("clearHeldItems"));
        CHECK(document["playerInputLock"] == false);
        CHECK(document["fade"] == false);
        CHECK(document["camera"] == "none");
        CHECK(document["sceneControls"] == false);
        CHECK(document["placement"] == "followActor");
        CHECK(document["tags"] == nlohmann::json::array({ "suitprotocol", "helmet" }));
        CHECK(document["roles"] == nlohmann::json::array({
            { { "name", "player" }, { "mask", "upperBody" },
              { "preserveBones", nlohmann::json::array({ "Weapon", "WeaponLeft" }) } } }));
        CHECK(document["props"]["helmet"]["attachmentNode"] == "R_AnimObject1");
        CHECK(document["props"]["helmet"]["source"]["equippedArmor"]["excludeKeyword"] ==
            nlohmann::json::array({ "ArmorTypeSpacesuitBody" }));
        CHECK(SceneRoutes().size() == HelmetScenes::All.size());
        CHECK(!document.contains("routes"));
        const auto& sceneIDs = HelmetScenes::All;
        std::size_t maskedHoldCount = 0;
        for (std::size_t index = 0; index < SceneRoutes().size(); ++index) {
            CHECK(sceneIDs[index] == SceneRoutes()[index]["id"]);
            const bool firstPerson = sceneIDs[index] == HelmetScenes::Equip1P || sceneIDs[index] == HelmetScenes::Remove1P;
            for (const auto& stage : SceneRoutes()[index]["stages"]) {
                const auto& clip = stage["clips"][0];
                CHECK(clip.is_string() || clip.is_object());
                const auto file = clip.is_string() ? clip.get<std::string>() : clip.at("file").get<std::string>();
                CHECK(clip.is_object());
                if (firstPerson) {
                    CHECK(clip.at("mask") == "arms");
                } else {
                    // All third-person stages inherit the engine's holster pose from the shared role.
                    CHECK(!SceneRoutes()[index].contains("roles"));
                    CHECK(!clip.contains("preserveBones"));
                    const bool upperBody = file.ends_with("helmet_head_to_held.af") || file.ends_with("helmet_held_to_head.af") ||
                        file.ends_with("helmet_held_to_head_heller.af") ||
                        file.ends_with("helmet_stowed_to_head.af") || file.ends_with("helmet_stowed_to_head_heller.af") ||
                        file.ends_with("helmet_stowed_to_head_tucked.af") || file.ends_with("helmet_stowed_to_head_heller_tucked.af") ||
                        file.ends_with("helmet_held_to_stow.af") || file.ends_with("helmet_stow_to_held.af");
                    CHECK(clip.at("mask") == (upperBody ? "upperBody" : "rightArm"));
                }
                if (file.ends_with("helmet_hold.af")) ++maskedHoldCount;
                CHECK(file.find('/') != std::string::npos);
                if (file.starts_with("OSF/")) {
                    CHECK(std::filesystem::exists(root / "dist" / file));
                }
            }
        }
        CHECK(maskedHoldCount == 8);
        CHECK(HelmetScenes::Remove(true) == HelmetScenes::UnsealHold);
        CHECK(HelmetScenes::Remove(false) == HelmetScenes::Unseal);
        CHECK(HelmetScenes::Remove(true, false) == HelmetScenes::UnsealHoldTucked);
        CHECK(HelmetScenes::Remove(false, false) == HelmetScenes::UnsealTucked);
        CHECK(HelmetScenes::Equip(HelmetEquip::Lin, false, false) == HelmetScenes::SealTucked);
        CHECK(HelmetScenes::Equip(HelmetEquip::Heller, false, false) == HelmetScenes::SealHellerTucked);
        CHECK(HelmetScenes::Abort(false) == HelmetScenes::AbortToStowedTucked);
        CHECK(HelmetScenes::AbortStow(false) == HelmetScenes::AbortToStowedTuckedStow);
        CHECK(HelmetScenes::HoldRoute(false) == HelmetScenes::HoldTucked);

        constexpr auto kHeadToHeldClip =
            "OSF/SuitProtocol/Animations/helmet_head_to_held.af";
        constexpr auto kHeldToStowClip =
            "OSF/SuitProtocol/Animations/helmet_held_to_stow.af";
        constexpr auto kStowToHeldClip =
            "OSF/SuitProtocol/Animations/helmet_stow_to_held.af";
        constexpr auto kHeldToStowTuckedClip =
            "OSF/SuitProtocol/Animations/helmet_held_to_stow_tucked.af";
        constexpr auto kStowToHeldTuckedClip =
            "OSF/SuitProtocol/Animations/helmet_stow_to_held_tucked.af";
        constexpr auto kHeldToHeadClip =
            "OSF/SuitProtocol/Animations/helmet_held_to_head.af";
        constexpr auto kStowedToHeadClip =
            "OSF/SuitProtocol/Animations/helmet_stowed_to_head.af";
        constexpr auto kStowedToHeadHellerClip =
            "OSF/SuitProtocol/Animations/helmet_stowed_to_head_heller.af";
        constexpr auto kStowedToHeadTuckedClip =
            "OSF/SuitProtocol/Animations/helmet_stowed_to_head_tucked.af";
        constexpr auto kStowedToHeadHellerTuckedClip =
            "OSF/SuitProtocol/Animations/helmet_stowed_to_head_heller_tucked.af";
        constexpr auto kHeldLoopClip =
            "OSF/SuitProtocol/Animations/helmet_hold.af";

        const std::pair<const char*, std::vector<const char*>> layouts[]{
            { HelmetScenes::Seal, { kStowedToHeadClip } },
            { HelmetScenes::SealFromHold, { kHeldToHeadClip } },
            { HelmetScenes::SealHeller, { kStowedToHeadHellerClip } },
            { HelmetScenes::Unseal, { kHeadToHeldClip, kHeldLoopClip, kHeldToStowClip } },
            { HelmetScenes::UnsealHold, { kHeadToHeldClip, kHeldLoopClip, kHeldToStowClip } },
            { HelmetScenes::AbortToStowed, { kHeadToHeldClip, kHeldToStowClip } },
            { HelmetScenes::UnsealConstellation, { kHeadToHeldClip, kHeldLoopClip, kHeldToStowClip } },
            { HelmetScenes::UnsealHoldConstellation, { kHeadToHeldClip, kHeldLoopClip, kHeldToStowClip } },
            { HelmetScenes::Hold, { kStowToHeldClip, kHeldLoopClip, kHeldToStowClip } },
            { HelmetScenes::SealTucked, { kStowedToHeadTuckedClip } },
            { HelmetScenes::SealHellerTucked, { kStowedToHeadHellerTuckedClip } },
            { HelmetScenes::UnsealTucked, { kHeadToHeldClip, kHeldLoopClip, kHeldToStowTuckedClip } },
            { HelmetScenes::UnsealHoldTucked, { kHeadToHeldClip, kHeldLoopClip, kHeldToStowTuckedClip } },
            { HelmetScenes::AbortToStowedTucked, { kHeadToHeldClip, kHeldToStowTuckedClip } },
            { HelmetScenes::HoldTucked, { kStowToHeldTuckedClip, kHeldLoopClip, kHeldToStowTuckedClip } },
        };
        for (const auto& [id, clips] : layouts) {
            const auto& stages = FindScene(id).at("stages");
            CHECK(stages.size() == clips.size());
            for (std::size_t index = 0; index < clips.size(); ++index) CHECK(stages[index]["clips"][0]["file"] == clips[index]);
        }

        const auto& seal = FindScene(
            "suitprotocol.route.helmet.stowed_to_head");
        CHECK(seal["stages"].size() == 1);
        CHECK(CountActions(seal["stages"][0], "osf.prop.destroy") == 1);
        CHECK(seal["stages"][0]["action"][0]["atFrame"] == 11);
        CHECK(seal["stages"][0]["action"][1]["type"] == "osf.prop.destroy");
        CHECK(seal["stages"][0]["action"][1]["atFrame"] == 90);
        CHECK(HasCue(seal["stages"][0], "suitprotocol.audio.unstow", 0));
        CHECK(HasCue(seal["stages"][0], "suitprotocol.helmet.apply_appearance", 11));
        CHECK(HasCue(seal["stages"][0], "suitprotocol.stow.suspend", 11));
        CHECK(HasCue(seal["stages"][0], "suitprotocol.tether.unclip", 21));
        CHECK(HasCue(seal["stages"][0], "suitprotocol.audio.seal", 32));
        CHECK(HasCue(seal["stages"][0], "suitprotocol.hair.fade_out", 79));
        CHECK(HasCue(seal["stages"][0], "suitprotocol.helmet.show_head", 88));
        CHECK(HasCue(seal["stages"][0], "suitprotocol.transition.commit", 88));
        CHECK(HasCue(seal["stages"][0], "suitprotocol.seat.settled", 91));
        CHECK(!HasCue(seal["stages"][0], "suitprotocol.hold.enter", 0));

        const auto& heldToHead = FindScene(
            "suitprotocol.route.helmet.held_to_head");
        CHECK(heldToHead["stages"][0]["action"][0]["type"] == "osf.prop.attach");
        CHECK(heldToHead["stages"][0]["action"][0]["at"] == "enter");
        CHECK(HasEnterCue(heldToHead["stages"][0], "suitprotocol.helmet.apply_appearance"));
        CHECK(HasEnterCue(heldToHead["stages"][0], "suitprotocol.stow.suspend"));
        CHECK(HasCue(heldToHead["stages"][0], "suitprotocol.helmet.show_head", 71));
        CHECK(HasCue(heldToHead["stages"][0], "suitprotocol.seat.settled", 74));
        CHECK(heldToHead["stages"][0]["action"][1]["type"] == "osf.prop.destroy");
        CHECK(heldToHead["stages"][0]["action"][1]["atFrame"] == 73);

        const auto& sealHeller = FindScene(HelmetScenes::SealHeller);
        CHECK(sealHeller["stages"].size() == 1);
        CHECK(HasCue(sealHeller["stages"][0], "suitprotocol.audio.unstow", 0));
        CHECK(HasCue(sealHeller["stages"][0], "suitprotocol.stow.suspend", 11));
        CHECK(HasCue(sealHeller["stages"][0], "suitprotocol.tether.unclip", 21));
        CHECK(HasCue(sealHeller["stages"][0], "suitprotocol.audio.seal", 47));
        CHECK(HasCue(sealHeller["stages"][0], "suitprotocol.helmet.show_head", 82));
        CHECK(HasCue(sealHeller["stages"][0], "suitprotocol.seat.settled", 85));
        const auto& heldToHeadHeller = FindScene(HelmetScenes::SealFromHoldHeller);
        CHECK(heldToHeadHeller["stages"][0]["action"][0]["type"] == "osf.prop.attach");
        CHECK(heldToHeadHeller["stages"][0]["action"][0]["at"] == "enter");
        CHECK(HasEnterCue(heldToHeadHeller["stages"][0], "suitprotocol.helmet.apply_appearance"));
        CHECK(HasCue(heldToHeadHeller["stages"][0], "suitprotocol.seat.settled", 76));

        const auto& abortToStowed = FindScene(HelmetScenes::AbortToStowed);
        CHECK(abortToStowed["stages"].size() == 2);
        CHECK(CountActions(abortToStowed["stages"][0], "osf.prop.destroy") == 0);
        CHECK(HasCue(abortToStowed["stages"][1], "suitprotocol.stow.handoff", 16));
        CHECK(abortToStowed["stages"][1]["action"][1]["type"] == "osf.prop.destroy");
        CHECK(abortToStowed["stages"][1]["action"][1]["atFrame"] == 17);
        CHECK(HasCue(abortToStowed["stages"][1], "suitprotocol.audio.stow", 0));
        CHECK(!abortToStowed["stages"][1].contains("sound"));

        const auto& unseal = FindScene(
            "suitprotocol.route.helmet.head_to_stowed");
        CHECK(unseal["stages"][1]["clips"][0]["mask"] == "rightArm");
        CHECK(unseal["stages"][1]["loops"] == 1);
        CHECK(CountActions(unseal["stages"][0], "osf.prop.destroy") == 0);
        CHECK(HasCue(unseal["stages"][0], "suitprotocol.transition.commit", 63));
        CHECK(HasCue(unseal["stages"][1], "suitprotocol.hold.enter", 0));
        CHECK(HasCue(unseal["stages"][2], "suitprotocol.stow.handoff", 16));
        CHECK(unseal["stages"][2]["action"][1]["atFrame"] == 17);

        const auto& carried = FindScene(
            "suitprotocol.route.helmet.head_to_held");
        CHECK(carried["stages"] == unseal["stages"]);
        const auto& carriedFrom = carried["stages"][0];
        const auto& carriedLoop = carried["stages"][1];
        const auto& carriedTo = carried["stages"][2];
        CHECK(CountActions(carriedFrom, "osf.prop.attach") == 1);
        CHECK(CountActions(carriedFrom, "osf.prop.destroy") == 0);
        CHECK(carriedLoop["loops"] == 1);
        CHECK(carriedLoop["clips"][0]["mask"] == "rightArm");
        CHECK(CountActions(carriedLoop, "osf.prop.destroy") == 0);
        CHECK(CountActions(carriedTo, "osf.prop.attach") == 1);
        CHECK(CountActions(carriedTo, "osf.prop.destroy") == 1);
        CHECK(carriedTo["action"][0]["atFrame"] == 0);

        auto firstAttach = carriedFrom["action"][0];
        auto secondAttach = carriedLoop["action"][0];
        auto thirdAttach = carriedTo["action"][0];
        firstAttach.erase("atFrame");
        secondAttach.erase("atFrame");
        thirdAttach.erase("atFrame");
        CHECK(firstAttach == secondAttach);
        CHECK(secondAttach == thirdAttach);

        const auto& hold = FindScene("suitprotocol.route.helmet.hold");
        CHECK(HasCue(hold["stages"][0], "suitprotocol.stow.suspend", 11));
        CHECK(HasCue(hold["stages"][0], "suitprotocol.tether.unclip", 21));
        CHECK(hold["stages"][1]["loops"] == 0);
        CHECK(hold["stages"][1]["advanceEdge"]["id"] == "stow");
        CHECK(hold["stages"][1]["advanceEdge"]["when"] == "advance");
        CHECK(hold["stages"][1]["advanceEdge"]["default"] == true);
        CHECK(hold["stages"][1]["advanceEdge"]["to"] == "suitprotocol.route.helmet.hold/segment-3");
        CHECK(hold["stages"][1]["clips"][0]["mask"] == "rightArm");
        CHECK(HasCue(hold["stages"][1], "suitprotocol.hold.enter", 0));
        CHECK(HasCue(hold["stages"][2], "suitprotocol.hold.exit", 0));
        CHECK(HasCue(hold["stages"][2], "suitprotocol.stow.handoff", 16));

        const auto& sealTucked = FindScene(HelmetScenes::SealTucked);
        CHECK(sealTucked["stages"].size() == 1);
        CHECK(sealTucked["stages"][0]["clips"][0]["mask"] == "upperBody");
        CHECK(sealTucked["stages"][0]["action"][0]["atFrame"] == 15);
        CHECK(sealTucked["stages"][0]["action"][1]["type"] == "osf.prop.destroy");
        CHECK(sealTucked["stages"][0]["action"][1]["atFrame"] == 85);
        CHECK(HasCue(sealTucked["stages"][0], "suitprotocol.stow.suspend", 15));
        CHECK(!HasCue(sealTucked["stages"][0], "suitprotocol.tether.unclip", 21));
        CHECK(HasCue(sealTucked["stages"][0], "suitprotocol.audio.unstow_tucked", 0));
        CHECK(HasCue(sealTucked["stages"][0], "suitprotocol.audio.seal", 27));
        CHECK(HasCue(sealTucked["stages"][0], "suitprotocol.helmet.show_head", 83));
        CHECK(HasCue(sealTucked["stages"][0], "suitprotocol.seat.settled", 86));
        const auto& sealHellerTucked = FindScene(HelmetScenes::SealHellerTucked);
        CHECK(sealHellerTucked["stages"].size() == 1);
        CHECK(sealHellerTucked["stages"][0]["clips"][0]["mask"] == "upperBody");
        CHECK(HasCue(sealHellerTucked["stages"][0], "suitprotocol.audio.unstow_tucked", 0));
        CHECK(HasCue(sealHellerTucked["stages"][0], "suitprotocol.audio.seal", 42));
        CHECK(HasCue(sealHellerTucked["stages"][0], "suitprotocol.helmet.show_head", 77));
        CHECK(HasCue(sealHellerTucked["stages"][0], "suitprotocol.seat.settled", 80));
        const auto& unsealTucked = FindScene(HelmetScenes::UnsealTucked);
        CHECK(unsealTucked["stages"][2]["clips"][0]["mask"] == "rightArm");
        CHECK(HasCue(unsealTucked["stages"][2], "suitprotocol.stow.handoff", 16));
        CHECK(unsealTucked["stages"][2]["action"][1]["atFrame"] == 17);
        CHECK(HasCue(unsealTucked["stages"][2], "suitprotocol.audio.stow_tucked", 0));
        CHECK(!unsealTucked["stages"][2].contains("sound"));

        const auto& equip1p = FindScene(HelmetScenes::Equip1P);
        CHECK(equip1p["roles"] == nlohmann::json::array({
            { { "name", "player" }, { "skeleton", "firstPerson" }, { "mask", "arms" } } }));
        CHECK(equip1p["stages"].size() == 1);
        CHECK(equip1p["stages"][0]["clips"][0]["file"] == "OSF/SuitProtocol/Animations/helmet_1p_equip.af");
        CHECK(ClipFrameCount(equip1p["stages"][0]) == 147);
        CHECK(HasEnterCue(equip1p["stages"][0], "suitprotocol.helmet.apply_appearance"));
        CHECK(HasEnterCue(equip1p["stages"][0], "suitprotocol.stow.suspend"));
        CHECK(HasCue(equip1p["stages"][0], "suitprotocol.audio.1p_equip", 0));
        CHECK(HasCue(equip1p["stages"][0], "suitprotocol.helmet.fade_out", 44));
        CHECK(HasCue(equip1p["stages"][0], "suitprotocol.helmet.show_head", 53));
        CHECK(HasCue(equip1p["stages"][0], "suitprotocol.transition.commit", 53));
        CHECK(HasCue(equip1p["stages"][0], "suitprotocol.seat.settled", 54));
        CHECK(equip1p["stages"][0]["action"][0]["type"] == "osf.prop.attach");
        CHECK(equip1p["stages"][0]["action"][0]["at"] == "enter");
        CHECK(equip1p["stages"][0]["action"][1]["type"] == "osf.prop.destroy");
        CHECK(equip1p["stages"][0]["action"][1]["atFrame"] == 53);

        const auto& remove1p = FindScene(HelmetScenes::Remove1P);
        CHECK(remove1p["roles"] == nlohmann::json::array({
            { { "name", "player" }, { "skeleton", "firstPerson" }, { "mask", "arms" } } }));
        CHECK(remove1p["stages"].size() == 1);
        CHECK(remove1p["stages"][0]["clips"][0]["file"] == "OSF/SuitProtocol/Animations/helmet_1p_remove.af");
        CHECK(ClipFrameCount(remove1p["stages"][0]) == 123);
        CHECK(HasCue(remove1p["stages"][0], "suitprotocol.audio.1p_remove", 0));
        CHECK(HasCue(remove1p["stages"][0], "suitprotocol.helmet.apply_appearance", 21));
        CHECK(HasCue(remove1p["stages"][0], "suitprotocol.helmet.fade_in", 21));
        CHECK(HasCue(remove1p["stages"][0], "suitprotocol.helmet.hide_head", 21));
        CHECK(HasCue(remove1p["stages"][0], "suitprotocol.transition.commit", 21));
        CHECK(HasCue(remove1p["stages"][0], "suitprotocol.audio.1p_stow", 98));
        CHECK(HasCue(remove1p["stages"][0], "suitprotocol.stow.resume", 114));
        CHECK(remove1p["stages"][0]["action"][0]["type"] == "osf.prop.attach");
        CHECK(remove1p["stages"][0]["action"][0]["atFrame"] == 21);
        CHECK(remove1p["stages"][0]["action"][1]["type"] == "osf.prop.destroy");
        CHECK(remove1p["stages"][0]["action"][1]["atFrame"] == 114);

        CHECK(text.find("helmet_equip.af") == std::string::npos);
        CHECK(text.find("helmet_unequip.af") == std::string::npos);
    }
    TEST(TestManualCycleFromShippedScenes)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed };
        bool handVisible = false;
        const auto play = [&](const char* id) {
            const auto handle = protocol.GetStatus().sceneHandle;
            CHECK(handle != 0);
            const auto scene = std::find_if(SceneRoutes().begin(), SceneRoutes().end(),
                [&](const auto& value) { return value["id"] == id; });
            CHECK(scene != SceneRoutes().end());
            for (const auto& stage : scene->at("stages")) {
                const int frameCount = ClipFrameCount(stage);
                for (int frame = 0; frame < frameCount; ++frame) {
                    for (const auto& action : stage.value("action", nlohmann::json::array())) {
                        if (EntryMatchesFrame(action, frame)) handVisible = action.at("type") == "osf.prop.attach";
                    }
                    for (const auto& cue : stage.value("cue", nlohmann::json::array())) {
                        if (EntryMatchesFrame(cue, frame)) protocol.OnCue(handle, cue.at("id").get<std::string>());
                    }
                    CHECK(runtime.visualSealed || handVisible || runtime.stowedHelmetVisible);
                }
            }
            CHECK(!handVisible);
            protocol.OnSceneEnd(handle, true);
        };
        protocol.Submit(Request{ .target = TargetState::Unsealed, .kind = RequestKind::Manual });
        protocol.Tick(Ctx());
        play("suitprotocol.route.helmet.head_to_held");
        CHECK(protocol.GetStatus().stable == TargetState::Unsealed);
        CHECK(!runtime.visualSealed && runtime.stowedHelmetVisible);
        protocol.Submit(Request{ .target = TargetState::Sealed, .kind = RequestKind::Manual });
        protocol.Tick(Ctx());
        play("suitprotocol.route.helmet.stowed_to_head");
        CHECK(protocol.GetStatus().stable == TargetState::Sealed);
        CHECK(runtime.visualSealed && !runtime.stowedHelmetVisible);
    }

    TEST(TestScalpHairGeometryNames)
    {
        CHECK(IsScalpHairGeometry("Human_Female_Hair_Choppy_Bob:0"));
        CHECK(IsScalpHairGeometry("Human_Male_Hair_Messy_Business"));
        CHECK(IsScalpHairGeometry("Hair_Long"));
        for (const auto* name : { "Human_Female_Head", "Human_Male_FacialHair_Beard", "Facial_Hair_Beard",
            "Human_Female_Eyebrow_Stern", "Human_Female_Eyelashes_02_Top",
            "Human_Female_LeftEye", "Chair", "Human_Female_Hairline" }) {
            CHECK(!IsScalpHairGeometry(name));
        }
        const auto custom = HairModelStem("Actors\\Human\\HeadParts\\CustomLongHair.nif");
        CHECK(custom == "customlonghair");
        CHECK(HairModelStem("Actors/Human/CustomLongHair.NIF") == custom);
        CHECK(IsScalpHairGeometry("CustomLongHair", custom));
        CHECK(IsScalpHairGeometry("CustomLongHair:2", custom));
        CHECK(!IsScalpHairGeometry("CustomLongHair_Eyebrow", custom));
        CHECK(!IsScalpHairGeometry("CustomLongHairExtra", custom));
        CHECK(!IsScalpHairGeometry("", ""));
    }

    TEST(TestHairCueBinding)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        protocol.OnCue(123, "suitprotocol.hair.fade_out");
        CHECK(runtime.hairFade == 1.0F);
        runtime.onStart = [&](std::int32_t handle) {
            protocol.OnCue(handle, "suitprotocol.hair.fade_out");
            protocol.OnCue(handle + 1, "suitprotocol.hair.fade_in");
        };
        protocol.Submit(Request{ .target = TargetState::Sealed, .kind = RequestKind::Manual });
        protocol.Tick(Ctx(1));
        const auto handle = protocol.GetStatus().sceneHandle;
        CHECK(runtime.hairFade == 0.0F); // Synchronous StartScene cue replayed after binding.
        protocol.OnCue(handle + 1, "suitprotocol.hair.fade_in");
        CHECK(runtime.hairFade == 0.0F);
        protocol.OnSceneEnd(handle, false);
        CHECK(runtime.hairFade == 1.0F);
        CHECK(protocol.ToggleHelmetHold());
        protocol.OnCue(protocol.GetStatus().helmetHoldSceneHandle, "suitprotocol.hair.fade_out");
        CHECK(runtime.hairFade == 1.0F); // Holding at the chest never owns scalp visibility.
    }

    TEST(TestNativeHairVisibilityFromShippedScenes)
    {
        int contactScenes = 0;
        for (const auto& scene : SceneRoutes()) {
            const auto sceneId = scene["id"].get<std::string>();
            if (sceneId.starts_with(HelmetScenes::Hold) || sceneId == HelmetScenes::Equip1P || sceneId == HelmetScenes::Remove1P) continue;
            ++contactScenes;
            const bool removing = scene["tags"][0] == "unseal";
            auto [runtime, protocol] = Rig{ removing ? TargetState::Sealed : TargetState::Unsealed };
            protocol.Submit(Request{ .target = removing ? TargetState::Unsealed : TargetState::Sealed, .kind = RequestKind::Manual });
            protocol.Tick(Ctx(1));
            const auto handle = protocol.GetStatus().sceneHandle;
            CHECK(handle != 0);
            int headSwaps = 0;
            for (const auto& stage : scene["stages"]) {
                const int frameCount = ClipFrameCount(stage);
                for (int frame = 0; frame < frameCount; ++frame) {
                    for (const auto& cue : stage.value("cue", nlohmann::json::array())) {
                        if (!EntryMatchesFrame(cue, frame)) continue;
                        const auto id = cue.at("id").get<std::string>();
                        if (id == (removing ? "suitprotocol.helmet.hide_head" : "suitprotocol.helmet.show_head")) {
                            int expected = 63;
                            if (!removing) {
                                const bool heller = sceneId.find(".heller") != std::string::npos;
                                int offset = 0;
                                if (sceneId == HelmetScenes::Seal) offset = Grip::kContinuousLinFrameOffset;
                                else if (sceneId == HelmetScenes::SealHeller) offset = Grip::kContinuousHellerFrameOffset;
                                else if (sceneId == HelmetScenes::SealTucked) offset = Grip::kContinuousTuckedLinFrameOffset;
                                else if (sceneId == HelmetScenes::SealHellerTucked) offset = Grip::kContinuousTuckedHellerFrameOffset;
                                expected = (heller ? 73 : 71) + offset;
                            }
                            CHECK(frame == expected);
                            ++headSwaps;
                        }
                        if (id == (removing ? "suitprotocol.helmet.hide_head" : "suitprotocol.helmet.show_head")) {
                            // Contact happens with the scalp hair already faded out.
                            CHECK(runtime.hairFade == 0.0F);
                        }
                        if (id.starts_with("suitprotocol.hair.")) {
                            CHECK(id == "suitprotocol.hair.fade_out" ||
                                id == "suitprotocol.hair.fade_hidden" || id == "suitprotocol.hair.fade_in");
                        }
                        protocol.OnCue(handle, id);
                    }
                }
            }
            CHECK(headSwaps == 1);
            protocol.OnSceneEnd(handle, true);
            CHECK(runtime.hairFade == 1.0F);
            CHECK(runtime.visualSealed == !removing);
            const auto fades = std::vector<std::string>(
                std::ranges::find_if(runtime.events, [](const auto& e) { return e.starts_with("hair:fade:"); }),
                runtime.events.end());
            std::vector<std::string> fadeEvents;
            for (const auto& event : fades) if (event.starts_with("hair:fade:")) fadeEvents.push_back(event);
            // Removal hides hair under the worn helmet, then fades it in once the
            // shell has lifted; equip fades it out before contact and restores
            // it under the seated helmet when the scene finishes.
            CHECK(fadeEvents == (removing ?
                std::vector<std::string>{ "hair:fade:out:now", "hair:fade:in" } :
                std::vector<std::string>{ "hair:fade:out", "hair:fade:in" }));
        }
        CHECK(contactScenes == 14);
    }

    TEST(TestHairCleanupPaths)
    {
        constexpr int interruptCount = static_cast<int>(InterruptReason::Count);
        enum class Exit { Failure = interruptCount, Completion, Reconcile, Countermand, Loading, WorldReset, Count };
        const char* exitNames[]{ "failure", "completion", "reconcile", "countermand", "loading", "world reset" };
        for (const bool removing : { false, true }) {
            for (const bool committed : { false, true }) {
                // Every interruption reason, failure, completion without a release
                // cue, reconcile, countermand, loading, and world reset.
                for (int exit = 0; exit < static_cast<int>(Exit::Count); ++exit) {
                    const CaseContext caseContext{ std::string(removing ? "remove, " : "seal, ") +
                        (committed ? "committed, " : "uncommitted, ") +
                        (exit < interruptCount ? "interrupt " + std::to_string(exit) : exitNames[exit - interruptCount]) };
                    FakeRuntime runtime;
                    Protocol protocol{ runtime };
                    const auto initial = removing ? TargetState::Sealed : TargetState::Unsealed;
                    const auto target = removing ? TargetState::Unsealed : TargetState::Sealed;
                    protocol.Reconcile(initial);
                    protocol.Submit(Request{ .target = target, .kind = RequestKind::Manual });
                    protocol.Tick(Ctx(1));
                    const auto handle = protocol.GetStatus().sceneHandle;
                    CHECK(handle != 0);
                    protocol.OnCue(handle, "suitprotocol.hair.fade_hidden");
                    if (committed) protocol.OnCue(handle, "suitprotocol.transition.commit");
                    CHECK(runtime.hairFade == 0.0F);
                    runtime.events.clear();
                    runtime.onStop = [&](std::int32_t stopped) {
                        protocol.OnCue(stopped, "suitprotocol.hair.fade_hidden");
                        protocol.OnSceneEnd(stopped, false);
                    };
                    if (exit < interruptCount) {
                        const auto reason = static_cast<InterruptReason>(exit);
                        protocol.Interrupt(reason);
                        if (reason == InterruptReason::PhotoMode) {
                            CHECK(protocol.GetStatus().active);
                            CHECK(protocol.GetStatus().photoModeHeld);
                            CHECK(runtime.hairFade == 0.0F);
                            protocol.Interrupt(InterruptReason::Combat);
                        }
                        CHECK(runtime.visualSealed == IsSealed(committed ? target : initial));
                    } else {
                        switch (static_cast<Exit>(exit)) {
                        case Exit::Failure: protocol.OnSceneEnd(handle, false); break;
                        case Exit::Completion: protocol.OnSceneEnd(handle, true); break;
                        case Exit::Reconcile: protocol.Reconcile(); break;
                        case Exit::Countermand:
                            protocol.Submit(Request{ .target = initial, .kind = RequestKind::Manual });
                            break;
                        case Exit::Loading: {
                            auto context = Ctx(2);
                            context.loading = true;
                            protocol.Tick(context);
                            CHECK(std::ranges::contains(runtime.events, "hair:fade:in:now"));
                            break;
                        }
                        case Exit::WorldReset:
                            protocol.ResetForLoad();
                            protocol.OnCue(handle, "suitprotocol.hair.fade_in");
                            protocol.OnSceneEnd(handle, true);
                            CHECK(runtime.events.empty()); // No old-world mutation.
                            // Runtime separately defers restoring/discarding retained nodes
                            // until the first permitted frame; core reconciles there too.
                            protocol.Reconcile();
                            break;
                        default: CHECK(false);
                        }
                    }
                    CHECK(!protocol.GetStatus().active);
                    const auto release = std::ranges::find_if(runtime.events, [](const auto& e) { return e.starts_with("hair:fade:in"); });
                    const auto visual = std::ranges::find_if(runtime.events, [](const auto& e) { return e.starts_with("visual:"); });
                    CHECK(release != runtime.events.end());
                    CHECK(visual == runtime.events.end() || release < visual);
                    protocol.OnCue(handle, "suitprotocol.hair.fade_hidden");
                    protocol.OnSceneEnd(handle, true);
                    CHECK(runtime.hairFade == 1.0F);
                }
            }
        }
    }

    TEST(TestWorldResetDiscardsOldSceneWithoutEngineMutation)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed };
        protocol.Submit(Request{ .target = TargetState::Unsealed, .kind = RequestKind::Manual });
        protocol.Tick(Ctx());
        const auto handle = protocol.GetStatus().sceneHandle;
        protocol.OnCue(handle, "suitprotocol.transition.commit");
        runtime.events.clear();
        protocol.ResetForLoad();
        protocol.OnCue(handle, "suitprotocol.helmet.hide_head");
        protocol.OnSceneEnd(handle, true);
        CHECK(runtime.events.empty());
        CHECK(!protocol.GetStatus().active && !protocol.GetStatus().pending);
        runtime.visualSealed = true; // New world's equipment presentation.
        protocol.Reconcile();
        CHECK(protocol.GetStatus().stable == TargetState::Sealed);
        CHECK(!runtime.stowedHelmetVisible);
    }

    TEST(TestStaleCueIsIgnored)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        protocol.OnCue(999, "suitprotocol.helmet.show_head");
        CHECK(!runtime.visualSealed);
    }

    TEST(TestPersistentStowFollowsReconciledState)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        CHECK(runtime.stowedHelmetVisible);
        protocol.Reconcile(TargetState::Sealed);
        CHECK(!runtime.stowedHelmetVisible);
    }

    TEST(TestLoadingSuspendsStowUntilReconciliation)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        CHECK(runtime.stowedHelmetVisible);
        CHECK(protocol.ToggleHelmetHold());
        protocol.OnCue(100, "suitprotocol.hold.enter");
        CHECK(protocol.GetStatus().holdingHelmet);
        auto loading = Ctx(1.0);
        loading.loading = true;
        protocol.Tick(loading);
        CHECK(!runtime.stowedHelmetVisible);
        CHECK(protocol.GetStatus().phase == Phase::Reconciling);
        CHECK(!protocol.GetStatus().holdingHelmet);
        protocol.Reconcile(TargetState::Unsealed);
        CHECK(runtime.stowedHelmetVisible);
    }

    TEST(TestLoadingDiscardsPendingGameplayRequest)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
        CHECK(protocol.GetStatus().pending.has_value());

        auto loading = Ctx(1.0);
        loading.loading = true;
        protocol.Tick(loading);
        CHECK(!protocol.GetStatus().pending.has_value());
        CHECK(protocol.GetStatus().phase == Phase::Reconciling);
        CHECK(protocol.GetStatus().desired == TargetState::Unsealed);
    }

    TEST(TestStowCueControlsOnlyPersistentStow)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        CHECK(runtime.stowedHelmetVisible);
        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
        protocol.Tick(Ctx(1.0));
        const auto handle = protocol.GetStatus().sceneHandle;
        protocol.OnCue(handle, "suitprotocol.stow.suspend");
        CHECK(!runtime.stowedHelmetVisible);
        protocol.OnCue(handle, "suitprotocol.stow.handoff");
        CHECK(runtime.stowedHelmetVisible);
        CHECK(runtime.events.back() == "stow:handoff");
        protocol.OnCue(handle, "suitprotocol.stow.suspend");
        protocol.OnCue(handle, "suitprotocol.stow.resume");
        CHECK(runtime.stowedHelmetVisible);
    }

    TEST(TestHelmetProfilesLoadAndInheritStowAttachment)
    {
        std::istringstream input{ R"json(
        {
          "schema": 1,
          "profiles": [
            {
              "form": "Starfield.esm|001234",
              "profile": "standard",
              "stowAttachment": {
                "node": "C_BackPack",
                "position": [0.1, 0.2, 0.3],
                "rotation": [10.0, 20.0, 30.0],
                "scale": 1.25
              }
            },
            { "form": "Starfield.esm|005678", "stowAttachment": { "node": "C_BackPack" } }
          ]
        })json" };
        HelmetProfileSet profiles;
        std::string error;
        CHECK(profiles.Load(input, error));
        CHECK(error.empty());
        CHECK(profiles.Profiles().size() == 2);
        const auto& profile = profiles.Profiles().front();
        CHECK(profile.kind == HelmetProfileKind::Standard);
        CHECK(profile.SupportsProxy());
        CHECK(profile.stow.node == "C_BackPack");
        CHECK(profile.stow.rotation[1] == 20.0F);
        CHECK(profile.stow.scale == 1.25F);

        const auto& inherited = profiles.Profiles()[1].stow;
        const auto& defaults = HelmetProfileSet::Default().stow;
        CHECK(inherited.node == "C_BackPack");
        CHECK(inherited.position == defaults.position);
        CHECK(inherited.rotation == defaults.rotation);
        CHECK(inherited.scale == defaults.scale);
    }

    TEST(TestExampleProfileInheritsBuiltInPlacement)
    {
        const auto root = FindProjectRoot();
        CHECK(!root.empty());
        const auto& expected = HelmetProfileSet::Default();
        HelmetProfileSet example;
        std::string error;
        CHECK(example.Load(root / "dist/SFSE/Plugins/SuitProtocol/profiles.example.json", error));
        CHECK(example.Profiles().size() == 1);
        CHECK(example.Profiles().front().stow.position == expected.stow.position);
    }

    TEST(TestSceneLaneOrdering)
    {
        const auto root = FindProjectRoot();
        CHECK(!root.empty());

        const auto& document = SceneDocument();
        CHECK(!document.contains("clearHeldItems"));

        // OSF executes actions before cues at a shared frame, so the native
        // replacement cue must precede prop destruction by at least one frame.
        std::size_t destroyCount = 0;
        std::size_t sealSoundCount = 0;
        std::size_t linSoundCount = 0;
        std::size_t hellerSoundCount = 0;
        std::size_t unsealSoundCount = 0;
        for (const auto& scene : SceneRoutes()) {
            const auto sceneId = scene.at("id").get<std::string>();
            const bool firstPerson = sceneId == HelmetScenes::Equip1P || sceneId == HelmetScenes::Remove1P;
            for (const auto& stage : scene.at("stages")) {
                CHECK(stage.at("clips").size() == 1);
                const auto& clip = stage.at("clips").at(0);
                CHECK(clip.is_object());

                const auto actions = stage.value("action", nlohmann::json::array());
                const auto cues = stage.value("cue", nlohmann::json::array());
                const auto sounds = stage.value("sound", nlohmann::json::array());
                const int frameCount = ClipFrameCount(stage);
                std::int32_t previousActionAt = -1;
                for (const auto& action : actions) {
                    const auto actionAtOpt = EntryFrame(action);
                    CHECK(actionAtOpt.has_value());
                    const auto actionAt = *actionAtOpt;
                    CHECK(actionAt >= 0 && actionAt < frameCount);
                    CHECK(actionAt >= previousActionAt);
                    previousActionAt = actionAt;
                    if (action.at("type") != "osf.prop.destroy") {
                        continue;
                    }

                    ++destroyCount;
                    std::int32_t replacementAt = -1;
                    for (const auto& cue : cues) {
                        const auto cueAt = EntryFrame(cue);
                        if (!cueAt) {
                            continue;
                        }
                        if (*cueAt <= actionAt) {
                            replacementAt = std::max(replacementAt, *cueAt);
                        }
                    }
                    CHECK(replacementAt >= 0);
                    CHECK(firstPerson ? actionAt >= replacementAt : actionAt > replacementAt);
                }

                std::int32_t previousCueAt = -1;
                for (const auto& cue : cues) {
                    const auto cueAtOpt = EntryFrame(cue);
                    if (!cueAtOpt) {
                        continue;
                    }
                    const auto cueAt = *cueAtOpt;
                    CHECK(cueAt >= 0 && cueAt < frameCount);
                    CHECK(cueAt >= previousCueAt);
                    previousCueAt = cueAt;
                }

                // Hip stow/unstow foley is player-only and cue-driven at F0 so companions do not echo belt clips.
                const auto clipFile = clip.at("file").get<std::string>();
                const char* expectedHandlingCue = nullptr;
                const char* expectedHandlingWav = nullptr;
                bool continuousEquip = false;
                if (clipFile == "OSF/SuitProtocol/Animations/helmet_stow_to_held.af") {
                    expectedHandlingCue = "suitprotocol.audio.unstow";
                    expectedHandlingWav = "Sound/OSF/SuitProtocol/helmet_unstow_foley.wav";
                } else if (clipFile == "OSF/SuitProtocol/Animations/helmet_held_to_stow.af") {
                    expectedHandlingCue = "suitprotocol.audio.stow";
                    expectedHandlingWav = "Sound/OSF/SuitProtocol/helmet_stow_foley.wav";
                } else if (clipFile == "OSF/SuitProtocol/Animations/helmet_stow_to_held_tucked.af") {
                    expectedHandlingCue = "suitprotocol.audio.unstow_tucked";
                    expectedHandlingWav = "Sound/OSF/SuitProtocol/helmet_unstow_foley_tucked.wav";
                } else if (clipFile == "OSF/SuitProtocol/Animations/helmet_held_to_stow_tucked.af") {
                    expectedHandlingCue = "suitprotocol.audio.stow_tucked";
                    expectedHandlingWav = "Sound/OSF/SuitProtocol/helmet_stow_foley_tucked.wav";
                } else if (clipFile == "OSF/SuitProtocol/Animations/helmet_stowed_to_head.af" ||
                           clipFile == "OSF/SuitProtocol/Animations/helmet_stowed_to_head_heller.af") {
                    expectedHandlingCue = "suitprotocol.audio.unstow";
                    expectedHandlingWav = "Sound/OSF/SuitProtocol/helmet_unstow_foley.wav";
                    continuousEquip = true;
                } else if (clipFile == "OSF/SuitProtocol/Animations/helmet_stowed_to_head_tucked.af" ||
                           clipFile == "OSF/SuitProtocol/Animations/helmet_stowed_to_head_heller_tucked.af") {
                    expectedHandlingCue = "suitprotocol.audio.unstow_tucked";
                    expectedHandlingWav = "Sound/OSF/SuitProtocol/helmet_unstow_foley_tucked.wav";
                    continuousEquip = true;
                }
                if (expectedHandlingCue) {
                    if (!continuousEquip) CHECK(sounds.empty());
                    CHECK(HasCue(stage, expectedHandlingCue, 0));
                    CHECK(std::filesystem::is_regular_file(root / "dist" / expectedHandlingWav));
                }

                for (const auto& sound : sounds) {
                    CHECK(sound.at("atFrame").is_number_integer());
                    CHECK(sound.at("atFrame").get<int>() >= 0 && sound.at("atFrame").get<int>() < frameCount);
                    CHECK(sound.at("role") == "player");
                    const auto spec = sound.at("spec").get<std::string>();
                    const bool lin = spec == "event:QSTMQ10108LinPutOnHelmetOneshot";
                    const bool heller = spec == "event:QSTMQ10106HellerPutOnHelmetOneshot";
                    const bool seal = lin || heller;
                    const bool unseal = spec == "Sound/OSF/SuitProtocol/helmet_unequip_foley.wav";
                    CHECK(seal || unseal);
                    sealSoundCount += seal ? 1 : 0;
                    linSoundCount += lin ? 1 : 0;
                    hellerSoundCount += heller ? 1 : 0;
                    unsealSoundCount += unseal ? 1 : 0;
                    CHECK(sound.at("emitter") == "role");
                    if (!seal) CHECK(std::filesystem::is_regular_file(root / "dist" / spec));
                    if (seal) {
                        const bool validLinClip =
                            clipFile == "OSF/SuitProtocol/Animations/helmet_held_to_head.af" ||
                            clipFile == "OSF/SuitProtocol/Animations/helmet_stowed_to_head.af" ||
                            clipFile == "OSF/SuitProtocol/Animations/helmet_stowed_to_head_tucked.af";
                        const bool validHellerClip =
                            clipFile == "OSF/SuitProtocol/Animations/helmet_held_to_head_heller.af" ||
                            clipFile == "OSF/SuitProtocol/Animations/helmet_stowed_to_head_heller.af" ||
                            clipFile == "OSF/SuitProtocol/Animations/helmet_stowed_to_head_heller_tucked.af";
                        CHECK(lin ? validLinClip : validHellerClip);
                        // Seated handoff minus the recording's measured contact peak.
                        std::int32_t seatFrame = -1;
                        for (const auto& cue : cues) {
                            if (cue.at("id") == "suitprotocol.helmet.show_head") {
                                seatFrame = cue.at("atFrame").get<std::int32_t>();
                                break;
                            }
                        }
                        CHECK(seatFrame > 0);
                        CHECK(sound.at("atFrame") == seatFrame - (lin ? 56 : 35));
                    } else {
                        CHECK(clipFile == "OSF/SuitProtocol/Animations/helmet_head_to_held.af");
                        CHECK(sound.at("atFrame") == 0);
                    }

                    const auto expectedCue = seal ?
                        "suitprotocol.audio.seal" : "suitprotocol.audio.unseal";
                    bool cueAligned = false;
                    for (const auto& cue : cues) {
                        if (cue.at("id") == expectedCue &&
                            cue.at("atFrame") == sound.at("atFrame")) {
                            cueAligned = true;
                            break;
                        }
                    }
                    CHECK(cueAligned);
                }
            }
        }
        CHECK(destroyCount == 18);
        CHECK(sealSoundCount == 6);
        CHECK(linSoundCount == 3);
        CHECK(hellerSoundCount == 3);
        CHECK(unsealSoundCount == 6);

        // On the composed automatic unseal, the action lane must create the OSF
        // prop at the exact mark where the cue lane hides the equipped helmet.
        const nlohmann::json* unsealStage = nullptr;
        for (const auto& scene : SceneRoutes()) {
            if (scene.at("id") == "suitprotocol.route.helmet.head_to_stowed") {
                unsealStage = &scene.at("stages").at(0);
                break;
            }
        }
        CHECK(unsealStage != nullptr);

        std::int32_t attachAt = -1;
        for (const auto& action : unsealStage->at("action")) {
            if (action.at("type") == "osf.prop.attach" &&
                action.at("prop") == "helmet") {
                attachAt = action.at("atFrame").get<std::int32_t>();
                break;
            }
        }
        std::int32_t hideAt = -1;
        for (const auto& cue : unsealStage->at("cue")) {
            if (cue.at("id") == "suitprotocol.helmet.hide_head") {
                hideAt = cue.at("atFrame").get<std::int32_t>();
                break;
            }
        }
        CHECK(attachAt >= 0);
        CHECK(hideAt == attachAt);
    }

    // The `default` block is the whole point of the live-reload tuning loop: on a
    // stock install no helmet has an entry, so the fallback is what every stow
    // actually uses and it has to be reachable from the file.
    TEST(TestHelmetProfilesDefaultBlockRehomesFallback)
    {
        std::istringstream input{ R"json(
        {
          "schema": 1,
          "default": {
            "handoffHoldMs": 133,
            "handoffSettleMs": 167,
            "stowAttachment": {
              "node": "C_BackPack",
              "position": [0.5, 0.25, -0.125],
              "rotation": [180.0, -90.0, 0.0],
              "scale": 0.75
            }
          },
          "profiles": [
            { "form": "InheritsTheDefault" },
            { "form": "OverridesOneField", "stowAttachment": { "rotation": [0.0, 0.0, 90.0] } }
          ]
        })json" };
        HelmetProfileSet profiles;
        std::string error;
        CHECK(profiles.Load(input, error));
        CHECK(error.empty());

        const auto& fallback = profiles.Fallback();
        CHECK(fallback.stow.node == "C_BackPack");
        CHECK(fallback.stow.position[0] == 0.5F);
        CHECK(fallback.stow.rotation[0] == 180.0F);
        CHECK(fallback.stow.scale == 0.75F);
        CHECK(fallback.SupportsProxy());
        CHECK(fallback.handoffHoldMs == 133);
        CHECK(fallback.handoffSettleMs == 167);

        CHECK(profiles.Profiles().size() == 2);
        const auto& inherited = profiles.Profiles()[0];
        CHECK(inherited.stow.node == "C_BackPack");
        CHECK(inherited.stow.position == fallback.stow.position);
        CHECK(inherited.stow.scale == 0.75F);
        CHECK(inherited.handoffHoldMs == 133);
        CHECK(inherited.handoffSettleMs == 167);

        const auto& overridden = profiles.Profiles()[1];
        CHECK(overridden.stow.node == "C_BackPack");
        CHECK(overridden.stow.position == fallback.stow.position);
        CHECK(overridden.stow.rotation[2] == 90.0F);
    }

    // A live reload runs against a file someone is actively editing, so half a
    // save must not become half a profile set: a rejected load has to leave both
    // the entries and the fallback exactly as they were.
    TEST(TestRejectedHelmetProfileLoadKeepsPreviousValues)
    {
        std::istringstream good{ R"json(
        {
          "schema": 1,
          "default": { "stowAttachment": { "node": "C_BackPack", "scale": 0.5 } },
          "profiles": [ { "form": "HelmetA" } ]
        })json" };
        HelmetProfileSet profiles;
        std::string error;
        CHECK(profiles.Load(good, error));

        std::istringstream truncated{ R"json({ "schema": 1, "default": { "stow)json" };
        CHECK(!profiles.Load(truncated, error));
        CHECK(!error.empty());
        CHECK(profiles.Fallback().stow.node == "C_BackPack");
        CHECK(profiles.Fallback().stow.scale == 0.5F);
        CHECK(profiles.Profiles().size() == 1);

        std::istringstream badDefault{ R"json(
        {
          "schema": 1,
          "default": { "stowAttachment": { "scale": 40.0 } },
          "profiles": []
        })json" };
        CHECK(!profiles.Load(badDefault, error));
        CHECK(error.find("default") != std::string::npos);
        CHECK(profiles.Fallback().stow.node == "C_BackPack");
        CHECK(profiles.Profiles().size() == 1);
    }

    // The built-in placement is the only default. No profiles.json ships, so a
    // user's override file is never overwritten and never duplicates it.
    TEST(TestNoProfilesFileShips)
    {
        const auto root = FindProjectRoot();
        CHECK(!root.empty());
        CHECK(!std::filesystem::exists(root / "dist" / "SFSE" / "Plugins" / "SuitProtocol" / "profiles.json"));
        CHECK(std::filesystem::exists(root / "dist" / "SFSE" / "Plugins" / "SuitProtocol" / "profiles.example.json"));
    }

    TEST(TestHelmetProfilesRejectDuplicates)
    {
        std::istringstream input{ R"json(
        {
          "schema": 1,
          "profiles": [
            { "form": "HelmetA", "profile": "standard" },
            { "form": "HelmetA", "profile": "unsupported" }
          ]
        })json" };
        HelmetProfileSet profiles;
        std::string error;
        CHECK(!profiles.Load(input, error));
        CHECK(error.find("duplicate") != std::string::npos);
    }

    // Player preferences belong to OSF Settings; no load-time settings file ships.
    TEST(TestNoLoadTimeSettingsFileShips)
    {
        const auto root = FindProjectRoot();
        CHECK(!root.empty());
        CHECK(!std::filesystem::exists(root / "dist" / "SFSE" / "Plugins" / "SuitProtocol" / "settings.json"));
    }

    const nlohmann::json& ReadSettingsSchema()
    {
        static const auto schema = nlohmann::json::parse(ProjectText("dist/SFSE/Plugins/OSF/Settings/schemas/osf.suit-protocol.json"));
        return schema;
    }

    std::vector<std::reference_wrapper<const nlohmann::json>> SchemaControls()
    {
        std::vector<std::reference_wrapper<const nlohmann::json>> controls;
        for (const auto& group : ReadSettingsSchema()["groups"]) {
            for (const auto& item : group) {
                const auto type = item.value("type", "");
                if (type != "note" && type != "image" && type != "action") controls.emplace_back(item);
            }
        }
        return controls;
    }

    // Every public default matches the runtime. Built-in behavior is pinned
    // separately, rather than requiring a control for every runtime field.
    TEST(TestSettingsSchemaDefaultsMatchRuntimeDefaults)
    {
        const auto& schema = ReadSettingsSchema();
        CHECK(schema["schemaVersion"] == 1);

        // Change every public setting: applying all schema defaults must bring
        // them back without altering any built-in behavior.
        LiveSettings applied;
        applied.mode = BehaviorMode::Manual;
        applied.companionEnabled = false;
        applied.showUnownedHelmets = true;
        applied.stowDisplay = StowDisplayMode::Hidden;
        CHECK(!(applied == LiveSettings{}));

        std::vector<std::string> schemaKeys;
        std::size_t keyControls{};
        for (const auto wrapped : SchemaControls()) {
            const auto& item = wrapped.get();
            const std::string type = item.value("type", "");
            const std::string key = item.at("key").get<std::string>();
            CHECK(!Contains(schemaKeys, key));
            schemaKeys.push_back(key);

            if (type == "key") {
                ++keyControls;
                CHECK(key == "hotkeys.toggle" ||
                    key == "hotkeys.holdHelmet");
                CHECK(item.at("default") == "");
                CHECK(item.at("allowUnbound") == true);
            }

            const auto result =
                ApplySetting(key, item.at("default"), applied);
            CHECK(result == SettingApply::Applied ||
                result == SettingApply::Ignored);

        }

        CHECK(applied == LiveSettings{});

        // allowUnbound is the only thing that makes an empty key default legal.
        // Both action hotkeys intentionally start unbound.
        CHECK(keyControls == 0);
        CHECK(schema.at("hotkeys").size() == 2);
        CHECK(!schema.at("hotkeys").at("toggle").contains("default"));
        CHECK(schema.at("hotkeys").at("toggle").value("allowInDialogue", false) == true);
        CHECK(!schema.at("hotkeys").at("holdHelmet").contains("default"));
        CHECK(!schema.at("hotkeys").at("holdHelmet").contains("allowInDialogue"));

        const std::vector<std::string> expectedKeys{
            "mode",
            "companion.enabled",
            "proxy.mode",
            "picker.showUnowned"
        };
        CHECK(schemaKeys.size() == expectedKeys.size());
        for (const auto& key : expectedKeys) {
            CHECK(Contains(schemaKeys, key));
        }
        const auto ordered = nlohmann::ordered_json::parse(ProjectText("dist/SFSE/Plugins/OSF/Settings/schemas/osf.suit-protocol.json"));
        CHECK(ordered["groups"].size() == 3);
        const auto& advanced = ordered["groups"]["Advanced"];
        CHECK(advanced.size() == 3 && advanced[0]["key"] == "picker.showUnowned");
        CHECK(ordered["menus"]["helmetFit"]["menu"] == SuitProtocol::kHelmetFitMenuName);
        CHECK(advanced[1]["type"] == "action" && advanced[1]["id"] == SuitProtocol::kRebuildThumbnailAction);
        CHECK(advanced[1]["label"] == "Rebuild Thumbnail Cache" && advanced[1]["button"] == "Rebuild");
        CHECK(advanced[2]["type"] == "action" && advanced[2]["id"] == "recoverCompanionVisibility");
        CHECK(!advanced[2].at("confirmation").get<std::string>().empty());
        CHECK(ordered["groups"].begin().key() == "General");
        CHECK(ordered["groups"]["General"].size() == 3);
        CHECK(ordered["groups"]["General"][0]["key"] == "mode");
        for (const auto& hotkey : ordered["hotkeys"]) CHECK(hotkey["group"] == "General");
        const auto& hip = ordered["groups"]["Hip position"];
        CHECK(hip.size() == 1);
        CHECK(hip[0]["type"] == "action" && hip[0]["id"] == SuitProtocol::kOpenHelmetFitAction);
        CHECK(hip[0]["label"] == ordered["menus"]["helmetFit"]["title"]);
        CHECK(hip[0]["button"] == "Open");
        CHECK(!hip[0].contains("confirmation"));

        // The stowed helmet's procedural spring was removed, and with it the
        // only presets the schema had. An empty preset list would still render
        // a dead control, so the key itself must be gone.
        CHECK(!schema.contains("presets"));
    }

    // Pin the deliberate Automatic defaults independently so changing both
    // sources together cannot silently weaken fresh-install behavior.
    TEST(TestSettingsDefaultsArePinned)
    {
        std::map<std::string, nlohmann::json> defaults;
        for (const auto wrapped : SchemaControls()) {
            const auto& item = wrapped.get();
            defaults.emplace(
                item.at("key").get<std::string>(), item.at("default"));

        }

        const auto expect = [&defaults](const char* key,
            const nlohmann::json& value) {
            const auto it = defaults.find(key);
            CHECK(it != defaults.end());
            CHECK(it->second == value);
        };

        expect("mode", "automatic");
        constexpr AutoPolicyConfig builtIn{};
        CHECK(builtIn.sealBusyTimeoutSeconds == 5.0);
        CHECK(kPostCombatCalmSeconds == 4.0);
        CHECK(builtIn.unsealSettleSeconds == 0.6);
        CHECK(builtIn.sealSettleSeconds == 0.15);
        expect("companion.enabled", true);
        expect("proxy.mode", "clipped");
        expect("picker.showUnowned", false);
        // Both modes and all three stowed-helmet modes stay selectable with expected labels.
        bool sawMode = false;
        bool sawCompanion = false;
        bool sawProxyMode = false;
        for (const auto wrapped : SchemaControls()) {
            const auto& item = wrapped.get();
            const auto key = item.value("key", "");
            if (key == "mode") {
                sawMode = true;
                CHECK(item.at("label") == "Helmet mode");
                const auto& options = item.at("options");
                CHECK(options.size() == 2);
                CHECK(options.at("automatic") == "Automatic");
                CHECK(options.at("manual") == "Manual");
                CHECK(ParseBehaviorMode("automatic") == BehaviorMode::Automatic);
                CHECK(ParseBehaviorMode("manual") == BehaviorMode::Manual);
            } else if (key == "companion.enabled") {
                sawCompanion = true;
                CHECK(item.at("label") == "Companion helmets");
            } else if (key == "proxy.mode") {
                sawProxyMode = true;
                CHECK(item.at("label") == "Stowed helmet");
                const auto& options = item.at("options");
                CHECK(options.size() == 3);
                CHECK(options.at("clipped") == "Belt clip");
                CHECK(options.at("tucked") == "Tucked");
                CHECK(options.at("hidden") == "Hidden");
                CHECK(ParseStowDisplayMode("clipped") == StowDisplayMode::Clipped);
                CHECK(ParseStowDisplayMode("tucked") == StowDisplayMode::Tucked);
                CHECK(ParseStowDisplayMode("hidden") == StowDisplayMode::Hidden);
            }
        }
        CHECK(sawMode && sawCompanion && sawProxyMode);
    }

    TEST(TestUISettingValueParsing)
    {
        LiveSettings settings;
        CHECK(settings.ShowStowedHelmet());
        CHECK(settings.UseBeltClip());
        CHECK(ApplySetting("mode", "manual", settings) == SettingApply::Applied);
        CHECK(settings.mode == BehaviorMode::Manual);
        CHECK(ApplySetting("mode", "follow_game", settings) == SettingApply::BadValue);
        CHECK(ApplySetting("mode", false, settings) == SettingApply::BadValue);
        CHECK(settings.mode == BehaviorMode::Manual);
        CHECK(ApplySetting("mode", "automatic", settings) == SettingApply::Applied);
        CHECK(settings.mode == BehaviorMode::Automatic);

        CHECK(ApplySetting("proxy.mode", "tucked", settings) == SettingApply::Applied);
        CHECK(settings.stowDisplay == StowDisplayMode::Tucked);
        CHECK(settings.ShowStowedHelmet());
        CHECK(!settings.UseBeltClip());
        CHECK(ApplySetting("proxy.mode", "hidden", settings) == SettingApply::Applied);
        CHECK(settings.stowDisplay == StowDisplayMode::Hidden);
        CHECK(!settings.ShowStowedHelmet());
        CHECK(!settings.UseBeltClip());
        CHECK(ApplySetting("proxy.mode", "yes", settings) == SettingApply::BadValue);
        CHECK(ApplySetting("proxy.mode", false, settings) == SettingApply::BadValue);
        CHECK(settings.stowDisplay == StowDisplayMode::Hidden);
        CHECK(ApplySetting("proxy.mode", "clipped", settings) == SettingApply::Applied);
        CHECK(settings.stowDisplay == StowDisplayMode::Clipped);
        CHECK(settings.ShowStowedHelmet());
        CHECK(settings.UseBeltClip());
        CHECK(ApplySetting("companion.enabled", false, settings) == SettingApply::Applied);
        CHECK(!settings.companionEnabled);
        CHECK(ApplySetting("companion.enabled", 1, settings) == SettingApply::BadValue);
        CHECK(!settings.companionEnabled);
        CHECK(ApplySetting("companion.enabled", true, settings) == SettingApply::Applied);
        CHECK(settings == LiveSettings{});

        // Hotkeys are handled by their own callbacks, including unbound values.
        for (const auto key : { "hotkeys.toggle", "hotkeys.holdHelmet" }) {
            CHECK(ApplySetting(key, "F10", settings) == SettingApply::Ignored);
            CHECK(ApplySetting(key, "", settings) == SettingApply::Ignored);
        }
        CHECK(ApplySetting("picker.showUnowned", true, settings) == SettingApply::Applied);
        CHECK(ApplySetting("picker.showUnowned", 0, settings) == SettingApply::BadValue);
        CHECK(settings.showUnownedHelmets);
        CHECK(ApplySetting("picker.showUnowned", false, settings) == SettingApply::Applied);
        // Unknown controls are rejected without effect; the
        // format is unreleased, so retired names get no special handling.
        CHECK(ApplySetting("behavior.departureAnticipation", false, settings) == SettingApply::UnknownKey);
        for (auto key : { "proxy.rightCm", "proxy.forwardCm", "proxy.upCm" })
            CHECK(ApplySetting(key, 1, settings) == SettingApply::UnknownKey);
        CHECK(ApplySetting("nonsense.key", 8.0, settings) == SettingApply::UnknownKey);
        CHECK(settings == LiveSettings{});
    }

    TEST(TestFadeWaitsForRendererRegistration)
    {
        FadeGeometryBinding binding;
        constexpr std::uint32_t model = 23;
        std::uint64_t keys = 0xabc000000045ULL;
        bool writable = false, sceneReady = false;
        int writes = 0, registrations = 0;
        const auto apply = [&](std::uint32_t geometry) {
            return binding.Apply(geometry, keys, model, [&](std::uint64_t updated) {
                ++writes;
                if (writable) keys = updated;
                return writable;
            }, [&] {
                ++registrations;
                return sceneReady;
            });
        };
        CHECK(!apply(19));
        CHECK(writes == 1 && registrations == 0);
        writable = true;
        CHECK(!apply(19));
        CHECK(keys == 0xabc000000017ULL);
        CHECK(!apply(19)); // Keys changed, but a shader still cannot use the private Model.
        CHECK(writes == 2 && registrations == 2);
        sceneReady = true;
        CHECK(apply(19));
        CHECK(apply(19));
        CHECK(writes == 2 && registrations == 3);
        CHECK(binding.originalKeys == 0xabc000000045ULL);

        CHECK(apply(20)); // A new renderer handle must establish its own registration.
        CHECK(writes == 2 && registrations == 4);
        keys = 0xdef000000008ULL; // The engine rebound the geometry during apparel refresh.
        CHECK(apply(20));
        CHECK(keys == 0xdef000000017ULL && binding.originalKeys == 0xdef000000008ULL);
        CHECK(writes == 3 && registrations == 5);
    }

    TEST(TestFirstPersonFadeLoadCleanup)
    {
        int retained{}, replacement{};
        CHECK(ChooseFadeCleanup(false, true, &retained, nullptr) == FadeCleanup::Wait);
        CHECK(ChooseFadeCleanup(false, true, &retained, &retained) == FadeCleanup::Wait);
        CHECK(ChooseFadeCleanup(false, false, &retained, nullptr) == FadeCleanup::Wait);
        CHECK(ChooseFadeCleanup(false, false, &retained, &retained) == FadeCleanup::Restore);
        CHECK(ChooseFadeCleanup(false, false, &retained, &replacement) == FadeCleanup::Discard);
        CHECK(ChooseFadeCleanup(true, true, &retained, &retained) == FadeCleanup::Discard);
        CHECK(ChooseFadeCleanup(false, true, nullptr, nullptr) == FadeCleanup::Discard);
    }

    TEST(TestSceneGraphReadsRejectInaccessibleMemory)
    {
        namespace Read = Util::GraphRead;
        SYSTEM_INFO system{};
        GetSystemInfo(&system);
        const auto page = static_cast<std::size_t>(system.dwPageSize);
        const auto release = [](unsigned char* p) { if (p) VirtualFree(p, 0, MEM_RELEASE); };
        const std::unique_ptr<unsigned char, decltype(release)> memory{
            static_cast<unsigned char*>(VirtualAlloc(nullptr, 2 * page,
                MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)), release };
        CHECK(memory != nullptr);
        const auto base = reinterpret_cast<std::uintptr_t>(memory.get());
        CHECK(VirtualFree(memory.get() + page, page, MEM_DECOMMIT));

        // Batched actor-value cache entry read: valid, null process/cache, and fault cases.
        struct FakeEntry { std::uint32_t value; std::uint32_t dirty; };
        struct FakeCache { std::uintptr_t entries; };
        struct FakeProcess { std::uintptr_t cache; };
        FakeEntry entries[2]{ { 0x3F800000U, 0U }, { 0x00000000U, 1U } };
        FakeCache cache{ reinterpret_cast<std::uintptr_t>(entries) };
        FakeProcess process{ reinterpret_cast<std::uintptr_t>(&cache) };
        std::uint32_t outBits = 0x11111111U, outDirty = 0x22222222U;
        CHECK(Read::ActorValueCacheEntry(0, 0, 0, 0, 0, 4, outBits, outDirty) == Read::CacheEntryResult::Empty);
        CHECK(Read::ActorValueCacheEntry(reinterpret_cast<std::uintptr_t>(&process), 0, 0, sizeof(FakeEntry), 0, 4, outBits, outDirty) ==
            Read::CacheEntryResult::Ok);
        CHECK(outBits == 0U && outDirty == 1U);
        process.cache = 0;
        CHECK(Read::ActorValueCacheEntry(reinterpret_cast<std::uintptr_t>(&process), 0, 0, 0, 0, 4, outBits, outDirty) ==
            Read::CacheEntryResult::Empty);
        process.cache = base + page; // decommitted page
        outBits = 0x33333333U;
        outDirty = 0x44444444U;
        CHECK(Read::ActorValueCacheEntry(reinterpret_cast<std::uintptr_t>(&process), 0, 0, 0, 0, 4, outBits, outDirty) ==
            Read::CacheEntryResult::Fault);
        CHECK(outBits == 0x33333333U && outDirty == 0x44444444U);
    }


    TEST(TestFitWorkerPublishesOnlyCompletedAsset)
    {
        Grip::DeferredHelmetFit worker;
        std::promise<void> release;
        const auto gate = release.get_future().share();
        const bool started = worker.Start("first", [gate]() -> std::optional<Grip::RuntimeFitResult> {
            gate.wait();
            return Grip::RuntimeFitResult{ .matchedWorn = "first.nif" };
        });
        const bool busy = worker.Busy();
        const bool premature = worker.Poll().has_value();
        const bool replaced = worker.Start("second", [] { return std::optional<Grip::RuntimeFitResult>{}; });
        release.set_value(); // release even when an assertion fails
        CHECK(started && busy && !premature && !replaced);
        auto wait = [&] {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (std::chrono::steady_clock::now() < deadline) {
                if (auto result = worker.Poll()) return result;
                std::this_thread::yield();
            }
            return std::optional<Grip::DeferredHelmetFit::Result>{};
        };
        auto first = wait();
        CHECK(first && first->key == "first" && first->fit && first->fit->matchedWorn == "first.nif");
        CHECK(!worker.Busy() && !worker.Poll());
        CHECK(worker.Start("second", []() -> std::optional<Grip::RuntimeFitResult> { throw std::runtime_error("bad model"); }));
        auto second = wait();
        CHECK(second && second->key == "second" && !second->fit && second->error);
        CHECK(!worker.Busy());
    }

    TEST(TestFramePercentileBoundariesAndReset)
    {
        FrameProfiler profiler;
        for (int i = 0; i < 100; ++i) {
            profiler.BeginFrameAt(0.);
            profiler.EndFrameAt(i < 95 ? 0.25 : i < 99 ? 0.26 : 22.);
        }
        CHECK(profiler.PercentileUpperMs(95) == 0.25);
        CHECK(profiler.PercentileUpperMs(99) == 0.5);
        CHECK(profiler.PercentileUpperMs(100) == 22.);
        profiler.Reset();
        CHECK(profiler.PercentileUpperMs(99) == 0.);
    }

    TEST(TestFrameProfilerAccumulatesZoneStats)
    {
        FrameProfiler profiler{ 1.0 };

        profiler.BeginFrameAt(0.0);
        profiler.Record(PerfZone::ProxyClone, 2.0);
        profiler.Record(PerfZone::ProxyClone, 3.0);
        profiler.Record(PerfZone::DrainCommands, 0.5);
        CHECK(profiler.EndFrameAt(6.0) == 6.0);

        const auto& clone = profiler.Zone(PerfZone::ProxyClone);
        CHECK(clone.calls == 2);
        CHECK(clone.totalMs == 5.0);
        CHECK(clone.maxMs == 3.0);
        CHECK(profiler.Frames() == 1);

        // Zone stats keep accumulating for work recorded outside a frame,
        // but must not corrupt the last-frame breakdown.
        profiler.Record(PerfZone::ProxyClone, 7.0);
        CHECK(profiler.Zone(PerfZone::ProxyClone).calls == 3);
        CHECK(profiler.Zone(PerfZone::ProxyClone).maxMs == 7.0);
        CHECK(profiler.Frames() == 1);
    }

    TEST(TestFrameProfilerSpikeAndWorstFrame)
    {
        FrameProfiler profiler{ 1.0 };

        profiler.BeginFrameAt(0.0);
        profiler.Record(PerfZone::ProtocolTick, 0.2);
        CHECK(profiler.EndFrameAt(0.25) == 0.25);
        CHECK(profiler.Spikes() == 0);

        profiler.BeginFrameAt(10.0);
        profiler.Record(PerfZone::DrainCommands, 4.5);
        profiler.Record(PerfZone::ProxyClone, 4.0);
        profiler.Record(PerfZone::ProxyCloneNative, 0.5);
        profiler.Record(PerfZone::ProxyAttachNative, 0.25);
        profiler.Record(PerfZone::ProxyDetachNative, 0.125);
        CHECK(profiler.EndFrameAt(15.0) == 5.0);
        CHECK(profiler.Spikes() == 1);
        CHECK(profiler.WorstFrameMs() == 5.0);

        // A later cheaper frame must not displace the worst-frame snapshot.
        profiler.BeginFrameAt(20.0);
        profiler.EndFrameAt(20.5);
        CHECK(profiler.Frames() == 3);
        CHECK(profiler.WorstFrameMs() == 5.0);

        // The breakdown names the zones so a log reader can attribute the
        // spike, and "other" carries the unattributed remainder of the
        // phase zones (5.0 total - 4.5 drain; the clone nests inside).
        const std::string last = profiler.FormatLastFrame();
        CHECK(last.find("total 0.500 ms") != std::string::npos);
        const auto summary = profiler.SummaryLines();
        CHECK(summary.size() >= 3);
        CHECK(summary[1].find("drainCommands 4.500") != std::string::npos);
        CHECK(summary[1].find("proxyClone 4.000") != std::string::npos);
        CHECK(summary[1].find("proxyCloneNative 0.500") != std::string::npos);
        CHECK(summary[1].find("proxyAttachNative 0.250") != std::string::npos);
        CHECK(summary[1].find("proxyDetachNative 0.125") != std::string::npos);
        CHECK(summary[1].find("other 0.500") != std::string::npos);

        bool sawCloneRow = false;
        for (const auto& line : summary) {
            if (line.starts_with("zone proxyClone:")) {
                sawCloneRow = true;
                CHECK(line.find("calls 1") != std::string::npos);
                CHECK(line.find("max 4.000 ms") != std::string::npos);
            }
        }
        CHECK(sawCloneRow);
    }

    TEST(TestPollTokenDeadlinesAndReset)
    {
        PollToken poll;
        const auto first = *poll.Poll(0, 2, 1);
        CHECK(!poll.Poll(1, 2, 1));
        CHECK(!poll.Accept(first + 1, 1));
        CHECK(!poll.Accept(first, 2)); // Deadline is exclusive.
        const auto second = *poll.Poll(2, 2, 1);
        CHECK(second != first);
        CHECK(!poll.Accept(first, 2));
        CHECK(poll.Accept(second, 2));
        CHECK(!poll.Accept(second, 2));
        CHECK(!poll.Poll(2.5, 2, 1)); // Completion preserves poll cadence.
        const auto candidate = poll.Next(); // Airlock activation shares sequence.
        poll.Reset();
        const auto afterLoad = *poll.Poll(0, 2, 1);
        CHECK(afterLoad != first && afterLoad != second && afterLoad != candidate);
        CHECK(!poll.Accept(second, 0));
        poll.Cancel();
        CHECK(!poll.Accept(afterLoad, 0));
        CHECK(!poll.Poll(0.5, 2, 1));
    }

    TEST(TestActivityTrackerCombatEdgesAndHoldWindow)
    {
        PlayerActivityTracker tracker;
        using Edge = PlayerActivityTracker::CombatEdge;

        CHECK(tracker.Update(true, false) == Edge::None);
        CHECK(tracker.Update(true, true) == Edge::Entered);
        CHECK(tracker.InCombat());
        CHECK(tracker.AutomaticUnsealHeld(0.0));
        // Staying in combat is not another edge.
        CHECK(tracker.Update(true, true) == Edge::None);

        // A combat the caller never armed must not hold automatic motion.
        CHECK(tracker.Update(true, false) == Edge::Exited);
        CHECK(!tracker.StartPostCombatHold(10.0, 4.0));
        CHECK(!tracker.AutomaticUnsealHeld(10.0));

        // An armed hold starts its window on exit.
        CHECK(tracker.Update(true, true) == Edge::Entered);
        tracker.ArmPostCombatHold();
        CHECK(tracker.Update(true, false) == Edge::Exited);
        CHECK(tracker.StartPostCombatHold(10.0, 4.0));
        CHECK(tracker.AutomaticUnsealHeld(13.9));
        CHECK(!tracker.AutomaticUnsealHeld(14.0));

        // Re-entering combat clears a leftover hold; negative hold clamps to 0.
        CHECK(tracker.Update(true, true) == Edge::Entered);
        tracker.ArmPostCombatHold();
        CHECK(tracker.HoldUntil() == -1.0);
        CHECK(tracker.Update(true, false) == Edge::Exited);
        CHECK(tracker.StartPostCombatHold(20.0, -1.0));
        CHECK(!tracker.AutomaticUnsealHeld(20.0));

        // Leaving Automatic mode drops both the armed hold and the window.
        CHECK(tracker.Update(true, true) == Edge::Entered);
        tracker.ArmPostCombatHold();
        CHECK(tracker.Update(true, false) == Edge::Exited);
        CHECK(tracker.StartPostCombatHold(30.0, 8.0));
        CHECK(tracker.AutomaticUnsealHeld(31.0));
        tracker.CancelPostCombatHold();
        CHECK(!tracker.AutomaticUnsealHeld(31.0));
    }

    TEST(TestProfilerZoneDeltaTracksOnlySelectedNestedZones)
    {
        FrameProfiler profiler;
        profiler.Record(PerfZone::ProxyAttachNative, 12.0);
        const FrameProfiler::ZoneDelta total{ profiler, PerfZone::ProxyAttach };
        const FrameProfiler::ZoneDelta native{ profiler, PerfZone::ProxyAttachNative, PerfZone::ProxyDetachNative };
        profiler.Record(PerfZone::ProxyAttach, 4.0);
        profiler.Record(PerfZone::ProxyAttachNative, 2.0);
        profiler.Record(PerfZone::ProxyDetachNative, 0.5);
        profiler.Record(PerfZone::SceneStart, 100.0);
        CHECK(total.Milliseconds() == 4.0);
        CHECK(native.Milliseconds() == 2.5);
    }

    TEST(TestFrameProfilerResetClears)
    {
        FrameProfiler profiler{ 1.0 };
        profiler.BeginFrameAt(0.0);
        profiler.Record(PerfZone::SceneStart, 3.0);
        profiler.CountHelmetPolicyRead();
        profiler.CountHelmetPolicyRead();
        profiler.CountFollowerRead();
        profiler.EndFrameAt(4.0);
        CHECK(profiler.Frames() == 1);
        CHECK(profiler.Spikes() == 1);
        CHECK(std::ranges::any_of(profiler.SummaryLines(), [](const auto& line) {
            return line == "helmet policy reads 2, follower roster reads 1";
        }));

        profiler.Reset();
        CHECK(profiler.Frames() == 0);
        CHECK(profiler.Spikes() == 0);
        CHECK(profiler.WorstFrameMs() == 0.0);
        CHECK(profiler.Zone(PerfZone::SceneStart).calls == 0);
        CHECK(profiler.SummaryLines().size() == 1);
        CHECK(profiler.SummaryLines()[0] == "no frames recorded");

        // An EndFrame with no matching BeginFrame is dropped rather than
        // recorded as a garbage frame.
        CHECK(profiler.EndFrameAt(100.0) == 0.0);
        CHECK(profiler.Frames() == 0);
        profiler.BeginFrameAt(100.0);
        profiler.EndFrameAt(100.5);
        CHECK(std::ranges::any_of(profiler.SummaryLines(), [](const auto& line) {
            return line == "helmet policy reads 0, follower roster reads 0";
        }));
    }

    TEST(TestHairProfilerNestedZoneAttribution)
    {
        FrameProfiler profiler;
        profiler.BeginFrameAt(0);
        profiler.Record(PerfZone::HairMaintenance, 2.0);
        profiler.Record(PerfZone::HairUpdate, 2.0);
        profiler.Record(PerfZone::HairSnapshot, 1.5);
        profiler.EndFrameAt(3.0);
        const auto line = profiler.FormatLastFrame();
        CHECK(line.find("hairMaintenance 2.000") != std::string::npos);
        CHECK(line.find("hairSnapshot 1.500") != std::string::npos);
        CHECK(line.find("other 1.000") != std::string::npos); // Nested details aren't double-counted.
    }

    TEST(TestManualCompanionWaitsForPlayerStartAndFollowsOnce)
    {
        for (const auto target : { TargetState::Sealed, TargetState::Unsealed }) {
            const auto initial = TargetFor(!IsSealed(target));
            Rig player{ initial }, follower{ initial };
            ManualCompanionFollow follow;
            const Request request{ .target = target, .kind = RequestKind::Manual };
            player.protocol.Submit(request);
            follow.Queue(request);
            const auto ready = [&](double now) {
                return follow.TakeReady(now, player.protocol.GetStatus(), follower.protocol.GetStatus());
            };
            CHECK(!ready(0.0));
            CHECK(!ready(5.0));
            player.protocol.Tick(Ctx());
            CHECK(player.protocol.GetStatus().active);
            CHECK(!ready(5.0));
            CHECK(!ready(5.34));
            const auto mirrored = ready(5.91);
            CHECK(mirrored && mirrored->target == target && mirrored->kind == RequestKind::Manual);
            CHECK(!ready(6.0));
            follower.protocol.Submit(*mirrored);
            follower.protocol.Tick(Ctx());
            CHECK(follower.protocol.GetStatus().active);

            const Request reverse{ .target = initial, .kind = RequestKind::Manual };
            player.protocol.Submit(reverse);
            follow.Queue(reverse);
            const auto countermand = ready(6.01);
            CHECK(countermand && countermand->target == initial);
            follower.protocol.Submit(*countermand);
            CHECK(!follower.protocol.GetStatus().active && follower.protocol.GetStatus().stable == initial);
        }
    }

    TEST(TestManualCompanionDropsReplacedAndRetiredCommands)
    {
        Rig player{ TargetState::Sealed }, follower{ TargetState::Sealed };
        ManualCompanionFollow follow;
        const Request remove{ .target = TargetState::Unsealed, .kind = RequestKind::Manual };
        const Request equip{ .target = TargetState::Sealed, .kind = RequestKind::Manual };
        const auto ready = [&](double now) {
            return follow.TakeReady(now, player.protocol.GetStatus(), follower.protocol.GetStatus());
        };
        player.protocol.Submit(remove);
        player.protocol.Tick(Ctx());
        follow.Queue(remove);
        CHECK(!ready(1.0));
        player.protocol.Submit(equip);
        follow.Queue(equip);
        CHECK(!ready(1.1));
        CHECK(!ready(2.0));

        player.protocol.Submit(remove);
        player.protocol.Tick(Ctx());
        follow.Queue(remove);
        CHECK(!ready(3.0));
        follow.Reset();
        CHECK(!ready(7.0));
    }

    TEST(TestFollowerRecoverySurvivesAnUnobservedLoadingPause)
    {
        FollowerDiscovery followers;
        FollowerRecovery recovery;
        CHECK(followers.Complete(*followers.Poll(0), FollowerMembers{ { 0x5986, FollowerState::Following } }, 0));
        CHECK(!recovery.Awaiting(0, true, false, followers.StateFor(0x5986, 0)));
        // No loading frames ran while a door transition blocked the drain.
        CHECK(followers.StateFor(0x5986, 20) != FollowerState::Following);
        CHECK(recovery.Awaiting(20, true, false, followers.StateFor(0x5986, 20)));
        CHECK(followers.Complete(*followers.Poll(21), std::nullopt, 21));
        CHECK(recovery.Awaiting(24.9, true, false, followers.StateFor(0x5986, 24.9)));
        CHECK(!recovery.Awaiting(25, true, false, followers.StateFor(0x5986, 25)));
        CHECK(!recovery.Awaiting(26, true, false, followers.StateFor(0x5986, 26))); // No indefinite renewal.
        CHECK(followers.Complete(*followers.Poll(26), FollowerMembers{ { 0x5986, FollowerState::Following } }, 26));
        CHECK(!recovery.Awaiting(26, true, false, followers.StateFor(0x5986, 26)));
        CHECK(followers.StateFor(0x5986, 26) == FollowerState::Following);
        CHECK(recovery.Awaiting(40, true, false, followers.StateFor(0x5986, 40)));
        CHECK(followers.Complete(*followers.Poll(40), FollowerMembers{ { 0x5986, FollowerState::Waiting } }, 40));
        CHECK(!recovery.Awaiting(40, true, false, followers.StateFor(0x5986, 40)));
        CHECK(followers.StateFor(0x5986, 40) != FollowerState::Following);
        CHECK(recovery.Awaiting(50, true, false, followers.StateFor(0x5986, 50)));
        CHECK(followers.Complete(*followers.Poll(50), FollowerMembers{}, 50));
        CHECK(!recovery.Awaiting(50, true, false, followers.StateFor(0x5986, 50)));
        CHECK(recovery.Awaiting(60, true, false, followers.StateFor(0x5986, 60)));
        CHECK(!recovery.Awaiting(60, false, false, followers.StateFor(0x5986, 60))); // Settings off is immediate.
        followers.Reset();
        CHECK(recovery.Awaiting(70, true, true, followers.StateFor(0x5986, 70)));
        CHECK(recovery.Awaiting(74, true, false, followers.StateFor(0x5986, 74)));
        CHECK(!recovery.Awaiting(75, true, false, followers.StateFor(0x5986, 75)));
    }

    TEST(TestFollowerDiscoveryWarnsOnceWhenScriptsStaySilent)
    {
        FollowerDiscovery followers;
        CHECK(followers.Poll(0).has_value());
        // A load cancels the outstanding query; that is not silence.
        followers.Reset();
        CHECK(followers.Poll(1).has_value());
        CHECK(!followers.Poll(2)); // Still inside the reply deadline.
        for (const double time : { 6.0, 11.0 }) {
            CHECK(followers.Poll(time).has_value());
            CHECK(!followers.TakeSilentWarning());
        }
        CHECK(followers.Poll(16).has_value());
        CHECK(followers.TakeSilentWarning());
        CHECK(!followers.TakeSilentWarning());
        CHECK(followers.Poll(21).has_value());
        CHECK(!followers.TakeSilentWarning()); // One warning per silent streak.
        // A reply ends the streak; a later one warns again.
        CHECK(followers.Complete(*followers.Poll(26), FollowerMembers{}, 26));
        for (const double time : { 27.0, 32.0, 37.0 }) CHECK(followers.Poll(time).has_value() && !followers.TakeSilentWarning());
        CHECK(followers.Poll(42).has_value());
        CHECK(followers.TakeSilentWarning());
    }

    // The native roster observes without tokens. Papyrus replies are then only
    // compared: accepting one never changes the state, and an unsent query
    // still counts toward the warning without marking the roster unavailable.
    TEST(TestFollowerDiscoveryNativeObservationWithPapyrusCrossCheck)
    {
        FollowerDiscovery followers;
        followers.Observe(FollowerMembers{ { 0x5986, FollowerState::Following } }, 0.0);
        CHECK(followers.StateFor(0x5986, 0.0) == FollowerState::Following);
        const auto token = followers.Poll(0.0);
        CHECK(token.has_value());
        CHECK(followers.Accept(*token, 0.5));
        CHECK(!followers.Accept(*token, 0.5)); // Consumed once.
        CHECK(followers.StateFor(0x5986, 0.5) == FollowerState::Following);

        followers.Observe(FollowerMembers{ { 0x5986, FollowerState::Waiting } }, 1.0);
        CHECK(followers.StateFor(0x5986, 1.0) == FollowerState::Waiting);
        for (const double time : { 1.0, 2.0 }) {
            followers.Unsent(*followers.Poll(time), time);
            CHECK(followers.StateFor(0x5986, time) == FollowerState::Waiting);
            CHECK(!followers.TakeSilentWarning());
        }
        followers.Unsent(*followers.Poll(3.0), 3.0);
        CHECK(followers.TakeSilentWarning());
        // Native samples expire like Papyrus replies when reading stops.
        CHECK(!followers.Members(4.1));
        // The player is never a follower, and a member state needs an actor.
        followers.Observe(FollowerMembers{ { 0x14, FollowerState::Following } }, 5.0);
        CHECK(!followers.Members(5.0));
        followers.Observe(FollowerMembers{ { 0, FollowerState::Following } }, 5.0);
        CHECK(!followers.Members(5.0));
    }

    TEST(TestFollowerSourceChangeRetiresDelayedRepliesAndImmediatelyResumesPolling)
    {
        FollowerDiscovery followers;
        const auto oldFallback = followers.Poll(0.0);
        CHECK(oldFallback);
        followers.RestartPolling();
        followers.Observe(FollowerMembers{ { 0x5986, FollowerState::Following } }, 0.25);
        CHECK(!followers.Complete(*oldFallback, FollowerMembers{}, 0.26));
        CHECK(followers.StateFor(0x5986, 0.26) == FollowerState::Following);

        // A private comparison can still be in flight when the reader fails.
        const auto comparison = followers.Poll(0.25);
        CHECK(comparison);
        followers.RestartPolling();
        const auto fallback = followers.Poll(0.5);
        CHECK(fallback && fallback != comparison && fallback != oldFallback);
        CHECK(!followers.Complete(*comparison, FollowerMembers{}, 0.51));
        CHECK(!followers.Complete(*oldFallback, FollowerMembers{}, 0.52));
        CHECK(followers.StateFor(0x5986, 0.52) == FollowerState::Following);
        CHECK(followers.Complete(*fallback, FollowerMembers{ { 0x59A9, FollowerState::Following } }, 0.53));
        CHECK(followers.StateFor(0x59A9, 0.53) == FollowerState::Following);
    }

    TEST(TestFollowerDiscoveryWarnsWhenQueriesCannotBeSent)
    {
        FollowerDiscovery followers;
        for (const double time : { 0.0, 1.0 }) {
            followers.Undeliverable(*followers.Poll(time), time);
            CHECK(!followers.Members(time));
            CHECK(!followers.TakeSilentWarning());
        }
        followers.Undeliverable(*followers.Poll(2.0), 2.0);
        CHECK(followers.TakeSilentWarning());
        followers.Undeliverable(*followers.Poll(3.0), 3.0);
        CHECK(!followers.TakeSilentWarning()); // One warning per streak.
        // Unsent and unanswered queries share one streak; a reply ends it.
        CHECK(followers.Complete(*followers.Poll(4.0), FollowerMembers{}, 4.0));
        followers.Undeliverable(*followers.Poll(5.0), 5.0);
        for (const double time : { 6.0, 11.0 }) CHECK(followers.Poll(time).has_value() && !followers.TakeSilentWarning());
        CHECK(followers.Poll(16.0).has_value());
        CHECK(followers.TakeSilentWarning());
    }

    TEST(TestFollowerReportsExpireAndCannotCrossLoads)
    {
        FollowerDiscovery followers;
        const auto old = *followers.Poll(0.0);
        CHECK(!followers.Poll(0.5));
        followers.Reset();
        const auto current = *followers.Poll(1.0);
        CHECK(current != old);
        CHECK(!followers.Complete(old, FollowerMembers{ { 0x5986, FollowerState::Following } }, 1.1));
        CHECK(followers.StateFor(0x5986, 1.1) != FollowerState::Following);
        CHECK(followers.Complete(current, FollowerMembers{ { 0x5986, FollowerState::Following } }, 1.2));
        CHECK(followers.StateFor(0x5986, 1.2) == FollowerState::Following);
        CHECK(!followers.Complete(current, FollowerMembers{ { 0x59A9, FollowerState::Following } }, 1.3));
        CHECK(followers.StateFor(0x5986, 4.3) != FollowerState::Following);
        const auto timedOut = *followers.Poll(5.0);
        CHECK(!followers.Complete(timedOut, FollowerMembers{ { 0x5986, FollowerState::Following } }, 10.0));
        const auto retried = *followers.Poll(10.0);
        CHECK(retried != timedOut);
        CHECK(followers.Complete(retried, FollowerMembers{ { 0x59A9, FollowerState::Following } }, 10.1));
        CHECK(followers.StateFor(0x59A9, 10.1) == FollowerState::Following);
    }

    TEST(TestMultiFollowerSnapshotsReplaceMembershipAtomically)
    {
        FollowerDiscovery followers;
        FollowerMembers party{ { 0x5986, FollowerState::Following }, { 0x59A9, FollowerState::Following } };
        const auto first = *followers.Poll(0);
        CHECK(followers.Complete(first, party, 0));
        CHECK(followers.StateFor(0x5986, 0) == FollowerState::Following);
        CHECK(followers.StateFor(0x59A9, 0) == FollowerState::Following);
        party.at(0x5986) = FollowerState::Waiting;
        CHECK(followers.Complete(*followers.Poll(1), party, 1));
        party.erase(0x5986);
        CHECK(!followers.Complete(first, party, 1));
        CHECK(followers.StateFor(0x5986, 1) == FollowerState::Waiting);
        followers.Observe(party, 2);
        CHECK(followers.StateFor(0x5986, 2) == FollowerState::None);
        CHECK(followers.StateFor(0x59A9, 2) == FollowerState::Following);
        CHECK(followers.StateFor(0x59A9, 6) == FollowerState::Unavailable);
    }

    TEST(TestFollowerWaitAndDismissWithdrawSelection)
    {
        FollowerDiscovery followers;
        const auto report = [&](double now, std::uint32_t actor, FollowerState state) {
            CHECK(followers.Complete(*followers.Poll(now), SingleFollower(actor, state), now));
        };
        report(0, 0x5986, FollowerState::Following);
        CHECK(followers.StateFor(0x5986, 0) == FollowerState::Following);
        report(1, 0x5986, FollowerState::Waiting);
        CHECK(followers.StateFor(0x5986, 1) != FollowerState::Following);
        CHECK(followers.StateFor(0x5986, 1) == FollowerState::Waiting);
        report(2, 0x5986, FollowerState::Following);
        CHECK(followers.StateFor(0x5986, 2) == FollowerState::Following);
        report(3, 0, FollowerState::None);
        CHECK(followers.StateFor(0x5986, 3) != FollowerState::Following);
        report(4, 0, FollowerState::Unavailable);
        CHECK(followers.StateFor(0x5986, 4) != FollowerState::Following);
        report(5, 0x14, FollowerState::Following);
        CHECK(followers.StateFor(0x5986, 5) != FollowerState::Following);
        report(6, 0, FollowerState::Following);
        CHECK(!followers.Members(6));
    }

    TEST(TestCompanionCleanupKeepsSuppressionThroughMissingRoster)
    {
        for (const auto reason : { CompanionReleaseReason::Explicit, CompanionReleaseReason::PresentationConflict }) {
            CompanionCleanup cleanup;
            FollowerDiscovery followers;
            FollowerRecovery recovery;
            constexpr std::uint32_t actor = 0x5986;
            CHECK(followers.Complete(*followers.Poll(10.0), FollowerMembers{ { actor, FollowerState::Following } }, 10.0));
            cleanup.Request(reason);
            CHECK(cleanup.Requested() && cleanup.SuppressRebind());
            // Cleanup is still waiting on unloaded 3D when the roster expires.
            CHECK(recovery.Awaiting(14.0, true, false, followers.StateFor(actor, 14.0)));
            CHECK(!recovery.Awaiting(19.0, true, false, followers.StateFor(actor, 19.0)));
            CHECK(!followers.Members(19.0));
            cleanup.Request(CompanionReleaseReason::RosterUnavailable);
            cleanup.Request(CompanionReleaseReason::RosterUnavailable);
            CHECK(cleanup.SuppressRebind());
            CHECK(followers.Complete(*followers.Poll(20.0), FollowerMembers{ { actor, FollowerState::Following } }, 20.1));
            CHECK(followers.StateFor(actor, 20.1) == FollowerState::Following);
            // The same follower returned; no selection change authorized a new
            // session after the existing presentation is finally restored.
            CHECK(cleanup.Requested() && cleanup.SuppressRebind());
        }
    }

    TEST(TestCompanionCleanupAllowsConfirmedSelectionRetry)
    {
        CompanionCleanup cleanup;
        CHECK(!cleanup.Requested() && !cleanup.SuppressRebind());
        cleanup.Request(CompanionReleaseReason::RosterUnavailable);
        CHECK(cleanup.Requested() && !cleanup.SuppressRebind()); // Timeout alone may retry.
        cleanup.Request(CompanionReleaseReason::Explicit);
        CHECK(cleanup.SuppressRebind());
        cleanup.Request(CompanionReleaseReason::SelectionChanged); // Wait/resume or settings off/on.
        CHECK(cleanup.Requested() && !cleanup.SuppressRebind()); // Still finish the old cleanup first.
        cleanup.Request(CompanionReleaseReason::RosterUnavailable);
        CHECK(!cleanup.SuppressRebind());
        cleanup.Request(CompanionReleaseReason::PresentationConflict);
        CHECK(cleanup.SuppressRebind());
    }

    TEST(TestCompanionCleanupFinishesBeforeRosterRecovery)
    {
        constexpr std::uint32_t actor = 0x5986;
        for (const auto reason : { CompanionReleaseReason::Explicit, CompanionReleaseReason::PresentationConflict }) {
            CompanionCleanup cleanup;
            FollowerDiscovery followers;
            FollowerRecovery recovery;
            CHECK(followers.Complete(*followers.Poll(10.0), FollowerMembers{ { actor, FollowerState::Following } }, 10.0));
            cleanup.Request(reason);

            // The actor remains held while 3D cleanup is pending. The
            // roster expires independently and does not authorize reacquisition.
            CHECK(recovery.Awaiting(14.0, true, false, followers.StateFor(actor, 14.0)));
            CHECK(!recovery.Awaiting(19.0, true, false, followers.StateFor(actor, 19.0)));
            cleanup.Request(CompanionReleaseReason::RosterUnavailable);
            CHECK(followers.StateFor(actor, 19.0) == FollowerState::Unavailable);
            const auto suppressed = cleanup.SuppressedActor(actor, true);
            CHECK(suppressed == actor);

            CHECK(followers.Complete(*followers.Poll(20.0), FollowerMembers{ { actor, FollowerState::Following } }, 20.1));
            CHECK(!recovery.Awaiting(20.1, true, false, followers.StateFor(actor, 20.1)));
            CHECK(followers.StateFor(suppressed, 20.1) == FollowerState::Following); // Same follower stays excluded.
            CHECK(cleanup.SuppressedActor(actor, false) == 0); // Manual cleanup adds no automatic suppression.
            cleanup.Request(CompanionReleaseReason::SelectionChanged);
            CHECK(cleanup.SuppressedActor(actor, true) == 0);
        }
    }

    TEST(TestManualHelmetRecord)
    {
        struct Record { std::uint32_t type{}, version{}, length{}, data{}; } record;
        OSFRecordWriterV1 writer{
            .size = sizeof(OSFRecordWriterV1), .context = &record,
            .OpenRecord = [](OSFRecordWriterV1* w, std::uint32_t type, std::uint32_t version) -> std::uint8_t {
                *static_cast<Record*>(w->context) = { type, version };
                return 1;
            },
            .WriteRecordData = [](OSFRecordWriterV1* w, const void* data, std::uint32_t length) -> std::uint8_t {
                auto& r = *static_cast<Record*>(w->context);
                if (length != sizeof(r.data)) return 0;
                r.length = length;
                std::memcpy(&r.data, data, length);
                return 1;
            }
        };
        OSFRecordReaderV1 reader{
            .size = sizeof(OSFRecordReaderV1), .context = &record,
            .ReadRecordData = [](OSFRecordReaderV1* r, void* data, std::uint32_t length) -> std::uint32_t {
                const auto& item = *static_cast<Record*>(r->context);
                if (length != item.length) return 0;
                std::memcpy(data, &item.data, length);
                return length;
            }
        };
        CHECK(ManualHelmetRecord::Write(&writer, ManualHelmet::Unset) && !record.type);
        for (const auto saved : { ManualHelmet::Sealed, ManualHelmet::Stowed }) {
            CHECK(ManualHelmetRecord::Write(&writer, saved));
            CHECK(record.type == OSF_PERSISTENCE_FOURCC('M', 'A', 'N', 'U'));
            auto restored = ManualHelmet::Unset;
            CHECK(ManualHelmetRecord::Read(&reader, record.version, record.length, restored));
            CHECK(restored == saved);
            CHECK(!ManualHelmetRecord::Read(&reader, record.version, record.length, restored));
        }
        auto restored = ManualHelmet::Unset;
        CHECK(!ManualHelmetRecord::Read(&reader, 2, record.length, restored));
        CHECK(!ManualHelmetRecord::Read(&reader, 1, record.length - 1, restored));
        record.data = 3;
        CHECK(!ManualHelmetRecord::Read(&reader, 1, record.length, restored));
        CHECK(restored == ManualHelmet::Unset);
    }

    TEST(TestManualReloadRestoresTheSaveEvenWhenVanillaDisagrees)
    {
        for (const auto target : { TargetState::Sealed, TargetState::Unsealed }) {
            Rig rig{ target };
            const auto saved = SavedManualHelmet(rig.protocol.GetStatus());
            // Change the live state after saving. Neither that state nor vanilla's
            // breathable-area mask should determine what comes back after death.
            rig.protocol.Snap(TargetFor(!IsSealed(target)));
            rig.protocol.ResetForLoad();
            rig.runtime.visualSealed = !IsSealed(target);
            const auto restore = PlayerLoadTarget(BehaviorMode::Manual, saved, true);
            rig.protocol.Reconcile(restore);
            rig.protocol.Reconcile(restore); // TESLoadGameEvent can repeat reconciliation.
            const auto status = rig.protocol.GetStatus();
            CHECK(status.stable == target && status.desired == target);
            CHECK(rig.runtime.visualSealed == IsSealed(target));
            CHECK(rig.runtime.stowedHelmetVisible == !IsSealed(target));
            CHECK(!status.active && !status.pending && rig.runtime.startedTransitions.empty());
        }
        CHECK(PlayerLoadTarget(BehaviorMode::Manual, ManualHelmet::Unset, true) == TargetState::Sealed);
        CHECK(PlayerLoadTarget(BehaviorMode::Manual, ManualHelmet::Stowed, false) == TargetState::Sealed);
        CHECK(!PlayerLoadTarget(BehaviorMode::Automatic, ManualHelmet::Sealed, true));
        CHECK(PlayerLoadTarget(BehaviorMode::Automatic, ManualHelmet::Stowed, false) == TargetState::Sealed);
    }

    TEST(TestManualSaveUsesCommitNotPendingMotion)
    {
        Rig rig{ TargetState::Sealed };
        rig.protocol.Submit({ .target = TargetState::Unsealed, .kind = RequestKind::Manual });
        CHECK(SavedManualHelmet(rig.protocol.GetStatus()) == ManualHelmet::Sealed);
        rig.protocol.Tick({});
        const auto handle = rig.protocol.GetStatus().sceneHandle;
        CHECK(handle != 0);
        rig.protocol.OnCue(handle, "suitprotocol.helmet.hide_head");
        CHECK(!rig.runtime.visualSealed);
        CHECK(SavedManualHelmet(rig.protocol.GetStatus()) == ManualHelmet::Sealed);
        rig.protocol.OnCue(handle, "suitprotocol.transition.commit");
        CHECK(SavedManualHelmet(rig.protocol.GetStatus()) == ManualHelmet::Stowed);
        rig.protocol.OnSceneEnd(handle, true);
        CHECK(SavedManualHelmet(rig.protocol.GetStatus()) == ManualHelmet::Stowed);
    }

    TEST(TestLegacyPresentationMigrationStoreAndDecoder)
    {
        CHECK(HasStuckCompanionVisibility(1.0F, 1.0F));
        CHECK(!HasStuckCompanionVisibility(1.0F, 0.0F));
        CHECK(!HasStuckCompanionVisibility(0.0F, 1.0F));
        CHECK(!HasStuckCompanionVisibility(0.0F, 0.0F));
        CHECK(!HasStuckCompanionVisibility(2.0F, 1.0F));
        // Decode legacy v1.0.x / v1.1.0 owned AV triplets (000B120B, 000B120D, 000A73F8).
        {
            // Companion owning A73F8=1 over baseline 0 (0x140 = (1 | 0 | 4) << 6)
            // plus B120B=0 over baseline 1 (0x03 = 1 | 2 | 0) and B120D=1 over baseline 0 (0x28 = (1 | 0 | 4) << 3).
            const auto comp = LegacyActorValueMigration::Decode(0x140U | 0x28U | 0x03U, true);
            CHECK(comp.AnyOwned());
            CHECK(comp.hideHelmet.owned && comp.hideHelmet.baseline && !comp.hideHelmet.written);
            CHECK(comp.hideHelmet.RestoreTarget(false) == std::optional<bool>{ true });
            CHECK(comp.hideHelmet.RestoreTarget(true) == std::nullopt); // External write wins.

            CHECK(comp.forceHideHelmet.owned && !comp.forceHideHelmet.baseline && comp.forceHideHelmet.written);
            CHECK(comp.forceHideHelmet.RestoreTarget(true) == std::optional<bool>{ false });
            CHECK(comp.forceHideHelmet.RestoreTarget(false) == std::nullopt);

            CHECK(comp.showSuit.owned && !comp.showSuit.baseline && comp.showSuit.written);
            CHECK(comp.showSuit.RestoreTarget(true) == std::optional<bool>{ false });
            CHECK(comp.showSuit.RestoreTarget(false) == std::nullopt);

            // Player decoder never touches A73F8 (showSuit).
            const auto player = LegacyActorValueMigration::Decode(0x140U | 0x03U, false);
            CHECK(player.hideHelmet.owned && !player.showSuit.owned);
            CHECK(!LegacyActorValueMigration::Decode(0U, true).AnyOwned());
        }

        // Legacy migration queue preserves un-migrated companions across saves and clears migrated entries.
        PresentationState store;
        CHECK(!store.HasPendingPlayer() && !store.HasPendingCompanions());
        store.Load({
            .player = 0x28U,
            .companions = {
                { 0x5986U, { 0x140U, true } },
                { 0x59A9U, { 0U, true } },     // Zero-bit entries are dropped on load.
                { 0x0014U, { 0x140U, false } } // Player ID cannot appear in companion map.
            }
        });
        CHECK(store.HasPendingPlayer() && store.HasPendingCompanions());
        CHECK(store.Save().companions.size() == 1U && store.Save().companions.contains(0x5986U));

        std::uint32_t playerBits{};
        std::uint64_t playerEpoch{};
        CHECK(store.TakePendingPlayer(playerBits, playerEpoch) && playerBits == 0x28U);
        CHECK(!store.TakePendingPlayer(playerBits, playerEpoch)); // Same epoch is idempotent.
        CHECK(store.ClearPendingPlayer(playerEpoch));
        CHECK(!store.HasPendingPlayer() && store.Save().player == 0U);

        PresentationState::Companions pending;
        std::uint64_t compEpoch{};
        CHECK(store.TakePendingCompanions(pending, compEpoch) && pending.size() == 1U);
        // Reload advances the epoch so stale clears cannot erase a newer load.
        const auto saved = store.Save();
        store.Load(saved);
        CHECK(!store.ClearPendingCompanion(0x5986U, compEpoch));
        CHECK(store.TakePendingCompanions(pending, compEpoch));
        CHECK(store.ClearPendingCompanion(0x5986U, compEpoch));
        CHECK(!store.HasPendingCompanions() && store.Save().companions.empty());
    }

    TEST(TestTwoActorsKeepSceneCuesHairAndPropsIndependent)
    {
        FakeRuntime playerRuntime, companionRuntime;
        playerRuntime.visualSealed = companionRuntime.visualSealed = true;
        companionRuntime.nextHandle = 200;
        Protocol player{ playerRuntime }, companion{ companionRuntime };
        SceneOwnership playerScene, companionScene;
        player.Reconcile(TargetState::Sealed);
        companion.Reconcile(TargetState::Sealed);
        unsigned actorSceneLookups{};
        const auto accepts = [&](const SceneOwnership& scene, std::int32_t handle, bool actorMatches, std::int32_t current) {
            return scene.Accepts(handle, actorMatches, [&] {
                ++actorSceneLookups;
                return current;
            });
        };
        const auto cue = [&](std::int32_t handle, std::string_view value, std::int32_t currentPlayer, std::int32_t currentCompanion) {
            // Actor-less lifecycle cues still route only by owned scene identity.
            if (accepts(playerScene, handle, true, currentPlayer)) player.OnCue(handle, value);
            if (accepts(companionScene, handle, true, currentCompanion)) companion.OnCue(handle, value);
        };
        playerRuntime.onStart = [&](std::int32_t handle) {
            playerScene.BeginStart();
            cue(handle, "suitprotocol.hair.fade_hidden", handle, 0);
            playerScene.EndStart(handle);
        };
        companionRuntime.onStart = [&](std::int32_t handle) {
            companionScene.BeginStart();
            cue(handle, "suitprotocol.hair.fade_hidden", 100, handle);
            companionScene.EndStart(handle);
        };
        const Request unseal{ .target = TargetState::Unsealed, .kind = RequestKind::Manual };
        player.Submit(unseal);
        player.Tick(Ctx(1.0));
        CHECK(playerRuntime.hairFade == 0 && companionRuntime.hairFade == 1);
        companion.Submit(unseal);
        companion.Tick(Ctx(1.0));
        CHECK(companionRuntime.hairFade == 0);
        CHECK(actorSceneLookups == 2); // One lookup per actor's synchronous start cue.
        cue(100, "suitprotocol.transition.commit", 100, 200);
        cue(100, "suitprotocol.stow.handoff", 100, 200);
        CHECK(!playerRuntime.visualSealed && companionRuntime.visualSealed);
        CHECK(playerRuntime.stowedHelmetVisible && !companionRuntime.stowedHelmetVisible);
        CHECK(!accepts(playerScene, 100, false, 100));
        companion.Interrupt(InterruptReason::EquipmentChanged);
        CHECK(companionRuntime.visualSealed && companionRuntime.hairFade == 1);
        CHECK(player.GetStatus().active && playerRuntime.hairFade == 0);
        player.OnSceneEnd(100, true);
        playerScene.Reset();
        CHECK(!player.GetStatus().active && playerRuntime.stowedHelmetVisible && playerRuntime.hairFade == 1);
        CHECK(!accepts(playerScene, 100, true, 100));
        companion.ResetForLoad();
        companionScene.Reset();
        cue(200, "suitprotocol.helmet.hide_head", 0, 0);
        CHECK(companionRuntime.visualSealed);
        CHECK(!accepts(playerScene, 0, true, 0));
        CHECK(actorSceneLookups == 2); // Owned, unrelated and late cues use the stored handle.
        // A previous scene's late end cannot clear ownership during a new start.
        playerScene.BeginStart();
        playerScene.EndStart(100);
        playerScene.BeginStart();
        CHECK(!accepts(playerScene, 100, true, 101));
        CHECK(accepts(playerScene, 101, true, 101));
        CHECK(!accepts(playerScene, 101, false, 101));
        CHECK(!accepts(playerScene, 0, true, 0));
        CHECK(actorSceneLookups == 4);
        playerScene.EndStart(101);
        CHECK(accepts(playerScene, 101, true, 0)); // End callbacks can follow roster removal.
        CHECK(actorSceneLookups == 4);
        playerScene.BeginStart();
        playerScene.Reset(); // An end callback arrived inside StartScene.
        playerScene.EndStart(102);
        CHECK(!playerScene.Active() && !accepts(playerScene, 102, true, 102));
    }

    TEST(TestPapyrusHelmetConditionOnlyMatchesPlayerHelmet)
    {
        constexpr auto helmet = 0x000BEA53U;
        CHECK(IsPlayerHelmetCondition(helmet, kPlayerFormID));
        CHECK(!IsPlayerHelmetCondition(helmet, 0U));
        CHECK(!IsPlayerHelmetCondition(helmet, 0x0000059FU));
        CHECK(!IsPlayerHelmetCondition(0x000BEA52U, kPlayerFormID)); // Pack
        CHECK(!IsPlayerHelmetCondition(0x00194ABFU, kPlayerFormID)); // Suit
        CHECK(!IsPlayerHelmetCondition(0x000B1205U, kPlayerFormID)); // Not breathable
        CHECK(!IsPlayerHelmetCondition(0x0011F365U, kPlayerFormID)); // Hazardous
    }

    TEST(TestPapyrusHelmetConditionTracksHeadVisibilityAndReleases)
    {
        using Mode = HelmetMaskOverride;
        constexpr FavoriteHelmetSnapshot equipped{ .ready = true, .equippedHelmet = 42U };
        for (bool original : { false, true }) {
            CHECK(ResolvePlayerHelmetCondition(original, equipped, Mode::Sealed));
            CHECK(!ResolvePlayerHelmetCondition(original, equipped, Mode::Unsealed));
            CHECK(ResolvePlayerHelmetCondition(original, equipped, Mode::None) == original);

            // A stale override must not leak through a load, unequip, hidden suit or integrated helmet.
            const auto opposite = original ? Mode::Unsealed : Mode::Sealed;
            CHECK(ResolvePlayerHelmetCondition(original, { .equippedHelmet = 42U }, opposite) == original);
            CHECK(ResolvePlayerHelmetCondition(original, { .ready = true }, opposite) == original);
            CHECK(ResolvePlayerHelmetCondition(original, { true, true, 42U }, opposite) == original);
        }
    }

    TEST(TestApparelVisibilityMaskOverridesAndRefreshGuard)
    {
        constexpr std::uint32_t kSealedWithPack = kSpacesuitBody | kSpacesuitHelmet | kSpacesuitPack;     // 0x07
        constexpr std::uint32_t kUnsealedWithPack = kSpacesuitBody | kSpacesuitPack | kHeadwear;          // 0x15
        constexpr std::uint32_t kSealedNoPack = kSpacesuitBody | kSpacesuitHelmet;                        // 0x03
        constexpr std::uint32_t kUnsealedNoPack = kSpacesuitBody | kHeadwear;                             // 0x11
        constexpr std::uint32_t kCivilianOutfit = kCivilianApparel | kHeadwear;                           // 0x18

        // None passes every mask through unchanged.
        for (const auto mask : { 0U, kSealedWithPack, kUnsealedWithPack, kSealedNoPack, kUnsealedNoPack, kCivilianOutfit }) {
            CHECK(ApplyHelmetMaskOverride(mask, HelmetMaskOverride::None) == mask);
        }

        // Sealed/Unsealed toggle only bits 0x02 (helmet) and 0x10 (headwear) while suit body is visible.
        CHECK(ApplyHelmetMaskOverride(kUnsealedWithPack, HelmetMaskOverride::Sealed) == kSealedWithPack);
        CHECK(ApplyHelmetMaskOverride(kSealedWithPack, HelmetMaskOverride::Sealed) == kSealedWithPack);
        CHECK(ApplyHelmetMaskOverride(kSealedWithPack, HelmetMaskOverride::Unsealed) == kUnsealedWithPack);
        CHECK(ApplyHelmetMaskOverride(kUnsealedWithPack, HelmetMaskOverride::Unsealed) == kUnsealedWithPack);
        CHECK(ApplyHelmetMaskOverride(kUnsealedNoPack, HelmetMaskOverride::Sealed) == kSealedNoPack);
        CHECK(ApplyHelmetMaskOverride(kSealedNoPack, HelmetMaskOverride::Unsealed) == kUnsealedNoPack);

        // When Starfield or a mod hides the spacesuit body (bit 0 = 0), NEVER override or force a suit on.
        for (const std::uint32_t hiddenSuit : { 0U, kCivilianOutfit, std::uint32_t{ kCivilianApparel } }) {
            CHECK(ApplyHelmetMaskOverride(hiddenSuit, HelmetMaskOverride::Sealed) == hiddenSuit);
            CHECK(ApplyHelmetMaskOverride(hiddenSuit, HelmetMaskOverride::Unsealed) == hiddenSuit);
        }

        // Only expedite ApplyApparelVisibility when solely helmet/headwear bits (0x12) changed.
        CHECK(ShouldExpediteApparelRefresh(kSealedWithPack, kUnsealedWithPack));
        CHECK(ShouldExpediteApparelRefresh(kUnsealedWithPack, kSealedWithPack));
        CHECK(ShouldExpediteApparelRefresh(kSealedNoPack, kUnsealedNoPack));
        CHECK(ShouldExpediteApparelRefresh(kUnsealedNoPack, kSealedNoPack));
        CHECK(!ShouldExpediteApparelRefresh(kSealedWithPack, kSealedWithPack));
        CHECK(!ShouldExpediteApparelRefresh(0U, kSealedWithPack));
        CHECK(!ShouldExpediteApparelRefresh(0U, kUnsealedWithPack));
        CHECK(!ShouldExpediteApparelRefresh(kSealedWithPack, kCivilianOutfit));
        CHECK(!ShouldExpediteApparelRefresh(kCivilianOutfit, kUnsealedWithPack));
        CHECK(!ShouldExpediteApparelRefresh(kSealedNoPack, kSealedWithPack));
    }

    TEST(TestStaleAirlockGuardProbingClearingAndRecovery)
    {
        StaleAirlockGuard guard;
        int probes = 0;
        bool clearPath = false;
        const auto probe = [&] { ++probes; return clearPath; };

        // Normal actors without ENV_Actor_InAirlockInterior never probe.
        auto r = guard.Evaluate(1.0, false, false, probe);
        CHECK(!r.overrideExposed && !r.dispatchClear && probes == 0);
        CHECK(!guard.NeedsFreshConditions(false));

        // Companion genuinely behind a closed airlock door: probes once, backs
        // off for kRetryProbeSeconds, and never overrides breathable.
        r = guard.Evaluate(1.0, true, true, probe);
        CHECK(!r.overrideExposed && !r.dispatchClear && probes == 1);
        r = guard.Evaluate(1.2, true, true, probe);
        CHECK(!r.overrideExposed && !r.dispatchClear && probes == 1);

        // Once the companion steps outside beside the player (clear path), the
        // next probe overrides exposed immediately and dispatches one clear.
        clearPath = true;
        r = guard.Evaluate(1.5, true, true, probe);
        CHECK(r.overrideExposed && r.dispatchClear && probes == 2);

        // While the async Papyrus removal is in flight, stay exposed without
        // re-probing or dispatching duplicate calls.
        r = guard.Evaluate(1.6, true, true, probe);
        CHECK(r.overrideExposed && !r.dispatchClear && probes == 2);
        CHECK(!guard.NeedsFreshConditions(true));

        // When the keyword clears, NeedsFreshConditions forces an immediate
        // condition refresh and Evaluate resets cleanly.
        CHECK(guard.NeedsFreshConditions(false));
        r = guard.Evaluate(1.65, false, false, probe);
        CHECK(!r.overrideExposed && !r.dispatchClear && !guard.NeedsFreshConditions(false));

        // If the clear call didn't take effect within kClearHoldSeconds, it
        // re-verifies before retrying.
        clearPath = true;
        r = guard.Evaluate(10.0, true, true, probe);
        CHECK(r.overrideExposed && r.dispatchClear && probes == 3);
        clearPath = false; // Companion walked back behind a wall before retry.
        r = guard.Evaluate(11.1, true, true, probe);
        CHECK(!r.overrideExposed && !r.dispatchClear && probes == 4);

        // Load/reset discards any in-flight hold.
        clearPath = true;
        r = guard.Evaluate(12.0, true, true, probe);
        CHECK(r.overrideExposed && r.dispatchClear);
        guard.Reset();
        CHECK(!guard.NeedsFreshConditions(false));
    }

    TEST(TestExternalHelmetFitsAndRejection)
    {
        HelmetFitCatalog catalog;
        std::string error;
        const auto builtin = HelmetModelFits().front();
        CHECK(catalog.Find(builtin.ground, builtin.worn) == FindHelmetModelFit(builtin.ground, builtin.worn));
        nlohmann::json document = {
            { "schema", 1 }, { "reference", "constellation-v1" },
            { "fits", nlohmann::json::array({ {
                { "id", "modded" }, { "ground", "Data/Meshes/Custom/Shell_go.nif" }, { "worn", "custom/shell_f.nif" },
                { "rotation", { 1,0,0,0,1,0,0,0,1 } }, { "translation", { .1, .2, -.3 } }
            } }) }
        };
        auto load = [&](const nlohmann::json& value) { std::istringstream stream{ value.dump() }; return catalog.Load(stream, error); };
        CHECK(load(document));
        const auto* fit = catalog.Find("CUSTOM\\Shell_go.nif", "Meshes/custom/shell_f.nif");
        CHECK(fit && fit->id == "modded");
        CHECK(!catalog.Find("custom/shell_go.nif", "custom/shell_m.nif"));
        CHECK(std::abs(fit->translation[1] - .2F) < .00001F);
        // A failed reload must preserve both pointers and the usable snapshot.
        auto invalid = document;
        invalid["fits"][0]["rotation"][0] = -1;
        CHECK(!load(invalid));
        CHECK(catalog.Find(fit->ground, fit->worn) == fit);
        invalid = document;
        invalid["fits"].push_back(document["fits"][0]);
        CHECK(!load(invalid));
        invalid = document;
        invalid["fits"][0]["ground"] = "../escape.nif";
        CHECK(!load(invalid));
        invalid = document;
        invalid["fits"][0]["translation"][0] = 1e100;
        CHECK(!load(invalid));
        invalid = document;
        invalid["reference"] = "unrelated-animation";
        CHECK(!load(invalid));
        document["fits"].push_back({ { "ground", builtin.ground }, { "worn", builtin.worn }, { "disabled", true } });
        CHECK(load(document));
        CHECK(!catalog.Find(builtin.ground, builtin.worn));
        CHECK(catalog.Disabled(builtin.ground, builtin.worn));
        CHECK(catalog.Find("custom/shell_go.nif", "custom/shell_f.nif"));
    }

    TEST(TestHelmetModelFitsRequireBothPaths)
    {
        const auto fits = HelmetModelFits();
        CHECK(fits.size() == 19);
        for (const auto& fit : fits) {
            CHECK(FindHelmetModelFit(fit.ground, fit.worn) == &fit);
            std::string alternate = "Data\\Meshes\\" + std::string{ fit.ground };
            for (auto& c : alternate) {
                if (c == '/') c = '\\';
                else c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            }
            CHECK(FindHelmetModelFit(alternate, fit.worn) == &fit);
            // A distinct female mesh cannot inherit a measured male-path fit.
            CHECK(!FindHelmetModelFit(fit.ground, "female/unverified.nif"));
            CHECK(!FindHelmetModelFit(fit.ground, "unknown.nif"));
            CHECK(!FindHelmetModelFit("unknown.nif", fit.worn));
            CHECK(!FindHelmetModelFit(std::filesystem::path{ fit.ground }.filename().string(), fit.worn));
        }
        CHECK(!FindHelmetModelFit("", ""));
        CHECK(!FindHelmetModelFit("clothes/spacesuit_suitzero/spacesuit_suitzero_helmet_go.nif",
            "clothes/spacesuit_suitzero/spacesuit_suitzero_helmet_m.nif"));

        // Every official integrated suit grounds to one of these storage cases.
        for (const auto container : { "SetDressing\\SpaceSuitContainer01.nif", "SetDressing\\SpaceSuitContainer_yellow.nif",
                 "Data\\Meshes\\SetDressing\\SpaceSuitContainer_black.nif", "setdressing/outfitcontainer01.nif" })
            CHECK(IsSuitContainerModel(container));
        CHECK(!IsSuitContainerModel(""));
        for (const auto& fit : fits) CHECK(!IsSuitContainerModel(fit.ground));
    }

    TEST(TestHelmetAlignmentComposesInPropSpace)
    {
        const HelmetModelFit fit{
            "test", "ground", "worn",
            { 1, 0, 0, 0, 0, -1, 0, 1, 0 }, { 1, 0, 0 }
        };
        const ProxyAttachment placement{
            .node = "C_Hips", .position = { 10, 20, 30 },
            .rotation = { 0, 0, 90 }, .scale = 2
        };
        const auto aligned = AlignHelmetPlacement(placement, &fit);
        const std::array<float, 9> expected{ 0, 0, 1, 1, 0, 0, 0, 1, 0 };
        for (std::size_t i = 0; i < expected.size(); ++i) CHECK(std::abs(aligned.rotation[i] - expected[i]) < 1e-6F);
        CHECK(std::abs(aligned.translation[0] - 10) < 1e-6F);
        CHECK(std::abs(aligned.translation[1] - 22) < 1e-6F);
        CHECK(std::abs(aligned.translation[2] - 30) < 1e-6F);
        CHECK(aligned.scale == 2);
        const auto again = AlignHelmetPlacement(placement, &fit);
        CHECK(again.rotation == aligned.rotation && again.translation == aligned.translation);
        const auto original = AlignHelmetPlacement(placement, nullptr);
        CHECK(original.translation == placement.position && original.scale == placement.scale);
    }

    TEST(TestHelmetHandoffPreservesWorldPoseUnderRotatedHip)
    {
        // Hip +X points down in world space; the helmet is 22.5 cm below it.
        // A mistaken native-matrix transpose mirrors that displacement upward.
        // Hip Y and helmet X rotations do not commute, catching order errors too.
        const ModelPlacement hip{
            { 0, 0, 1, 0, 1, 0, -1, 0, 0 }, { 10, 20, 1.2F }, 1.25F
        };
        const ModelPlacement world{
            { 0, 1, 0, 0, 0, -1, -1, 0, 0 }, { 9.90625F, 20.10625F, 0.975F }, 1.0F
        };
        const auto local = RelativeHelmetPlacement(world, hip);
        CHECK(local.has_value());
        if (!local) return;
        const std::array<float, 9> rotation{ 1, 0, 0, 0, 0, -1, 0, 1, 0 };
        const std::array<float, 3> position{ 0.180F, 0.085F, -0.075F };
        for (std::size_t i = 0; i < rotation.size(); ++i) CHECK(std::abs(local->rotation[i] - rotation[i]) < 1e-6F);
        for (std::size_t i = 0; i < position.size(); ++i) CHECK(std::abs(local->translation[i] - position[i]) < 1e-6F);
        CHECK(std::abs(local->scale - 0.8F) < 1e-6F);

        auto invalidParent = hip;
        invalidParent.scale = 0;
        CHECK(!RelativeHelmetPlacement(world, invalidParent));
        auto invalidWorld = world;
        invalidWorld.translation[2] = std::numeric_limits<float>::quiet_NaN();
        CHECK(!RelativeHelmetPlacement(invalidWorld, hip));
    }

    TEST(TestIntegratedSuitYieldsToVanillaAcrossHelmetChanges)
    {
        FakeRuntime runtime;
        Protocol protocol(runtime);
        const auto handle = StartHeldRemoval(protocol);
        runtime.excluded = true;
        protocol.Tick(Ctx(2.0));
        CHECK(Contains(runtime.events, "scene:stop"));
        CHECK(!protocol.GetStatus().active && !runtime.stowedHelmetVisible);

        runtime.events.clear();
        protocol.OnCue(handle, "suitprotocol.helmet.show_head");
        for (auto kind : { RequestKind::Manual, RequestKind::Automatic })
            protocol.Submit(RequestFor(TargetState::Sealed, kind, true));
        protocol.Snap(TargetState::Sealed);
        CHECK(!protocol.ToggleHelmetHold());
        protocol.Tick(Ctx());
        CHECK(!protocol.GetStatus().pending && !protocol.GetStatus().active);
        CHECK(runtime.events.empty());

        runtime.excluded = false;
        protocol.Reconcile(TargetState::Sealed);
        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
        protocol.Tick(Ctx(51.0));
        CHECK(protocol.GetStatus().active);
    }

    TEST(TestExcludedPresentationNeverOverridesMask)
    {
        // Integrated suits and hidden spacesuits clear overrides and leave vanilla masks untouched.
        constexpr std::uint32_t kSealedSuit = kSpacesuitBody | kSpacesuitHelmet | kSpacesuitPack;
        constexpr std::uint32_t kCivilian = kCivilianApparel | kHeadwear;
        CHECK(ApplyHelmetMaskOverride(kSealedSuit, HelmetMaskOverride::None) == kSealedSuit);
        CHECK(ApplyHelmetMaskOverride(kCivilian, HelmetMaskOverride::Sealed) == kCivilian);
        CHECK(ApplyHelmetMaskOverride(kCivilian, HelmetMaskOverride::Unsealed) == kCivilian);
    }

    TEST(TestHelmetSceneAttachmentsUseIdentityAndFitCues)
    {
        const auto root = FindProjectRoot();
        std::ifstream stream{ root / "dist/OSF/SuitProtocol/suitprotocol.osf.json" };
        const auto document = nlohmann::json::parse(stream);
        const auto& prop = document.at("props").at("helmet");
        CHECK(prop.at("attachmentNode") == "R_AnimObject1");
        for (const auto key : { "position", "rotation", "scale" }) CHECK(!prop.contains(key));
        for (const auto& scene : SceneRoutes()) {
            for (const auto& stage : scene.at("stages")) {
                std::vector<std::pair<bool, int>> attachments, cues;
                for (const auto& action : stage.value("action", nlohmann::json::array())) {
                    if (action.at("type") != "osf.prop.attach") continue;
                    CHECK(action.at("prop") == "helmet");
                    for (const auto key : { "source", "node", "attachmentNode", "position", "rotation", "scale", "use" })
                        CHECK(!action.contains(key));
                    const bool isEnter = action.contains("at") && action["at"] == "enter";
                    const auto at = EntryFrame(action);
                    CHECK(at.has_value());
                    attachments.emplace_back(isEnter, *at);
                }
                for (const auto& cue : stage.value("cue", nlohmann::json::array())) {
                    if (cue.at("id") == "suitprotocol.helmet.apply_appearance") {
                        const bool isEnter = cue.contains("at") && cue["at"] == "enter";
                        const auto at = EntryFrame(cue);
                        CHECK(at.has_value());
                        cues.emplace_back(isEnter, *at);
                    }
                }
                CHECK(attachments == cues); // Includes same-object reattachments at stage boundaries and "enter" handoffs.
            }
        }
        for (const auto& fit : HelmetModelFits()) {
            const auto fitted = AlignHelmetPlacement(ProxyAttachment{}, &fit);
            CHECK(fitted.rotation == fit.rotation);
            CHECK(fitted.translation == fit.translation);
            CHECK(fitted.scale == 1.0F);
        }
    }

    TEST(TestHelmetPolicyIdleDeadlinesAndInvalidation)
    {
        HelmetPolicyCadence cadence;
        CHECK(cadence.Due(0.0, true));
        cadence.Sampled(1.0);
        // Steady unsealed polls at 10 Hz (0.10 s); steady sealed polls at 4 Hz (0.25 s).
        CHECK(!cadence.Due(1.099, false));
        CHECK(cadence.Due(1.10, false));
        CHECK(!cadence.Due(1.249, true));
        CHECK(cadence.Due(1.25, true));
        CHECK(cadence.Due(120.0, true));
        cadence.Sampled(120.0);
        cadence.Invalidate();
        CHECK(cadence.Due(120.0, true));
    }

    TEST(TestHelmetPolicySamplesWhileTransitionCanWrite)
    {
        HelmetPolicyCadence cadence;
        cadence.Sampled(10.0);

        Status status;
        // Reconciling requires immediate fresh conditions.
        CHECK(HelmetPolicyCadence::NeedsFreshPolicy(status));
        CHECK(cadence.Due(10.0, true, status));

        status.phase = Phase::Sealed;
        CHECK(!HelmetPolicyCadence::NeedsFreshPolicy(status));
        CHECK(!cadence.Due(10.20, true, status));
        CHECK(cadence.Due(10.25, true, status));

        // Pending transition polls at 20 Hz (0.05 s) rather than every single frame.
        status.pending.emplace();
        CHECK(!HelmetPolicyCadence::NeedsFreshPolicy(status));
        CHECK(!cadence.Due(10.049, true, status));
        CHECK(cadence.Due(10.05, true, status));
        status.pending.reset();

        // Active unsealing polls at 20 Hz (0.05 s) to abort quickly on atmosphere loss.
        status.active = Request{ .target = TargetState::Unsealed, .kind = RequestKind::Automatic };
        CHECK(!cadence.Due(10.049, true, status));
        CHECK(cadence.Due(10.05, true, status));

        // Active sealing polls at 5 Hz (0.20 s) since helmet is already going onto head.
        status.active = Request{ .target = TargetState::Sealed, .kind = RequestKind::Automatic };
        CHECK(!cadence.Due(10.199, false, status));
        CHECK(cadence.Due(10.20, false, status));

        status.active.reset();
        status.helmetHoldSceneHandle = 7;
        CHECK(!HelmetPolicyCadence::NeedsFreshPolicy(status));
        CHECK(!cadence.Due(10.099, false, status));
        CHECK(cadence.Due(10.10, false, status));
    }

    TEST(TestTetherPendulumSettlesAtRestAndWakesOnMotion)
    {
        TetherPendulum p;
        const std::array<float, 9> rot{ 1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F };
        const std::array<float, 3> pos{ 0.0F, 0.0F, 1.0F };
        p.Reset(0.18F);
        CHECK(!p.IsSettled());
        // Step stationary at 1g until settled.
        for (int i = 0; i < 120; ++i) {
            p.Step(1.0F / 60.0F, rot, pos, 0.18F, true);
        }
        CHECK(p.IsSettled());

        // Sudden motion immediately wakes the pendulum.
        const std::array<float, 3> moved{ 0.25F, 0.0F, 1.0F };
        p.Step(1.0F / 60.0F, rot, moved, 0.18F, true);
        CHECK(!p.IsSettled());

        // Zero-G never reports settled because micro-drift stays alive.
        p.Reset(0.18F);
        const TetherEnvironment zeroG{ .gravityG = 0.0F };
        for (int i = 0; i < 120; ++i) {
            p.Step(1.0F / 60.0F, rot, pos, 0.18F, true, 0.0F, {}, 0.0F, zeroG);
        }
        CHECK(!p.IsSettled());
    }

    // ---- Rebuilt AutoPolicy, Protocol, AirlockCycle, and ActorPlace tests ----

    TEST(TestAutoPolicyUnsealSettleAndDoorwayDebounce)
    {
        AutoPolicy policy;
        AutoPolicyInput in{ .now = 1.0, .breathable = true, .current = TargetState::Sealed };
        CHECK(policy.Update(in) == AutoAction::None);
        in.now = 1.59;
        CHECK(policy.Update(in) == AutoAction::None);
        // Stepping back into vacuum before 0.6s resets the settle clock.
        in.now = 1.60;
        in.breathable = false;
        CHECK(policy.Update(in) == AutoAction::None);
        in.now = 2.0;
        in.breathable = true;
        CHECK(policy.Update(in) == AutoAction::None);
        in.now = 2.6;
        CHECK(policy.Update(in) == AutoAction::AnimateUnseal);
    }

    TEST(TestAutoPolicyBusyWaitsForRemovalAndSnapsSealAfterTimeout)
    {
        AutoPolicy policy;
        // Removal NEVER snaps even after a long busy period.
        AutoPolicyInput remove{ .now = 0.0, .breathable = true, .busy = true, .current = TargetState::Sealed };
        CHECK(policy.Update(remove) == AutoAction::None);
        remove.now = 30.0;
        CHECK(policy.Update(remove) == AutoAction::None);
        remove.busy = false;
        CHECK(policy.Update(remove) == AutoAction::None);
        remove.now = 30.6;
        CHECK(policy.Update(remove) == AutoAction::AnimateUnseal);

        // Seamless vacuum while busy snaps on after 5 seconds.
        AutoPolicyInput seal{ .now = 40.0, .breathable = false, .busy = true, .current = TargetState::Unsealed };
        CHECK(policy.Update(seal) == AutoAction::None);
        seal.now = 44.99;
        CHECK(policy.Update(seal) == AutoAction::None);
        seal.now = 45.0;
        CHECK(policy.Update(seal) == AutoAction::SnapSeal);

        // Seamless vacuum when calm animates on after the short seal settle.
        AutoPolicyInput calmSeal{ .now = 50.0, .breathable = false, .busy = false, .current = TargetState::Unsealed };
        CHECK(policy.Update(calmSeal) == AutoAction::None);
        calmSeal.now = 50.15;
        CHECK(policy.Update(calmSeal) == AutoAction::AnimateSeal);
    }

    TEST(TestAutoPolicyAreaArrivalSnapsOnlyInVacuum)
    {
        AutoPolicy policy;
        // Arriving behind a load or fade into vacuum snaps sealed immediately, even while busy/fading.
        CHECK(policy.Update({ .now = 1.0, .breathable = false, .busy = true, .areaChanged = true, .behindFade = true,
            .current = TargetState::Unsealed }) == AutoAction::SnapSeal);
        CHECK(policy.Update({ .now = 1.5, .breathable = false, .areaChanged = true, .behindFade = true,
            .current = TargetState::Unsealed, .animating = true }) == AutoAction::SnapSeal);
        // Already sealed on vacuum arrival does nothing.
        CHECK(policy.Update({ .now = 2.0, .breathable = false, .busy = true, .areaChanged = true, .behindFade = true,
            .current = TargetState::Sealed }) == AutoAction::None);
        // Arriving via load/fade into breathable air keeps helmet on and animates off after settle.
        CHECK(policy.Update({ .now = 3.0, .breathable = true, .areaChanged = true, .behindFade = true,
            .current = TargetState::Sealed }) == AutoAction::None);
        CHECK(policy.Update({ .now = 3.6, .breathable = true, .current = TargetState::Sealed }) == AutoAction::AnimateUnseal);
    }

    TEST(TestAutoPolicySeamlessCrossingIntoVacuumNeverSnaps)
    {
        // Bareheaded through an open door: the helmet goes on with its animation after the settle.
        AutoPolicy policy;
        CHECK(policy.Update({ .now = 1.0, .breathable = false, .areaChanged = true,
            .current = TargetState::Unsealed }) == AutoAction::None);
        CHECK(policy.Update({ .now = 1.15, .breathable = false, .current = TargetState::Unsealed }) == AutoAction::AnimateSeal);

        // A seal that is still playing at the doorway plays on.
        CHECK(policy.Update({ .now = 10.0, .breathable = false, .areaChanged = true,
            .current = TargetState::Unsealed, .animating = true }) == AutoAction::None);
        CHECK(policy.Update({ .now = 11.0, .breathable = false,
            .current = TargetState::Unsealed, .animating = true }) == AutoAction::None);

        // A busy actor still gets the helmet after the unsafe-air timeout.
        CHECK(policy.Update({ .now = 20.0, .breathable = false, .busy = true, .areaChanged = true,
            .current = TargetState::Unsealed }) == AutoAction::None);
        CHECK(policy.Update({ .now = 25.0, .breathable = false, .busy = true,
            .current = TargetState::Unsealed }) == AutoAction::SnapSeal);

        // Without a carriable helmet or OSF Animation there is nothing to play.
        CHECK(policy.Update({ .now = 30.0, .breathable = false, .areaChanged = true, .carriable = false,
            .current = TargetState::Unsealed }) == AutoAction::SnapSeal);
        CHECK(policy.Update({ .now = 40.0, .breathable = false, .areaChanged = true, .animationAvailable = false,
            .current = TargetState::Unsealed }) == AutoAction::SnapSeal);
    }

    TEST(TestManualModeRetainsIndoorStateAndSealsInExposure)
    {
        AutoPolicy policy;
        AutoPolicyInput input{ .breathable = true, .current = TargetState::Sealed, .mode = BehaviorMode::Manual };
        CHECK(policy.Update(input) == AutoAction::None);
        input.now = 10.0;
        CHECK(policy.Update(input) == AutoAction::None);
        input.breathable = false;
        input.areaChanged = true;
        input.current = TargetState::Unsealed;
        CHECK(policy.Update(input) == AutoAction::None);
        input.now += 0.15;
        input.areaChanged = false;
        CHECK(policy.Update(input) == AutoAction::AnimateSeal);

        input.busy = true;
        CHECK(policy.Update(input) == AutoAction::None);
        input.now += 4.9;
        input.breathable = true;
        CHECK(policy.Update(input) == AutoAction::None);
        input.breathable = false;
        input.now += 0.2;
        CHECK(policy.Update(input) == AutoAction::None);
        input.now += 5.0;
        CHECK(policy.Update(input) == AutoAction::SnapSeal);
    }

    TEST(TestAutoPolicyManualOverrideAndClearing)
    {
        AutoPolicy policy;
        policy.SetManualOverride(TargetState::Sealed);
        CHECK(policy.ManualOverride() == TargetState::Sealed);
        // Holds helmet on in breathable air.
        CHECK(policy.Update({ .now = 1.0, .breathable = true, .current = TargetState::Sealed }) == AutoAction::None);
        CHECK(policy.Update({ .now = 10.0, .breathable = true, .current = TargetState::Sealed }) == AutoAction::None);

        // Area change clears override and lets Auto unseal after settle.
        CHECK(policy.Update({ .now = 11.0, .breathable = true, .areaChanged = true,
            .current = TargetState::Sealed }) == AutoAction::None);
        CHECK(!policy.ManualOverride().has_value());
        CHECK(policy.Update({ .now = 11.6, .breathable = true, .current = TargetState::Sealed }) == AutoAction::AnimateUnseal);

        // Unsafe air and outward airlock also clear manual override.
        policy.SetManualOverride(TargetState::Unsealed);
        CHECK(policy.Update({ .now = 20.0, .breathable = true, .airlockSealing = true,
            .current = TargetState::Unsealed }) == AutoAction::None);
        CHECK(!policy.ManualOverride().has_value());
        CHECK(policy.Update({ .now = 20.15, .breathable = true, .airlockSealing = true,
            .current = TargetState::Unsealed }) == AutoAction::AnimateSeal);
    }

    TEST(TestAutoPolicyAirlockDoesNotSnapWhileBusyInBreathableAir)
    {
        AutoPolicy policy;
        AutoPolicyInput in{ .now = 0.0, .breathable = true, .airlockSealing = true, .busy = true,
            .current = TargetState::Unsealed };
        CHECK(policy.Update(in) == AutoAction::None);
        in.now = 10.0;
        CHECK(policy.Update(in) == AutoAction::None);
        in.busy = false;
        CHECK(policy.Update(in) == AutoAction::None);
        in.now = 10.15;
        CHECK(policy.Update(in) == AutoAction::AnimateSeal);
    }

    TEST(TestAutoPolicyNonCarriableAndUnavailableAnimationSnap)
    {
        AutoPolicy policy;
        CHECK(policy.Update({ .now = 1.0, .breathable = true, .carriable = false,
            .current = TargetState::Sealed }) == AutoAction::SnapUnseal);
        CHECK(policy.Update({ .now = 2.0, .breathable = false, .animationAvailable = false,
            .current = TargetState::Unsealed }) == AutoAction::SnapSeal);
    }

    TEST(TestAutoPolicyCompanionStaggerInBreathableOnly)
    {
        CompanionStagger stagger;
        Status player;
        player.sceneHandle = 42;
        player.active = Request{ .target = TargetState::Unsealed, .kind = RequestKind::Automatic };
        stagger.Observe(10.0, 7, player);
        const double deadline = stagger.Until(7, TargetState::Unsealed);
        CHECK(deadline >= 10.85 && deadline <= 11.55);
        CHECK(stagger.Until(8, TargetState::Unsealed) == 0.0);
        CHECK(stagger.Until(7, TargetState::Sealed) == 0.0);

        AutoPolicy policy;
        AutoPolicyInput in{ .now = 10.0, .breathable = true, .current = TargetState::Sealed,
            .startNotBefore = deadline };
        CHECK(policy.Update(in) == AutoAction::None);
        in.now = deadline - 0.01;
        CHECK(policy.Update(in) == AutoAction::None);
        in.now = deadline;
        CHECK(policy.Update(in) == AutoAction::None); // Settle begins at deadline.
        in.now = deadline + 0.6;
        CHECK(policy.Update(in) == AutoAction::AnimateUnseal);

        // Actual vacuum bypasses stagger.
        AutoPolicy vacuumPolicy;
        CHECK(vacuumPolicy.Update({ .now = 10.0, .breathable = false, .current = TargetState::Unsealed,
            .startNotBefore = 20.0 }) == AutoAction::None);
        CHECK(vacuumPolicy.Update({ .now = 10.15, .breathable = false, .current = TargetState::Unsealed,
            .startNotBefore = 20.0 }) == AutoAction::AnimateSeal);
    }

    TEST(TestProtocolSnapAbortUnsealAndAutomaticFailure)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed };
        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Automatic));
        protocol.Tick(Ctx());
        CHECK(protocol.GetStatus().phase == Phase::Unsealing);
        protocol.AbortUnseal();
        CHECK(!protocol.GetStatus().active && protocol.GetStatus().stable == TargetState::Sealed && runtime.visualSealed);

        protocol.Snap(TargetState::Unsealed);
        CHECK(protocol.GetStatus().stable == TargetState::Unsealed && !runtime.visualSealed && runtime.stowedHelmetVisible);

        // Failed automatic start falls back silently to instant state so AutoPolicy never loops.
        runtime.failStart = true;
        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Automatic));
        protocol.Tick(Ctx());
        CHECK(protocol.GetStatus().stable == TargetState::Sealed && runtime.visualSealed && !Notified(runtime));
    }

    TEST(TestSynchronousAirlockCycleLifecycle)
    {
        AirlockCycle cycle;
        AirlockSnapshot sample{ 2, 3, { 9, 10 }, 1, 3, false };
        // Must be inside the chamber trigger, safe inside, matching outer door, exposed outside.
        CHECK(!cycle.TryStart(1, 3, sample, true, true, 0.0));
        sample.inChamber = true;
        CHECK(!cycle.TryStart(1, 4, sample, true, true, 0.0));
        CHECK(!cycle.TryStart(1, 3, sample, false, true, 0.0));
        CHECK(!cycle.TryStart(1, 3, sample, true, false, 0.0));
        CHECK(cycle.TryStart(1, 3, sample, true, true, 0.0));
        CHECK(cycle.Active(0.0) && cycle.Companions() == sample.companions);
        CHECK(!cycle.PollDue(0.24));
        CHECK(cycle.PollDue(0.25));

        sample.insideState = 4;
        cycle.Update(sample, true, true, 0.25);
        CHECK(cycle.Active(0.25) && cycle.Progress());

        sample.insideState = 3;
        cycle.Update(sample, true, true, 0.50);
        CHECK(cycle.Active(0.50));

        // Confirmed safe return with outer closed and inner opening releases the cycle.
        sample.insideState = 2;
        sample.outsideState = 3;
        cycle.Update(sample, false, false, 0.75);
        CHECK(cycle.Active(0.75));
        cycle.Update(sample, true, true, 1.0);
        CHECK(!cycle.Active(1.0));

        // Leaving chamber into exposure releases so normal unsafe-air policy takes over.
        sample = { 2, 3, {}, 4, 3, true };
        CHECK(cycle.TryStart(1, 3, sample, true, true, 5.0));
        sample.inChamber = false;
        sample.insideState = 3;
        sample.outsideState = 1;
        cycle.Update(sample, false, false, 5.25);
        CHECK(!cycle.Active(5.25));

        // Stuck door is bounded at 60 s and cell/mode changes reset immediately.
        sample = { 2, 3, {}, 4, 3, true };
        CHECK(cycle.TryStart(1, 3, sample, true, true, 10.0));
        CHECK(!cycle.Active(70.0));
        CHECK(cycle.TryStart(1, 3, sample, true, true, 80.0));
        cycle.Observe(2, true, 80.5);
        CHECK(!cycle.Active(80.5));
    }

    TEST(TestExteriorCellCrossingIsNotAnAreaChange)
    {
        ActorPlace from{ .cell = 0x1000, .worldspace = 0x3000, .ship = 0, .exterior = true, .valid = true };
        auto to = from;
        to.cell = 0x2000;
        CHECK(SameExteriorWalk(from, to));

        auto interior = to;
        interior.exterior = false;
        CHECK(!SameExteriorWalk(from, interior));
        CHECK(!SameExteriorWalk(interior, to));

        auto otherWorld = to;
        otherWorld.worldspace = 0x4000;
        CHECK(!SameExteriorWalk(from, otherWorld));

        auto boarded = to;
        boarded.ship = 0x99;
        CHECK(!SameExteriorWalk(from, boarded));
        CHECK(!SameExteriorWalk(ActorPlace{}, to));

        // SamePlace matches exact cell or exterior walk on the same worldspace/ship.
        CHECK(SamePlace(from, to));
        CHECK(SamePlace(interior, interior));
        CHECK(!SamePlace(from, interior));
        CHECK(!SamePlace(from, otherWorld));
        CHECK(!SamePlace(from, boarded));
        CHECK(!SamePlace(ActorPlace{}, to));
    }

    TEST(TestAutoPolicyMirroredOverrideFollowsPlayerWhenSafe)
    {
        AutoPolicy companion;
        // Player toggles helmet ON indoors in Auto mode -> follower animates ON after stagger/settle.
        AutoPolicyInput in{ .now = 1.0, .breathable = true, .current = TargetState::Unsealed,
            .mirroredOverride = TargetState::Sealed };
        CHECK(companion.Update(in) == AutoAction::None);
        in.now = 1.15;
        CHECK(companion.Update(in) == AutoAction::AnimateSeal);

        // Holds helmet ON indoors while player's override remains active.
        in.current = TargetState::Sealed;
        in.now = 10.0;
        CHECK(companion.Update(in) == AutoAction::None);

        // When player's override clears (e.g. area change), follower returns to normal Auto removal.
        in.mirroredOverride.reset();
        in.now = 11.0;
        CHECK(companion.Update(in) == AutoAction::None);
        in.now = 11.6;
        CHECK(companion.Update(in) == AutoAction::AnimateUnseal);

        // Unsafe air or airlock cycling on the follower always overrides a mirrored Unsealed choice.
        in.current = TargetState::Unsealed;
        in.mirroredOverride = TargetState::Unsealed;
        in.breathable = false;
        in.now = 20.0;
        CHECK(companion.Update(in) == AutoAction::None);
        in.now = 20.15;
        CHECK(companion.Update(in) == AutoAction::AnimateSeal);

        in.breathable = true;
        in.airlockSealing = true;
        in.now = 30.0;
        CHECK(companion.Update(in) == AutoAction::None);
        in.now = 30.15;
        CHECK(companion.Update(in) == AutoAction::AnimateSeal);

        // Stagger also applies to player manual-toggle overrides in Automatic mode, but not in Manual mode.
        CompanionStagger stagger;
        Status player;
        player.sceneHandle = 77;
        player.active = Request{ .target = TargetState::Sealed, .kind = RequestKind::Manual };
        stagger.Observe(10.0, 7, player, false);
        CHECK(stagger.Until(7, TargetState::Sealed) == 0.0);
        stagger.Observe(10.0, 7, player, true);
        const double overrideDeadline = stagger.Until(7, TargetState::Sealed);
        CHECK(overrideDeadline >= 10.85 && overrideDeadline <= 11.55);
    }

    TEST(TestPlaceTrackerAndModelPath)
    {
        PlaceTracker tracker;
        const ActorPlace extA{ .cell = 10, .worldspace = 1, .exterior = true, .valid = true };
        const ActorPlace extB{ .cell = 11, .worldspace = 1, .exterior = true, .valid = true };
        const ActorPlace interior{ .cell = 20, .exterior = false, .valid = true };

        auto step = tracker.Observe(extA, false);
        CHECK(!step.cellChanged && !step.areaChanged);
        tracker.Commit(step.place);

        // Walking across an exterior grid without fading is not an area change.
        step = tracker.Observe(extB, false);
        CHECK(step.cellChanged && !step.areaChanged);
        tracker.Commit(step.place);

        // Fading before an exterior cell change makes it an area change.
        tracker.Observe(extB, true);
        step = tracker.Observe(extA, false);
        CHECK(step.cellChanged && step.areaChanged && step.behindFade);
        tracker.Commit(step.place);

        // Entering an interior cell is an area change unless reconciling.
        step = tracker.Observe(interior, false, true);
        CHECK(step.cellChanged && !step.areaChanged && !step.behindFade);
        step = tracker.Observe(interior, false, false);
        CHECK(step.cellChanged && step.areaChanged && !step.behindFade);
        tracker.Set(interior);
        CHECK(tracker.Current() == interior);

        // A load hides the change, and so does a fade that is still up. One that ended before does not.
        tracker.MarkFaded();
        step = tracker.Observe(extA, false);
        CHECK(step.areaChanged && step.behindFade);
        tracker.Commit(step.place);
        step = tracker.Observe(interior, true);
        CHECK(step.areaChanged && step.behindFade);
        tracker.Commit(step.place);
        tracker.Observe(interior, true);
        tracker.Observe(interior, false);
        step = tracker.Observe(extA, false);
        CHECK(step.areaChanged && !step.behindFade);

        CHECK(NormalizeModelPath("./Data\\Meshes\\Clothes\\Helmet.NIF") == "clothes/helmet.nif");
        CHECK(SameModelPath("DATA/meshes/A/B.nif", "a\\b.NIF"));
        CHECK(!SameModelPath("", ""));

        HelmetFitCatalog catalog;
        std::string error;
        std::istringstream stream{ R"({
            "schema": 1,
            "reference": "constellation-v1",
            "fits": [
                { "ground": "meshes/a/g.nif", "worn": "a/w.nif", "disabled": true },
                { "id": "ok", "ground": "a/g2.nif", "worn": "a/w2.nif",
                  "rotation": [1,0,0, 0,1,0, 0,0,1], "translation": [0,0,0] }
            ]
        })" };
        CHECK(catalog.Load(stream, error));
        const auto dis = catalog.Lookup("A\\G.NIF", "Data/Meshes/a/w.nif");
        CHECK(dis.disabled && !dis.fit);
        const auto ok = catalog.Lookup("a/g2.nif", "a/w2.nif");
        CHECK(!ok.disabled && ok.fit && ok.fit->id == "ok");
    }

    TEST(TestCameraChangedInterruptSettlesWithoutRetry)
    {
        CHECK(BusyFromInterrupt(InterruptReason::CameraChanged) == BusyReason::None);
        CHECK(std::string_view{ EnumName(InterruptReason::CameraChanged, kInterruptReasonNames) } == "CAMERA_CHANGED");
        CHECK(kInterruptReasonNames.size() == static_cast<std::size_t>(InterruptReason::Count));

        for (const bool removing : { false, true }) {
            const auto startState = removing ? TargetState::Sealed : TargetState::Unsealed;
            const auto targetState = removing ? TargetState::Unsealed : TargetState::Sealed;
            for (const bool committed : { false, true }) {
                auto [runtime, protocol] = Rig{ startState };
                protocol.Submit(RequestFor(targetState, RequestKind::Manual));
                protocol.Tick(Ctx(1));
                const auto handle = protocol.GetStatus().sceneHandle;
                CHECK(handle != 0);
                if (committed) {
                    protocol.OnCue(handle, "suitprotocol.transition.commit");
                }
                protocol.Interrupt(InterruptReason::CameraChanged);
                const auto expected = committed ? targetState : startState;
                const auto status = protocol.GetStatus();
                CHECK(!status.active);
                CHECK(!status.pending);
                CHECK(status.stable == expected);
                CHECK(status.desired == expected);
                CHECK(runtime.visualSealed == IsSealed(expected));
                CHECK(runtime.stowedHelmetVisible == !IsSealed(expected));
                // Next tick must not re-launch a 3P retry.
                const auto startsBefore = runtime.startedTransitions.size();
                protocol.Tick(Ctx(2));
                CHECK(runtime.startedTransitions.size() == startsBefore);
                CHECK(!protocol.GetStatus().active);
            }
        }
    }

    TEST(TestPhotoModeFreezesActiveTransitionsAndCarryAndResumes)
    {
        CHECK(BusyFromInterrupt(InterruptReason::PhotoMode) == BusyReason::Menu);
        CHECK(std::string_view{ EnumName(InterruptReason::PhotoMode, kInterruptReasonNames) } == "PHOTO_MODE");

        // Mid-removal (before commit) freezes at speed 0 and resumes original speed on exit.
        {
            auto [runtime, protocol] = Rig{ TargetState::Sealed };
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            CHECK(handle != 0);
            runtime.sceneSpeed = 0.85F;
            protocol.Interrupt(InterruptReason::PhotoMode);
            CHECK(protocol.GetStatus().photoModeHeld);
            CHECK(!protocol.GetStatus().dialogueHeld);
            CHECK(protocol.GetStatus().sceneHandle == handle);
            CHECK(runtime.sceneSpeed == 0.0F);
            const auto photoCtx = Context{ .playerStable = false, .photoMode = true };
            for (int i = 0; i < 4; ++i) {
                protocol.Interrupt(InterruptReason::PhotoMode);
                protocol.Tick(photoCtx);
            }
            CHECK(runtime.speedChanges.size() == 1);
            protocol.Tick(Ctx(2.0));
            CHECK(!protocol.GetStatus().photoModeHeld);
            CHECK(runtime.sceneSpeed == 0.85F);
            CHECK(runtime.speedChanges.size() == 2);
            CHECK(protocol.GetStatus().sceneHandle == handle);
        }

        // Active carry hold freezes in Photo Mode and resumes carrying on exit.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            CHECK(protocol.ToggleHelmetHold());
            const auto handle = protocol.GetStatus().helmetHoldSceneHandle;
            protocol.OnCue(handle, "suitprotocol.stow.suspend");
            protocol.OnCue(handle, "suitprotocol.hold.enter");
            protocol.Interrupt(InterruptReason::PhotoMode);
            CHECK(protocol.GetStatus().photoModeHeld);
            CHECK(protocol.GetStatus().helmetHoldSceneHandle == handle);
            CHECK(protocol.GetStatus().holdingHelmet);
            CHECK(!runtime.stowedHelmetVisible);
            CHECK(runtime.sceneSpeed == 0.0F);
            protocol.Tick(Context{ .playerStable = false, .photoMode = true });
            CHECK(protocol.GetStatus().photoModeHeld);
            protocol.Tick(Ctx(3.0));
            CHECK(!protocol.GetStatus().photoModeHeld);
            CHECK(runtime.sceneSpeed == 1.0F);
            CHECK(protocol.GetStatus().helmetHoldSceneHandle == handle);
            CHECK(protocol.GetStatus().holdingHelmet);
        }

        // Overlapping dialogue + photo mode stays paused until both end.
        {
            FakeRuntime runtime;
            Protocol protocol{ runtime };
            const auto handle = StartHeldRemoval(protocol);
            protocol.Interrupt(InterruptReason::Dialogue);
            CHECK(protocol.GetStatus().dialogueHeld);
            CHECK(!protocol.GetStatus().photoModeHeld);
            protocol.Interrupt(InterruptReason::PhotoMode);
            CHECK(protocol.GetStatus().dialogueHeld);
            CHECK(protocol.GetStatus().photoModeHeld);
            CHECK(runtime.speedChanges.size() == 1);
            // Exit photo mode while still in dialogue: remain paused.
            protocol.Tick(Context{ .playerStable = false, .dialogue = true, .photoMode = false });
            CHECK(protocol.GetStatus().dialogueHeld);
            CHECK(!protocol.GetStatus().photoModeHeld);
            CHECK(runtime.sceneSpeed == 0.0F);
            CHECK(runtime.speedChanges.size() == 1);
            // Exit dialogue: now resume.
            protocol.Tick(Ctx(4.0));
            CHECK(!protocol.GetStatus().dialogueHeld);
            CHECK(!protocol.GetStatus().photoModeHeld);
            CHECK(runtime.sceneSpeed == 1.0F);
            CHECK(protocol.GetStatus().sceneHandle == handle);
        }

        // Hard blockers and load reset still cancel/clear Photo Mode pauses cleanly.
        {
            FakeRuntime runtime;
            Protocol protocol{ runtime };
            const auto handle = StartHeldRemoval(protocol);
            protocol.Interrupt(InterruptReason::PhotoMode);
            CHECK(protocol.GetStatus().photoModeHeld);
            protocol.Interrupt(InterruptReason::Combat);
            CHECK(!protocol.GetStatus().photoModeHeld);
            CHECK(!protocol.GetStatus().active);
            CHECK(runtime.stowedHelmetVisible);
            protocol.OnSceneEnd(handle, true);
            protocol.Tick(Ctx(5.0));
            CHECK(runtime.speedChanges.size() == 1);
        }
        {
            FakeRuntime runtime;
            Protocol protocol{ runtime };
            const auto handle = StartHeldRemoval(protocol);
            protocol.Interrupt(InterruptReason::PhotoMode);
            runtime.events.clear();
            protocol.ResetForLoad();
            protocol.OnSceneEnd(handle, true);
            CHECK(runtime.events.empty());
            CHECK(!protocol.GetStatus().photoModeHeld);
        }
        // Failed pause/resume settles safely.
        {
            for (const bool failPause : { false, true }) {
                FakeRuntime runtime;
                Protocol protocol{ runtime };
                StartHeldRemoval(protocol);
                runtime.failSpeedChange = failPause;
                protocol.Interrupt(InterruptReason::PhotoMode);
                if (!failPause) {
                    CHECK(protocol.GetStatus().photoModeHeld);
                    runtime.failSpeedChange = true;
                    protocol.Tick(Ctx(2.0));
                }
                CHECK(!protocol.GetStatus().photoModeHeld);
                CHECK(!protocol.GetStatus().active);
                CHECK(runtime.stowedHelmetVisible);
            }
        }
    }

    TEST(TestSeamlessEquipCancelWindows)
    {
        // E1: pre-pickup (carrier still on Hip) -> clean stop, audio stopped, helmet stays on hip.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowRedirect = true;
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            CHECK(handle != 0 && protocol.GetStatus().carrier == HelmetCarrier::Hip);

            runtime.events.clear();
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            CHECK(!protocol.GetStatus().active);
            CHECK(protocol.GetStatus().stable == TargetState::Unsealed);
            CHECK(runtime.redirects.empty());
            CHECK(runtime.audioStops > 0);
            CHECK(Contains(runtime.events, "scene:stop"));
            CHECK(runtime.stowedHelmetVisible);
        }

        // E2a/E2b: helmet in Hand after stow.suspend -> LowerToStow in-session (zero hip snap, same handle).
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowRedirect = true;
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            protocol.OnCue(handle, "suitprotocol.stow.suspend");
            CHECK(protocol.GetStatus().carrier == HelmetCarrier::Hand);
            CHECK(!runtime.stowedHelmetVisible);

            runtime.events.clear();
            runtime.nodeTransitionState = NodeTransitionState::Pending;
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            const auto redirected = protocol.GetStatus();
            CHECK(redirected.active && redirected.sceneHandle == handle);
            CHECK(redirected.phase == Phase::Unsealing);
            CHECK(redirected.desired == TargetState::Unsealed);
            CHECK(redirected.carrier == HelmetCarrier::Hand);
            CHECK(redirected.redirecting);
            CHECK(!runtime.stowedHelmetVisible); // Never teleports back to hip!
            CHECK(!Contains(runtime.events, "scene:stop"));
            CHECK(runtime.redirects.size() == 1);
            CHECK(runtime.redirects[0].plan.kind == RedirectKind::LowerToStow);

            // Stale cues from the outgoing equip clip are ignored until OnNodeTransition.
            protocol.OnCue(handle, "suitprotocol.helmet.show_head");
            CHECK(!runtime.visualSealed);

            protocol.OnNodeTransition(handle);
            CHECK(!protocol.GetStatus().redirecting);
            protocol.OnCue(handle, "suitprotocol.stow.handoff");
            CHECK(runtime.stowedHelmetVisible);
            CHECK(protocol.GetStatus().carrier == HelmetCarrier::Hip);
            protocol.OnSceneEnd(handle, true);
            CHECK(!protocol.GetStatus().active);
            CHECK(protocol.GetStatus().stable == TargetState::Unsealed);
            CHECK(runtime.stowedHelmetVisible && !runtime.visualSealed);
        }

        // E2c: seating micro-buffer (hair.fade_out / helmet.fade_out -> seat.settled).
        for (const char* lockCue : { "suitprotocol.hair.fade_out", "suitprotocol.helmet.fade_out" }) {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowRedirect = true;
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            protocol.OnCue(handle, "suitprotocol.stow.suspend");
            protocol.OnCue(handle, lockCue);
            CHECK(protocol.GetStatus().commitLocked);

            // Press Unequip during seating overlap -> buffers and speeds up 1.25x, does not redirect yet.
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            CHECK(protocol.GetStatus().desired == TargetState::Unsealed);
            CHECK(runtime.redirects.empty());
            CHECK(runtime.sceneSpeed == 1.25F);

            // Toggling back to Sealed before seat.settled cancels the buffer and restores 1.0x.
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            CHECK(protocol.GetStatus().desired == TargetState::Sealed);
            CHECK(runtime.sceneSpeed == 1.0F);

            // Press Unequip again, then complete seating -> seat.settled flushes FastRemoveFromHead!
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            CHECK(runtime.sceneSpeed == 1.25F);
            protocol.OnCue(handle, "suitprotocol.helmet.show_head");
            protocol.OnCue(handle, "suitprotocol.transition.commit");
            CHECK(runtime.redirects.empty());
            protocol.OnCue(handle, "suitprotocol.seat.settled");
            CHECK(!protocol.GetStatus().commitLocked);
            CHECK(runtime.redirects.size() == 1);
            CHECK(runtime.redirects[0].handle == handle);
            CHECK(runtime.redirects[0].plan.kind == RedirectKind::FastRemoveFromHead);
            CHECK(protocol.GetStatus().phase == Phase::Unsealing);
            CHECK(!protocol.GetStatus().committed);
            CHECK(protocol.GetStatus().carrier == HelmetCarrier::Head);
        }

        // E3: post-seat follow-through (after seat.settled) -> immediate FastRemoveFromHead.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowRedirect = true;
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            protocol.OnCue(handle, "suitprotocol.stow.suspend");
            protocol.OnCue(handle, "suitprotocol.hair.fade_out");
            protocol.OnCue(handle, "suitprotocol.helmet.show_head");
            protocol.OnCue(handle, "suitprotocol.transition.commit");
            protocol.OnCue(handle, "suitprotocol.seat.settled");
            CHECK(protocol.GetStatus().carrier == HelmetCarrier::Head && !protocol.GetStatus().commitLocked);

            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            CHECK(runtime.redirects.size() == 1);
            CHECK(runtime.redirects[0].plan.kind == RedirectKind::FastRemoveFromHead);
            CHECK(protocol.GetStatus().sceneHandle == handle);
            CHECK(protocol.GetStatus().phase == Phase::Unsealing);
            CHECK(!protocol.GetStatus().committed);
        }
    }

    TEST(TestSeamlessRemoveCancelWindows)
    {
        // U1: pre-unseal (carrier still on Head) -> clean stop, audio stopped, helmet stays on head.
        {
            auto [runtime, protocol] = Rig{ TargetState::Sealed };
            runtime.allowRedirect = true;
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            CHECK(handle != 0 && protocol.GetStatus().carrier == HelmetCarrier::Head);

            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            CHECK(!protocol.GetStatus().active);
            CHECK(protocol.GetStatus().stable == TargetState::Sealed);
            CHECK(runtime.redirects.empty());
            CHECK(runtime.audioStops > 0);
            CHECK(runtime.visualSealed && !runtime.stowedHelmetVisible);
        }

        // U2 (mid-lowering), U3 (waist hold), U4 (mid-stow) -> RaiseFromHand in-session (zero hip snap!).
        for (int stage = 0; stage < 3; ++stage) {
            auto [runtime, protocol] = Rig{ TargetState::Sealed };
            runtime.allowRedirect = true;
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            protocol.OnCue(handle, "suitprotocol.helmet.hide_head");
            protocol.OnCue(handle, "suitprotocol.transition.commit");
            if (stage >= 1) protocol.OnCue(handle, "suitprotocol.hold.enter");
            if (stage >= 2) protocol.OnCue(handle, "suitprotocol.hold.exit");
            CHECK(protocol.GetStatus().carrier == HelmetCarrier::Hand);
            CHECK(!runtime.stowedHelmetVisible);

            runtime.events.clear();
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            CHECK(protocol.GetStatus().active && protocol.GetStatus().sceneHandle == handle);
            CHECK(protocol.GetStatus().phase == Phase::Sealing);
            CHECK(!runtime.stowedHelmetVisible);
            CHECK(!Contains(runtime.events, "scene:stop"));
            CHECK(runtime.redirects.size() == 1);
            CHECK(runtime.redirects[0].plan.kind == RedirectKind::RaiseFromHand);
            CHECK(!runtime.redirects[0].plan.urgent);
        }

        // U5: post-stow.handoff (carrier on Hip) -> QuickPickupFromHip in-session.
        {
            auto [runtime, protocol] = Rig{ TargetState::Sealed };
            runtime.allowRedirect = true;
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            protocol.OnCue(handle, "suitprotocol.helmet.hide_head");
            protocol.OnCue(handle, "suitprotocol.transition.commit");
            protocol.OnCue(handle, "suitprotocol.hold.enter");
            protocol.OnCue(handle, "suitprotocol.hold.exit");
            protocol.OnCue(handle, "suitprotocol.stow.handoff");
            CHECK(protocol.GetStatus().carrier == HelmetCarrier::Hip);
            CHECK(runtime.stowedHelmetVisible);

            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            CHECK(protocol.GetStatus().active && protocol.GetStatus().sceneHandle == handle);
            CHECK(protocol.GetStatus().phase == Phase::Sealing);
            CHECK(runtime.redirects.size() == 1);
            CHECK(runtime.redirects[0].plan.kind == RedirectKind::QuickPickupFromHip);
        }
    }

    TEST(TestSeamlessHelmetHoldAndUrgentAbort)
    {
        // Standalone ToggleHelmetHold: cancel during pickup (after stow.suspend) -> LowerToStow.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowRedirect = true;
            CHECK(protocol.ToggleHelmetHold());
            const auto handle = protocol.GetStatus().helmetHoldSceneHandle;
            protocol.OnCue(handle, "suitprotocol.stow.suspend");
            CHECK(protocol.GetStatus().carrier == HelmetCarrier::Hand);
            CHECK(!protocol.GetStatus().holdingHelmet);

            CHECK(protocol.ToggleHelmetHold());
            CHECK(protocol.GetStatus().helmetHoldSceneHandle == handle);
            CHECK(protocol.GetStatus().helmetHoldReleasing);
            CHECK(runtime.redirects.size() == 1);
            CHECK(runtime.redirects[0].plan.kind == RedirectKind::LowerToStow);
            CHECK(!runtime.stowedHelmetVisible);
        }

        // Standalone ToggleHelmetHold: Equip while helmet is in Hand promotes live handle via RaiseFromHand.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowRedirect = true;
            CHECK(protocol.ToggleHelmetHold());
            const auto handle = protocol.GetStatus().helmetHoldSceneHandle;
            protocol.OnCue(handle, "suitprotocol.stow.suspend");
            protocol.OnCue(handle, "suitprotocol.hold.enter");

            runtime.events.clear();
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            const auto status = protocol.GetStatus();
            CHECK(status.helmetHoldSceneHandle == 0);
            CHECK(status.active && status.sceneHandle == handle);
            CHECK(status.phase == Phase::Sealing);
            CHECK(!runtime.stowedHelmetVisible);
            CHECK(!Contains(runtime.events, "scene:stop"));
            CHECK(runtime.redirects.size() == 1);
            CHECK(runtime.redirects[0].plan.kind == RedirectKind::RaiseFromHand);
        }

        // Standalone ToggleHelmetHold: Equip after stow.handoff promotes via QuickPickupFromHip.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowRedirect = true;
            CHECK(protocol.ToggleHelmetHold());
            const auto handle = protocol.GetStatus().helmetHoldSceneHandle;
            protocol.OnCue(handle, "suitprotocol.stow.suspend");
            protocol.OnCue(handle, "suitprotocol.hold.enter");
            CHECK(protocol.ToggleHelmetHold());
            protocol.OnNodeTransition(handle);
            protocol.OnCue(handle, "suitprotocol.hold.exit");
            protocol.OnCue(handle, "suitprotocol.stow.handoff");

            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            CHECK(protocol.GetStatus().sceneHandle == handle);
            CHECK(runtime.redirects.size() == 1);
            CHECK(runtime.redirects[0].plan.kind == RedirectKind::QuickPickupFromHip);
        }

        // Urgent vacuum AbortUnseal while helmet is in Hand -> urgent RaiseFromHand (no hip snap!).
        {
            auto [runtime, protocol] = Rig{ TargetState::Sealed };
            runtime.allowRedirect = true;
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            protocol.OnCue(handle, "suitprotocol.helmet.hide_head");
            protocol.OnCue(handle, "suitprotocol.transition.commit");

            protocol.AbortUnseal();
            CHECK(protocol.GetStatus().active && protocol.GetStatus().sceneHandle == handle);
            CHECK(protocol.GetStatus().phase == Phase::Sealing);
            CHECK(!runtime.stowedHelmetVisible);
            CHECK(runtime.redirects.size() == 1);
            CHECK(runtime.redirects[0].plan.kind == RedirectKind::RaiseFromHand);
            CHECK(runtime.redirects[0].plan.urgent);
        }

        // Hard gameplay interrupt (WeaponDrawn) still aborts immediately and stops audio.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowRedirect = true;
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            protocol.OnCue(handle, "suitprotocol.stow.suspend");
            runtime.audioStops = 0;
            protocol.Interrupt(InterruptReason::WeaponDrawn);
            CHECK(!protocol.GetStatus().active);
            CHECK(runtime.audioStops > 0);
            CHECK(runtime.stowedHelmetVisible);
        }
    }

    TEST(TestRapidTapCoalescingAndPendingRecovery)
    {
        // Spam taps during redirectInFlight coalesce to latest intent and flush on OnNodeTransition.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowRedirect = true;
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            protocol.OnCue(handle, "suitprotocol.stow.suspend");

            runtime.nodeTransitionState = NodeTransitionState::Pending;
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            CHECK(runtime.redirects.size() == 1);
            CHECK(protocol.GetStatus().redirecting);

            // Rapidly tap Equip -> Unequip -> Equip while redirect #1 is still preparing.
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            CHECK(protocol.GetStatus().desired == TargetState::Sealed);
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            CHECK(protocol.GetStatus().desired == TargetState::Unsealed);
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            CHECK(protocol.GetStatus().desired == TargetState::Sealed);
            CHECK(runtime.redirects.size() == 1); // Only 1 redirect dispatched so far.

            // OnNodeTransition finishes redirect #1 -> flushes latest intent (Sealed -> RaiseFromHand).
            protocol.OnNodeTransition(handle);
            CHECK(runtime.redirects.size() == 2);
            CHECK(runtime.redirects[1].plan.kind == RedirectKind::RaiseFromHand);
            CHECK(protocol.GetStatus().phase == Phase::Sealing);
            CHECK(protocol.GetStatus().redirecting);
        }

        // Async refusal recovery: when ReplaceNode fails after being accepted (PollNodeTransition -> Failed),
        // Protocol rolls back to pre-redirect state, stops the resumed old scene, and preserves latest intent.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowRedirect = true;
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            protocol.OnCue(handle, "suitprotocol.stow.suspend");

            runtime.nodeTransitionState = NodeTransitionState::Pending;
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            CHECK(runtime.redirects.size() == 1);

            protocol.Tick(Ctx(1.1));
            CHECK(protocol.GetStatus().redirecting);
            CHECK(runtime.redirects.size() == 1);

            runtime.nodeTransitionState = NodeTransitionState::Failed;
            runtime.events.clear();
            protocol.Tick(Ctx(1.2));
            CHECK(Contains(runtime.events, "scene:stop"));
            CHECK(!protocol.GetStatus().redirecting);
            CHECK(protocol.GetStatus().desired == TargetState::Sealed);
            // Fresh Seal starts immediately because latest buffered intent was Sealed.
            CHECK(protocol.GetStatus().active && protocol.GetStatus().sceneHandle != handle);
            CHECK(protocol.GetStatus().phase == Phase::Sealing);
        }
    }

    TEST(TestBeltTetherLayoutAndCollarLock)
    {
        auto det3 = [](const std::array<float, 9>& r) {
            return r[0] * (r[4] * r[8] - r[5] * r[7]) - r[1] * (r[3] * r[8] - r[5] * r[6]) +
                   r[2] * (r[3] * r[7] - r[4] * r[6]);
        };

        // 1. Constellation baseline layout produces proper SO(3) transforms and locks chin collar inside carabiner basket.
        const SuitHipProfile constellation{ .beltRadius = 0.183F, .upperHipRadius = 0.176F, .lowerHipRadius = 0.165F, .measured = true };
        Grip::HelmetProfile helmet{};
        helmet.halfWidthX = 0.122;
        helmet.halfDepthY = 0.157;
        helmet.collarHookPoint = { -0.041, 0.088, 0.006 };
        helmet.collarRimOut = { -0.42261826, 0.90630779, 0.0 };
        helmet.collarOuterRadius = 0.112;
        helmet.hasCollarHook = true;

        const auto layout = SolveBeltTetherLayout(constellation, &helmet);
        CHECK(std::abs(det3(layout.anchorInHips.rotation) - 1.0F) < 1e-4F);
        CHECK(std::abs(det3(layout.helmetInPivot.rotation) - 1.0F) < 1e-4F);
        // Belt height is +34 mm above C_Hips (in C_Hips local, -X is actor +Z).
        CHECK(std::abs(layout.anchorInHips.translation[0] - (-0.034F)) < 1e-4F);
        // Collar hook point mapped by helmetInPivot lands right at the carabiner cradle (0.004, 0, -0.090).
        const auto& r = layout.helmetInPivot.rotation;
        const auto& t = layout.helmetInPivot.translation;
        const float hx = static_cast<float>(helmet.collarHookPoint[0]);
        const float hy = static_cast<float>(helmet.collarHookPoint[1]);
        const float hz = static_cast<float>(helmet.collarHookPoint[2]);
        const float cx = r[0] * hx + r[1] * hy + r[2] * hz + t[0];
        const float cy = r[3] * hx + r[4] * hy + r[5] * hz + t[1];
        const float cz = r[6] * hx + r[7] * hy + r[8] * hz + t[2];
        CHECK(std::abs(cx - 0.004F) < 1e-4F && std::abs(cy) < 1e-4F && std::abs(cz - (-0.090F)) < 1e-4F);

        // Even under large 5-DOF secondary swing + swivel, the collar hook stays mathematically locked
        // to the carabiner cradle position (0.000 mm drift).
        const TetherPose activePose{ 0.32F, -0.18F, 0.25F, 0.22F, -0.20F };
        const auto restHips = EvaluateTetheredHelmetInHips(layout, activePose.strapOutRad, activePose.strapTanRad, nullptr);
        const auto swingHips = EvaluateTetheredHelmetInHips(layout, activePose, nullptr);
        auto mapPt = [](const ModelPlacement& p, float x, float y, float z) {
            return std::array<float, 3>{
                p.rotation[0] * x + p.rotation[1] * y + p.rotation[2] * z + p.translation[0],
                p.rotation[3] * x + p.rotation[4] * y + p.rotation[5] * z + p.translation[1],
                p.rotation[6] * x + p.rotation[7] * y + p.rotation[8] * z + p.translation[2],
            };
        };
        const auto hRest = mapPt(restHips, hx, hy, hz);
        const auto hSwing = mapPt(swingHips, hx, hy, hz);
        CHECK(std::abs(hRest[0] - hSwing[0]) < 1e-4F &&
              std::abs(hRest[1] - hSwing[1]) < 1e-4F &&
              std::abs(hRest[2] - hSwing[2]) < 1e-4F);

        // Opposite rim on the left. Neither the clip nor the helmet is a
        // reflected mesh, and the collar stays locked even when twisted.
        for (const int angle : { -180, -47, 0, 90, 180 }) {
            auto left = layout;
            ApplyBeltFit(left, { { 22, -17, 8 }, true, angle, angle / 2 });
            const auto pivot = ComposePlacement(left.anchorInHips, BuildTetherPivotPlacement(
                left.pivotOriginInAnchor, activePose.strapOutRad, activePose.strapTanRad));
            const auto shell = EvaluateTetheredHelmetInHips(left, activePose, nullptr);
            const auto rim = mapPt(shell, -hx, hy, hz);
            const auto seat = mapPt(pivot, left.cradleInPivot[0], left.cradleInPivot[1], left.cradleInPivot[2]);
            for (int i = 0; i < 3; ++i) CHECK(std::abs(rim[i] - seat[i]) < 1e-5F);
            CHECK(std::abs(det3(left.anchorInHips.rotation) - 1.F) < 1e-5F);
            CHECK(std::abs(det3(shell.rotation) - 1.F) < 1e-5F);
            CHECK(shell.scale == 1.F && left.anchorInHips.scale == 1.F);
        }

        // 2. Wasp-waisted armored suits (hip wider than waist) increase pivot standoff & loaded rest angle.
        const SuitHipProfile varuun{ .beltRadius = 0.140F, .upperHipRadius = 0.167F, .lowerHipRadius = 0.160F, .measured = true };
        const auto varuunLayout = SolveBeltTetherLayout(varuun, &helmet);
        CHECK(varuunLayout.pivotOriginInAnchor[0] > layout.pivotOriginInAnchor[0]);
        CHECK(varuunLayout.loadedRestOutRad > layout.loadedRestOutRad);
        CHECK(varuunLayout.emptyRestOutRad < varuunLayout.loadedRestOutRad);

        // 3. Body morph weights expand heavy/muscular suits and slim thin suits within bounded margins.
        const auto heavySuit = ApplyBodyMorphToSuitProfile(constellation, { .thin = 0.0F, .muscular = 0.0F, .heavy = 1.0F });
        const auto thinSuit = ApplyBodyMorphToSuitProfile(constellation, { .thin = 1.0F, .muscular = 0.0F, .heavy = 0.0F });
        CHECK(heavySuit.beltRadius > constellation.beltRadius + 0.015F);
        CHECK(thinSuit.beltRadius < constellation.beltRadius - 0.004F);
    }

    TEST(TestTetherPendulumInwardClampGravityAndReset)
    {
        TetherPendulum pendulum;
        constexpr float kMinOut = 0.45F; // ~25.8 deg
        pendulum.Reset(kMinOut);
        // Upright anchor in world space: uOut = +X, uTan = +Y, uUp = +Z.
        constexpr std::array<float, 9> kUpright{ 1, 0, 0, 0, 1, 0, 0, 0, 1 };

        // Release kick swings both strap and secondary helmet hinge outward subtly then damps calmly back.
        pendulum.KickReleaseImpulse();
        float peakOut = kMinOut;
        float peakHelmOut = 0.0F;
        for (int i = 0; i < 240; ++i) {
            pendulum.Step(1.0F / 60.0F, kUpright, { 0.0F, 0.0F, 1.0F }, kMinOut, true);
            CHECK(pendulum.OutTiltRad() >= kMinOut - 1e-5F);
            peakOut = std::max(peakOut, pendulum.OutTiltRad());
            peakHelmOut = std::max(peakHelmOut, pendulum.Pose().helmOutRad);
        }
        CHECK(peakOut > kMinOut + 0.03F && peakOut < kMinOut + 0.22F);
        CHECK(peakHelmOut > 0.05F && peakHelmOut < 0.28F);
        CHECK(std::abs(pendulum.OutTiltRad() - kMinOut) < 0.02F);

        // Rapid yaw spinning produces restrained outward centrifugal lift without excessive swing.
        pendulum.Reset(kMinOut);
        float spinPeakOut = kMinOut;
        for (int i = 0; i < 45; ++i) {
            const float yaw = static_cast<float>(i) * (4.0F / 60.0F);
            const float c = std::cos(yaw), s = std::sin(yaw);
            const std::array<float, 9> rot{ c, -s, 0, s, c, 0, 0, 0, 1 };
            pendulum.Step(1.0F / 60.0F, rot, { 0.0F, 0.0F, 1.0F }, kMinOut, true);
            spinPeakOut = std::max(spinPeakOut, pendulum.OutTiltRad() + pendulum.Pose().helmOutRad);
        }
        CHECK(spinPeakOut > kMinOut + 0.06F && spinPeakOut < kMinOut + 0.65F);

        // Right-thigh rearward stride smoothly lifts the dynamic collision floor outward.
        pendulum.Reset(kMinOut);
        for (int i = 0; i < 20; ++i) {
            const float thigh = 0.45F * (static_cast<float>(i) / 19.0F);
            pendulum.Step(1.0F / 60.0F, kUpright, { 0.0F, 0.0F, 1.0F }, kMinOut, true, thigh);
        }
        CHECK(pendulum.OutTiltRad() > kMinOut + 0.05F && pendulum.OutTiltRad() < kMinOut + 0.25F);

        // Production profile stays calm under 2 mm 60 Hz idle jitter.
        pendulum.Reset(kMinOut);
        float jitterPeak = 0.0F;
        for (int i = 0; i < 60; ++i) {
            const float j = (i & 1) ? 0.002F : -0.002F;
            pendulum.Step(1.0F / 60.0F, kUpright, { j, -j, 1.0F }, kMinOut, true);
            jitterPeak = std::max(jitterPeak, std::abs(pendulum.TanSwayRad()) + std::abs(pendulum.Pose().helmTanRad));
        }
        CHECK(jitterPeak < 0.025F);

        // Strong outward acceleration pushes pendulum inward -> hard clamp must hold strictly >= kMinOut.
        pendulum.Reset(kMinOut);
        for (int i = 0; i < 60; ++i) {
            const float t = static_cast<float>(i) / 60.0F;
            const float x = 4.0F * t * t; // +8 m/s^2 along +uOut drives inward (-out) inertial torque
            pendulum.Step(1.0F / 60.0F, kUpright, { x, 0.0F, 1.0F }, kMinOut, true);
            CHECK(pendulum.OutTiltRad() >= kMinOut - 1e-5F);
        }

        // Large position jump (load/teleport) resets pendulum cleanly without flailing.
        pendulum.Step(1.0F / 60.0F, kUpright, { 50.0F, 0.0F, 1.0F }, kMinOut, true);
        CHECK(std::abs(pendulum.OutTiltRad() - kMinOut) < 1e-4F);
        CHECK(std::abs(pendulum.TanSwayRad()) < 1e-4F);
        CHECK(std::abs(pendulum.Pose().helmOutRad) < 1e-4F);
    }

    TEST(TestHelmetProfileExtractsChinCollarHook)
    {
        // Synthetic Constellation-like cylinder/dome cloud with bottom collar rim at Z = 0.002 m, R = 0.09..0.11 m.
        std::vector<std::array<float, 3>> verts;
        for (int iz = 0; iz <= 28; ++iz) {
            const float z = 0.002F + 0.010F * static_cast<float>(iz);
            const float rOuter = iz <= 2 ? 0.112F : (iz <= 20 ? 0.122F : 0.105F);
            for (int ia = 0; ia < 36; ++ia) {
                const float a = static_cast<float>(ia) * (2.0F * 3.14159265F / 36.0F);
                verts.push_back({ rOuter * std::cos(a), rOuter * std::sin(a), z });
                if (iz <= 2) verts.push_back({ 0.088F * std::cos(a), 0.088F * std::sin(a), z });
            }
        }
        Grip::GroundGeometryPart part{};
        part.hasBounds = true;
        part.boundCenter = { 0.0F, 0.0F, 0.142F };
        part.boundHalfExtents = { 0.122F, 0.122F, 0.140F };
        std::array<Grip::GroundGeometryPart, 1> parts{ part };
        std::array<std::vector<std::array<float, 3>>, 1> clouds{ std::move(verts) };
        const auto profile = Grip::MeasureHelmetProfileFromVertices(parts, clouds, nullptr);
        CHECK(profile.has_value());
        CHECK(profile->hasCollarHook);
        // Hook should sit at azimuth +115 deg, radius ~0.100 m, Z ~ 0.006 m.
        const double hookR = std::hypot(profile->collarHookPoint[0], profile->collarHookPoint[1]);
        CHECK(hookR > 0.092 && hookR < 0.108);
        CHECK(profile->collarHookPoint[0] < -0.030 && profile->collarHookPoint[1] > 0.080);
        CHECK(profile->collarHookPoint[2] > 0.003 && profile->collarHookPoint[2] < 0.015);
    }

    TEST(TestShippedBeltCarabinerNifAndMeshes)
    {
        auto readFile = [](const std::filesystem::path& path) -> std::vector<std::uint8_t> {
            std::ifstream in(path, std::ios::binary | std::ios::ate);
            if (!in) return {};
            const auto sz = in.tellg();
            if (sz <= 0) return {};
            std::vector<std::uint8_t> buf(static_cast<std::size_t>(sz));
            in.seekg(0);
            in.read(reinterpret_cast<char*>(buf.data()), sz);
            return in ? buf : std::vector<std::uint8_t>{};
        };

        const auto distRoot = std::filesystem::path{ "dist" };
        const auto nifBytes = readFile(distRoot / "Meshes/SuitProtocol/helmet_carabiner.nif");
        CHECK(!nifBytes.empty());

        const std::string_view nifText{ reinterpret_cast<const char*>(nifBytes.data()), nifBytes.size() };
        CHECK(nifText.find("TetherPivot") != std::string_view::npos);
        CHECK(nifText.find("MetalSteel02_Gray01.mat") != std::string_view::npos);
        CHECK(nifText.find("PlasticPlainMatte02_Black01.mat") != std::string_view::npos);
        CHECK(nifText.find("NAMetalGoldPattern01b.mat") != std::string_view::npos);

        // Verify TetherPivot is an articulated NiNode positioned at kBasePivotOrigin (0.012, 0, -0.015),
        // and no unused CarabinerGate NiNode remains in the scene graph.
        const auto container = Grip::Detail::ParseNifContainer(nifBytes, true, true);
        CHECK(container.has_value());
        bool foundPivotNode = false;
        bool foundGateNode = false;
        if (container) {
            for (std::uint32_t i = 0; i < container->blocks.size(); ++i) {
                if (container->BlockType(i) != "NiNode") continue;
                Grip::Detail::BinaryReader in{ container->blocks[i] };
                const auto nameIdx = in.Get<std::int32_t>();
                if (!in.ok || nameIdx < 0 || static_cast<std::size_t>(nameIdx) >= container->strings.size()) continue;
                const auto& nodeName = container->strings[static_cast<std::size_t>(nameIdx)];
                if (nodeName == "CarabinerGate") {
                    foundGateNode = true;
                    continue;
                }
                if (nodeName != "TetherPivot") continue;
                Grip::Detail::BinaryReader headerIn{ container->blocks[i] };
                Grip::Detail::NifRigidTransform xf{};
                CHECK(Grip::Detail::ReadAVObjectHeader(headerIn, &xf));
                CHECK(std::abs(xf.t[0] - 0.012F) < 1e-4F);
                CHECK(std::abs(xf.t[1]) < 1e-4F);
                CHECK(std::abs(xf.t[2] - (-0.015F)) < 1e-4F);
                foundPivotNode = true;
            }
        }
        CHECK(foundPivotNode);
        CHECK(!foundGateNode);

        // Optimized 4-draw-call topology (merged static belt clip + bail, webbing, carabiner body, gold gate).
        const auto parts = Grip::ParseGroundNifGeometry(nifBytes);
        CHECK(parts.size() == 4);
        bool skinned = false;
        const auto clouds = Grip::LoadGroundPartVertices(parts, [&](const std::string& rel) {
            return readFile(distRoot / rel);
        }, &skinned);
        CHECK(!skinned);
        CHECK(clouds.size() == 4);
        std::size_t totalVerts = 0;
        for (const auto& cloud : clouds) {
            CHECK(cloud.size() >= 16);
            totalVerts += cloud.size();
        }
        CHECK(totalVerts >= 300 && totalVerts <= 800);
    }

    TEST(TestHipFitInheritanceAndPersistence)
    {
        const auto file = FindProjectRoot() / "build" / "test-hip-fits.json";
        HipFits fits;
        const HipFitKey a{ "starfield.esm|1", "starfield.esm|2" }, b{ a.suit, "mod.esm|3" };
        const HipFit base{ { 7, -4, 1 } }, other{ { -500, 51, 500 }, true, -180, 45 };
        CHECK(fits.Resolve(a).scope == FitScope::Automatic);
        fits.Set(a, FitScope::Suit, base);
        CHECK(fits.Resolve(b).fit == base);
        fits.Set(b, FitScope::Pair, {});
        fits.Write(file);
        fits.Set(a, FitScope::Suit, other);
        fits.Write(file);
        const auto json = nlohmann::json::parse(std::ifstream(file));
        CHECK(json.at("suits").at(a.suit).at("") == other.mm);
        CHECK(json.at("clips").at(a.suit).at("").at("side") == "left");
        CHECK(json.at("clips").at(a.suit).at("").at("tilt") == other.helmetTiltDeg);
        CHECK(!json.at("clips").at(a.suit).contains(b.helmet));
        fits = HipFits::Read(file);
        CHECK(fits.Resolve(a).fit == other);
        CHECK(fits.Resolve({ "another.esm|1", b.helmet }).scope == FitScope::Automatic);
        CHECK(fits.Resolve(b).scope == FitScope::Pair);
        CHECK(fits.Resolve(b).fit == HipFit{});
        fits.Reset(b, FitScope::Pair);
        CHECK(fits.Resolve(b).fit == other);
        fits.Set(b, FitScope::Pair, base);
        fits.Reset(a, FitScope::Suit);
        CHECK(fits.Resolve(a).scope == FitScope::Automatic);
        CHECK(fits.Resolve(b).fit == base);
        fits.Reset(b, FitScope::Pair);
        fits.Write(file);
        CHECK(HipFits::Read(file).Empty());
        CHECK(!nlohmann::json::parse(std::ifstream(file)).contains("clips"));
        for (const auto* invalid : { R"({"side":"left","angle":181})", R"({"side":"right","angle":-181})",
                 R"({"side":"right","angle":1.5})", R"({"side":"center","angle":0})",
                 R"({"side":"left","angle":4294967296})", R"({"side":"left"})",
                 R"({"side":"left","angle":0,"tilt":91})", R"({"side":"left","angle":0,"tilt":-91})",
                 R"({"side":"left","angle":0,"tilt":"5"})" }) {
            auto bad = json;
            bad["clips"][a.suit][""] = nlohmann::json::parse(invalid);
            std::ofstream(file) << bad;
            bool rejected{};
            try { (void)HipFits::Read(file); } catch (const std::exception&) { rejected = true; }
            CHECK(rejected);
        }
        // Fits saved before helmet tilt existed still load, and tilt alone is worth saving.
        auto older = json;
        older["clips"][a.suit][""].erase("tilt");
        std::ofstream(file) << older;
        fits = HipFits::Read(file);
        CHECK((fits.Resolve(a).fit == HipFit{ other.mm, other.leftClip, other.clipAngleDeg }));
        const HipFit tilted{ .helmetTiltDeg = -90 };
        fits.Set(a, FitScope::Suit, tilted);
        fits.Write(file);
        CHECK(HipFits::Read(file).Resolve(a).fit == tilted);
        for (const auto* invalid : { "501", "-501", "1.5", "4294967296" }) {
            std::ofstream(file) << R"({"version":1,"suits":{"bad":{"":[1,2,)" << invalid << "]}}}";
            bool rejected{};
            try { (void)HipFits::Read(file); } catch (const std::exception&) { rejected = true; }
            CHECK(rejected);
        }
        std::filesystem::remove(file);
    }

    TEST(TestVanillaHipFits)
    {
        HipFitLibrary fits;
        CHECK(fits.Load(FindProjectRoot() / "dist/SFSE/Plugins/SuitProtocol", {}).empty());
        const auto ranger = fits.Resolve({ "starfield.esm|227CA0", "starfield.esm|1E2B17" });
        CHECK(ranger.fromAuthor && ranger.scope == FitScope::Suit && !ranger.CanReset());
        CHECK((ranger.fit == HipFit{ 14, 4, 10 }));

        const auto mercury = fits.Resolve({ "starfield.esm|1D0F96", "starfield.esm|257806" });
        CHECK(mercury.fromAuthor && mercury.scope == FitScope::Pair && !mercury.CanReset());
        CHECK((mercury.fit == HipFit{ 9, -5, 10 }));
        CHECK(fits.Resolve({ "starfield.esm|1D0F96", "starfield.esm|1E2B17" }).scope == FitScope::Automatic);
        CHECK(fits.Resolve({ "starfield.esm|1E2B18", "starfield.esm|1E2B17" }).scope == FitScope::Automatic);
    }

    TEST(TestPublishedAndPersonalHipFits)
    {
        namespace fs = std::filesystem;
        const auto root = FindProjectRoot() / "build" / ("test-hip-library-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        const auto data = root / "Data", user = root / "Documents";
        const auto base = data / "HipFits.json", packs = data / "HipFits";
        const auto legacy = user / "HipFits.json", custom = user / "HipFits_Custom.json";
        const HipFitKey a{ "starfield.esm|1E2B18", "starfield.esm|1E2B17" }, b{ a.suit, "other.esm|000123" };
        const HipFit suit{ { 1, 2, 3 } }, pair{ { 7, -4, 0 }, false, 15 }, changed{ { -125, 83, 51 }, true, -31 }, zero{};
        HipFitLibrary fits;
        CHECK(fits.Load(data, user).empty() && fits.Empty());
        HipFits published;
        published.Set(a, FitScope::Suit, suit);
        published.Write(base);
        HipFits pack;
        pack.Set(b, FitScope::Pair, pair);
        pack.Write(packs / "90-last.json");
        pack.Set(b, FitScope::Pair, changed);
        pack.Write(packs / "10-first.json");
        CHECK(fits.Load(data, user).empty() && !fits.Empty());
        CHECK(fits.Resolve(a).fromAuthor && !fits.Resolve(a).CanReset() && fits.Resolve(a).fit == suit);
        CHECK(fits.Resolve(b).fromAuthor && fits.Resolve(b).fit == pair);
        CHECK(!fs::exists(custom));

        // A personal suit default covers published pairs. A zero override
        // is meaningful, and removing it reveals the next applicable layer.
        fits.Save(a, FitScope::Suit, &changed);
        CHECK(fits.Resolve(b).fit == changed && fits.Resolve(b).CanReset());
        fits.Save(b, FitScope::Pair, &zero);
        CHECK(fits.Load(data, user).empty());
        CHECK(fits.Resolve(b).scope == FitScope::Pair && fits.Resolve(b).fit == zero);
        fits.Save(b, FitScope::Pair, nullptr);
        CHECK(fits.Resolve(b).fit == changed);
        fits.Save(a, FitScope::Suit, nullptr);
        CHECK(fits.Resolve(b).fit == pair && fits.Resolve(b).fromAuthor);
        CHECK(HipFits::Read(custom).Empty() && !fs::exists(legacy));
        CHECK(HipFits::Read(base).Resolve(a).fit == suit);
        CHECK(HipFits::Read(packs / "90-last.json").Resolve(b).fit == pair);

        // Existing Documents files are imported only while no custom file
        // exists. A reset must stay reset after restarting.
        fs::remove(custom);
        pack.Write(legacy);
        CHECK(fits.Load(data, user).empty() && fits.Resolve(b).fit == changed);
        CHECK(!fits.Resolve(b).fromAuthor && !fs::exists(custom));
        fits.Save(a, FitScope::Pair, &zero);
        CHECK(HipFits::Read(custom).Resolve(b).fit == changed);
        fits.Save(b, FitScope::Pair, nullptr);
        CHECK(fits.Load(data, user).empty() && fits.Resolve(b).fit == pair);
        CHECK(HipFits::Read(legacy).Resolve(b).fit == changed);

        // A broken pack cannot disable personal edits. A broken personal
        // file cannot be replaced by an edit or silently fall back to legacy.
        std::ofstream(packs / "90-last.json") << "bad";
        CHECK(fits.Load(data, user).size() == 1);
        CHECK(fits.Resolve(b).fromAuthor && fits.Resolve(b).fit == changed);
        fits.Save(a, FitScope::Pair, nullptr);
        CHECK(HipFits::Read(custom).Empty());
        std::ofstream(custom) << "bad";
        CHECK(fits.Load(data, user).size() == 2);
        CHECK(fits.Resolve(a).fromAuthor && fits.Resolve(a).fit == suit);
        bool rejected{};
        try { fits.Save(a, FitScope::Suit, &zero); } catch (const std::exception&) { rejected = true; }
        CHECK(rejected && fs::file_size(custom) == 3 && fits.Resolve(a).fit == suit);
        for (const auto& file : { custom, legacy, base, packs / "10-first.json", packs / "90-last.json",
                 packs, user, data, root }) fs::remove(file);
    }

    TEST(TestHelmetThumbnailCache)
    {
        using namespace Thumbnail;
        const auto key = Filename("mod.esm|001234", "helmets\\a.nif", false);
        CHECK(key == Filename("Mod.ESM|001234", "Helmets/A.nif", false));
        CHECK(key != Filename("other.esm|001234", "helmets/a.nif", false));
        CHECK(key != Filename("mod.esm|001234", "helmets/b.nif", false));
        CHECK(!key.empty() && Filename("mod.esm|001234", "helmets/a.nif", true).empty());
        CHECK(Filename({}, "a.nif", false).empty());
        CHECK(Filename("../a.esm|000123", "../a.nif", false).find_first_of("/\\") == std::string::npos);
        const auto first = Region(1680,1050,0);
        CHECK(first.left == 208 && first.top == 217 && first.side == 158);
        CHECK(Region(1920,1080,12).side == 0 && !Region(320,240,0).side);
        CHECK(Region(2560,1080,11).left == 1822);
        SuitProtocol::Fit::Panel panel{};
        CHECK(!panel.picker.Visible());
        panel.picker.open = true;
        CHECK(panel.picker.Visible()); // Empty rebuild grid.
        panel.picker.open = false;
        panel.picker.choices[0].label[0] = 'A';
        CHECK(panel.picker.Visible()); // Selected helmet card.
        panel.picker.open = true;
        panel.picker.pages = 1;
        for (unsigned i = 0; i < 12; ++i) {
            panel.picker.choices[i].label[0] = 'A';
            const auto layout = SuitProtocol::Fit::Layout(panel);
            CHECK(layout.rows * layout.columns >= i+1);
            for (unsigned slot = 0; slot <= i; ++slot) {
                const auto box = Region(1680,1050,slot,layout);
                CHECK(box.side && box.left + box.side < 1680 && box.top + box.side < 1050);
            }
            if (i == 1) {
                CHECK(layout.scale > 1.F && layout.rows == 1 && layout.columns == 2);
                CHECK(std::abs(layout.CenterX(0) + layout.CenterX(1) - 1920.F) < 0.001F);
            }
        }
        panel.picker.pages = 2;
        CHECK(SuitProtocol::Fit::Layout(panel).columns == 4);

        constexpr unsigned pitch = Size*4+32;
        std::vector<std::uint8_t> frame(Size*pitch, 19);
        CHECK(Pixels(frame,pitch,Size).empty());
        for (int y = 45; y < 115; ++y)
            for (int x = 45; x < 115; ++x)
                frame[y*pitch+x*4+2] = 235;
        const auto pixels = Pixels(frame,pitch,Size);
        CHECK(pixels.size() == Size*Size);
        CHECK(!pixels.empty() && pixels[80*Size+80] == 0xFF1313EB);
        CHECK(!pixels.empty() && (pixels[0] >> 24) == 0);
        CHECK(!pixels.empty() && (pixels[30*Size+30] >> 24) == 0);
        frame[(Size-3)*pitch+4*(Size-3)] = 255;
        CHECK(Pixels(frame,pitch,Size).empty());
        CHECK(Pixels(frame,pitch-50,Size).empty());
        const auto file = FindProjectRoot() / "build" / "test-helmet-thumbnail.dds";
        CHECK(Save(file,pixels) && Valid(file));
        CHECK(!Save(file,{}) && Valid(file));
        std::ofstream(file,std::ios::binary|std::ios::app) << "extra";
        CHECK(!Valid(file));
        CHECK(Save(file,pixels) && Valid(file));
        std::ofstream(file,std::ios::binary|std::ios::in|std::ios::out) << "bad!";
        CHECK(!Valid(file));
        std::ofstream(file) << "DDS ";
        CHECK(!Valid(file));
        // A Windows reader can temporarily prevent the rebuild from replacing the tile.
        {
            std::ifstream reader(file, std::ios::binary);
            CHECK(reader.is_open());
            std::jthread release([&reader] {
                std::this_thread::sleep_for(std::chrono::milliseconds(8));
                reader.close();
            });
            CHECK(Save(file,pixels) && Valid(file));
        }
        {
            std::ifstream reader(file, std::ios::binary);
            CHECK(reader.is_open());
            CHECK(!Save(file, pixels));
            CHECK(Valid(file) && !std::filesystem::exists(file.string() + ".tmp"));
        }
        std::filesystem::remove(file);
    }

    TEST(TestThumbnailWaitsForRenderingAndStablePage)
    {
        using namespace std::chrono_literals;
        const Thumbnail::Settle::Clock::time_point start{};
        Thumbnail::Settle wait;
        for (int i = 0; i < 12; ++i) CHECK(!wait.Ready(start + i * 10ms, false));
        CHECK(!wait.Ready(start + 499ms, false));
        CHECK(wait.Ready(start + 500ms, false));
        wait = {};
        for (int i = 0; i < 12; ++i) CHECK(!wait.Ready(start + i * 10ms, true));
        CHECK(wait.Ready(start + 250ms, true));
        wait = {};
        for (int i = 0; i < 11; ++i) CHECK(!wait.Ready(start + i * 50ms, true));
        CHECK(wait.Ready(start + 550ms, true));
    }

    TEST(TestHelmetThumbnailRebuild)
    {
        for (bool includeUnowned : {false, true}) {
            HelmetPicker picker(includeUnowned);
            for (unsigned i = 1; i <= 25; ++i) picker.Add(i, "Helmet", i < 15);
            picker.Finish(1);
            picker.StartRebuild();
            CHECK(picker.rebuilding && picker.page == 0);
            CHECK(picker.Count() == (includeUnowned ? 25 : 14));
            CHECK(picker.Request(HelmetPicker::Choose + 2, false) == -1);
            picker.Request(HelmetPicker::Next, false);
            CHECK(picker.page == 0);
            CHECK(picker.AdvanceRebuild() && picker.page == 1);
            if (includeUnowned) CHECK(picker.AdvanceRebuild() && picker.page == 2);
            CHECK(!picker.AdvanceRebuild() && !picker.rebuilding);
            picker.StartRebuild();
            picker.Request(HelmetPicker::Close, false);
            CHECK(!picker.open && !picker.rebuilding);
        }
        HelmetPicker empty;
        empty.StartRebuild();
        CHECK(!empty.rebuilding && empty.Index(0) == -1);
    }

    TEST(TestHelmetPicker)
    {
        auto populate = [](HelmetPicker& picker) {
            CHECK(picker.Add(50, "Equipped", true));
            CHECK(!picker.Add(50, "Duplicate", true));
            CHECK(!picker.Add(50, "Duplicate", false));
            picker.Add(60, "Z", true);
            for (unsigned i = 1; i <= 13; ++i) picker.Add(i, "Other", false);
            picker.Finish(50);
        };
        HelmetPicker inventory;
        CHECK(inventory.SelectedSlot() == -1);
        populate(inventory);
        CHECK(inventory.SelectedSlot() == 0);
        CHECK(inventory.IsEquipped() && inventory.SelectedForm() == 50 && !inventory.open);
        CHECK(!inventory.IncludesUnowned() && inventory.Count() == 2);
        CHECK(inventory.items[0].form == 50 && inventory.items[1].form == 60);
        inventory.Request(HelmetPicker::Open, true);
        CHECK(!inventory.open);
        inventory.Request(HelmetPicker::Open, false);
        inventory.Request(HelmetPicker::Next, false);
        CHECK(inventory.open && inventory.Pages() == 1 && inventory.page == 0);
        CHECK(inventory.Request(HelmetPicker::Choose + 1, false) == 1);
        CHECK(inventory.Request(HelmetPicker::Choose + 2, false) == -1);

        HelmetPicker picker(true);
        populate(picker);
        CHECK(picker.Count() == 15 && picker.items[1].form == 60 && !picker.items[2].owned);
        picker.Request(HelmetPicker::Open, false);
        CHECK(picker.Pages() == 2 && picker.Index(11) == 11);
        picker.Request(HelmetPicker::Next, false);
        picker.Request(HelmetPicker::Next, false);
        CHECK(picker.page == 1 && picker.Index(2) == 14 && picker.Index(3) == -1);
        CHECK(picker.SelectedSlot() == -1);
        CHECK(picker.Request(HelmetPicker::Choose + 1, false) == -1);
        CHECK(picker.Request(HelmetPicker::Choose + 13, false) == 13 && picker.selected == 0);
        picker.selected = 13;
        CHECK(!picker.IsEquipped());
        picker.Request(HelmetPicker::Close, false);
        CHECK(!picker.open && picker.selected == 13);
        picker.Request(HelmetPicker::Open, false);
        CHECK(picker.open && picker.page == 1);
        CHECK(picker.SelectedSlot() == 1);
    }

    TEST(TestHelmetPickerWithoutEquippedHelmet)
    {
        HelmetPicker empty;
        CHECK(!empty.Add(0, "Helmet", true));
        CHECK(!empty.Add(10, "Unowned", false));
        empty.Finish(0);
        CHECK(!empty.open && !empty.SelectedForm() && empty.SelectedSlot() == -1);
        CHECK(empty.Request(HelmetPicker::Open, false) == -1 && !empty.open);

        HelmetPicker picker(true);
        picker.Add(30, "Z", true);
        picker.Add(20, "A", true);
        for (unsigned i = 1; i <= 12; ++i) picker.Add(i, "Other", false);
        picker.Finish(0);
        CHECK(picker.open && !picker.SelectedForm() && picker.SelectedSlot() == -1);
        CHECK(picker.items[0].form == 20 && picker.items[1].form == 30 && !picker.items[2].owned);
        picker.Request(HelmetPicker::Next, false);
        CHECK(picker.page == 1 && picker.Request(HelmetPicker::Choose, false) == -1);
        picker.Request(HelmetPicker::Close, false);
        CHECK(!picker.open && !picker.SelectedForm());
        picker.Request(HelmetPicker::Open, false);
        CHECK(picker.open && picker.page == 0);
        const int first = picker.Request(HelmetPicker::Choose, false);
        CHECK(first == 0 && first != picker.selected && !picker.IsEquipped());
        // A failed attachment leaves no selection. A successful retry can use slot zero.
        CHECK(!picker.SelectedForm());
        picker.selected = first;
        picker.Request(HelmetPicker::Close, false);
        CHECK(picker.SelectedForm() == 20 && !picker.IsEquipped() && picker.SelectedSlot() == 0);
        picker.Request(HelmetPicker::Open, false);
        CHECK(picker.open && picker.SelectedForm() == 20);
    }

    TEST(TestHipPreviewMissingEquipment)
    {
        SuitProtocol::Fit::View view{};
        SuitProtocol::Fit::Panel panel{};
        HipPreviewPanel::NoSuit(view, panel, 12.F);
        CHECK(std::string_view(panel.status) == "Equip a spacesuit to adjust helmet fit.");
        CHECK(view.width > 0 && view.z > 14.F && !view.marker);
        CHECK(!panel.picker.Visible() && !*panel.controls[0].label);

        HelmetPicker picker;
        picker.Add(20, "Explorer", true);
        picker.Finish(0);
        picker.Request(HelmetPicker::Close, false);
        panel = {};
        HipPreviewPanel::ChooseHelmet(panel, picker, "Armada", {});
        CHECK(std::string_view(panel.subject) == "Armada");
        CHECK(panel.controls[0].enabled && panel.controls[0].primary == HelmetPicker::Open);
        CHECK(!*panel.controls[1].label && !picker.SelectedForm());
        picker.Request(panel.controls[0].primary, false);
        CHECK(picker.open && picker.Request(HelmetPicker::Choose, false) == 0);

        panel = {};
        HipPreviewPanel::ChooseHelmet(panel, HelmetPicker{}, "Armada", {});
        CHECK(!*panel.controls[0].label && *panel.status);
        CHECK(std::string_view(panel.help).find("Show unowned helmets") != std::string_view::npos);
    }

    TEST(TestHipFitAxes)
    {
        HipOffsets fit{};
        NudgeHipFit(fit, 1, 300);
        CHECK(fit[1] == 300);
        NudgeHipFit(fit, 1, std::numeric_limits<int>::max());
        CHECK(fit[1] == 500);
        NudgeHipFit(fit, 1, -1001);
        CHECK(fit[1] == -500);
        NudgeHipFit(fit, 1, 1);
        CHECK(fit[1] == -499);
        const auto up = HipOffsetCm(fit);
        CHECK(up[0] == 0 && up[1] == 0 && std::abs(up[2] + 49.9F) < 1e-5F);
        const auto forward = HipOffsetCm({ 10, 0, 0 });
        const auto outward = HipOffsetCm({ 0, 0, 10 });
        CHECK(forward[0] > 0 && forward[1] > 0 && outward[0] > 0 && outward[1] < 0);
        CHECK(std::abs(forward[0]*outward[0] + forward[1]*outward[1]) < 0.00001F);
    }

    TEST(TestHipDraftDragAndDiscard)
    {
        HipFitDraft edit;
        edit.Begin({ { 2, 4, 7 }, FitScope::Suit });
        for (int i = 0; i < 10; ++i) edit.Drag(0.1F, -0.2F, 1);
        CHECK(edit.Dirty());
        CHECK((edit.draft == HipFit{ 3, 2, 7 }));
        edit.Drag(1.F, 0, -0.5F);
        CHECK(edit.draft.mm[0] == 1);
        edit.Drag(100.F, -100.F, 0);
        CHECK((edit.draft == HipFit{ 251, -98, 7 }));
        edit.Drag(400.F, -500.F, 1);
        CHECK((edit.draft == HipFit{ 500, -500, 7 }));
        edit.Begin(edit.baseline);
        CHECK(!edit.Dirty());
        CHECK((edit.draft == HipFit{ 2, 4, 7 }));
        CHECK(edit.along == 0 && edit.height == 0);
    }

    TEST(TestBeltFitEditorCommands)
    {
        using namespace HipPreviewPanel;
        HipFitDraft edit;
        edit.Begin({ { { 7, 6, 5 } }, FitScope::Suit });
        Adjust(edit, ClipLeft, false);
        Adjust(edit, AngleMore, false);
        CHECK(!edit.Dirty());
        Adjust(edit, ClipLeft, true);
        Adjust(edit, ClipLeft, true);
        CHECK(edit.Dirty() && edit.draft.leftClip);
        Adjust(edit, ClipRight, true);
        CHECK(!edit.Dirty());
        Adjust(edit, AngleLess, true);
        CHECK(edit.Dirty() && edit.draft.clipAngleDeg == -1);
        Adjust(edit, AngleMore, true);
        CHECK(!edit.Dirty());
        edit.TurnClip(999);
        CHECK(edit.draft.clipAngleDeg == 180);
        edit.TurnClip(-999);
        CHECK(edit.draft.clipAngleDeg == -180);
        Adjust(edit, TiltMore, false);
        CHECK(edit.draft.helmetTiltDeg == 0);
        Adjust(edit, TiltMore, true);
        CHECK(edit.draft.helmetTiltDeg == 1);
        Adjust(edit, TiltLess, true);
        Adjust(edit, TiltLess, true);
        CHECK(edit.draft.helmetTiltDeg == -1);
        edit.TiltHelmet(-999);
        CHECK(edit.draft.helmetTiltDeg == -90);
        edit.TiltHelmet(999);
        CHECK(edit.draft.helmetTiltDeg == 90);
        Adjust(edit, ClipLeft, true);
        edit.Begin({ edit.draft, FitScope::Pair });
        Adjust(edit, Forward, false);
        CHECK((edit.draft == HipFit{ { 8, 6, 5 }, true, -180, 90 }));
        edit.Begin(edit.baseline);
        CHECK(!edit.Dirty() && edit.draft.mm[0] == 7);
    }

    TEST(TestBeltFitSideAndAngle)
    {
        SuitHipProfile shape{ .beltNormalAzRad = -1.08F, .beltNormalPitchRad = .07F };
        shape.beltSkinWeights = { .50F, 0.F, 0.F, 0.F, 0.F, .25F, .05F, .15F, .05F };
        const auto base = SolveBeltTetherLayout(shape, nullptr);
        constexpr HipOffsets mm{ 18, -9, 14 };
        const auto automatic = EvaluateHipPreview(base, {}, {}, nullptr);
        CHECK(automatic.clipInHips.translation == base.anchorInHips.translation);
        CHECK(automatic.clipInHips.rotation == base.anchorInHips.rotation);
        const auto right = EvaluateHipPreview(base, {}, { mm }, nullptr);
        const auto turned = EvaluateHipPreview(base, {}, { mm, false, 90 }, nullptr);
        CHECK(turned.clipInHips.translation == right.clipInHips.translation);
        // Yaw +90 about -X in hips space takes (x,y,z) to (x,z,-y).
        for (int i = 0; i < 3; ++i) {
            const auto& r = right.clipInHips.rotation;
            const auto& t = turned.clipInHips.rotation;
            CHECK(std::abs(r[i] - t[i]) < 1e-6F);
            CHECK(std::abs(r[6+i] - t[3+i]) < 1e-6F);
            CHECK(std::abs(r[3+i] + t[6+i]) < 1e-6F);
        }
        for (const int angle : { 0, -23, 90 }) {
            const auto left = EvaluateHipPreview(base, {}, { mm, true, angle }, nullptr);
            const auto opposite = EvaluateHipPreview(base, {}, { mm, false, angle }, nullptr);
            CHECK(left.clipInHips.translation[2] > 0 && opposite.clipInHips.translation[2] < 0);
            for (int i = 0; i < 3; ++i) {
                const float sign = i == 2 ? -1.F : 1.F;
                CHECK(left.clipInHips.translation[i] == sign * opposite.clipInHips.translation[i]);
                CHECK(std::abs(left.helmetInHips.translation[i] - sign * opposite.helmetInHips.translation[i]) < 1e-6F);
                // Clip outward and helmet forward should both face the mirrored direction.
                CHECK(left.clipInHips.rotation[3*i] == sign * opposite.clipInHips.rotation[3*i]);
                CHECK(std::abs(left.helmetInHips.rotation[3*i+1] - sign * opposite.helmetInHips.rotation[3*i+1]) < 1e-6F);
            }
        }
        // Tilt lifts the crown away from the suit however the clip is turned, moves only the
        // helmet, and mirrors with the clip side.
        const auto& belt = base.anchorInHips.rotation;
        const auto crownOut = [&](const HipPreviewPose& pose, float side) {
            const auto& h = pose.helmetInHips.rotation;
            return h[2] * belt[0] + h[5] * belt[3] + side * h[8] * belt[6];
        };
        for (const int angle : { 0, -23, 90, 180 }) {
            const auto level = EvaluateHipPreview(base, {}, { mm, false, angle }, nullptr);
            const auto up = EvaluateHipPreview(base, {}, { mm, false, angle, 25 }, nullptr);
            const auto left = EvaluateHipPreview(base, {}, { mm, true, angle, 25 }, nullptr);
            CHECK(up.clipInHips.translation == level.clipInHips.translation);
            CHECK(up.clipInHips.rotation == level.clipInHips.rotation);
            CHECK(up.pivotInClip.rotation == level.pivotInClip.rotation);
            CHECK(crownOut(up, 1.F) > crownOut(level, 1.F) + .05F);
            // Actor up is -X in hips space. Turned sideways or inward, the crown swings out more than up.
            if (std::abs(angle) < 90) CHECK(up.helmetInHips.rotation[2] < level.helmetInHips.rotation[2] - .05F);
            CHECK(std::abs(crownOut(up, 1.F) - crownOut(left, -1.F)) < 1e-5F);
            for (int i = 0; i < 3; ++i) {
                const float sign = i == 2 ? -1.F : 1.F;
                CHECK(std::abs(left.helmetInHips.translation[i] - sign * up.helmetInHips.translation[i]) < 1e-6F);
            }
        }
        auto mirrored = base;
        ApplyBeltFit(mirrored, { mm, true, 90 });
        CHECK(base.StrideBone() == BeltSkinBone::RThigh && mirrored.StrideBone() == BeltSkinBone::LThigh);
        CHECK(mirrored.beltSkinWeights[std::to_underlying(BeltSkinBone::LButt)] ==
              base.beltSkinWeights[std::to_underlying(BeltSkinBone::RButt)]);
        CHECK(mirrored.beltSkinWeights[std::to_underlying(BeltSkinBone::LThigh)] ==
              base.beltSkinWeights[std::to_underlying(BeltSkinBone::RThigh)]);
        auto normal = base;
        ApplyBeltFit(normal, { mm, false, 90 });
        CHECK(SolveBeltTetherReachDeltaActor(mirrored) == SolveBeltTetherReachDeltaActor(normal));
        CHECK((SolveBeltTetherReachDeltaActor(mirrored) != std::array<float, 3>{}));
    }

    TEST(TestHipOffsetMovesClipHelmetAndReachTogether)
    {
        auto layout = SolveBeltTetherLayout(SuitHipProfile{}, nullptr);
        const auto before = EvaluateTetheredHelmetInHips(layout, 0.2F, 0.1F, nullptr);
        ApplyHipOffset(layout.anchorInHips.translation, { 1.F, -2.F, 0.5F });
        const auto after = EvaluateTetheredHelmetInHips(layout, 0.2F, 0.1F, nullptr);
        const auto reach = SolveBeltTetherReachDeltaActor(layout);
        constexpr std::array hipDelta{ -0.005F, 0.02F, -0.01F };
        constexpr std::array actorDelta{ 0.01F, -0.02F, 0.005F };
        CHECK(before.rotation == after.rotation);
        for (std::size_t i = 0; i < 3; ++i) {
            CHECK(std::abs(after.translation[i] - before.translation[i] - hipDelta[i]) < 1e-5F);
            CHECK(std::abs(reach[i] - actorDelta[i]) < 1e-5F);
        }
    }

    TEST(TestBeltTetherReachDeltaActor)
    {
        // Constellation reference profile must produce exact zero delta.
        const auto refLayout = SolveBeltTetherLayout(SuitHipProfile{}, nullptr);
        const auto refDelta = SolveBeltTetherReachDeltaActor(refLayout);
        CHECK(std::abs(refDelta[0]) < 1e-5F && std::abs(refDelta[1]) < 1e-5F && std::abs(refDelta[2]) < 1e-5F);

        // Bulky spacesuit shifts the carabiner outward (+X) and rearward (-Y) along az = -55 deg.
        const SuitHipProfile bulky{ .beltRadius = 0.215F, .upperHipRadius = 0.220F, .lowerHipRadius = 0.210F, .measured = true };
        const auto bulkyDelta = SolveBeltTetherReachDeltaActor(SolveBeltTetherLayout(bulky, nullptr));
        const float bulkyLen = std::sqrt(bulkyDelta[0] * bulkyDelta[0] + bulkyDelta[1] * bulkyDelta[1] + bulkyDelta[2] * bulkyDelta[2]);
        CHECK(bulkyDelta[0] > 0.015F && bulkyDelta[1] < -0.020F);
        CHECK(bulkyLen > 0.028F && bulkyLen < 0.045F);

        // Extreme modded suit is safely clamped to <= 60 mm.
        const SuitHipProfile extreme{ .beltRadius = 0.340F, .upperHipRadius = 0.360F, .lowerHipRadius = 0.350F, .measured = true };
        const auto extremeDelta = SolveBeltTetherReachDeltaActor(SolveBeltTetherLayout(extreme, nullptr));
        const float extremeLen = std::sqrt(extremeDelta[0] * extremeDelta[0] + extremeDelta[1] * extremeDelta[1] + extremeDelta[2] * extremeDelta[2]);
        CHECK(extremeLen <= 0.0601F && extremeLen >= 0.0595F);

        // A helmet whose NIF collar hook sits at a shifted origin on a reference-sized suit must NOT
        // generate a spurious inward reach shift into the player's thigh.
        Grip::HelmetProfile shiftedHook{};
        shiftedHook.halfWidthX = 0.1220;
        shiftedHook.halfDepthY = 0.1567;
        shiftedHook.hasCollarHook = true;
        shiftedHook.collarHookPoint = { -0.095, 0.130, 0.045 };
        shiftedHook.collarRimOut = { -0.42261826, 0.90630779, 0.0 };
        const auto shiftedDelta = SolveBeltTetherReachDeltaActor(SolveBeltTetherLayout(SuitHipProfile{}, &shiftedHook));
        const float shiftedLen = std::sqrt(shiftedDelta[0] * shiftedDelta[0] + shiftedDelta[1] * shiftedDelta[1] + shiftedDelta[2] * shiftedDelta[2]);
        CHECK(shiftedLen < 1e-4F);

        // Ultra-slim suit inward reach pull stays safely clamped <= 35 mm.
        const SuitHipProfile ultraSlim{ .beltRadius = 0.105F, .upperHipRadius = 0.105F, .lowerHipRadius = 0.100F, .measured = true };
        const auto slimDelta = SolveBeltTetherReachDeltaActor(SolveBeltTetherLayout(ultraSlim, nullptr));
        const float slimLen = std::sqrt(slimDelta[0] * slimDelta[0] + slimDelta[1] * slimDelta[1] + slimDelta[2] * slimDelta[2]);
        CHECK(slimDelta[0] < -0.010F && slimDelta[1] > 0.015F);
        CHECK(slimLen <= 0.0351F && slimLen >= 0.0345F);
    }

    TEST(TestApplyTetherReachShiftPreservesBoneLengthsAndWristOrientation)
    {
        // Build a bent 2-bone right arm chain in R_Clavicle column-major local matrices:
        // R_Biceps at (0.18, 0, 0), R_Forearm +0.26 m down-rear, R_Wrist +0.25 m forward-down.
        auto makeColMat = [](const std::array<float, 9>& colR, const std::array<float, 3>& t) {
            std::array<float, 16> m{};
            m[0] = colR[0]; m[1] = colR[1]; m[2] = colR[2]; m[3] = 0.0F;
            m[4] = colR[3]; m[5] = colR[4]; m[6] = colR[5]; m[7] = 0.0F;
            m[8] = colR[6]; m[9] = colR[7]; m[10] = colR[8]; m[11] = 0.0F;
            m[12] = t[0];   m[13] = t[1];   m[14] = t[2];   m[15] = 1.0F;
            return m;
        };
        auto mulCol = [](const std::array<float, 16>& a, const std::array<float, 16>& b) {
            std::array<float, 16> out{};
            for (int c = 0; c < 4; ++c) {
                for (int r = 0; r < 4; ++r) {
                    float sum = 0.0F;
                    for (int k = 0; k < 4; ++k) sum += a[k * 4 + r] * b[c * 4 + k];
                    out[c * 4 + r] = sum;
                }
            }
            return out;
        };
        const std::array<float, 9> kEye{ 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        // 40-deg bend at elbow around Y so the arm is comfortably bent (reach ~0.82).
        const float ang = 0.70F;
        const float c = std::cos(ang), s = std::sin(ang);
        const std::array<float, 9> kBend{ c, 0, -s, 0, 1, 0, s, 0, c };

        auto mBiceps = makeColMat(kEye, { 0.18F, -0.02F, 0.03F });
        auto mForearm = makeColMat(kBend, { 0.0F, -0.08F, -0.25F });
        auto mWrist = makeColMat(kEye, { 0.04F, 0.05F, -0.24F });
        auto mCarrier = makeColMat(kEye, { 0.08F, 0.02F, -0.03F });

        std::array<float*, 4> slots{ mBiceps.data(), mForearm.data(), mWrist.data(), mCarrier.data() };
        const auto beforeW = mulCol(mulCol(mBiceps, mForearm), mWrist);

        // Zero shift / zero weight is an exact no-op.
        CHECK(!Grip::ApplyTetherReachShift(slots.data(), 4, { 0.0F, 0.0F, 0.0F }, 1.0F));
        CHECK(!Grip::ApplyTetherReachShift(slots.data(), 4, { 0.02F, -0.03F, 0.0F }, 0.0F));

        // Apply a 35 mm bulky-suit outward-rear shift at full weight.
        const std::array<float, 3> deltaActor{ 0.020F, -0.029F, 0.002F };
        CHECK(Grip::ApplyTetherReachShift(slots.data(), 4, deltaActor, 1.0F));

        const auto afterUpper = mBiceps;
        const auto afterLower = mulCol(afterUpper, mForearm);
        const auto afterW = mulCol(afterLower, mWrist);

        // Expected shift in R_Clavicle frame = R_clav_bind^T * deltaActor.
        const float expX = +0.98014398F * deltaActor[0] - 0.09204453F * deltaActor[1] + 0.17562900F * deltaActor[2];
        const float expY = +0.08894581F * deltaActor[0] + 0.99571123F * deltaActor[1] + 0.02545179F * deltaActor[2];
        const float expZ = -0.17721847F * deltaActor[0] - 0.00932495F * deltaActor[1] + 0.98412735F * deltaActor[2];
        CHECK(std::abs((afterW[12] - beforeW[12]) - expX) < 1e-4F);
        CHECK(std::abs((afterW[13] - beforeW[13]) - expY) < 1e-4F);
        CHECK(std::abs((afterW[14] - beforeW[14]) - expZ) < 1e-4F);

        // Wrist orientation must stay identical (0.000 mm palm slip on R_AnimObject1).
        for (int col = 0; col < 3; ++col) {
            for (int row = 0; row < 3; ++row) {
                CHECK(std::abs(afterW[col * 4 + row] - beforeW[col * 4 + row]) < 1e-4F);
            }
        }
        // R_AnimObject1 local transform must be untouched.
        CHECK(std::abs(mCarrier[12] - 0.08F) < 1e-6F && std::abs(mCarrier[13] - 0.02F) < 1e-6F && std::abs(mCarrier[14] + 0.03F) < 1e-6F);

        // Bone lengths must remain invariant.
        const auto dist3 = [](const std::array<float, 16>& a, const std::array<float, 16>& b) {
            return std::sqrt((a[12] - b[12]) * (a[12] - b[12]) + (a[13] - b[13]) * (a[13] - b[13]) + (a[14] - b[14]) * (a[14] - b[14]));
        };
        const float origA = std::sqrt(0.08F * 0.08F + 0.25F * 0.25F);
        const float origB = std::sqrt(0.04F * 0.04F + 0.05F * 0.05F + 0.24F * 0.24F);
        CHECK(std::abs(dist3(afterUpper, afterLower) - origA) < 1e-4F);
        CHECK(std::abs(dist3(afterLower, afterW) - origB) < 1e-4F);
    }

    TEST(TestLeftHandHelmetPose)
    {
        using namespace Grip;
        const auto library = nlohmann::json::parse(ProjectText("authoring/grip-library.json"));
        const auto motion = Prepare(library, "constellation-v1", {}, false);
        CHECK(motion);
        for (unsigned i = 0; i < kOutputBones; ++i) CHECK(library.at("output")[i] == Mirror::Joints[i]);
        using Matrix = std::array<float, 16>;
        constexpr auto count = Mirror::Joints.size();
        std::array<Matrix, count> pose{};
        std::array<float*, count> slots{};
        for (unsigned i = 0; i < count; ++i) {
            const float angle = .017F * (i + 1);
            const float s = std::sin(angle), c = std::cos(angle);
            pose[i] = { c, s, 0, 0, -s, c, 0, 0, 0, 0, 1, 0, .01F * i, .04F, .03F, 1 };
            slots[i] = pose[i].data();
        }
        const auto joint = [](std::string_view name) {
            const auto it = std::ranges::find(Mirror::Joints, name);
            CHECK(it != Mirror::Joints.end());
            return static_cast<unsigned>(it - Mirror::Joints.begin());
        };
        const auto world = [&](std::initializer_list<const char*> chain) {
            Matrix m{ 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };
            for (const auto* name : chain) {
                const auto& local = pose[joint(name)];
                Matrix product{};
                for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
                    for (int k = 0; k < 4; ++k) product[4*c+r] += m[4*k+r] * local[4*c+k];
                m = product;
            }
            return m;
        };
        const auto carry = Mirror::CarrySlots(slots.data());
        CHECK(carry[0] == slots[joint("R_Biceps")] && carry[3] == slots[joint("R_AnimObject1")]);
        for (int frame = kGripFirstFrame; frame <= kGripLastFrame; ++frame) {
            motion->Apply(float(frame) / kLibraryFps, slots.data(), kOutputBones);
            const auto before = pose;
            const auto right = world({ "C_Spine", "C_Spine1", "C_Spine2", "C_Chest",
                "R_Clavicle", "R_Biceps", "R_Forearm", "R_Wrist", "R_AnimObject1" });
            Mirror::Apply(slots.data(), count);
            const auto left = world({ "C_Spine", "C_Spine1", "C_Spine2", "C_Chest",
                "L_Clavicle", "L_Biceps", "L_Forearm", "L_Wrist", "L_AnimObject1" });
            for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r) {
                const float sign = (c == 0) != (r == 0) ? -1.F : 1.F;
                CHECK(std::abs(left[4*c+r] - sign * right[4*c+r]) < 1.e-5F);
            }
            CHECK(pose[joint("L_Index")][13] == -before[joint("R_Index")][13]);
            CHECK(pose[joint("R_Thumb2")][12] == before[joint("L_Thumb2")][12]);
            Mirror::Apply(slots.data(), count);
            CHECK(pose == before);
        }
        const auto before = pose;
        Mirror::Apply(slots.data(), count - 1);
        CHECK(pose == before);
        slots[joint("L_Wrist_Twist2")] = nullptr;
        Mirror::Apply(slots.data(), count);
        CHECK(pose[joint("R_Wrist_Twist2")] == before[joint("R_Wrist_Twist2")]);
    }

    TEST(TestBeltTetherReleaseDecomposeAndGravityDrop)
    {
        const auto layout = SolveBeltTetherLayout(SuitHipProfile{}, nullptr);
        constexpr float kDeg = 3.14159265F / 180.0F;
        // Include a non-trivial rotated HelmetModelFit to prove fit cancels identically.
        const float fAng = 0.35F;
        const HelmetModelFit fit{
            .id = "test-rot",
            .rotation = { std::cos(fAng), -std::sin(fAng), 0.0F, std::sin(fAng), std::cos(fAng), 0.0F, 0.0F, 0.0F, 1.0F },
            .translation = { 0.008F, -0.012F, 0.005F },
        };
        const TetherPose authored{
            .strapOutRad = 22.0F * kDeg,
            .strapTanRad = 38.0F * kDeg,
            .helmOutRad = 78.0F * kDeg,
            .helmTanRad = -20.0F * kDeg,
            .helmTwistRad = 25.0F * kDeg,
        };
        const auto exactInHips = EvaluateTetheredHelmetInHips(layout, authored, &fit);

        auto left = layout;
        ApplyBeltFit(left, { .leftClip = true });
        auto leftPose = authored;
        leftPose.strapTanRad *= -1.F;
        leftPose.helmTanRad *= -1.F;
        leftPose.helmTwistRad *= -1.F;
        const auto leftInHips = EvaluateTetheredHelmetInHips(left, leftPose, &fit);
        const auto catchPose = DecomposeBeltTetherRelease(left, leftInHips, &fit);
        CHECK(std::abs(catchPose.strapTanRad - leftPose.strapTanRad) < 1e-3F);
        CHECK(std::abs(catchPose.helmTanRad - leftPose.helmTanRad) < 1e-3F);
        CHECK(std::abs(catchPose.helmTwistRad - leftPose.helmTwistRad) < 1e-3F);
        for (float v : catchPose.residualOffsetInHips) CHECK(std::abs(v) < 1e-4F);
        TetherPendulum rightDrop, leftDrop;
        rightDrop.BeginReleaseDrop(authored.strapOutRad, authored.strapTanRad, authored.helmOutRad,
            authored.helmTanRad, authored.helmTwistRad);
        leftDrop.BeginReleaseDrop(leftPose.strapOutRad, leftPose.strapTanRad, leftPose.helmOutRad,
            leftPose.helmTanRad, leftPose.helmTwistRad, nullptr, true);
        CHECK(rightDrop.Velocity().strapTan == -leftDrop.Velocity().strapTan);
        CHECK(rightDrop.Velocity().helmTan == -leftDrop.Velocity().helmTan);
        CHECK(rightDrop.Velocity().helmTwist == -leftDrop.Velocity().helmTwist);
        rightDrop.SetDrivenStrap(.4F, 1.28F);
        leftDrop.SetDrivenStrap(.4F, -1.28F, true);
        CHECK(rightDrop.TanSwayRad() == -leftDrop.TanSwayRad());
        rightDrop.BeginEmptyRelease(.4F, rightDrop.TanSwayRad());
        leftDrop.BeginEmptyRelease(.4F, leftDrop.TanSwayRad(), true);
        CHECK(rightDrop.TanSwayRad() == -leftDrop.TanSwayRad());
        CHECK(rightDrop.Velocity().strapTan == -leftDrop.Velocity().strapTan);

        // Analytical Link 1 strap IK must recover exact swung strap angles with zero cradle gap.
        const auto solvedStrap = SolveBeltTetherStrapToHook(layout, exactInHips, &fit, layout.loadedRestOutRad);
        CHECK(solvedStrap.valid);
        CHECK(std::abs(solvedStrap.strapOutRad - authored.strapOutRad) < 1e-3F);
        CHECK(std::abs(solvedStrap.strapTanRad - authored.strapTanRad) < 1e-3F);
        CHECK(solvedStrap.cradleGapM < 1e-4F);

        // Exact 2-link decomposition recovers all 5 angles with zero residual offset.
        const auto decExact = DecomposeBeltTetherRelease(layout, exactInHips, &fit);
        CHECK(std::abs(decExact.strapOutRad - authored.strapOutRad) < 1e-3F);
        CHECK(std::abs(decExact.strapTanRad - authored.strapTanRad) < 1e-3F);
        CHECK(std::abs(decExact.helmOutRad - authored.helmOutRad) < 1e-3F);
        CHECK(std::abs(decExact.helmTanRad - authored.helmTanRad) < 1e-3F);
        CHECK(std::abs(decExact.helmTwistRad - authored.helmTwistRad) < 1e-3F);
        CHECK(std::abs(decExact.residualOffsetInHips[0]) < 1e-4F);
        CHECK(std::abs(decExact.residualOffsetInHips[1]) < 1e-4F);
        CHECK(std::abs(decExact.residualOffsetInHips[2]) < 1e-4F);

        // Live-spine offset: strap aims at shifted hook, and reconstructed handoff pose matches exactly.
        auto perturbedInHips = exactInHips;
        perturbedInHips.translation[0] += 0.014F;
        perturbedInHips.translation[1] -= 0.018F;
        perturbedInHips.translation[2] += 0.006F;
        const auto decPerturbed = DecomposeBeltTetherRelease(layout, perturbedInHips, &fit);
        const auto recon = EvaluateTetheredHelmetInHips(layout, TetherPose{
            .strapOutRad = decPerturbed.strapOutRad,
            .strapTanRad = decPerturbed.strapTanRad,
            .helmOutRad = decPerturbed.helmOutRad,
            .helmTanRad = decPerturbed.helmTanRad,
            .helmTwistRad = decPerturbed.helmTwistRad,
        }, &fit);
        for (int i = 0; i < 3; ++i) {
            CHECK(std::abs((recon.translation[i] + decPerturbed.residualOffsetInHips[i]) - perturbedInHips.translation[i]) < 1e-4F);
        }
        for (int i = 0; i < 9; ++i) {
            CHECK(std::abs(recon.rotation[i] - perturbedInHips.rotation[i]) < 2e-3F);
        }

        // Simulate coupled 2-link C1 velocity-inherited 1g gravity catch -> both strap & helmet must
        // swing smoothly back & down to rest without an unphysical slingshot spike or hip clipping.
        TetherPendulum pendulum;
        const TetherVelocity liveVel{ -0.28F, -2.85F, -3.70F, 0.78F, -1.25F };
        pendulum.BeginReleaseDrop(
            decExact.strapOutRad, decExact.strapTanRad, decExact.helmOutRad, decExact.helmTanRad, decExact.helmTwistRad,
            &liveVel);
        const std::array<float, 9> kUpright{ 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        float minOutSeen = 10.0F;
        for (int i = 0; i < 100; ++i) {
            pendulum.Step(1.0F / 60.0F, kUpright, { 0.0F, 0.0F, 1.0F }, layout.loadedRestOutRad, true);
            minOutSeen = std::min(minOutSeen, pendulum.Pose().helmOutRad);
            if (i == 5) {
                // Balanced 1g compound-pendulum drop: brisk mid-fall at 0.10 s without slingshot whip.
                CHECK(pendulum.Pose().strapTanRad < 28.0F * kDeg && pendulum.Pose().strapTanRad > 14.0F * kDeg);
                CHECK(pendulum.Pose().helmOutRad < 60.0F * kDeg && pendulum.Pose().helmOutRad > 40.0F * kDeg);
            }
            if (i == 42) {
                // Settled crisply within 0.72 s (no slow-creep tail or bouncy rebound).
                CHECK(std::abs(pendulum.Pose().helmOutRad) < 4.0F * kDeg);
                CHECK(std::abs(pendulum.Pose().strapTanRad) < 4.0F * kDeg);
            }
        }
        CHECK(minOutSeen >= -8.0F * kDeg);
        CHECK(std::abs(pendulum.Pose().strapOutRad - layout.loadedRestOutRad) < 3.0F * kDeg);
        CHECK(std::abs(pendulum.Pose().strapTanRad) < 3.0F * kDeg);
        CHECK(std::abs(pendulum.Pose().helmOutRad) < 4.0F * kDeg);
        CHECK(std::abs(pendulum.Pose().helmTanRad) < 3.0F * kDeg);
        CHECK(std::abs(pendulum.Pose().helmTwistRad) < 3.0F * kDeg);

        // Simulate unstow pull tracking followed by empty carabiner spring-back at unclip.
        pendulum.SetDrivenStrap(22.0F * kDeg, 38.0F * kDeg);
        CHECK(std::abs(pendulum.OutTiltRad() - 22.0F * kDeg) < 1e-4F);
        CHECK(std::abs(pendulum.TanSwayRad() - 38.0F * kDeg) < 1e-4F);
        pendulum.BeginEmptyRelease(pendulum.OutTiltRad(), pendulum.TanSwayRad());
        for (int i = 0; i < 48; ++i) {
            pendulum.Step(1.0F / 60.0F, kUpright, { 0.0F, 0.0F, 1.0F }, layout.emptyRestOutRad, false);
        }
        CHECK(std::abs(pendulum.OutTiltRad() - layout.emptyRestOutRad) < 2.0F * kDeg);
        CHECK(std::abs(pendulum.TanSwayRad()) < 2.0F * kDeg);
    }

    TEST(TestTetherPendulumOneGBaselineEquivalenceAndSanitization)
    {
        constexpr float kMinOut = 0.22F;
        constexpr float kDt = 1.0F / 60.0F;
        constexpr std::array<float, 9> kUpright{ 1, 0, 0, 0, 1, 0, 0, 0, 1 };

        TetherPendulum a, b;
        a.Reset(kMinOut);
        b.Reset(kMinOut);
        a.KickReleaseImpulse();
        b.KickReleaseImpulse();

        const TetherEnvironment explicitOneG{ .gravityG = 1.0F };
        for (int i = 0; i < 120; ++i) {
            const float t = static_cast<float>(i) * kDt;
            const float yaw = 0.8F * std::sin(1.7F * t);
            const float c = std::cos(yaw), s = std::sin(yaw);
            const std::array<float, 9> rot{ c, -s, 0, s, c, 0, 0, 0, 1 };
            const std::array<float, 3> pos{ 0.4F * std::sin(2.5F * t), 2.5F * t, 1.0F };
            const float thighR = std::max(0.0F, 0.35F * std::sin(5.0F * t));
            const float thighF = 0.30F * std::cos(5.0F * t);

            a.Step(kDt, rot, pos, kMinOut, true, thighR, {}, thighF);
            b.Step(kDt, rot, pos, kMinOut, true, thighR, {}, thighF, explicitOneG);

            const auto pa = a.Pose();
            const auto pb = b.Pose();
            CHECK(std::abs(pa.strapOutRad - pb.strapOutRad) < 1e-6F);
            CHECK(std::abs(pa.strapTanRad - pb.strapTanRad) < 1e-6F);
            CHECK(std::abs(pa.helmOutRad - pb.helmOutRad) < 1e-6F);
            CHECK(std::abs(pa.helmTanRad - pb.helmTanRad) < 1e-6F);
            CHECK(std::abs(pa.helmTwistRad - pb.helmTwistRad) < 1e-6F);
        }

        // Non-finite gravity sanitizes cleanly to finite 1g behavior.
        TetherPendulum badEnv;
        badEnv.Reset(kMinOut);
        badEnv.KickReleaseImpulse();
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const TetherEnvironment garbage{ .gravityG = nan };
        for (int i = 0; i < 30; ++i) {
            badEnv.Step(kDt, kUpright, { 0.0F, 0.0F, 1.0F }, kMinOut, true, 0.0F, {}, 0.0F, garbage);
        }
        const auto pBad = badEnv.Pose();
        CHECK(std::isfinite(pBad.strapOutRad) && pBad.strapOutRad >= kMinOut - 1e-5F);
        CHECK(std::isfinite(pBad.strapTanRad) && std::isfinite(pBad.helmOutRad));
        CHECK(std::isfinite(pBad.helmTanRad) && std::isfinite(pBad.helmTwistRad));
    }

    TEST(TestTetherPendulumZeroGWeightlessFloatAndHipClearance)
    {
        constexpr float kMinOut = 0.20F;
        constexpr float kDt = 1.0F / 60.0F;
        constexpr std::array<float, 9> kUpright{ 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        const TetherEnvironment zeroG{ .gravityG = 0.0F };

        // 1. Stationary zero-G: helmet floats weightlessly off the hip instead of hanging flat at 1g rest.
        TetherPendulum p;
        p.Reset(kMinOut);
        float maxStrapTanAbs = 0.0F;
        float maxHelmTwistAbs = 0.0F;
        for (int i = 0; i < 240; ++i) {
            p.Step(kDt, kUpright, { 0.0F, 0.0F, 1.0F }, kMinOut, true, 0.0F, {}, 0.0F, zeroG);
            CHECK(p.Pose().strapOutRad >= kMinOut - 1e-5F);
            maxStrapTanAbs = std::max(maxStrapTanAbs, std::abs(p.Pose().strapTanRad));
            maxHelmTwistAbs = std::max(maxHelmTwistAbs, std::abs(p.Pose().helmTwistRad));
        }
        CHECK(p.Pose().strapOutRad > kMinOut + 0.20F);
        CHECK(p.Pose().helmOutRad > 0.25F);
        CHECK(maxStrapTanAbs > 0.02F);
        CHECK(maxHelmTwistAbs > 0.02F);

        // 2. Zero-G release drop: floats buoyantly off-hip instead of dropping dead to 1g rest (helmOut ~ 0).
        constexpr float kDeg = 3.14159265F / 180.0F;
        TetherPendulum drop0g;
        drop0g.BeginReleaseDrop(22.0F * kDeg, 38.0F * kDeg, 78.0F * kDeg, -20.0F * kDeg, 25.0F * kDeg);
        for (int i = 0; i < 300; ++i) {
            drop0g.Step(kDt, kUpright, { 0.0F, 0.0F, 1.0F }, kMinOut, true, 0.0F, {}, 0.0F, zeroG);
            CHECK(drop0g.Pose().strapOutRad >= kMinOut - 1e-5F);
            CHECK(drop0g.Pose().helmOutRad >= -0.15F);
        }
        CHECK(drop0g.Pose().strapOutRad > kMinOut + 0.18F);
        CHECK(drop0g.Pose().helmOutRad > 0.20F);

        // 3. Strong inward inertial push in zero-G must still strictly respect hip clearance floor.
        TetherPendulum pushIn;
        pushIn.Reset(kMinOut);
        for (int i = 0; i < 90; ++i) {
            const float t = static_cast<float>(i) * kDt;
            const float x = 4.5F * t * t; // +9 m/s^2 outward accel pushes helmet inward toward hip
            pushIn.Step(kDt, kUpright, { x, 0.0F, 1.0F }, kMinOut, true, 0.0F, {}, 0.0F, zeroG);
            CHECK(pushIn.Pose().strapOutRad >= kMinOut - 1e-5F);
            CHECK(pushIn.Pose().helmOutRad >= -0.15F);
        }

        // 4. Zero-G rotational & tangential impulse produces free bounded 5-DOF drift.
        TetherPendulum drift;
        drift.Reset(kMinOut);
        float maxTan = 0.0F, maxTwist = 0.0F;
        for (int i = 0; i < 120; ++i) {
            const float t = static_cast<float>(i) * kDt;
            const float yaw = (i < 25) ? (2.2F * t) : (2.2F * 25.0F * kDt);
            const float c = std::cos(yaw), s = std::sin(yaw);
            const std::array<float, 9> rot{ c, -s, 0, s, c, 0, 0, 0, 1 };
            const float y = (i < 20) ? (3.0F * t * t) : (3.0F * (20.0F * kDt) * (2.0F * t - 20.0F * kDt));
            drift.Step(kDt, rot, { 0.0F, y, 1.0F }, kMinOut, true, 0.0F, {}, 0.0F, zeroG);
            maxTan = std::max(maxTan, std::abs(drift.Pose().strapTanRad) + std::abs(drift.Pose().helmTanRad));
            maxTwist = std::max(maxTwist, std::abs(drift.Pose().helmTwistRad));
            CHECK(std::abs(drift.Pose().strapTanRad) <= 45.0F * kDeg);
            CHECK(std::abs(drift.Pose().helmTanRad) <= 42.0F * kDeg);
            CHECK(std::abs(drift.Pose().helmTwistRad) <= 44.0F * kDeg);
        }
        CHECK(maxTan > 0.35F);
        CHECK(maxTwist > 0.10F);
    }

    TEST(TestTetherPendulumLowGVsHighGPhysics)
    {
        constexpr float kMinOut = 0.22F;
        constexpr float kDt = 1.0F / 60.0F;
        constexpr std::array<float, 9> kUpright{ 1, 0, 0, 0, 1, 0, 0, 0, 1 };

        auto runKick = [&](float gravityG) {
            TetherPendulum p;
            p.Reset(kMinOut);
            p.KickReleaseImpulse();
            struct Metrics
            {
                float peakHelmOut{};
                float peakStrapExcursion{};
                int frameOfPeak{};
                float residualAt1Sec{};
            } m{};
            const TetherEnvironment env{ .gravityG = gravityG };
            for (int i = 0; i < 180; ++i) {
                p.Step(kDt, kUpright, { 0.0F, 0.0F, 1.0F }, kMinOut, true, 0.0F, {}, 0.0F, env);
                CHECK(p.Pose().strapOutRad >= kMinOut - 1e-5F);
                if (p.Pose().helmOutRad > m.peakHelmOut) {
                    m.peakHelmOut = p.Pose().helmOutRad;
                    m.frameOfPeak = i;
                }
                m.peakStrapExcursion = std::max(m.peakStrapExcursion, p.Pose().strapOutRad - kMinOut);
                if (i == 60) {
                    m.residualAt1Sec = std::abs(p.Pose().helmOutRad) + std::abs(p.Pose().strapOutRad - kMinOut);
                }
            }
            return m;
        };

        const auto lunar = runKick(0.16F);
        const auto earth = runKick(1.00F);
        const auto highG = runKick(2.00F);

        // Low-G (0.16g) produces wider swing arc & slower period; high-G (2.0g) produces tighter hang & faster period.
        CHECK(lunar.peakHelmOut > earth.peakHelmOut * 1.25F);
        CHECK(earth.peakHelmOut > highG.peakHelmOut * 1.15F);
        CHECK(lunar.peakStrapExcursion > earth.peakStrapExcursion * 1.20F);
        CHECK(earth.peakStrapExcursion > highG.peakStrapExcursion * 1.15F);
        CHECK(lunar.frameOfPeak > earth.frameOfPeak);
        CHECK(earth.frameOfPeak > highG.frameOfPeak);
        CHECK(lunar.residualAt1Sec > highG.residualAt1Sec * 2.0F);

        // Forward run trail lean scales up in low-G and tightens in high-G (settled steady-state run).
        auto runForwardTrail = [&](float gravityG) {
            TetherPendulum p;
            p.Reset(kMinOut);
            const TetherEnvironment env{ .gravityG = gravityG };
            float y = 0.0F;
            for (int i = 0; i < 480; ++i) {
                const float ramp = std::min(1.0F, static_cast<float>(i) / 60.0F);
                y += 4.5F * ramp * kDt;
                p.Step(kDt, kUpright, { 0.0F, y, 1.0F }, kMinOut, true, 0.0F, {}, 0.0F, env);
            }
            return std::abs(p.Pose().strapTanRad) + std::abs(p.Pose().helmTanRad);
        };
        const float trailLunar = runForwardTrail(0.16F);
        const float trailEarth = runForwardTrail(1.00F);
        const float trailHighG = runForwardTrail(2.00F);
        CHECK(trailLunar > trailEarth * 1.40F);
        CHECK(trailEarth > trailHighG * 1.25F);

        // Extreme 3.0g at coarse 20 FPS (dt = 0.050s) release drop remains completely stable via substepping.
        constexpr float kDeg = 3.14159265F / 180.0F;
        TetherPendulum extreme3g;
        extreme3g.BeginReleaseDrop(22.0F * kDeg, 38.0F * kDeg, 78.0F * kDeg, -20.0F * kDeg, 25.0F * kDeg);
        const TetherEnvironment env3g{ .gravityG = 3.0F };
        for (int i = 0; i < 40; ++i) {
            extreme3g.Step(0.050F, kUpright, { 0.0F, 0.0F, 1.0F }, kMinOut, true, 0.0F, {}, 0.0F, env3g);
            const auto pose = extreme3g.Pose();
            CHECK(std::isfinite(pose.strapOutRad) && pose.strapOutRad >= kMinOut - 1e-5F);
            CHECK(std::isfinite(pose.helmOutRad) && std::isfinite(pose.strapTanRad));
        }
        CHECK(std::abs(extreme3g.Pose().helmOutRad) < 4.0F * kDeg);
        CHECK(std::abs(extreme3g.Pose().strapTanRad) < 4.0F * kDeg);
    }

    TEST(TestMeasureSuitHipProfileRayProbeIgnoresPouchesAndHandlesSlimWaists)
    {
        auto pushU8 = [](std::vector<std::uint8_t>& b, std::uint8_t v) { b.push_back(v); };
        auto pushU16 = [](std::vector<std::uint8_t>& b, std::uint16_t v) {
            const auto off = b.size(); b.resize(off + 2); std::memcpy(b.data() + off, &v, 2);
        };
        auto pushI16 = [](std::vector<std::uint8_t>& b, std::int16_t v) {
            const auto off = b.size(); b.resize(off + 2); std::memcpy(b.data() + off, &v, 2);
        };
        auto pushU32 = [](std::vector<std::uint8_t>& b, std::uint32_t v) {
            const auto off = b.size(); b.resize(off + 4); std::memcpy(b.data() + off, &v, 4);
        };
        auto pushI32 = [](std::vector<std::uint8_t>& b, std::int32_t v) {
            const auto off = b.size(); b.resize(off + 4); std::memcpy(b.data() + off, &v, 4);
        };
        auto pushF32 = [](std::vector<std::uint8_t>& b, float v) {
            const auto off = b.size(); b.resize(off + 4); std::memcpy(b.data() + off, &v, 4);
        };
        auto pushStr32 = [&](std::vector<std::uint8_t>& b, std::string_view s) {
            pushU32(b, static_cast<std::uint32_t>(s.size()));
            b.insert(b.end(), s.begin(), s.end());
        };

        auto buildSyntheticSuit = [&](float beltR, float hipR, float upperPouchR, float sidePouchR) {
            // Build triangle mesh in actor-rel-hips space, stored in C_Hips local via kHipsFromActor
            // (so skinning with C_Hips bind + identity boneData recovers exact actor-rel-hips coords).
            std::vector<std::array<float, 3>> verts;
            std::vector<std::array<std::uint16_t, 3>> tris;

            auto addArcBand = [&](float zBot, float zTop, float r, float azStartDeg, float azEndDeg, int segs) {
                const std::uint16_t base = static_cast<std::uint16_t>(verts.size());
                for (int i = 0; i <= segs; ++i) {
                    const float a = (azStartDeg + (azEndDeg - azStartDeg) * (float(i) / float(segs))) * (3.14159265F / 180.0F);
                    const float x = r * std::cos(a);
                    const float y = r * std::sin(a);
                    // Convert actor-rel-hips -> C_Hips local: (-z, -y, -x).
                    verts.push_back({ -zBot, -y, -x });
                    verts.push_back({ -zTop, -y, -x });
                }
                for (int i = 0; i < segs; ++i) {
                    const std::uint16_t b0 = static_cast<std::uint16_t>(base + i * 2);
                    tris.push_back({ b0, static_cast<std::uint16_t>(b0 + 2), static_cast<std::uint16_t>(b0 + 1) });
                    tris.push_back({ static_cast<std::uint16_t>(b0 + 1), static_cast<std::uint16_t>(b0 + 2), static_cast<std::uint16_t>(b0 + 3) });
                }
            };

            // Lower/upper hip shell [-250..+0] mm, waist belt [+0..+48] mm, plus overhanging upper lumbar pouch
            // [+46..+80] mm and adjacent rear pouch at az [-72..-63] deg that would poison wide vertex bands.
            addArcBand(-0.250F, -0.005F, hipR, -75.0F, -35.0F, 16);
            addArcBand(-0.005F, 0.048F, beltR, -75.0F, -35.0F, 16);
            if (upperPouchR > 0.0F) addArcBand(0.046F, 0.080F, upperPouchR, -72.0F, -40.0F, 16);
            if (sidePouchR > 0.0F) addArcBand(0.010F, 0.055F, sidePouchR, -72.0F, -63.0F, 8);

            // Serialize Starfield .mesh v2
            std::vector<std::uint8_t> mesh;
            pushU32(mesh, 2U);
            pushU32(mesh, static_cast<std::uint32_t>(tris.size() * 3));
            for (const auto& t : tris) { pushU16(mesh, t[0]); pushU16(mesh, t[1]); pushU16(mesh, t[2]); }
            const float maxBorder = 0.5F;
            pushF32(mesh, maxBorder);
            pushU32(mesh, 1U); // weightsPerVertex
            pushU32(mesh, static_cast<std::uint32_t>(verts.size()));
            for (const auto& v : verts) {
                for (float c : v) {
                    pushI16(mesh, static_cast<std::int16_t>(std::lround(std::clamp(c / maxBorder, -1.0F, 1.0F) * 32767.0F)));
                }
            }
            for (int attr = 0; attr < 5; ++attr) pushU32(mesh, 0U);
            pushU32(mesh, static_cast<std::uint32_t>(verts.size()));
            for (std::size_t i = 0; i < verts.size(); ++i) { pushU16(mesh, 0U); pushU16(mesh, 65535U); }

            // Serialize minimal Starfield .nif container with 4 blocks:
            //   0: NiNode ("C_Hips")
            //   1: BSGeometry (refs skin 2, external mesh "geometries/test/suit.mesh")
            //   2: BSSkin::Instance (refs boneData 3, bone [0])
            //   3: BSSkin::BoneData (1 identity bone)
            std::vector<std::uint8_t> b0;
            pushU32(b0, 0U); // nameIdx "C_Hips"

            std::vector<std::uint8_t> b1;
            pushU32(b1, 1U); // nameIdx "SuitGeo"
            pushU32(b1, 0U); // extraCount
            for (int i = 0; i < 4 + 4 + 12 + 36 + 4 + 4 + 16 + 12 + 12; ++i) pushU8(b1, 0U);
            pushI32(b1, 2);  // skinId
            pushI32(b1, -1); // shader
            pushU32(b1, 0U); // geo flags
            pushU8(b1, 1U);  // hasMesh
            pushU32(b1, static_cast<std::uint32_t>(tris.size() * 3));
            pushU32(b1, static_cast<std::uint32_t>(verts.size()));
            pushU32(b1, 0x40U); // external mesh flag
            pushStr32(b1, "test/suit.mesh");

            std::vector<std::uint8_t> b2;
            pushI32(b2, 0); // skeleton root
            pushI32(b2, 3); // boneDataId
            pushU32(b2, 1U); // numBones
            pushI32(b2, 0); // boneRef -> block 0 ("C_Hips")

            std::vector<std::uint8_t> b3;
            pushU32(b3, 1U); // bdCount
            for (int i = 0; i < 4; ++i) pushF32(b3, 0.0F); // bounding sphere
            constexpr std::array<float, 9> kEye{ 1, 0, 0, 0, 1, 0, 0, 0, 1 };
            for (float v : kEye) pushF32(b3, v);
            for (int i = 0; i < 3; ++i) pushF32(b3, 0.0F);
            pushF32(b3, 1.0F); // scale

            std::vector<std::uint8_t> nif;
            constexpr std::string_view kMagic = "Gamebryo File Format, Version 20.2.0.7\n";
            nif.insert(nif.end(), kMagic.begin(), kMagic.end());
            pushU32(nif, 0x14020007U);
            pushU8(nif, 1U);
            pushU32(nif, 12U);
            pushU32(nif, 4U);   // blockCount
            pushU32(nif, 172U); // bsVer
            pushU8(nif, 0U);    // author
            pushU32(nif, 0U);   // unknown
            pushU8(nif, 0U);    // process
            pushU8(nif, 0U);    // export
            pushU16(nif, 4U);   // typeCount
            pushStr32(nif, "NiNode");
            pushStr32(nif, "BSGeometry");
            pushStr32(nif, "BSSkin::Instance");
            pushStr32(nif, "BSSkin::BoneData");
            for (std::uint16_t tid : std::array<std::uint16_t, 4>{ 0, 1, 2, 3 }) pushU16(nif, tid);
            pushU32(nif, static_cast<std::uint32_t>(b0.size()));
            pushU32(nif, static_cast<std::uint32_t>(b1.size()));
            pushU32(nif, static_cast<std::uint32_t>(b2.size()));
            pushU32(nif, static_cast<std::uint32_t>(b3.size()));
            pushU32(nif, 2U);  // stringCount
            pushU32(nif, 16U); // maxStringLength
            pushStr32(nif, "C_Hips");
            pushStr32(nif, "SuitGeo");
            pushU32(nif, 0U); // groupCount
            for (const auto* blk : { &b0, &b1, &b2, &b3 }) nif.insert(nif.end(), blk->begin(), blk->end());
            return std::pair{ std::move(nif), std::move(mesh) };
        };

        // 1. Armada-like suit: 141 mm waist with a 196 mm upper lumbar pouch & 240 mm rear pouch.
        // Ray-probing the BeltClip footprint must measure 141 mm (zero floating!) while still detecting 175 mm hip below.
        {
            const auto [nif, mesh] = buildSyntheticSuit(0.141F, 0.175F, 0.196F, 0.240F);
            const std::array<std::string, 1> nifs{ "clothes/test_armada.nif" };
            const auto prof = MeasureSuitHipProfile(nifs, [&](const std::string& p) -> std::vector<std::uint8_t> {
                if (p == "meshes/clothes/test_armada.nif") return nif;
                if (p == "geometries/test/suit.mesh") return mesh;
                return {};
            });
            CHECK(prof.measured);
            CHECK(std::abs(prof.beltRadius - 0.141F) < 0.003F);
            CHECK(std::abs(prof.upperHipRadius - 0.175F) < 0.004F);
            CHECK(std::abs(prof.lowerHipRadius - 0.175F) < 0.004F);
        }

        // 2. Slim Starborn-like waist (105 mm) + thin morph must not clamp outward to 115 mm.
        {
            const auto [nif, mesh] = buildSyntheticSuit(0.105F, 0.165F, 0.0F, 0.0F);
            const std::array<std::string, 1> nifs{ "clothes/test_starborn.nif" };
            const auto base = MeasureSuitHipProfile(nifs, [&](const std::string& p) -> std::vector<std::uint8_t> {
                if (p == "meshes/clothes/test_starborn.nif") return nif;
                if (p == "geometries/test/suit.mesh") return mesh;
                return {};
            });
            CHECK(base.measured);
            CHECK(std::abs(base.beltRadius - 0.105F) < 0.003F);
            const auto slim = ApplyBodyMorphToSuitProfile(base, { .thin = 1.0F });
            CHECK(slim.beltRadius < 0.102F && slim.beltRadius > 0.095F);
            const auto layout = SolveBeltTetherLayout(slim, nullptr);
            const float anchorR = std::hypot(layout.anchorInHips.translation[2], layout.anchorInHips.translation[1]);
            CHECK(std::abs(anchorR - (slim.beltRadius - 0.006F)) < 1e-4F);
        }
    }

    TEST(TestBeltTetherMultiBoneSkinningAndLiveLbsTracking)
    {
        auto pushU8 = [](std::vector<std::uint8_t>& b, std::uint8_t v) { b.push_back(v); };
        auto pushU16 = [](std::vector<std::uint8_t>& b, std::uint16_t v) {
            const auto off = b.size(); b.resize(off + 2); std::memcpy(b.data() + off, &v, 2);
        };
        auto pushI16 = [](std::vector<std::uint8_t>& b, std::int16_t v) {
            const auto off = b.size(); b.resize(off + 2); std::memcpy(b.data() + off, &v, 2);
        };
        auto pushU32 = [](std::vector<std::uint8_t>& b, std::uint32_t v) {
            const auto off = b.size(); b.resize(off + 4); std::memcpy(b.data() + off, &v, 4);
        };
        auto pushI32 = [](std::vector<std::uint8_t>& b, std::int32_t v) {
            const auto off = b.size(); b.resize(off + 4); std::memcpy(b.data() + off, &v, 4);
        };
        auto pushF32 = [](std::vector<std::uint8_t>& b, float v) {
            const auto off = b.size(); b.resize(off + 4); std::memcpy(b.data() + off, &v, 4);
        };
        auto pushStr32 = [&](std::vector<std::uint8_t>& b, std::string_view s) {
            pushU32(b, static_cast<std::uint32_t>(s.size()));
            b.insert(b.end(), s.begin(), s.end());
        };
        auto floatToHalf = [](float v) -> std::uint16_t {
            if (v == 0.0F) return 0U;
            const std::uint32_t bits = std::bit_cast<std::uint32_t>(v);
            const std::uint16_t sign = static_cast<std::uint16_t>((bits >> 16U) & 0x8000U);
            const int exp = static_cast<int>((bits >> 23U) & 0xFFU) - 127 + 15;
            const std::uint32_t mant = (bits & 0x7FFFFFU) >> 13U;
            if (exp <= 0) return sign;
            if (exp >= 31) return static_cast<std::uint16_t>(sign | 0x7BFFU);
            return static_cast<std::uint16_t>(sign | (static_cast<std::uint16_t>(exp) << 10U) | static_cast<std::uint16_t>(mant));
        };
        auto mul3 = [](const std::array<float, 9>& a, const std::array<float, 9>& b) {
            std::array<float, 9> out{};
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) {
                    out[r * 3 + c] = a[r * 3 + 0] * b[0 * 3 + c] + a[r * 3 + 1] * b[1 * 3 + c] + a[r * 3 + 2] * b[2 * 3 + c];
                }
            }
            return out;
        };
        auto transpose3 = [](const std::array<float, 9>& m) {
            return std::array<float, 9>{ m[0], m[3], m[6], m[1], m[4], m[7], m[2], m[5], m[8] };
        };
        auto mulVec3 = [](const std::array<float, 9>& m, const std::array<float, 3>& v) {
            return std::array<float, 3>{
                m[0] * v[0] + m[1] * v[1] + m[2] * v[2],
                m[3] * v[0] + m[4] * v[1] + m[5] * v[2],
                m[6] * v[0] + m[7] * v[1] + m[8] * v[2],
            };
        };
        auto det3 = [](const std::array<float, 9>& r) {
            return r[0] * (r[4] * r[8] - r[5] * r[7]) - r[1] * (r[3] * r[8] - r[5] * r[6]) +
                   r[2] * (r[3] * r[7] - r[4] * r[6]);
        };

        // 1. Build a synthetic elliptical spacesuit skinned to 4 bones (35% C_Hips, 30% C_Spine, 25% C_Spine1, 10% R_Butt)
        //    with boneData inverse-binds so every mesh vertex in actor-rel-hips space maps cleanly to itself at bind pose,
        //    plus a single-column protruding belt loop at az=-59 deg and a matching MDAT morph.dat!
        struct BoneDef
        {
            std::string_view name;
            std::array<float, 9> bindR;
            std::array<float, 3> bindT;
            std::uint16_t weightU16;
        };
        const std::array<BoneDef, 4> suitBones{ {
            { "C_Hips",
              { 0.0F, 0.0F, -1.0F, 0.0F, -1.0F, 0.0F, -1.0F, 0.0F, 0.0F },
              { 0.0F, 0.0F, 0.0F }, 22937U }, // ~35%
            { "C_Spine",
              { 0.0F, 0.0F, -1.0F, 0.065005F, 0.997885F, 0.0F, 0.997885F, -0.065005F, 0.0F },
              { 0.0F, 0.0F, 0.006000F }, 19661U }, // ~30%
            { "C_Spine1",
              { 0.0F, 0.0F, -1.0F, -0.044693F, 0.999001F, 0.0F, 0.999001F, 0.044693F, 0.0F },
              { 0.0F, 0.003363F, 0.057600F }, 16384U }, // ~25%
            { "R_Butt",
              { 0.118273F, 0.014715F, 0.992872F, -0.152714F, 0.988264F, 0.003545F, -0.981168F, -0.152045F, 0.119132F },
              { 0.079759F, -0.123064F, -0.087914F }, 6553U }, // ~10%
        } };

        // Elliptical waist rx=0.200, ry=0.145 -> radius at az=-55 deg is ~0.160 m, outward normal az ~ -67 deg.
        std::vector<std::array<float, 3>> actorVerts;
        std::vector<std::array<std::uint16_t, 3>> tris;
        constexpr float kPi = 3.14159265F;
        auto addEllipseBand = [&](float zBot, float zTop, float rx, float ry, float azStartDeg, float azEndDeg, int segs) {
            const std::uint16_t base = static_cast<std::uint16_t>(actorVerts.size());
            for (int i = 0; i <= segs; ++i) {
                const float a = (azStartDeg + (azEndDeg - azStartDeg) * (float(i) / float(segs))) * (kPi / 180.0F);
                const float x = rx * std::cos(a);
                const float y = ry * std::sin(a);
                actorVerts.push_back({ x, y, zBot });
                actorVerts.push_back({ x, y, zTop });
            }
            for (int i = 0; i < segs; ++i) {
                const std::uint16_t b0 = static_cast<std::uint16_t>(base + i * 2);
                tris.push_back({ b0, static_cast<std::uint16_t>(b0 + 2), static_cast<std::uint16_t>(b0 + 1) });
                tris.push_back({ static_cast<std::uint16_t>(b0 + 1), static_cast<std::uint16_t>(b0 + 2), static_cast<std::uint16_t>(b0 + 3) });
            }
        };
        addEllipseBand(-0.250F, 0.050F, 0.200F, 0.145F, -78.0F, -32.0F, 24);
        // Protruding belt loop ONLY at -61..-57.5 deg (+14 mm out): 40th percentile must ignore it!
        addEllipseBand(0.020F, 0.044F, 0.214F, 0.159F, -61.0F, -57.5F, 4);

        // Compute expected ellipse radius & outward normal azimuth at -55 deg.
        const float az55 = -55.0F * (kPi / 180.0F);
        const float expectedBeltR = 1.0F / std::hypot(std::cos(az55) / 0.200F, std::sin(az55) / 0.145F);
        const float ex55 = expectedBeltR * std::cos(az55);
        const float ey55 = expectedBeltR * std::sin(az55);
        const float expectedNormAz = std::atan2(ey55 / (0.145F * 0.145F), ex55 / (0.200F * 0.200F));

        // Serialize .mesh v2 (weightsPerVertex = 4, raw vertices directly in actor-rel-hips space).
        std::vector<std::uint8_t> mesh;
        pushU32(mesh, 2U);
        pushU32(mesh, static_cast<std::uint32_t>(tris.size() * 3));
        for (const auto& t : tris) { pushU16(mesh, t[0]); pushU16(mesh, t[1]); pushU16(mesh, t[2]); }
        const float maxBorder = 0.5F;
        pushF32(mesh, maxBorder);
        pushU32(mesh, 4U);
        pushU32(mesh, static_cast<std::uint32_t>(actorVerts.size()));
        for (const auto& v : actorVerts) {
            for (float c : v) {
                pushI16(mesh, static_cast<std::int16_t>(std::lround(std::clamp(c / maxBorder, -1.0F, 1.0F) * 32767.0F)));
            }
        }
        for (int attr = 0; attr < 5; ++attr) pushU32(mesh, 0U);
        pushU32(mesh, static_cast<std::uint32_t>(actorVerts.size() * 4));
        for (std::size_t i = 0; i < actorVerts.size(); ++i) {
            for (std::uint16_t b = 0; b < 4; ++b) {
                pushU16(mesh, b);
                pushU16(mesh, suitBones[b].weightU16);
            }
        }

        // Serialize 4-bone NIF: blocks 0..3 = NiNode bone names, 4 = BSGeometry, 5 = BSSkin::Instance, 6 = BSSkin::BoneData.
        std::vector<std::vector<std::uint8_t>> blocks(7);
        for (std::uint32_t b = 0; b < 4; ++b) pushU32(blocks[b], b);
        pushU32(blocks[4], 4U); // "SuitGeo"
        pushU32(blocks[4], 0U); // extraCount
        for (int i = 0; i < 4 + 4 + 12 + 36 + 4 + 4 + 16 + 12 + 12; ++i) pushU8(blocks[4], 0U);
        pushI32(blocks[4], 5);  // skinId
        pushI32(blocks[4], -1); // shader
        pushU32(blocks[4], 0U); // geo flags
        pushU8(blocks[4], 1U);  // hasMesh
        pushU32(blocks[4], static_cast<std::uint32_t>(tris.size() * 3));
        pushU32(blocks[4], static_cast<std::uint32_t>(actorVerts.size()));
        pushU32(blocks[4], 0x40U);
        pushStr32(blocks[4], "test/elliptical.mesh");

        pushI32(blocks[5], 0);
        pushI32(blocks[5], 6);
        pushU32(blocks[5], 4U);
        for (std::int32_t b = 0; b < 4; ++b) pushI32(blocks[5], b);

        pushU32(blocks[6], 4U);
        for (const auto& bd : suitBones) {
            for (int i = 0; i < 4; ++i) pushF32(blocks[6], 0.0F);
            // Inverse bind: R_inv = bindR^T, t_inv = -bindR^T * bindT -> slots[b].r = I, slots[b].t = 0.
            const auto rInv = transpose3(bd.bindR);
            const auto rt = mulVec3(rInv, bd.bindT);
            for (float v : rInv) pushF32(blocks[6], v);
            pushF32(blocks[6], -rt[0]);
            pushF32(blocks[6], -rt[1]);
            pushF32(blocks[6], -rt[2]);
            pushF32(blocks[6], 1.0F);
        }

        std::vector<std::uint8_t> nif;
        constexpr std::string_view kMagic = "Gamebryo File Format, Version 20.2.0.7\n";
        nif.insert(nif.end(), kMagic.begin(), kMagic.end());
        pushU32(nif, 0x14020007U);
        pushU8(nif, 1U);
        pushU32(nif, 12U);
        pushU32(nif, 7U);
        pushU32(nif, 172U);
        pushU8(nif, 0U);
        pushU32(nif, 0U);
        pushU8(nif, 0U);
        pushU8(nif, 0U);
        pushU16(nif, 4U);
        pushStr32(nif, "NiNode");
        pushStr32(nif, "BSGeometry");
        pushStr32(nif, "BSSkin::Instance");
        pushStr32(nif, "BSSkin::BoneData");
        for (std::uint16_t tid : std::array<std::uint16_t, 7>{ 0, 0, 0, 0, 1, 2, 3 }) pushU16(nif, tid);
        for (const auto& blk : blocks) pushU32(nif, static_cast<std::uint32_t>(blk.size()));
        pushU32(nif, 5U);
        pushU32(nif, 16U);
        for (const auto& bd : suitBones) pushStr32(nif, bd.name);
        pushStr32(nif, "SuitGeo");
        pushU32(nif, 0U);
        for (const auto& blk : blocks) nif.insert(nif.end(), blk.begin(), blk.end());

        // Serialize matching Starfield MDAT morph.dat (Overweight=+8 mm, Thin=-3 mm, Strong=+2 mm radially).
        std::vector<std::uint8_t> mdat;
        mdat.insert(mdat.end(), { 'M', 'D', 'A', 'T' });
        pushU32(mdat, 3U);
        pushU32(mdat, static_cast<std::uint32_t>(actorVerts.size()));
        pushU32(mdat, 3U);
        pushStr32(mdat, "Overweight");
        pushStr32(mdat, "Thin");
        pushStr32(mdat, "Strong");
        pushU32(mdat, static_cast<std::uint32_t>(actorVerts.size() * 3));
        pushU32(mdat, static_cast<std::uint32_t>(actorVerts.size()));
        for (const auto& v : actorVerts) {
            const float rad = std::max(1e-4F, std::hypot(v[0], v[1]));
            const float ux = v[0] / rad, uy = v[1] / rad;
            for (float dr : { 0.008F, -0.003F, 0.002F }) {
                pushU16(mdat, floatToHalf(ux * dr));
                pushU16(mdat, floatToHalf(uy * dr));
                pushU16(mdat, 0U);
                for (int pad = 0; pad < 10; ++pad) pushU8(mdat, 0U);
            }
        }
        for (std::size_t i = 0; i < actorVerts.size(); ++i) {
            pushU32(mdat, static_cast<std::uint32_t>(i * 3));
            pushU32(mdat, 0x7U); // bits 0, 1, 2 set
            pushU32(mdat, 0U);
            pushU32(mdat, 0U);
            pushU32(mdat, 0U);
        }

        const std::array<std::string, 1> nifs{ "clothes/spacesuit_testellip/spacesuit_testellip_torso_m.nif" };
        const auto prof = MeasureSuitHipProfile(nifs, [&](const std::string& p) -> std::vector<std::uint8_t> {
            if (p == "meshes/clothes/spacesuit_testellip/spacesuit_testellip_torso_m.nif") return nif;
            if (p == "geometries/test/elliptical.mesh") return mesh;
            if (p == "meshes/morphs/clothes/spacesuit_testellip/spacesuit_testellip_m/chargen/spacesuit_testellip_torso_m/morph.dat") {
                return mdat;
            }
            return {};
        });
        CHECK(prof.measured);
        CHECK(std::abs(prof.beltRadius - expectedBeltR) < 0.003F);
        CHECK(std::abs(prof.beltNormalAzRad - expectedNormAz) < 0.05F);
        CHECK(std::abs(prof.beltSkinWeights[static_cast<std::size_t>(BeltSkinBone::Hips)] - 0.35F) < 0.02F);
        CHECK(std::abs(prof.beltSkinWeights[static_cast<std::size_t>(BeltSkinBone::Spine)] - 0.30F) < 0.02F);
        CHECK(std::abs(prof.beltSkinWeights[static_cast<std::size_t>(BeltSkinBone::Spine1)] - 0.25F) < 0.02F);
        CHECK(std::abs(prof.beltSkinWeights[static_cast<std::size_t>(BeltSkinBone::RButt)] - 0.10F) < 0.02F);
        CHECK(prof.morphMeasured);
        CHECK(std::abs(prof.morphHeavyDelta - 0.008F) < 0.0006F);
        CHECK(std::abs(prof.morphThinDelta - (-0.003F)) < 0.0006F);
        CHECK(std::abs(prof.morphMuscularDelta - 0.002F) < 0.0006F);

        // ApplyBodyMorphToSuitProfile uses measured MDAT deltas instead of the coarser 16 mm heuristic.
        const auto morphedHeavy = ApplyBodyMorphToSuitProfile(prof, { .heavy = 1.0F });
        CHECK(std::abs((morphedHeavy.beltRadius - prof.beltRadius) - 0.008F) < 0.0006F);

        const auto layout = SolveBeltTetherLayout(prof, nullptr);
        CHECK(std::abs(det3(layout.anchorInHips.rotation) - 1.0F) < 1e-4F);
        CHECK(std::abs(layout.beltSkinWeights[static_cast<std::size_t>(BeltSkinBone::Spine)] - 0.30F) < 0.02F);

        // 2. EvaluateLiveBeltAnchorInHips: exact identity at bind pose under arbitrary world transform + NPC scale.
        constexpr std::array<float, 9> kHipsFromActor{
            0.0F, 0.0F, -1.0F,
            0.0F, -1.0F, 0.0F,
            -1.0F, 0.0F, 0.0F,
        };
        auto rotZ = [](float rad) {
            const float c = std::cos(rad), s = std::sin(rad);
            return std::array<float, 9>{ c, -s, 0, s, c, 0, 0, 0, 1 };
        };
        auto rotX = [](float rad) {
            const float c = std::cos(rad), s = std::sin(rad);
            return std::array<float, 9>{ 1, 0, 0, 0, c, -s, 0, s, c };
        };
        auto rotY = [](float rad) {
            const float c = std::cos(rad), s = std::sin(rad);
            return std::array<float, 9>{ c, 0, s, 0, 1, 0, -s, 0, c };
        };

        const float npcScale = 1.08F;
        const auto actorWorldR = mul3(rotZ(1.15F), rotX(0.18F));
        const std::array<float, 3> actorWorldT{ 12.5F, -4.3F, 1.8F };
        const ModelPlacement wHips{
            .rotation = mul3(actorWorldR, kHipsFromActor),
            .translation = actorWorldT,
            .scale = npcScale,
        };

        auto makeBindWorld = [&](const BoneDef& bd) -> BeltSkinBoneWorld {
            const auto rRel = mul3(kHipsFromActor, bd.bindR);
            const auto tRel = mulVec3(kHipsFromActor, bd.bindT);
            return { ComposePlacement(wHips, ModelPlacement{ rRel, tRel, 1.0F }), true };
        };

        std::array<BeltSkinBoneWorld, kBeltSkinBoneCount> bindBones{};
        bindBones[static_cast<std::size_t>(BeltSkinBone::Hips)] = { wHips, true };
        bindBones[static_cast<std::size_t>(BeltSkinBone::Spine)] = makeBindWorld(suitBones[1]);
        bindBones[static_cast<std::size_t>(BeltSkinBone::Spine1)] = makeBindWorld(suitBones[2]);
        bindBones[static_cast<std::size_t>(BeltSkinBone::RButt)] = makeBindWorld(suitBones[3]);

        const auto atBind = EvaluateLiveBeltAnchorInHips(layout, bindBones);
        for (int i = 0; i < 3; ++i) CHECK(std::abs(atBind.translation[i] - layout.anchorInHips.translation[i]) < 1e-4F);
        for (int i = 0; i < 9; ++i) CHECK(std::abs(atBind.rotation[i] - layout.anchorInHips.rotation[i]) < 1e-4F);

        // 3. Apply realistic sneak/twist deformation (C_Spine & C_Spine1 counter-rotate + pitch forward relative to C_Hips)
        //    and prove EvaluateLiveBeltAnchorInHips matches the exact GPU LBS skinned vertex to < 0.05 mm!
        auto posedBones = bindBones;
        auto poseBone = [&](BeltSkinBone idx, const BoneDef& bd, const std::array<float, 9>& deltaActorR,
                            const std::array<float, 3>& deltaActorT) {
            const auto liveActorR = mul3(deltaActorR, bd.bindR);
            const auto liveActorT = std::array<float, 3>{
                bd.bindT[0] + deltaActorT[0],
                bd.bindT[1] + deltaActorT[1],
                bd.bindT[2] + deltaActorT[2],
            };
            const auto rRel = mul3(kHipsFromActor, liveActorR);
            const auto tRel = mulVec3(kHipsFromActor, liveActorT);
            posedBones[static_cast<std::size_t>(idx)] = { ComposePlacement(wHips, ModelPlacement{ rRel, tRel, 1.0F }), true };
        };
        poseBone(BeltSkinBone::Spine, suitBones[1], mul3(rotZ(0.24F), rotX(-0.32F)), { 0.004F, 0.012F, -0.010F });
        poseBone(BeltSkinBone::Spine1, suitBones[2], mul3(rotZ(0.38F), mul3(rotX(-0.52F), rotY(0.10F))), { 0.008F, 0.032F, -0.022F });
        poseBone(BeltSkinBone::RButt, suitBones[3], rotY(0.08F), { 0.003F, -0.004F, -0.002F });

        const auto liveAnchor = EvaluateLiveBeltAnchorInHips(layout, posedBones);
        CHECK(std::abs(det3(liveAnchor.rotation) - 1.0F) < 1e-4F);

        // Independent ground-truth GPU LBS vertex evaluation in world space, mapped back into C_Hips local space.
        const auto pWorldBind = ComposePlacement(wHips, layout.anchorInHips).translation;
        std::array<float, 3> gpuWorldSum{};
        const std::array<std::pair<BeltSkinBone, std::size_t>, 4> checkBones{ {
            { BeltSkinBone::Hips, 0 }, { BeltSkinBone::Spine, 1 },
            { BeltSkinBone::Spine1, 2 }, { BeltSkinBone::RButt, 3 },
        } };
        for (const auto& [bEnum, bIdx] : checkBones) {
            const float w = layout.beltSkinWeights[static_cast<std::size_t>(bEnum)];
            const auto& bwBind = bindBones[static_cast<std::size_t>(bEnum)].world;
            const auto& bwLive = posedBones[static_cast<std::size_t>(bEnum)].world;
            const std::array<float, 3> diff{
                pWorldBind[0] - bwBind.translation[0],
                pWorldBind[1] - bwBind.translation[1],
                pWorldBind[2] - bwBind.translation[2],
            };
            auto pInBone = mulVec3(transpose3(bwBind.rotation), diff);
            for (float& c : pInBone) c /= bwBind.scale;
            const auto pBoneLive = mulVec3(bwLive.rotation, pInBone);
            for (int k = 0; k < 3; ++k) {
                gpuWorldSum[k] += w * (bwLive.translation[k] + bwLive.scale * pBoneLive[k]);
            }
        }
        const auto liveWorld = ComposePlacement(wHips, liveAnchor).translation;
        const float errWorld = std::sqrt(
            (liveWorld[0] - gpuWorldSum[0]) * (liveWorld[0] - gpuWorldSum[0]) +
            (liveWorld[1] - gpuWorldSum[1]) * (liveWorld[1] - gpuWorldSum[1]) +
            (liveWorld[2] - gpuWorldSum[2]) * (liveWorld[2] - gpuWorldSum[2]));
        CHECK(errWorld < 5e-5F); // < 0.05 mm!

        // Compare a sequence of edits and a reset with the running game's two-stage
        // layout calculation for the same posed skeleton, including model correction.
        const auto* previewFit = &HelmetModelFits().front();
        const auto original = layout.anchorInHips.translation;
        for (const auto placement : { HipFit{ { 50, -30, 10 }, false, -27, 35 }, HipFit{ { -20, 20, -50 }, true, 42, -18 }, HipFit{} }) {
            const auto preview = EvaluateHipPreview(layout, posedBones, placement, previewFit);
            auto gameplay = layout;
            ApplyBeltFit(gameplay, placement);
            gameplay.anchorInHips = EvaluateLiveBeltAnchorInHips(gameplay, posedBones);
            const auto helmet = EvaluateTetheredHelmetInHips(gameplay, TetherPose{
                .strapOutRad = gameplay.loadedRestOutRad }, previewFit);
            CHECK(preview.clipInHips.translation == gameplay.anchorInHips.translation);
            CHECK(preview.clipInHips.rotation == gameplay.anchorInHips.rotation);
            CHECK(preview.helmetInHips.translation == helmet.translation);
            CHECK(preview.helmetInHips.rotation == helmet.rotation);
            CHECK(preview.pivotInClip.translation == layout.pivotOriginInAnchor);
            CHECK(layout.anchorInHips.translation == original);
        }
        // Confirm real movement occurred (anchor moved > 25 mm relative to static C_Hips!).
        const float movedInHips = std::sqrt(
            (liveAnchor.translation[0] - layout.anchorInHips.translation[0]) * (liveAnchor.translation[0] - layout.anchorInHips.translation[0]) +
            (liveAnchor.translation[1] - layout.anchorInHips.translation[1]) * (liveAnchor.translation[1] - layout.anchorInHips.translation[1]) +
            (liveAnchor.translation[2] - layout.anchorInHips.translation[2]) * (liveAnchor.translation[2] - layout.anchorInHips.translation[2]));
        CHECK(movedInHips > 0.025F);

        // 4. Missing optional bone degrades smoothly without blowing up, and corrupt/teleported bones fail closed.
        auto missingButt = posedBones;
        missingButt[static_cast<std::size_t>(BeltSkinBone::RButt)].valid = false;
        const auto withMissing = EvaluateLiveBeltAnchorInHips(layout, missingButt);
        CHECK(std::abs(det3(withMissing.rotation) - 1.0F) < 1e-4F);

        auto corrupt = posedBones;
        corrupt[static_cast<std::size_t>(BeltSkinBone::Spine)].world.translation[2] += 5.0F; // > 35 cm glitch
        const auto guarded = EvaluateLiveBeltAnchorInHips(layout, corrupt);
        for (int i = 0; i < 3; ++i) CHECK(std::abs(guarded.translation[i] - layout.anchorInHips.translation[i]) < 1e-6F);

        // 5. Staged VFS preload + off-thread DeferredSuitHipMeasure produces bit-identical results
        //    while reading at most 1 NIF per StepStage and touching zero VFS callbacks from the worker.
        Grip::DeferredSuitHipMeasure worker;
        CHECK(!worker.Busy());
        const std::vector<std::string> stagedPaths{
            "clothes/spacesuit_testellip/missing_accessory_m.nif",
            "clothes/spacesuit_testellip/spacesuit_testellip_torso_m.nif",
        };
        CHECK(worker.Start("M|ellip", 0x001E2B18U, false, stagedPaths));
        CHECK(worker.Busy());
        CHECK(worker.IsActiveKey("M|ellip"));

        int vfsCalls = 0;
        const auto mainTid = std::this_thread::get_id();
        bool wrongThreadRead = false;
        auto readRes = [&](const std::string& p) -> std::vector<std::uint8_t> {
            ++vfsCalls;
            if (std::this_thread::get_id() != mainTid) wrongThreadRead = true;
            if (p == "meshes/clothes/spacesuit_testellip/spacesuit_testellip_torso_m.nif") return nif;
            if (p == "geometries/test/elliptical.mesh") return mesh;
            if (p == "meshes/morphs/clothes/spacesuit_testellip/spacesuit_testellip_m/chargen/spacesuit_testellip_torso_m/morph.dat") {
                return mdat;
            }
            return {};
        };
        // Step 1 reads only NIF #0 (missing accessory) and does NOT launch the worker yet.
        worker.StepStage(readRes);
        CHECK(vfsCalls == 1);
        CHECK(!worker.Poll().has_value());
        // Step 2 reads only NIF #1 (paced to 1 resource read per frame).
        worker.StepStage(readRes);
        CHECK(vfsCalls == 2);
        CHECK(!worker.Poll().has_value());
        // Step 3 reads only the hip-region LOD0 .mesh.
        worker.StepStage(readRes);
        CHECK(vfsCalls == 3);
        CHECK(!worker.Poll().has_value());
        // Step 4 reads morph.dat and launches the background worker (Step 5 launches if morph was last).
        for (int s = 0; s < 3 && !worker.Poll().has_value(); ++s) {
            worker.StepStage(readRes);
            if (vfsCalls >= 4) break;
        }
        worker.StepStage(readRes);
        CHECK(vfsCalls >= 4);

        std::optional<Grip::DeferredSuitHipMeasure::Result> asyncRes;
        for (int tries = 0; tries < 200 && !asyncRes; ++tries) {
            asyncRes = worker.Poll();
            if (!asyncRes) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(asyncRes.has_value());
        CHECK(!wrongThreadRead);
        CHECK(!worker.Busy());
        CHECK(!asyncRes->error);
        CHECK(asyncRes->profile.measured);
        CHECK(std::abs(asyncRes->profile.beltRadius - prof.beltRadius) < 1e-5F);
        CHECK(std::abs(asyncRes->profile.beltNormalAzRad - prof.beltNormalAzRad) < 1e-5F);
        CHECK(asyncRes->profile.morphMeasured);
        CHECK(std::abs(asyncRes->profile.morphHeavyDelta - prof.morphHeavyDelta) < 1e-5F);
        for (std::size_t b = 0; b < kBeltSkinBoneCount; ++b) {
            CHECK(std::abs(asyncRes->profile.beltSkinWeights[b] - prof.beltSkinWeights[b]) < 1e-5F);
        }
    }

    TEST(TestNonWaistSuitMeshFilterAndHipBoneHelper)
    {
        // Accessories, decals, sleeves, gloves, watches, and 1st-person meshes must be skipped.
        CHECK(IsLikelyNonWaistSuitMesh("clothes/spacesuit_constellation/spacesuit_constellation_sleeves_m.nif"));
        CHECK(IsLikelyNonWaistSuitMesh("clothes/spacesuit_constellation/spacesuit_constellation_chronowatch_f.nif"));
        CHECK(IsLikelyNonWaistSuitMesh("clothes/spacesuit_constellation/spacesuit_constellation_logo_patch_m.nif"));
        CHECK(IsLikelyNonWaistSuitMesh("clothes/spacesuit_constellation/spacesuit_constellation_skillpatchname_m.nif"));
        CHECK(IsLikelyNonWaistSuitMesh("clothes/spacesuit_assault_01/spacesuit_assault_decals_01_m.nif"));
        CHECK(IsLikelyNonWaistSuitMesh("clothes/spacesuit_constellation/spacesuit_constellation_torso_m_1st.nif"));
        CHECK(IsLikelyNonWaistSuitMesh("clothes/spacesuit_ucmarine/ucmarine_glove_m.nif"));
        CHECK(IsLikelyNonWaistSuitMesh("clothes/spacesuit_constellation/spacesuit_constellation_backpack_m.nif"));

        // Body/torso/legs meshes must be kept, even when a folder name contains a skip-like word.
        CHECK(!IsLikelyNonWaistSuitMesh("clothes/spacesuit_constellation/spacesuit_constellation_torso_m.nif"));
        CHECK(!IsLikelyNonWaistSuitMesh("clothes/spacesuit_constellation/spacesuit_constellation_legs_f.nif"));
        CHECK(!IsLikelyNonWaistSuitMesh("clothes/spacesuit_assault_01/spacesuit_assault_upperbody_01_m.nif"));
        CHECK(!IsLikelyNonWaistSuitMesh("clothes/spacesuit_assault_01/spacesuit_assault_lowerbody_01_f.nif"));
        CHECK(!IsLikelyNonWaistSuitMesh("clothes/nightwatch_suit/nightwatch_torso_m.nif"));

        // Hip/waist bone table helper.
        CHECK(IsHipRegionBoneName("C_Hips"));
        CHECK(IsHipRegionBoneName("C_Spine"));
        CHECK(IsHipRegionBoneName("C_Spine1"));
        CHECK(IsHipRegionBoneName("R_Butt"));
        CHECK(IsHipRegionBoneName("C_Waist"));
        CHECK(!IsHipRegionBoneName("R_Wrist"));
        CHECK(!IsHipRegionBoneName("C_Head"));
    }

    TEST(PoseTelemetryMathAndCsvSchema)
    {
        using namespace Telemetry;
        // 1. Compose & RelativeTo round-trip under Starfield row-vector NiTransform layout.
        const float yaw = 0.73F;
        const float cy = std::cos(yaw), sy = std::sin(yaw);
        // Column-vector RotZ(yaw) stored transposed as Starfield rows:
        // row0 = (cy, sy, 0), row1 = (-sy, cy, 0), row2 = (0, 0, 1).
        const std::array<float, 16> rawParent{
            cy, sy, 0.0F, 0.0F,
            -sy, cy, 0.0F, 0.0F,
            0.0F, 0.0F, 1.0F, 0.0F,
            10.0F, -4.0F, 2.5F, 1.0F
        };
        const float pitch = -0.45F;
        const float cp = std::cos(pitch), sp = std::sin(pitch);
        // Column-vector RotX(pitch) stored transposed as Starfield rows:
        const std::array<float, 16> rawLocal{
            1.0F, 0.0F, 0.0F, 0.0F,
            0.0F, cp, sp, 0.0F,
            0.0F, -sp, cp, 0.0F,
            0.35F, 0.12F, 1.15F, 1.0F
        };
        const auto parent = ReadNiTransform(rawParent.data());
        const auto local = ReadNiTransform(rawLocal.data());
        CHECK(parent.has_value() && local.has_value());
        const auto world = Compose(*parent, *local);
        const auto back = RelativeTo(*parent, world);
        CHECK(Length(back.pos - local->pos) < 1e-4F);
        CHECK(QuatAngleDeg(MatrixToUnitQuat(back), MatrixToUnitQuat(*local)) < 0.05F);
        CHECK(std::abs(QuatAngleDeg(Quat{ 0, 0, 0, 1 }, MatrixToUnitQuat(*local)) - std::abs(pitch) * (180.0F / 3.14159265F)) < 0.1F);

        // 2. Right-arm metrics: 90-degree elbow flexion, pole pointing pure +X (az=0, el=0).
        const auto arm = ComputeArmMetrics({ 0.0F, 0.0F, 1.4F }, { 0.3F, 0.0F, 1.1F }, { 0.0F, 0.0F, 0.8F });
        CHECK(arm.valid);
        CHECK(std::abs(arm.elbowDeg - 90.0F) < 0.1F);
        CHECK(std::abs(arm.poleAzDeg - 0.0F) < 0.1F);
        CHECK(std::abs(arm.poleElDeg - 0.0F) < 0.1F);
        CHECK(std::abs(arm.reachRatio - std::sqrt(0.5F)) < 0.005F);

        // 3. CSV header & row column counts must match identically, and commas in tokens must be sanitized.
        TelemetryRow row{};
        row.frame = 1;
        row.timeSec = 0.033;
        row.dtMs = 33.3F;
        row.phase = "UNSEALED";
        row.carrier = "Hand";
        row.nodeId = "suitprotocol.route.helmet.hold";
        row.cues = "a,b|c";
        row.proxyLoc = "stashed";
        row.tetherTrack = "unstow_pull";
        row.stowHandoff = "inactive";
        row.bones[static_cast<std::size_t>(TrackedBone::RForearm)].valid = true;
        row.bones[static_cast<std::size_t>(TrackedBone::RForearm)].dPosMm = 19.5F;
        row.bones[static_cast<std::size_t>(TrackedBone::RWrist)].valid = true;
        row.bones[static_cast<std::size_t>(TrackedBone::RWrist)].dLocalRotDeg = 35.3F;
        row.sceneProp.visible = true;
        row.hipProxy.visible = true;
        row.propProxyGapMm = 4.2F;

        const std::string header{ kCsvHeader };
        const std::string formatted = FormatCsvRow(row);
        CHECK(!formatted.empty() && formatted.back() == '\n');
        const auto headerCols = std::ranges::count(header, ',') + 1;
        const auto rowCols = std::ranges::count(formatted, ',') + 1;
        CHECK(headerCols == rowCols);
        CHECK(formatted.find("a;b|c") != std::string::npos);

        // 4. CaptureSummary records peaks and snap count.
        CaptureSummary sum{};
        sum.Observe(row);
        CHECK(sum.frames == 1U);
        CHECK(std::abs(sum.maxRElbowPosMm - 19.5F) < 0.01F);
        CHECK(std::abs(sum.maxLocalRotDeg - 35.3F) < 0.01F);
        CHECK(std::string_view{ sum.maxLocalRotBone } == "R_Wrist");
        CHECK(sum.snapEventsOver10Deg == 1U);
        CHECK(std::abs(sum.maxHandoffGapMm - 4.2F) < 0.01F);

        // 5. AutoCaptureController lifecycle: start on motion, survive menus/chained motion, flush after tail, respect Manual.
        AutoCaptureController ctrl{ .tailSeconds = 2.0 };
        CHECK(ctrl.Update(false, false, 10.0) == AutoCaptureAction::None);
        CHECK(ctrl.Update(true, true, 10.5) == AutoCaptureAction::None); // paused never starts
        CHECK(ctrl.Update(true, false, 11.0) == AutoCaptureAction::StartAuto);
        CHECK(ctrl.mode == CaptureMode::Auto);
        CHECK(ctrl.Update(true, false, 12.0) == AutoCaptureAction::None);
        CHECK(ctrl.Update(false, false, 12.5) == AutoCaptureAction::None); // begins settle tail
        CHECK(ctrl.Update(false, false, 14.0) == AutoCaptureAction::None); // 1.5s < 2.0s tail
        CHECK(ctrl.Update(false, true, 20.0) == AutoCaptureAction::None);  // paused resets tail deadline
        CHECK(ctrl.Update(false, false, 21.5) == AutoCaptureAction::None); // 1.5s after resume
        CHECK(ctrl.Update(true, false, 21.8) == AutoCaptureAction::None);  // chained transition keeps same capture
        CHECK(ctrl.Update(false, false, 22.0) == AutoCaptureAction::None); // restarts tail
        CHECK(ctrl.Update(false, false, 24.05) == AutoCaptureAction::FlushAuto);
        CHECK(ctrl.mode == CaptureMode::Idle);

        ctrl.OnManualStarted();
        CHECK(ctrl.Update(true, false, 30.0) == AutoCaptureAction::None);
        CHECK(ctrl.Update(false, false, 40.0) == AutoCaptureAction::None); // auto never stops manual
        ctrl.OnStopped();
        CHECK(ctrl.mode == CaptureMode::Idle);

        // 6. SanitizeCaptureTag strips Suit Protocol prefixes and unsafe filename characters.
        CHECK(SanitizeCaptureTag("suitprotocol.route.helmet.stow_to_held") == "stow_to_held");
        CHECK(SanitizeCaptureTag("suitprotocol.route.helmet.head_to_stowed/segment-2") == "head_to_stowed_segment-2");
        CHECK(SanitizeCaptureTag("suitprotocol.helmet.hold:bad?name*") == "hold_badname");
        CHECK(SanitizeCaptureTag("").empty());
    }

    TEST(TestExposureAudioTrackerPressureState)
    {
        ExposureAudioTracker tracker{ 45.0 };

        // Casual warm breathable air from the start -> equalized (dry gasket break).
        tracker.Observe(10.0, true, false);
        CHECK(!tracker.WasRecentlyExposed(10.0));
        CHECK(!tracker.ConsumeUnsealPressureState(10.5));

        // Entering vacuum arms pressure differential upon returning to breathable air.
        tracker.Observe(20.0, false, false);
        tracker.Observe(25.0, true, false);
        CHECK(tracker.WasRecentlyExposed(25.0));
        CHECK(tracker.ConsumeUnsealPressureState(26.0));

        // Second casual unseal in the same warm room after equalizing -> equalized!
        CHECK(!tracker.WasRecentlyExposed(28.0));
        CHECK(!tracker.ConsumeUnsealPressureState(28.0));

        // Airlock cycle also arms pressure differential.
        tracker.Observe(100.0, true, true);
        CHECK(tracker.WasRecentlyExposed(110.0));
        // Waiting beyond the recent-exposure window (> 45 s) expires back to equalized.
        CHECK(!tracker.WasRecentlyExposed(146.0));
        CHECK(!tracker.ConsumeUnsealPressureState(146.0));

        // Reset clears exposure state on world reset / load.
        tracker.Observe(200.0, false, false);
        CHECK(tracker.WasRecentlyExposed(205.0));
        tracker.Reset();
        CHECK(!tracker.WasRecentlyExposed(205.0));
    }

    TEST(TestHapticPatternRecipesAndBounds)
    {
        const auto snap = HapticPatternFor(HapticCue::CarabinerSnap);
        CHECK(snap.leftStrength == 0.0F);
        CHECK(std::abs(snap.rightStrength - 0.18F) < 1e-5F);
        CHECK(std::abs(snap.durationSeconds - 0.025F) < 1e-5F);

        const auto lock = HapticPatternFor(HapticCue::CollarLock);
        CHECK(std::abs(lock.leftStrength - 0.28F) < 1e-5F);
        CHECK(std::abs(lock.rightStrength - 0.14F) < 1e-5F);
        CHECK(std::abs(lock.durationSeconds - 0.045F) < 1e-5F);

        const auto hiss = HapticPatternFor(HapticCue::PressurizeHiss);
        CHECK(hiss.leftStrength == 0.0F);
        CHECK(std::abs(hiss.rightStrength - 0.10F) < 1e-5F);
        CHECK(std::abs(hiss.durationSeconds - 0.120F) < 1e-5F);

        const auto gasket = HapticPatternFor(HapticCue::GasketBreak);
        CHECK(std::abs(gasket.leftStrength - 0.16F) < 1e-5F);
        CHECK(gasket.rightStrength == 0.0F);
        CHECK(std::abs(gasket.durationSeconds - 0.035F) < 1e-5F);

        // All recipes stay strictly subtle and within motor/duration bounds.
        for (std::uint8_t i = 0; i < static_cast<std::uint8_t>(HapticCue::Count); ++i) {
            const auto cue = static_cast<HapticCue>(i);
            const auto p = HapticPatternFor(cue);
            CHECK(p.leftStrength >= 0.0F && p.leftStrength <= 0.50F);
            CHECK(p.rightStrength >= 0.0F && p.rightStrength <= 0.50F);
            CHECK(p.leftStrength > 0.0F || p.rightStrength > 0.0F);
            CHECK(p.durationSeconds > 0.0F && p.durationSeconds <= kMaxHapticDurationSeconds);
            CHECK(!HapticCueName(cue).empty());
        }

        // Sanitizer clamps NaN, negative, and oversized inputs cleanly.
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const auto clampedHigh = SanitizeHapticPulse({ 2.5F, 9.0F, 5.0F });
        CHECK(clampedHigh.leftStrength == kMaxHapticStrength);
        CHECK(clampedHigh.rightStrength == kMaxHapticStrength);
        CHECK(clampedHigh.durationSeconds == kMaxHapticDurationSeconds);

        const auto clampedBad = SanitizeHapticPulse({ -0.5F, nan, nan });
        CHECK(clampedBad.leftStrength == 0.0F);
        CHECK(clampedBad.rightStrength == 0.0F);
        CHECK(clampedBad.durationSeconds == 0.0F);
    }

    TEST(TestHeadlampPolicyRememberSuppressAndDelayedBootUp)
    {
        HeadlampPolicy policy;

        // 1. Unseal while headlamp is ON -> remember, mark suppressed, turn headlamp & visor OFF.
        const auto unsealCmd = policy.OnUnsealStart(true);
        CHECK(unsealCmd == (HeadlampCommand{ .setHeadlampOn = false, .setFaceLightOn = false }));
        CHECK(policy.RememberedLightOn());
        CHECK(policy.SuppressedByProtocol());
        CHECK(!policy.RestorePending());

        policy.ConfirmSuppressedOff();
        // While unsealed and headlamp remains OFF, ticks emit nothing.
        CHECK(!policy.Tick(10.0, false, false).Any());
        CHECK(policy.RememberedLightOn() && policy.SuppressedByProtocol());

        // 2. Collar lock (`seat.settled`) arms the ~150 ms LED boot-up delay without immediate lamp-on.
        CHECK(!policy.OnSealSettled(20.0).Any());
        CHECK(policy.RestorePending());
        CHECK(policy.RestoreAt().has_value() && std::abs(*policy.RestoreAt() - 20.15) < 1e-6);

        // Idempotent OnSealFinished after OnSealSettled must not reset or double-fire the timer.
        CHECK(!policy.OnSealFinished(20.10).Any());
        CHECK(policy.RestoreAt().has_value() && std::abs(*policy.RestoreAt() - 20.15) < 1e-6);

        // Before 150 ms elapses, no command fires.
        CHECK(!policy.Tick(20.05, true, false).Any());
        CHECK(!policy.Tick(20.149, true, false).Any());
        CHECK(policy.RestorePending());

        // At 150 ms, headlamp and visor face light smoothly boot back ON and clear state.
        const auto bootCmd = policy.Tick(20.15, true, false);
        CHECK(bootCmd == (HeadlampCommand{ .setHeadlampOn = true, .setFaceLightOn = true }));
        CHECK(!policy.RememberedLightOn());
        CHECK(!policy.SuppressedByProtocol());
        CHECK(!policy.RestorePending());

        // Subsequent ticks and OnSealFinished do not re-trigger.
        CHECK(!policy.Tick(20.50, true, true).Any());
        CHECK(!policy.OnSealFinished(20.60).Any());
    }

    TEST(TestHeadlampPolicyManualOverrideNeverFightsUser)
    {
        HeadlampPolicy policy;
        CHECK(policy.OnUnsealStart(true) == (HeadlampCommand{ .setHeadlampOn = false, .setFaceLightOn = false }));
        policy.ConfirmSuppressedOff();

        // User manually toggles flashlight ON while helmet is unsealed/stowed -> clears memory immediately.
        CHECK(!policy.Tick(5.0, false, true).Any());
        CHECK(!policy.RememberedLightOn());
        CHECK(!policy.SuppressedByProtocol());
        CHECK(!policy.RestorePending());

        // Even if user turns it back OFF before sealing, Suit Protocol respects user intent and leaves it OFF.
        CHECK(!policy.Tick(6.0, false, false).Any());
        CHECK(!policy.OnSealSettled(7.0).Any());
        CHECK(!policy.RestorePending());
        CHECK(!policy.Tick(7.5, true, false).Any());

        // User manually toggling ON during the 150 ms post-seal boot-up window cancels the timer cleanly.
        CHECK(policy.OnUnsealStart(true) == (HeadlampCommand{ .setHeadlampOn = false, .setFaceLightOn = false }));
        policy.ConfirmSuppressedOff();
        CHECK(!policy.OnSealSettled(10.0).Any());
        CHECK(policy.RestorePending());
        CHECK(!policy.Tick(10.08, true, true).Any());
        CHECK(!policy.RestorePending() && !policy.RememberedLightOn() && !policy.SuppressedByProtocol());
        CHECK(!policy.Tick(10.20, true, true).Any());
    }

    TEST(TestHeadlampPolicyFailedUnsealImmediateRestoreAndReset)
    {
        HeadlampPolicy policy;

        // 1. Unseal starts (turns headlamp OFF), then aborts before leaving head -> immediate restore (0 ms).
        CHECK(policy.OnUnsealStart(true) == (HeadlampCommand{ .setHeadlampOn = false, .setFaceLightOn = false }));
        policy.ConfirmSuppressedOff();
        const auto abortCmd = policy.OnUnsealAbortedStayedSealed(false);
        CHECK(abortCmd == (HeadlampCommand{ .setHeadlampOn = true, .setFaceLightOn = true }));
        CHECK(!policy.RememberedLightOn() && !policy.SuppressedByProtocol() && !policy.RestorePending());

        // 2. Rapid re-unseal during the 150 ms post-seal window preserves remembered state for next seal.
        CHECK(policy.OnUnsealStart(true) == (HeadlampCommand{ .setHeadlampOn = false, .setFaceLightOn = false }));
        policy.ConfirmSuppressedOff();
        CHECK(!policy.OnSealSettled(30.0).Any());
        CHECK(policy.RestorePending());
        // Before 150 ms elapses, player re-unseals while headlamp is still OFF -> keep remembered=true.
        CHECK(!policy.OnUnsealStart(false).setHeadlampOn.has_value());
        CHECK(policy.RememberedLightOn() && policy.SuppressedByProtocol() && !policy.RestorePending());
        // Sealing again boots headlamp back ON after 150 ms.
        CHECK(!policy.OnSealSettled(35.0).Any());
        CHECK(policy.Tick(35.15, true, false) == (HeadlampCommand{ .setHeadlampOn = true, .setFaceLightOn = true }));

        // 3. Headlamp OFF at unseal only suppresses/restores visor FaceLight without touching headlamp.
        CHECK(policy.OnUnsealStart(false) == (HeadlampCommand{ .setHeadlampOn = std::nullopt, .setFaceLightOn = false }));
        CHECK(!policy.RememberedLightOn() && !policy.SuppressedByProtocol());
        CHECK(policy.OnSealSettled(40.0) == (HeadlampCommand{ .setHeadlampOn = std::nullopt, .setFaceLightOn = true }));
        CHECK(!policy.RestorePending());

        // 4. World reset / helmet unequip clears all state cleanly.
        CHECK(policy.OnUnsealStart(true) == (HeadlampCommand{ .setHeadlampOn = false, .setFaceLightOn = false }));
        CHECK(!policy.OnSealSettled(50.0).Any());
        CHECK(policy.RestorePending());
        policy.Reset();
        CHECK(!policy.RememberedLightOn() && !policy.SuppressedByProtocol() && !policy.RestorePending());
        CHECK(!policy.Tick(51.0, true, false).Any());
    }

    TEST(TestProtocolHeadlampHooks)
    {
        // 1. Animated unseal fires OnUnsealStarted once and does not re-fire on end.
        {
            Rig rig{ TargetState::Sealed };
            rig.protocol.Submit(Request{ .target = TargetState::Unsealed, .kind = RequestKind::Manual });
            rig.protocol.Tick(Context{});
            CHECK(rig.runtime.unsealStartedCount == 1);
            const auto handle = rig.protocol.GetStatus().sceneHandle;
            rig.protocol.OnCue(handle, "suitprotocol.helmet.hide_head");
            rig.protocol.OnCue(handle, "suitprotocol.transition.commit");
            rig.protocol.OnSceneEnd(handle, true);
            CHECK(rig.runtime.unsealStartedCount == 1);
            CHECK(rig.runtime.unsealAbortedCount == 0);

            // Seal back on head -> seat.settled fires OnSealSettled, scene end fires OnSealFinished.
            rig.protocol.Submit(Request{ .target = TargetState::Sealed, .kind = RequestKind::Manual });
            rig.protocol.Tick(Context{});
            const auto sealHandle = rig.protocol.GetStatus().sceneHandle;
            rig.protocol.OnCue(sealHandle, "suitprotocol.helmet.show_head");
            rig.protocol.OnCue(sealHandle, "suitprotocol.transition.commit");
            rig.protocol.OnCue(sealHandle, "suitprotocol.seat.settled");
            CHECK(rig.runtime.sealSettledCount == 1);
            rig.protocol.OnSceneEnd(sealHandle, true);
            CHECK(rig.runtime.sealFinishedCount == 1);
        }

        // 2. Uncommitted unseal interruption triggers immediate headlamp restore (never stranded).
        {
            Rig rig{ TargetState::Sealed };
            rig.protocol.Submit(Request{ .target = TargetState::Unsealed, .kind = RequestKind::Manual });
            rig.protocol.Tick(Context{});
            CHECK(rig.runtime.unsealStartedCount == 1);
            rig.protocol.Interrupt(InterruptReason::Combat);
            CHECK(rig.runtime.unsealAbortedCount == 1);
        }

        // 3. Reconcile during unseal does NOT spuriously invoke headlamp rollback or seal callbacks.
        {
            Rig rig{ TargetState::Sealed };
            rig.protocol.Submit(Request{ .target = TargetState::Unsealed, .kind = RequestKind::Manual });
            rig.protocol.Tick(Context{});
            CHECK(rig.runtime.unsealStartedCount == 1);
            rig.protocol.Reconcile(TargetState::Sealed);
            CHECK(rig.runtime.unsealAbortedCount == 0);
            CHECK(rig.runtime.sealFinishedCount == 0);
        }

        // 4. Instant Snap(Unsealed) and Snap(Sealed) fire unseal-start and seal-finished hooks cleanly.
        {
            Rig rig{ TargetState::Sealed };
            rig.protocol.Snap(TargetState::Unsealed);
            CHECK(rig.runtime.unsealStartedCount == 1);
            CHECK(rig.runtime.unsealAbortedCount == 0);
            rig.protocol.Snap(TargetState::Sealed);
            CHECK(rig.runtime.sealFinishedCount == 1);
        }
    }

    TEST(ProceduralPoseJuiceSequentialFingerRoll)
    {
        using namespace SuitProtocol::Juice;

        // Grab/acquire monotonicity and Thumb > Index > Middle > Ring > Pinky ordering.
        for (std::size_t d = 0; d < kDigitCount; ++d) {
            CHECK(FingerRollAcquireWeight(28.0, 28.0, 40.0, d) == 0.0);
            CHECK(FingerRollAcquireWeight(27.0, 28.0, 40.0, d) == 0.0);
            CHECK(FingerRollAcquireWeight(40.0, 28.0, 40.0, d) == 1.0);
            CHECK(FingerRollAcquireWeight(45.0, 28.0, 40.0, d) == 1.0);
            double prev = -1.0;
            for (double f = 28.0; f <= 40.0; f += 0.25) {
                const double w = FingerRollAcquireWeight(f, 28.0, 40.0, d);
                CHECK(std::isfinite(w) && w >= prev - 1e-12 && w >= 0.0 && w <= 1.0);
                prev = w;
            }
        }
        // Mid-acquire frame: strict sequential stagger ordering.
        const double acqMid = 34.0;
        for (std::size_t d = 0; d + 1 < kDigitCount; ++d) {
            CHECK(FingerRollAcquireWeight(acqMid, 28.0, 40.0, d) >
                  FingerRollAcquireWeight(acqMid, 28.0, 40.0, d + 1));
        }

        // Release monotonicity and Pinky < Ring < Middle < Index < Thumb ordering (pinky opens first).
        for (std::size_t d = 0; d < kDigitCount; ++d) {
            CHECK(FingerRollReleaseWeight(74.0, 74.0, 82.0, d) == 1.0);
            CHECK(FingerRollReleaseWeight(70.0, 74.0, 82.0, d) == 1.0);
            CHECK(FingerRollReleaseWeight(82.0, 74.0, 82.0, d) == 0.0);
            CHECK(FingerRollReleaseWeight(85.0, 74.0, 82.0, d) == 0.0);
            double prev = 2.0;
            for (double f = 74.0; f <= 82.0; f += 0.25) {
                const double w = FingerRollReleaseWeight(f, 74.0, 82.0, d);
                CHECK(std::isfinite(w) && w <= prev + 1e-12 && w >= 0.0 && w <= 1.0);
                prev = w;
            }
        }
        const double relMid = 78.0;
        for (std::size_t d = 0; d + 1 < kDigitCount; ++d) {
            CHECK(FingerRollReleaseWeight(relMid, 74.0, 82.0, d) >
                  FingerRollReleaseWeight(relMid, 74.0, 82.0, d + 1));
        }

        // Peak-contact hold plateau stays exact 1.0 for every digit, and short 4-frame 1P acquire stays bounded.
        for (std::size_t d = 0; d < kDigitCount; ++d) {
            for (double f = 40.0; f <= 74.0; f += 2.0) {
                CHECK(FingerRollHoldEnvelope(f, 28.0, 40.0, 74.0, 82.0, d) == 1.0);
            }
            CHECK(FingerRollAcquireWeight(59.0, 59.0, 63.0, d) == 0.0);
            CHECK(FingerRollAcquireWeight(63.0, 59.0, 63.0, d) == 1.0);
        }
        CHECK(FingerRollAcquireWeight(61.0, 59.0, 63.0, 0) > FingerRollAcquireWeight(61.0, 59.0, 63.0, 4));

        // Verify live grip-library.json EquipFrame carries staggered fingerWeights and exact 1.0 peak contact.
        const auto libPath = FindProjectRoot() / "authoring/grip-library.json";
        if (std::filesystem::is_regular_file(libPath)) {
            std::ifstream in(libPath);
            const auto libJson = nlohmann::json::parse(in);
            const auto motion = Grip::Prepare(libJson, "constellation-v1", {}, false);
            const auto& lin = motion->equip[static_cast<std::size_t>(Grip::EquipClip::Lin)];
            CHECK(lin.size() > 82);
            for (std::size_t d = 0; d < kDigitCount; ++d) {
                CHECK(lin[50].fingerWeights[d] == 1.0);
                CHECK(lin[28].fingerWeights[d] == 0.0);
                CHECK(lin[82].fingerWeights[d] == 0.0);
            }
            for (std::size_t d = 0; d + 1 < kDigitCount; ++d) {
                CHECK(lin[34].fingerWeights[d] > lin[34].fingerWeights[d + 1]);
                CHECK(lin[78].fingerWeights[d] > lin[78].fingerWeights[d + 1]);
            }
        }
    }

    TEST(ProceduralPoseJuiceHipGlanceAndOrthonormality)
    {
        using namespace SuitProtocol::Juice;

        auto makeIdentity = []() -> std::array<float, 16> {
            return { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0.05F, -0.02F, 0.14F, 1 };
        };
        auto checkOrthonormal = [](const std::array<float, 16>& m) {
            for (int i = 0; i < 16; ++i) CHECK(std::isfinite(m[i]));
            for (int c = 0; c < 3; ++c) {
                const float n = m[c * 4] * m[c * 4] + m[c * 4 + 1] * m[c * 4 + 1] + m[c * 4 + 2] * m[c * 4 + 2];
                CHECK(std::abs(n - 1.0F) < 1e-4F);
            }
            const float d01 = m[0] * m[4] + m[1] * m[5] + m[2] * m[6];
            const float d02 = m[0] * m[8] + m[1] * m[9] + m[2] * m[10];
            const float d12 = m[4] * m[8] + m[5] * m[9] + m[6] * m[10];
            CHECK(std::abs(d01) < 1e-4F && std::abs(d02) < 1e-4F && std::abs(d12) < 1e-4F);
        };

        // 1. Pre-stow hip glance: exact 0 outside window, ~8-11 deg total at peak.
        const auto gBefore = EvaluateHipGlance(5.0F, 5.0F, 12.5F, 20.5F);
        const auto gAfter = EvaluateHipGlance(20.5F, 5.0F, 12.5F, 20.5F);
        const auto gPeak = EvaluateHipGlance(12.5F, 5.0F, 12.5F, 20.5F);
        CHECK(gBefore.neckYawRightDeg == 0.0F && gBefore.headPitchDownDeg == 0.0F);
        CHECK(gAfter.neckYawRightDeg == 0.0F && gAfter.headPitchDownDeg == 0.0F);
        const float totalYaw = gPeak.neckYawRightDeg + gPeak.headYawRightDeg;
        const float totalPitch = gPeak.neckPitchDownDeg + gPeak.headPitchDownDeg;
        CHECK(totalYaw >= 8.0F && totalYaw <= 11.0F);
        CHECK(totalPitch >= 8.0F && totalPitch <= 11.0F);

        // 2. Matrix application preserves orthonormality, translation, and verified direction signs.
        auto neck = makeIdentity();
        auto head = makeIdentity();
        ApplyHeadNeckAdditive(neck.data(), head.data(), gPeak);
        checkOrthonormal(neck);
        checkOrthonormal(head);
        CHECK(head[12] == 0.05F && head[13] == -0.02F && head[14] == 0.14F);
        // Verify C_Head face direction (local +Y = actor +Y fwd) tilted toward actor +X (local -Z) and -Z (local -X)!
        // Column 1 of `head` is the rotated local +Y vector:
        CHECK(head[4] < -0.05F); // tilted toward local -X = actor -Z (DOWN)
        CHECK(head[6] < -0.05F); // tilted toward local -Z = actor +X (RIGHT)

        // NaN inputs must never corrupt joint matrices.
        auto untouched = makeIdentity();
        ApplyHeadNeckAdditive(untouched.data(), nullptr,
            { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), 0.0F, 0.0F });
        CHECK(untouched == makeIdentity());
    }

    TEST(TestOrganicMultiFollowerCompanionStagger)
    {
        Status player;
        player.sceneHandle = 99;
        player.active = Request{ .target = TargetState::Unsealed, .kind = RequestKind::Automatic };

        // 1 follower: rank 0 in [0.85, 1.55].
        {
            CompanionStagger stagger;
            const std::array f1{ FollowerProximity{ .actorID = 0x101, .distanceM = 2.5F, .inLineOfSight = true } };
            stagger.Observe(10.0, 5, player, true, f1);
            CHECK(stagger.RankOf(0x101) == 0U);
            const double d0 = stagger.Until(5, TargetState::Unsealed, 0x101) - 10.0;
            CHECK(d0 >= 0.85 && d0 <= 1.55);
        }

        // 2 followers: closer gets rank 0 [0.85, 1.55], farther gets rank 1 [1.65, 2.35].
        {
            CompanionStagger stagger;
            const std::array f2{
                FollowerProximity{ .actorID = 0x202, .distanceM = 5.0F, .inLineOfSight = false },
                FollowerProximity{ .actorID = 0x201, .distanceM = 2.0F, .inLineOfSight = true }
            };
            stagger.Observe(10.0, 5, player, true, f2);
            CHECK(stagger.RankOf(0x201) == 0U);
            CHECK(stagger.RankOf(0x202) == 1U);
            const double d0 = stagger.Until(5, TargetState::Unsealed, 0x201) - 10.0;
            const double d1 = stagger.Until(5, TargetState::Unsealed, 0x202) - 10.0;
            CHECK(d0 >= 0.85 && d0 <= 1.55);
            CHECK(d1 >= 1.65 && d1 <= 2.35);
            CHECK(d0 < d1);
        }

        // 3 followers: strictly ordered across rank 0, 1, 2.
        {
            CompanionStagger stagger;
            const std::array f3{
                FollowerProximity{ .actorID = 0x303, .distanceM = 6.0F, .inLineOfSight = false },
                FollowerProximity{ .actorID = 0x301, .distanceM = 1.8F, .inLineOfSight = true },
                FollowerProximity{ .actorID = 0x302, .distanceM = 3.5F, .inLineOfSight = false }
            };
            stagger.Observe(10.0, 5, player, true, f3);
            const double d0 = stagger.Until(5, TargetState::Unsealed, 0x301) - 10.0;
            const double d1 = stagger.Until(5, TargetState::Unsealed, 0x302) - 10.0;
            const double d2 = stagger.Until(5, TargetState::Unsealed, 0x303) - 10.0;
            CHECK(d0 >= 0.85 && d0 <= 1.55);
            CHECK(d1 >= 1.65 && d1 <= 2.35);
            CHECK(d2 >= 2.40 && d2 <= 3.20);
            CHECK(d0 < d1 && d1 < d2);
        }

        // 5 followers (large squad): LoS breaks near tie, all rank 2..4 capped <= 3.20 s,
        // and confirmed exposure bypasses stagger immediately for every follower.
        {
            CompanionStagger stagger;
            const std::array f5{
                FollowerProximity{ .actorID = 0x505, .distanceM = 9.0F, .inLineOfSight = false },
                FollowerProximity{ .actorID = 0x502, .distanceM = 2.0F, .inLineOfSight = false }, // behind player
                FollowerProximity{ .actorID = 0x501, .distanceM = 2.2F, .inLineOfSight = true },  // in LoS -> beats 0x502
                FollowerProximity{ .actorID = 0x504, .distanceM = 6.5F, .inLineOfSight = false },
                FollowerProximity{ .actorID = 0x503, .distanceM = 4.2F, .inLineOfSight = true }
            };
            stagger.Observe(10.0, 5, player, true, f5);
            CHECK(stagger.RankOf(0x501) == 0U);
            CHECK(stagger.RankOf(0x502) == 1U);
            CHECK(stagger.RankOf(0x503) == 2U);
            CHECK(stagger.RankOf(0x504) == 3U);
            CHECK(stagger.RankOf(0x505) == 4U);

            const std::array ids{ 0x501U, 0x502U, 0x503U, 0x504U, 0x505U };
            std::array<double, 5> delays{};
            for (std::size_t i = 0; i < ids.size(); ++i) {
                delays[i] = stagger.Until(5, TargetState::Unsealed, ids[i]) - 10.0;
            }
            CHECK(delays[0] >= 0.85 && delays[0] <= 1.55);
            CHECK(delays[1] >= 1.65 && delays[1] <= 2.35);
            for (std::size_t i = 2; i < 5; ++i) {
                CHECK(delays[i] >= 2.40 && delays[i] <= 3.20);
            }
            CHECK(delays[0] < delays[1] && delays[1] < delays[2]);
            // Late-joining follower falls cleanly into capped window.
            const double lateDelay = stagger.Until(5, TargetState::Unsealed, 0x599U) - 10.0;
            CHECK(lateDelay >= 2.40 && lateDelay <= 3.20);

            // Confirmed exposure bypasses stagger immediately for every follower in the squad!
            Status sealPlayer;
            sealPlayer.sceneHandle = 100;
            sealPlayer.active = Request{ .target = TargetState::Sealed, .kind = RequestKind::Automatic };
            stagger.Observe(20.0, 5, sealPlayer, true, f5);
            for (std::uint32_t id : ids) {
                AutoPolicy policy;
                const double deadline = stagger.Until(5, TargetState::Sealed, id);
                CHECK(deadline > 20.8);
                CHECK(policy.Update({ .now = 20.0, .breathable = false, .current = TargetState::Unsealed,
                    .startNotBefore = deadline }) == AutoAction::None);
                CHECK(policy.Update({ .now = 20.15, .breathable = false, .current = TargetState::Unsealed,
                    .startNotBefore = deadline }) == AutoAction::AnimateSeal);
            }
        }
    }

    TEST(TestCompanionStaggerNeedsProximitySampleOnlyOnNewAutoScene)
    {
        CompanionStagger stagger;
        Status idle;
        CHECK(!stagger.NeedsProximitySample(idle, true));
        CHECK(!stagger.NeedsProximitySample(idle, false));

        Status active;
        active.sceneHandle = 77;
        active.active = Request{ .target = TargetState::Unsealed, .kind = RequestKind::Automatic };
        CHECK(!stagger.NeedsProximitySample(active, false));
        CHECK(stagger.NeedsProximitySample(active, true));

        const std::array f1{ FollowerProximity{ .actorID = 0x501, .distanceM = 2.0F, .inLineOfSight = true } };
        stagger.Observe(1.0, 5, active, true, f1);
        // Same scene handle: no further proximity sampling needed on subsequent frames.
        CHECK(!stagger.NeedsProximitySample(active, true));

        // New scene handle needs fresh proximity sample.
        active.sceneHandle = 78;
        CHECK(stagger.NeedsProximitySample(active, true));

        // Returning to idle clears m_scene so a reused handle would sample again.
        stagger.Observe(2.0, 5, idle, true, {});
        CHECK(!stagger.NeedsProximitySample(idle, true));
        active.sceneHandle = 77;
        CHECK(stagger.NeedsProximitySample(active, true));
    }

    TEST(FirstPersonBrowSweepAlphaCurveShaping)
    {
        using namespace FirstPerson;

        // Boundary values & clamping (including out-of-range and NaN).
        CHECK(EvaluateBrowSweepFadeIn(-0.5F) == 0.0F);
        CHECK(EvaluateBrowSweepFadeIn(0.0F) == 0.0F);
        CHECK(EvaluateBrowSweepFadeIn(1.0F) == 1.0F);
        CHECK(EvaluateBrowSweepFadeIn(1.5F) == 1.0F);
        CHECK(EvaluateBrowSweepFadeIn(std::numeric_limits<float>::quiet_NaN()) == 0.0F);

        CHECK(EvaluateBrowSweepFadeOut(-0.5F) == 1.0F);
        CHECK(EvaluateBrowSweepFadeOut(0.0F) == 1.0F);
        CHECK(EvaluateBrowSweepFadeOut(1.0F) == 0.0F);
        CHECK(EvaluateBrowSweepFadeOut(1.5F) == 0.0F);
        CHECK(EvaluateBrowSweepFadeOut(std::numeric_limits<float>::quiet_NaN()) == 1.0F);

        // Strict monotonicity and exact near-plane symmetry: FadeOut(t) == FadeIn(1 - t).
        float prevIn = -1.0F;
        float prevOut = 2.0F;
        for (int i = 0; i <= 100; ++i) {
            const float t = static_cast<float>(i) / 100.0F;
            const float inVal = EvaluateBrowSweepFadeIn(t);
            const float outVal = EvaluateBrowSweepFadeOut(t);
            const float mirrorIn = EvaluateBrowSweepFadeIn(1.0F - t);
            CHECK(inVal >= 0.0F && inVal <= 1.0F);
            CHECK(outVal >= 0.0F && outVal <= 1.0F);
            CHECK(inVal > prevIn);
            CHECK(outVal < prevOut);
            CHECK(std::abs(outVal - mirrorIn) < 1e-5F);
            prevIn = inVal;
            prevOut = outVal;
        }
        // Asymmetric near-plane shaping: stays ghostly near eye line (< 5% at t=0.25 on FadeIn and t=0.75 on FadeOut).
        CHECK(EvaluateBrowSweepFadeIn(0.25F) < 0.05F);
        CHECK(EvaluateBrowSweepFadeOut(0.75F) < 0.05F);
        CHECK(EvaluateBrowSweepFadeIn(0.75F) > 0.70F);
        CHECK(EvaluateBrowSweepFadeOut(0.25F) > 0.70F);

        // Mid-fade reversal starts seamlessly at fromAlpha and reaches target.
        CHECK(std::abs(EvaluateBrowSweepAlpha(0.0F, true, 0.42F) - 0.42F) < 1e-5F);
        CHECK(std::abs(EvaluateBrowSweepAlpha(1.0F, true, 0.42F) - 1.0F) < 1e-5F);
        CHECK(std::abs(EvaluateBrowSweepAlpha(0.0F, false, 0.65F) - 0.65F) < 1e-5F);
        CHECK(std::abs(EvaluateBrowSweepAlpha(1.0F, false, 0.65F) - 0.0F) < 1e-5F);
    }

    TEST(FirstPersonPerspectiveHandoffProgressMapping)
    {
        using namespace FirstPerson;

        // 1. 1P Equip -> 3P Equip default (held_to_head, exact 1:1 53-frame lift window + "enter" prop migration).
        {
            const auto plan = PlanPerspectiveHandoff({
                .currentNode = HelmetScenes::Equip1P,
                .currentTimeSec = 20.0F / 30.0F,
                .toFirstPerson = false,
                .committed = false,
                .equipStyle = HelmetEquip::Lin
            });
            CHECK(plan.has_value());
            CHECK(std::string_view{ plan->targetNode } == HelmetScenes::SealFromHold);
            CHECK(std::abs(plan->targetFrame - 38.0F) < 1e-3F); // 18 + 20
            CHECK(std::abs(plan->startTimeSec - (38.0F / 30.0F)) < 1e-4F);
            CHECK(!plan->missedHairFadeOut);
        }
        // Late pre-commit 1P Equip -> 3P past hair.fade_out (F45 -> held_to_head F63 > F62) flags missedHairFadeOut.
        {
            const auto plan = PlanPerspectiveHandoff({
                .currentNode = HelmetScenes::Equip1P,
                .currentTimeSec = 45.0F / 30.0F,
                .toFirstPerson = false,
                .committed = false,
                .equipStyle = HelmetEquip::Lin
            });
            CHECK(plan.has_value());
            CHECK(std::abs(plan->targetFrame - 63.0F) < 1e-3F);
            CHECK(plan->missedHairFadeOut);
            CHECK(plan->targetFrame < 71.0F);
        }
        // 1P Equip -> explicit stowed_to_head (and Heller/tucked variants) maps cleanly onto each 53-frame lift window.
        for (const auto& [target3P, liftStart, commitFrame] : std::array<std::tuple<const char*, float, float>, 4>{ {
                 { HelmetScenes::Seal, 35.0F, 88.0F },
                 { HelmetScenes::SealTucked, 30.0F, 83.0F },
                 { HelmetScenes::SealHeller, 29.0F, 82.0F },
                 { HelmetScenes::SealHellerTucked, 24.0F, 77.0F }
             } }) {
            const auto to3P = PlanPerspectiveHandoff({
                .currentNode = HelmetScenes::Equip1P,
                .currentTimeSec = 25.0F / 30.0F,
                .toFirstPerson = false,
                .committed = false,
                .explicitTargetNode = target3P
            });
            CHECK(to3P.has_value());
            CHECK(std::string_view{ to3P->targetNode } == target3P);
            CHECK(std::abs(to3P->targetFrame - (liftStart + 25.0F)) < 1e-3F);

            // Round-trip 3P -> 1P recovers the exact 1P frame!
            const auto back1P = PlanPerspectiveHandoff({
                .currentNode = target3P,
                .currentTimeSec = to3P->startTimeSec,
                .toFirstPerson = true,
                .committed = false
            });
            CHECK(back1P.has_value());
            CHECK(std::string_view{ back1P->targetNode } == HelmetScenes::Equip1P);
            CHECK(std::abs(back1P->targetFrame - 25.0F) < 1e-3F);

            // Early hip-pickup 3P frame (< liftStart) clamps cleanly to 1P F0 (startTime=0).
            const auto early1P = PlanPerspectiveHandoff({
                .currentNode = target3P,
                .currentTimeSec = 5.0F / 30.0F,
                .toFirstPerson = true,
                .committed = false
            });
            CHECK(early1P.has_value());
            CHECK(early1P->targetFrame == 0.0F && early1P->startTimeSec == 0.0F);

            // Near-commit 3P frame clamps strictly below 1P commit (F52 <= F53 - 1) and flags missedFirstPersonFadeOut.
            const auto late1P = PlanPerspectiveHandoff({
                .currentNode = target3P,
                .currentTimeSec = (commitFrame - 0.2F) / 30.0F,
                .toFirstPerson = true,
                .committed = false
            });
            CHECK(late1P.has_value());
            CHECK(late1P->targetFrame <= 52.0F + 1e-3F);
            CHECK(late1P->missedFirstPersonFadeOut);

            // At/past commit frame refuses handoff cleanly.
            CHECK(!PlanPerspectiveHandoff({
                .currentNode = target3P,
                .currentTimeSec = commitFrame / 30.0F,
                .toFirstPerson = true,
                .committed = false
            }).has_value());
        }

        // 2. 1P Remove <-> 3P Remove (head_to_stowed / head_to_held / tucked) exact bidirectional mapping.
        {
            const auto to3P = PlanPerspectiveHandoff({
                .currentNode = HelmetScenes::Remove1P,
                .currentTimeSec = 10.0F / 30.0F,
                .toFirstPerson = false,
                .committed = false,
                .manualRequest = false,
                .beltClip = true
            });
            CHECK(to3P.has_value());
            CHECK(std::string_view{ to3P->targetNode } == HelmetScenes::Unseal);
            CHECK(std::abs(to3P->targetFrame - 52.0F) < 1e-3F); // 42 + 10

            const auto back1P = PlanPerspectiveHandoff({
                .currentNode = HelmetScenes::Unseal,
                .currentTimeSec = to3P->startTimeSec,
                .toFirstPerson = true,
                .committed = false
            });
            CHECK(back1P.has_value());
            CHECK(std::string_view{ back1P->targetNode } == HelmetScenes::Remove1P);
            CHECK(std::abs(back1P->targetFrame - 10.0F) < 1e-3F);

            // Early 3P reach (< F42) maps cleanly to 1P F0.
            const auto earlyRemove = PlanPerspectiveHandoff({
                .currentNode = HelmetScenes::UnsealTucked,
                .currentTimeSec = 15.0F / 30.0F,
                .toFirstPerson = true,
                .committed = false
            });
            CHECK(earlyRemove.has_value());
            CHECK(earlyRemove->targetFrame == 0.0F);
        }

        // 3. Post-commit Removal handoff (helmet carried in hand while lowering):
        // 1P F21..F75 -> 3P Remove @62.5f (fires F63 prop reattach), 1P F75..F112 -> 3P HoldStow @0f,
        // 3P F63..F105 -> 1P Remove1P @20.5f (fires F21 prop reattach).
        {
            const auto earlyPost1PTo3P = PlanPerspectiveHandoff({
                .currentNode = HelmetScenes::Remove1P,
                .currentTimeSec = 40.0F / 30.0F,
                .toFirstPerson = false,
                .committed = true,
                .manualRequest = false,
                .beltClip = true
            });
            CHECK(earlyPost1PTo3P.has_value());
            CHECK(std::string_view{ earlyPost1PTo3P->targetNode } == HelmetScenes::Unseal);
            CHECK(std::abs(earlyPost1PTo3P->targetFrame - 62.5F) < 1e-3F);

            const auto latePost1PTo3P = PlanPerspectiveHandoff({
                .currentNode = HelmetScenes::Remove1P,
                .currentTimeSec = 85.0F / 30.0F,
                .toFirstPerson = false,
                .committed = true,
                .manualRequest = false,
                .beltClip = true
            });
            CHECK(latePost1PTo3P.has_value());
            CHECK(std::string_view{ latePost1PTo3P->targetNode } == HelmetScenes::HoldStow(true));
            CHECK(latePost1PTo3P->targetFrame == 0.0F);

            // Past F112 (right before F114 destroy) refuses handoff cleanly.
            CHECK(!PlanPerspectiveHandoff({
                .currentNode = HelmetScenes::Remove1P,
                .currentTimeSec = 113.0F / 30.0F,
                .toFirstPerson = false,
                .committed = true
            }).has_value());

            const auto post3PTo1P = PlanPerspectiveHandoff({
                .currentNode = HelmetScenes::Unseal,
                .currentTimeSec = 80.0F / 30.0F,
                .toFirstPerson = true,
                .committed = true
            });
            CHECK(post3PTo1P.has_value());
            CHECK(std::string_view{ post3PTo1P->targetNode } == HelmetScenes::Remove1P);
            CHECK(std::abs(post3PTo1P->targetFrame - 20.5F) < 1e-3F);

            // Late 3P removal (>= F105, already near waist) refuses handoff cleanly.
            CHECK(!PlanPerspectiveHandoff({
                .currentNode = HelmetScenes::Unseal,
                .currentTimeSec = 110.0F / 30.0F,
                .toFirstPerson = true,
                .committed = true
            }).has_value());
        }

        // 4. Committed equip transitions, uncommitted past-commit frames, hold/segment nodes, same-POV, and invalid times are refused.
        CHECK(!PlanPerspectiveHandoff({ .currentNode = HelmetScenes::Equip1P, .currentTimeSec = 0.5F, .toFirstPerson = false, .committed = true }).has_value());
        CHECK(!PlanPerspectiveHandoff({ .currentNode = HelmetScenes::Remove1P, .currentTimeSec = 21.0F / 30.0F, .toFirstPerson = false, .committed = false }).has_value());
        CHECK(!PlanPerspectiveHandoff({ .currentNode = HelmetScenes::Equip1P, .currentTimeSec = 0.5F, .toFirstPerson = true, .committed = false }).has_value());
        CHECK(!PlanPerspectiveHandoff({ .currentNode = HelmetScenes::Hold, .currentTimeSec = 0.2F, .toFirstPerson = true, .committed = false }).has_value());
        CHECK(!PlanPerspectiveHandoff({ .currentNode = "suitprotocol.route.helmet.head_to_stowed/segment-2", .currentTimeSec = 0.2F, .toFirstPerson = true, .committed = false }).has_value());
        CHECK(!PlanPerspectiveHandoff({ .currentNode = HelmetScenes::Equip1P, .currentTimeSec = -0.1F, .toFirstPerson = false, .committed = false }).has_value());
        CHECK(!PlanPerspectiveHandoff({ .currentNode = HelmetScenes::Equip1P, .currentTimeSec = std::numeric_limits<float>::quiet_NaN(), .toFirstPerson = false, .committed = false }).has_value());
    }

    TEST(TestProtocolPerspectiveHandoffAndFallback)
    {
        // 1. Pre-commit 1P -> 3P via CameraChanged interrupt keeps scene alive on same handle and completes cleanly.
        for (const bool removing : { false, true }) {
            const auto startState = removing ? TargetState::Sealed : TargetState::Unsealed;
            const auto targetState = removing ? TargetState::Unsealed : TargetState::Sealed;
            auto [runtime, protocol] = Rig{ startState };
            runtime.allowPerspectiveSwitch = true;
            protocol.Submit(RequestFor(targetState, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            CHECK(handle != 0);

            runtime.nodeTransitionState = NodeTransitionState::Pending;
            protocol.Interrupt(InterruptReason::CameraChanged);
            const auto switching = protocol.GetStatus();
            CHECK(switching.active && switching.sceneHandle == handle);
            CHECK(!switching.committed);
            CHECK(switching.redirecting);
            CHECK(runtime.perspectiveSwitches.size() == 1);
            CHECK(runtime.perspectiveSwitches[0].handle == handle);
            CHECK(!runtime.perspectiveSwitches[0].toFirstPerson);

            // Stale commit cue from outgoing node is ignored while in flight.
            protocol.OnCue(handle, "suitprotocol.transition.commit");
            CHECK(!protocol.GetStatus().committed);

            // Duplicate perspective switch while in flight is refused.
            CHECK(!protocol.TrySwitchPerspective(true));
            CHECK(runtime.perspectiveSwitches.size() == 1);

            // Node transition completes handoff; new node commits and ends cleanly.
            protocol.OnNodeTransition(handle);
            CHECK(!protocol.GetStatus().redirecting);
            protocol.OnCue(handle, "suitprotocol.transition.commit");
            CHECK(protocol.GetStatus().committed);
            protocol.OnSceneEnd(handle, true);
            CHECK(!protocol.GetStatus().active);
            CHECK(protocol.GetStatus().stable == targetState);
            CHECK(runtime.visualSealed == IsSealed(targetState));
        }

        // 2. Pre-commit 3P -> 1P via TrySwitchPerspective(true) hands off seamlessly.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowPerspectiveSwitch = true;
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            CHECK(handle != 0);

            runtime.nodeTransitionState = NodeTransitionState::Pending;
            CHECK(protocol.TrySwitchPerspective(true));
            CHECK(protocol.GetStatus().redirecting);
            CHECK(runtime.perspectiveSwitches.size() == 1 && runtime.perspectiveSwitches[0].toFirstPerson);
            protocol.OnNodeTransition(handle);
            CHECK(!protocol.GetStatus().redirecting);
            protocol.OnCue(handle, "suitprotocol.transition.commit");
            protocol.OnSceneEnd(handle, true);
            CHECK(protocol.GetStatus().stable == TargetState::Sealed);
        }

        // 3. Post-commit CameraChanged must NOT call SwitchPerspective and settles cleanly without retry.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowPerspectiveSwitch = true;
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            protocol.OnCue(handle, "suitprotocol.transition.commit");
            CHECK(protocol.GetStatus().committed);
            CHECK(!protocol.TrySwitchPerspective(false));
            protocol.Interrupt(InterruptReason::CameraChanged);
            CHECK(runtime.perspectiveSwitches.empty());
            CHECK(!protocol.GetStatus().active);
            CHECK(protocol.GetStatus().stable == TargetState::Sealed);
        }

        // 3b. Post-commit Removal while carried in hand (before hold.enter) allows seamless 1P <-> 3P handoff.
        {
            auto [runtime, protocol] = Rig{ TargetState::Sealed };
            runtime.allowPerspectiveSwitch = true;
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            protocol.OnCue(handle, "suitprotocol.helmet.hide_head");
            protocol.OnCue(handle, "suitprotocol.transition.commit");
            CHECK(protocol.GetStatus().committed);
            CHECK(protocol.GetStatus().carrier == HelmetCarrier::Hand);
            CHECK(!protocol.GetStatus().holdingHelmet);

            runtime.nodeTransitionState = NodeTransitionState::Pending;
            protocol.Interrupt(InterruptReason::CameraChanged);
            CHECK(protocol.GetStatus().active);
            CHECK(protocol.GetStatus().redirecting);
            CHECK(runtime.perspectiveSwitches.size() == 1);
            CHECK(!runtime.perspectiveSwitches[0].toFirstPerson);
            CHECK(runtime.perspectiveSwitches[0].committed);

            protocol.OnNodeTransition(handle);
            // Destination re-fires hide_head/commit idempotently without disturbing committed state.
            protocol.OnCue(handle, "suitprotocol.helmet.hide_head");
            protocol.OnCue(handle, "suitprotocol.transition.commit");
            CHECK(protocol.GetStatus().committed);
            CHECK(protocol.GetStatus().carrier == HelmetCarrier::Hand);
            // Once hold.enter fires, waist hold is 3P-only and refuses 3P -> 1P handoff.
            protocol.OnCue(handle, "suitprotocol.hold.enter");
            CHECK(!protocol.TrySwitchPerspective(true));
            protocol.OnSceneEnd(handle, true);
            CHECK(protocol.GetStatus().stable == TargetState::Unsealed);
        }

        // 4. Refused SwitchPerspective (e.g. target 3D null / ReplaceNode rejected) falls back to existing CameraChanged abort.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowPerspectiveSwitch = false;
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            protocol.Interrupt(InterruptReason::CameraChanged);
            CHECK(runtime.perspectiveSwitches.empty());
            CHECK(!protocol.GetStatus().active);
            CHECK(protocol.GetStatus().stable == TargetState::Unsealed);
            CHECK(!runtime.visualSealed);
            CHECK(runtime.stowedHelmetVisible);
        }
    }

    TEST(TestRedirectMotionTrajectoryMapping)
    {
        // 1. Lin stowed_to_head (clipped) -> LowerToStow: monotone hip return before F27.5,
        //    seamless handoff into abort_to_stowed (helmet_head_to_held) across F27.5..F78.
        {
            float prevStow = 100.0F;
            for (float f = 11.0F; f < 27.5F; f += 1.5F) {
                const auto p = PlanRedirectMotion({
                    .kind = RedirectKind::LowerToStow,
                    .activeNode = HelmetScenes::Seal,
                    .currentFrame = f,
                    .beltClip = true
                });
                CHECK(std::string_view{ p.targetNode } == HelmetScenes::AbortToStowedStow);
                CHECK(p.targetFrame >= 0.0F && p.targetFrame <= 14.0F);
                CHECK(p.targetFrame <= prevStow + 1e-4F);
                prevStow = p.targetFrame;
            }
            // Mid-lift F35..F47 must route to abort_to_stowed (never yank 80 cm down to stow F0).
            float prevLower = 200.0F;
            for (float f = 27.5F; f <= 78.0F; f += 2.5F) {
                const auto p = PlanRedirectMotion({
                    .kind = RedirectKind::LowerToStow,
                    .activeNode = HelmetScenes::Seal,
                    .currentFrame = f,
                    .beltClip = true
                });
                CHECK(std::string_view{ p.targetNode } == HelmetScenes::AbortToStowed);
                CHECK(p.targetFrame >= 73.0F && p.targetFrame <= 140.0F);
                CHECK(p.targetFrame <= prevLower + 1e-4F);
                prevLower = p.targetFrame;
            }
            // Exact mirror symmetry on F40..F78 (151 - f).
            const auto mid = PlanRedirectMotion({
                .kind = RedirectKind::LowerToStow,
                .activeNode = HelmetScenes::Seal,
                .currentFrame = 55.0F,
                .beltClip = true
            });
            CHECK(std::abs(mid.targetFrame - 96.0F) < 0.05F);
            // Tucked Lin continuous equip routes to tucked abort nodes.
            const auto tuckedEarly = PlanRedirectMotion({
                .kind = RedirectKind::LowerToStow,
                .activeNode = HelmetScenes::SealTucked,
                .currentFrame = 18.0F,
                .beltClip = false
            });
            CHECK(std::string_view{ tuckedEarly.targetNode } == HelmetScenes::AbortToStowedTuckedStow);
            CHECK(tuckedEarly.targetFrame > 5.0F && tuckedEarly.targetFrame <= 12.0F);
            const auto tuckedMid = PlanRedirectMotion({
                .kind = RedirectKind::LowerToStow,
                .activeNode = HelmetScenes::SealTucked,
                .currentFrame = 45.0F,
                .beltClip = false
            });
            CHECK(std::string_view{ tuckedMid.targetNode } == HelmetScenes::AbortToStowedTucked);
            CHECK(std::abs(tuckedMid.targetFrame - 101.0F) < 0.05F);
        }

        // 2. Heller continuous & held_to_head -> LowerToStow stays in front of face (>= F100)
        //    instead of pushing backward through the forehead into F74..F95.
        {
            for (const char* node : { HelmetScenes::SealHeller, HelmetScenes::SealHellerTucked }) {
                const bool beltClip = node == std::string_view{ HelmetScenes::SealHeller };
                const float maxF = beltClip ? 72.0F : 67.0F;
                const float startF = beltClip ? 40.0F : 35.0F;
                float prev = 200.0F;
                for (float f = startF; f <= maxF; f += 4.0F) {
                    const auto p = PlanRedirectMotion({
                        .kind = RedirectKind::LowerToStow,
                        .activeNode = node,
                        .currentFrame = f,
                        .beltClip = beltClip
                    });
                    CHECK(std::string_view{ p.targetNode } == HelmetScenes::Abort(beltClip));
                    CHECK(p.targetFrame >= 100.0F && p.targetFrame <= 112.0F);
                    CHECK(p.targetFrame <= prev + 1e-4F);
                    CHECK(p.blendInSec >= 0.28F);
                    prev = p.targetFrame;
                }
            }
            const auto heldLin = PlanRedirectMotion({
                .kind = RedirectKind::LowerToStow,
                .activeNode = HelmetScenes::SealFromHold,
                .currentFrame = 20.0F,
                .beltClip = true
            });
            CHECK(std::string_view{ heldLin.targetNode } == HelmetScenes::AbortToStowed);
            CHECK(std::abs(heldLin.targetFrame - 114.0F) < 0.05F);
            const auto heldHeller = PlanRedirectMotion({
                .kind = RedirectKind::LowerToStow,
                .activeNode = HelmetScenes::SealFromHoldHeller,
                .currentFrame = 55.0F,
                .beltClip = true
            });
            CHECK(std::string_view{ heldHeller.targetNode } == HelmetScenes::AbortToStowed);
            CHECK(heldHeller.targetFrame >= 100.0F && heldHeller.targetFrame <= 104.0F);
        }

        // 3. Pickup (hold / hold.tucked) -> LowerToStow & RaiseFromHand.
        {
            const auto earlyCancel = PlanRedirectMotion({
                .kind = RedirectKind::LowerToStow,
                .activeNode = HelmetScenes::Hold,
                .currentFrame = 15.0F,
                .beltClip = true
            });
            CHECK(std::string_view{ earlyCancel.targetNode } == HelmetScenes::AbortToStowedStow);
            CHECK(earlyCancel.targetFrame >= 13.0F && earlyCancel.targetFrame <= 14.5F);
            const auto lateCancel = PlanRedirectMotion({
                .kind = RedirectKind::LowerToStow,
                .activeNode = HelmetScenes::Hold,
                .currentFrame = 33.0F,
                .beltClip = true
            });
            CHECK(lateCancel.targetFrame == 0.0F);

            // Promote pickup pre-unclip (F16) keeps F21 tether.unclip ahead; post-unclip (F24) skips F21.
            const auto preUnclipPromote = PlanRedirectMotion({
                .kind = RedirectKind::RaiseFromHand,
                .activeNode = HelmetScenes::Hold,
                .currentFrame = 16.0F,
                .beltClip = true,
                .chosenStyle = HelmetEquip::Heller
            });
            CHECK(std::string_view{ preUnclipPromote.targetNode } == HelmetScenes::SealHeller);
            CHECK(preUnclipPromote.targetFrame >= 12.0F && preUnclipPromote.targetFrame < 21.0F);
            const auto postUnclipPromote = PlanRedirectMotion({
                .kind = RedirectKind::RaiseFromHand,
                .activeNode = HelmetScenes::Hold,
                .currentFrame = 24.0F,
                .beltClip = true,
                .chosenStyle = HelmetEquip::Lin
            });
            CHECK(std::string_view{ postUnclipPromote.targetNode } == HelmetScenes::Seal);
            CHECK(postUnclipPromote.targetFrame >= 22.0F);
        }

        // 4. RaiseFromHand during lowering (F63..F140), stowing (F0..F15), and stationary waist hold.
        {
            // Head-to-chest (F63..F122): Lin continuity, stays strictly before F62 hair.fade_out.
            for (float f = 63.0F; f <= 122.0F; f += 5.0F) {
                const auto p = PlanRedirectMotion({
                    .kind = RedirectKind::RaiseFromHand,
                    .activeNode = HelmetScenes::UnsealHold,
                    .currentFrame = f,
                    .beltClip = true,
                    .chosenStyle = HelmetEquip::Heller // Must keep Lin continuity during active lowering.
                });
                CHECK(std::string_view{ p.targetNode } == HelmetScenes::SealFromHold);
                CHECK(p.targetFrame >= 12.0F && p.targetFrame <= 61.0F);
                CHECK(p.committedStyle == HelmetEquip::Lin);
            }
            // Chest-to-waist tail (F123..F140): enters stowed_to_head strictly past F21 unclip.
            float prevTail = 100.0F;
            for (float f = 123.0F; f <= 140.0F; f += 3.0F) {
                const auto p = PlanRedirectMotion({
                    .kind = RedirectKind::RaiseFromHand,
                    .activeNode = HelmetScenes::UnsealHold,
                    .currentFrame = f,
                    .beltClip = true,
                    .chosenStyle = HelmetEquip::Heller
                });
                CHECK(std::string_view{ p.targetNode } == HelmetScenes::Seal);
                CHECK(p.targetFrame >= 26.0F && p.targetFrame <= 38.0F);
                CHECK(p.targetFrame <= prevTail + 1e-4F);
                CHECK(p.committedStyle == HelmetEquip::Lin);
                prevTail = p.targetFrame;
            }
            // Stowing (clipped & tucked): enters continuous equip post-unclip / post-attach.
            const auto stowClipRaise = PlanRedirectMotion({
                .kind = RedirectKind::RaiseFromHand,
                .activeNode = "suitprotocol.route.helmet.head_to_held/segment-3",
                .currentFrame = 12.0F,
                .beltClip = true
            });
            CHECK(std::string_view{ stowClipRaise.targetNode } == HelmetScenes::Seal);
            CHECK(stowClipRaise.targetFrame >= 22.0F && stowClipRaise.targetFrame <= 26.0F);
            const auto stowTuckRaise = PlanRedirectMotion({
                .kind = RedirectKind::RaiseFromHand,
                .activeNode = HelmetScenes::AbortToStowedTuckedStow,
                .currentFrame = 10.0F,
                .beltClip = false
            });
            CHECK(std::string_view{ stowTuckRaise.targetNode } == HelmetScenes::SealTucked);
            CHECK(stowTuckRaise.targetFrame >= 16.0F && stowTuckRaise.targetFrame <= 21.5F);
            // Stationary waist hold: starts at F26 (waist sweep) and honors variation style.
            const auto waistHoldHeller = PlanRedirectMotion({
                .kind = RedirectKind::RaiseFromHand,
                .activeNode = "suitprotocol.route.helmet.hold/segment-2",
                .currentFrame = 15.0F,
                .beltClip = false,
                .chosenStyle = HelmetEquip::Heller
            });
            CHECK(std::string_view{ waistHoldHeller.targetNode } == HelmetScenes::SealHeller);
            CHECK(waistHoldHeller.targetFrame == 26.0F);
            CHECK(waistHoldHeller.committedStyle == HelmetEquip::Heller);
            CHECK(waistHoldHeller.audioCue == RedirectAudioCue::None);
        }

        // 5. FastRemoveFromHead (post-commit settle tail) & 1P reversals + QuickPickupFromHip.
        {
            const auto earlyTail = PlanRedirectMotion({
                .kind = RedirectKind::FastRemoveFromHead,
                .activeNode = HelmetScenes::Seal,
                .currentFrame = 92.0F,
                .beltClip = true,
                .manualRequest = true
            });
            CHECK(std::string_view{ earlyTail.targetNode } == HelmetScenes::UnsealHold);
            CHECK(earlyTail.targetFrame >= 50.0F && earlyTail.targetFrame <= 56.0F);
            CHECK(earlyTail.audioCue == RedirectAudioCue::None); // Too close to F63 hide_head to restart full track.
            const auto midTail = PlanRedirectMotion({
                .kind = RedirectKind::FastRemoveFromHead,
                .activeNode = HelmetScenes::Seal,
                .currentFrame = 125.0F,
                .beltClip = true,
                .manualRequest = true
            });
            CHECK(midTail.targetFrame >= 35.0F && midTail.targetFrame <= 45.0F);
            CHECK(midTail.audioCue == RedirectAudioCue::FirstPersonRemove);
            CHECK(midTail.armThirdPersonHoldAudioCut);
            const auto lateTail = PlanRedirectMotion({
                .kind = RedirectKind::FastRemoveFromHead,
                .activeNode = HelmetScenes::Seal,
                .currentFrame = 175.0F,
                .beltClip = true,
                .manualRequest = true
            });
            CHECK(lateTail.targetFrame == 0.0F);

            // 1P exact mirror + adaptive wider blend on late hip return (F100).
            const auto fpLower = PlanRedirectMotion({
                .kind = RedirectKind::LowerToStow,
                .activeNode = HelmetScenes::Equip1P,
                .currentFrame = 25.0F,
                .firstPerson = true
            });
            CHECK(std::string_view{ fpLower.targetNode } == HelmetScenes::Remove1P);
            CHECK(std::abs(fpLower.targetFrame - 49.0F) < 0.05F);
            const auto fpRaiseLate = PlanRedirectMotion({
                .kind = RedirectKind::RaiseFromHand,
                .activeNode = HelmetScenes::Remove1P,
                .currentFrame = 102.0F,
                .firstPerson = true
            });
            CHECK(std::string_view{ fpRaiseLate.targetNode } == HelmetScenes::Equip1P);
            CHECK(fpRaiseLate.targetFrame == 0.0F);
            CHECK(fpRaiseLate.blendInSec >= 0.34F);
            // High 1P raise (F28 -> Equip1P F43) stays before F44 fade_out and plays no bogus stow sound.
            const auto fpRaiseHigh = PlanRedirectMotion({
                .kind = RedirectKind::RaiseFromHand,
                .activeNode = HelmetScenes::Remove1P,
                .currentFrame = 28.0F,
                .firstPerson = true
            });
            CHECK(fpRaiseHigh.targetFrame == 43.0F);
            CHECK(fpRaiseHigh.audioCue == RedirectAudioCue::None);

            // QuickPickupFromHip must always start at F0 so stow.suspend hides the visible hip proxy.
            const auto quickHip = PlanRedirectMotion({
                .kind = RedirectKind::QuickPickupFromHip,
                .activeNode = HelmetScenes::AbortToStowedStow,
                .currentFrame = 16.5F,
                .beltClip = true,
                .handPropAlive = true,
                .chosenStyle = HelmetEquip::Lin
            });
            CHECK(std::string_view{ quickHip.targetNode } == HelmetScenes::SealFromHold);
            CHECK(quickHip.targetFrame == 0.0F);
        }
    }

    TEST(TestBeltTetherAndStaleAirlockRejectNonFiniteInputs)
    {
        const float qnan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();

        // Non-finite suit profile and morph weights must never produce NaN/Inf anchor or pivot transforms.
        {
            SuitHipProfile badSuit{};
            badSuit.beltRadius = qnan;
            badSuit.upperHipRadius = inf;
            badSuit.lowerHipRadius = -inf;
            badSuit.beltNormalAzRad = qnan;
            badSuit.beltNormalPitchRad = inf;
            badSuit.morphHeavyDelta = qnan;
            badSuit.morphMuscularDelta = inf;
            badSuit.morphThinDelta = -inf;
            badSuit.morphMeasured = true;

            const BodyMorphWeights badMorph{ .thin = qnan, .muscular = inf, .heavy = -inf };
            const auto morphed = ApplyBodyMorphToSuitProfile(badSuit, badMorph);
            CHECK(std::isfinite(morphed.beltRadius));
            CHECK(std::isfinite(morphed.upperHipRadius));
            CHECK(std::isfinite(morphed.lowerHipRadius));

            Grip::HelmetProfile badHelmet{};
            badHelmet.hasCollarHook = true;
            badHelmet.collarHookPoint = { qnan, inf, -inf };
            badHelmet.collarRimOut = { inf, qnan, 0.0 };

            const auto layout = SolveBeltTetherLayout(morphed, &badHelmet);
            auto allFinite3 = [](const std::array<float, 3>& v) {
                return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
            };
            auto allFinite9 = [](const std::array<float, 9>& m) {
                for (float x : m) {
                    if (!std::isfinite(x)) return false;
                }
                return true;
            };
            CHECK(allFinite3(layout.anchorInHips.translation));
            CHECK(allFinite9(layout.anchorInHips.rotation));
            CHECK(allFinite3(layout.pivotOriginInAnchor));
            CHECK(allFinite3(layout.cradleInPivot));
            CHECK(allFinite3(layout.helmetInPivot.translation));
            CHECK(allFinite9(layout.helmetInPivot.rotation));
            CHECK(std::isfinite(layout.emptyRestOutRad));
            CHECK(std::isfinite(layout.loadedRestOutRad));

            std::array<BeltSkinBoneWorld, kBeltSkinBoneCount> badBones{};
            badBones[0].valid = true;
            badBones[0].world.translation = { qnan, inf, 0.0F };
            badBones[0].world.rotation = { qnan, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F };
            const auto live = EvaluateLiveBeltAnchorInHips(layout, badBones);
            CHECK(allFinite3(live.translation));
            CHECK(allFinite9(live.rotation));
        }

        // Non-finite clock samples must never poison StaleAirlockGuard state or invoke the probe.
        {
            StaleAirlockGuard guard;
            int probeCalls = 0;
            auto probe = [&]() {
                ++probeCalls;
                return true;
            };
            const double dnan = std::numeric_limits<double>::quiet_NaN();
            const double dinf = std::numeric_limits<double>::infinity();
            const auto evNan = guard.Evaluate(dnan, true, true, probe);
            CHECK(!evNan.overrideExposed && !evNan.dispatchClear && probeCalls == 0);
            const auto evInf = guard.Evaluate(dinf, true, true, probe);
            CHECK(!evInf.overrideExposed && !evInf.dispatchClear && probeCalls == 0);
            // Guard must still function cleanly on subsequent finite timestamps.
            const auto ev0 = guard.Evaluate(1.0, true, true, probe);
            CHECK(ev0.overrideExposed && ev0.dispatchClear && probeCalls == 1);
            const auto ev1 = guard.Evaluate(1.5, true, true, probe);
            CHECK(ev1.overrideExposed && !ev1.dispatchClear && probeCalls == 1);
        }
    }

    TEST(TestLoadDoorSealImmediateAndDelayedOpenConfirmation)
    {
        // Animated door already in state 2 (Opening) at activation waits for
        // kMinOpenDelaySeconds of sustained Opening before starting to seal,
        // filtering out fast load doors while firing cleanly on delayed gates.
        LoadDoorSeal seal;
        CHECK(seal.TryArm(0x2B3DA2, 0x2B3BC7, { 0x5986 }, 2, false, 10.0));
        CHECK(seal.PendingOrActive() && seal.Confirming() && !seal.Active(10.0));
        CHECK(seal.Door() == 0x2B3BC7 && seal.Cell() == 0x2B3DA2);
        CHECK(seal.Companions().size() == 1 && seal.Companions()[0] == 0x5986);

        // Still confirming at 0.74 s; repeated Use or another door cannot reset timer.
        CHECK(!seal.TryArm(0x2B3DA2, 0x2B3BC7, { 0x5986 }, 2, false, 10.40));
        CHECK(!seal.TryArm(0x2B3DA2, 0x2B3FFF, {}, 3, false, 10.50));
        seal.Observe(0x2B3DA2, true, true, 2, false, 10.74);
        CHECK(seal.Confirming() && !seal.Active(10.74));
        seal.Observe(0x2B3DA2, true, true, 2, false, 10.75);
        CHECK(seal.Active(10.75) && !seal.Confirming());

        // Stays active across a multi-second animated opening (e.g. Cydonia 5.46 s)
        // and through FaderMenu fade-out after openState transitions 2 -> 1.
        seal.Observe(0x2B3DA2, true, true, 2, false, 15.0);
        CHECK(seal.Active(15.0));
        seal.Observe(0x2B3DA2, true, true, 1, false, 15.46); // brief frame before FaderMenu
        CHECK(seal.Active(15.46));
        seal.Observe(0x2B3DA2, true, true, 1, true, 15.50);  // FaderMenu fading out
        CHECK(seal.Active(15.50));
        seal.Observe(0x2B3DA2, true, true, 1, true, 15.90);
        CHECK(seal.Active(15.90));
        // Cell change resets cleanly on arrival.
        seal.Observe(0x2C7792, true, true, 1, true, 16.0);
        CHECK(!seal.PendingOrActive() && !seal.Active(16.0));

        // One-frame anim-graph lag: openState == 3 (Closed) at activation waits up to
        // 0.25 s for 3 -> 2, then requires kMinOpenDelaySeconds of sustained Opening.
        CHECK(seal.TryArm(0x2B3DA2, 0x2B3BC7, { 0x5986 }, 3, false, 20.0));
        CHECK(seal.PendingOrActive() && seal.Confirming() && !seal.Active(20.0));
        seal.Observe(0x2B3DA2, true, true, 3, false, 20.05);
        CHECK(seal.Confirming() && !seal.Active(20.05));
        seal.Observe(0x2B3DA2, true, true, 2, false, 20.08);
        CHECK(seal.Confirming() && !seal.Active(20.08));
        seal.Observe(0x2B3DA2, true, true, 2, false, 20.82);
        CHECK(seal.Confirming() && !seal.Active(20.82));
        seal.Observe(0x2B3DA2, true, true, 2, false, 20.83);
        CHECK(seal.Active(20.83) && !seal.Confirming());
        // Leaving Automatic mode immediately clears sealing.
        seal.Observe(0x2B3DA2, false, true, 2, false, 21.0);
        CHECK(!seal.PendingOrActive());
    }

    TEST(TestLoadDoorSealRejectsInstantBlockedAndStuckDoors)
    {
        LoadDoorSeal seal;
        const double dnan = std::numeric_limits<double>::quiet_NaN();
        const double dinf = std::numeric_limits<double>::infinity();
        const auto startSealing = [&](std::uint32_t cell, std::uint32_t door, double t0) {
            CHECK(seal.TryArm(cell, door, {}, 2, false, t0));
            seal.Observe(cell, true, true, 2, false, t0 + LoadDoorSeal::kMinOpenDelaySeconds);
            CHECK(seal.Active(t0 + LoadDoorSeal::kMinOpenDelaySeconds));
        };

        // Reject invalid inputs, non-animated/instant states, and already-fading activations.
        CHECK(!seal.TryArm(0, 0x100, {}, 2, false, 1.0));
        CHECK(!seal.TryArm(0x10, 0, {}, 2, false, 1.0));
        CHECK(!seal.TryArm(0x10, 0x100, {}, 2, true, 1.0));
        CHECK(!seal.TryArm(0x10, 0x100, {}, 0, false, 1.0));
        CHECK(!seal.TryArm(0x10, 0x100, {}, 1, false, 1.0));
        CHECK(!seal.TryArm(0x10, 0x100, {}, 4, false, 1.0));
        CHECK(!seal.TryArm(0x10, 0x100, {}, 2, false, dnan));
        CHECK(!seal.TryArm(0x10, 0x100, {}, 2, false, dinf));

        // Fast animated load door (e.g. 0.53 s ship hatch or 0.67 s industrial door)
        // finishes opening or begins fading before kMinOpenDelaySeconds -> never seals.
        CHECK(seal.TryArm(0x10, 0x150, {}, 2, false, 2.0));
        seal.Observe(0x10, true, true, 2, false, 2.50);
        CHECK(seal.Confirming() && !seal.Active(2.50));
        seal.Observe(0x10, true, true, 1, false, 2.67);
        CHECK(!seal.PendingOrActive() && !seal.Active(2.67));

        CHECK(seal.TryArm(0x10, 0x151, {}, 2, false, 3.0));
        seal.Observe(0x10, true, true, 2, true, 3.53);
        CHECK(!seal.PendingOrActive() && !seal.Active(3.53));

        // Script-blocked door stays Closed (3): expires after kConfirmWindowSeconds,
        // and repeated activations cannot extend the confirmation window.
        CHECK(seal.TryArm(0x10, 0x100, {}, 3, false, 5.0));
        CHECK(!seal.TryArm(0x10, 0x100, {}, 3, false, 5.20));
        seal.Observe(0x10, true, true, 3, false, 5.24);
        CHECK(seal.Confirming());
        seal.Observe(0x10, true, true, 3, false, 5.25);
        CHECK(!seal.PendingOrActive() && !seal.Active(5.25));

        // Instant door that fades while Confirming cancels without ever sealing.
        CHECK(seal.TryArm(0x10, 0x101, {}, 3, false, 10.0));
        seal.Observe(0x10, true, true, 3, true, 10.02);
        CHECK(!seal.PendingOrActive());

        // Repeated Use (same or different door) during Opening cannot downgrade or extend kMaxOpeningSeconds.
        startSealing(0x10, 0x103, 30.0);
        const double sealStart = 30.0 + LoadDoorSeal::kMinOpenDelaySeconds;
        CHECK(!seal.TryArm(0x10, 0x103, {}, 2, false, 40.0));
        CHECK(!seal.TryArm(0x10, 0x199, {}, 3, false, 35.0));
        CHECK(seal.Active(35.0) && seal.Door() == 0x103);
        CHECK(seal.Active(sealStart + LoadDoorSeal::kMaxOpeningSeconds - 0.1));
        CHECK(!seal.Active(sealStart + LoadDoorSeal::kMaxOpeningSeconds));
        seal.Observe(0x10, true, true, 2, false, sealStart + LoadDoorSeal::kMaxOpeningSeconds);
        CHECK(!seal.PendingOrActive());

        // Non-finite or backward clock samples reset cleanly (including during the release grace).
        startSealing(0x10, 0x104, 60.0);
        CHECK(!seal.Active(dnan));
        seal.Observe(0x10, true, true, 1, false, 62.0, false);
        CHECK(seal.Active(62.0) && !seal.Active(dnan));
        seal.Observe(0x10, true, true, 1, false, 61.5, false);
        CHECK(!seal.PendingOrActive());

        startSealing(0x10, 0x104, 70.0);
        seal.Observe(0x10, true, true, 2, false, 69.0);
        CHECK(!seal.PendingOrActive());
    }

    TEST(TestLoadDoorSealHoldsWhileDoorStandsOpen)
    {
        const auto open = [](double t0) {
            LoadDoorSeal seal;
            CHECK(seal.TryArm(0x10, 0x100, { 0x5986 }, 2, false, t0));
            seal.Observe(0x10, true, true, 2, false, t0 + LoadDoorSeal::kMinOpenDelaySeconds);
            seal.Observe(0x10, true, true, 1, false, t0 + 2.7);
            CHECK(seal.Active(t0 + 2.7) && seal.CurrentState() == LoadDoorSeal::State::Open);
            return seal;
        };

        // A seamless ship door stands open until the player walks through, here 22 s after they
        // used it. The helmet must not come off meanwhile, even past kMaxOpeningSeconds.
        {
            auto seal = open(4.3);
            AutoPolicy policy;
            for (double now = 7.0; now < 26.6; now += 0.1) {
                seal.Observe(0x10, true, true, 1, false, now);
                CHECK(policy.Update({ .now = now, .breathable = true, .airlockSealing = seal.Active(now),
                    .current = TargetState::Sealed }) == AutoAction::None);
            }
            CHECK(seal.Active(26.6) && seal.Companions().size() == 1);
            seal.Observe(0x20, true, true, 1, false, 26.62);
            CHECK(!seal.PendingOrActive());
            CHECK(policy.Update({ .now = 26.62, .breathable = false, .areaChanged = true,
                .current = TargetState::Sealed }) == AutoAction::None);
        }

        // Shutting the door without going through releases at once.
        for (const std::int32_t shut : { 3, 4 }) {
            auto seal = open(10.0);
            seal.Observe(0x10, true, true, shut, false, 60.0);
            CHECK(!seal.PendingOrActive());
        }

        // Walking away releases after the grace. Coming back within it keeps the seal.
        {
            auto seal = open(10.0);
            seal.Observe(0x10, true, true, 1, false, 20.0, false);
            seal.Observe(0x10, true, true, 1, false, 21.4, false);
            CHECK(seal.Active(21.4));
            seal.Observe(0x10, true, true, 1, false, 21.5, true);
            seal.Observe(0x10, true, true, 1, false, 30.0, false);
            CHECK(seal.Active(30.0));
            seal.Observe(0x10, true, true, 1, false, 30.0 + LoadDoorSeal::kReleaseGraceSeconds, false);
            CHECK(!seal.PendingOrActive());
        }

        // So does a door that disappears, unless a fade shows that travel has begun.
        {
            auto seal = open(10.0);
            seal.Observe(0x10, true, false, 0, false, 20.0, false);
            seal.Observe(0x10, true, false, 0, true, 21.0, false);
            seal.Observe(0x10, true, false, 0, false, 22.0, false);
            CHECK(seal.Active(22.0));
            seal.Observe(0x10, true, false, 0, false, 23.5, false);
            CHECK(!seal.PendingOrActive());
        }

        // Distance doesn't matter while a slow door still opens.
        {
            LoadDoorSeal seal;
            CHECK(seal.TryArm(0x10, 0x100, {}, 2, false, 10.0));
            seal.Observe(0x10, true, true, 2, false, 10.75, false);
            seal.Observe(0x10, true, true, 2, false, 15.0, false);
            CHECK(seal.Active(15.0) && seal.CurrentState() == LoadDoorSeal::State::Opening);
        }
    }

    TEST(TestLoadDoorFadeInterruptStopsSceneAndSettlesSealed)
    {
        // When FaderMenu interrupts an uncommitted load-door seal (forceDesired=true),
        // the OSF scene stops cleanly before PositionPlayer while settling to Sealed.
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Automatic));
        protocol.Tick(Ctx());
        const auto handle = protocol.GetStatus().sceneHandle;
        CHECK(handle != 0 && protocol.GetStatus().phase == Phase::Sealing && !protocol.GetStatus().committed);

        protocol.Interrupt(InterruptReason::Loading, true);
        const auto status = protocol.GetStatus();
        CHECK(!status.active && status.sceneHandle == 0);
        CHECK(status.phase == Phase::Sealed && status.stable == TargetState::Sealed && status.desired == TargetState::Sealed);
        CHECK(runtime.visualSealed && !runtime.stowedHelmetVisible);
        CHECK(runtime.currentActorScene == 0 && runtime.sealFinishedCount == 1);
    }

    TEST(TestLoadDoorSealReversesActiveUnsealAndHeldHelmet)
    {
        // Activating an exposed load door while mid-unseal (helmet in hand) redirects
        // straight to RaiseFromHand instead of finishing stow first.
        {
            auto [runtime, protocol] = Rig{ TargetState::Sealed };
            runtime.allowRedirect = true;
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Automatic));
            protocol.Tick(Ctx());
            const auto handle = protocol.GetStatus().sceneHandle;
            protocol.OnCue(handle, "suitprotocol.helmet.hide_head");
            protocol.OnCue(handle, "suitprotocol.transition.commit");
            CHECK(protocol.GetStatus().carrier == HelmetCarrier::Hand);

            protocol.AbortUnseal();
            const auto status = protocol.GetStatus();
            CHECK(status.phase == Phase::Sealing && status.desired == TargetState::Sealed);
            CHECK(status.redirecting && status.sceneHandle == handle);
            CHECK(!runtime.redirects.empty() && runtime.redirects.back().plan.kind == RedirectKind::RaiseFromHand);
        }

        // Activating an exposed load door while carrying a helmet promotes the hold to seal.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowRedirect = true;
            CHECK(protocol.ToggleHelmetHold());
            const auto handle = protocol.GetStatus().helmetHoldSceneHandle;
            protocol.OnCue(handle, "suitprotocol.hold.enter");
            CHECK(protocol.GetStatus().holdingHelmet && protocol.GetStatus().carrier == HelmetCarrier::Hand);

            protocol.AbortUnseal();
            const auto status = protocol.GetStatus();
            CHECK(status.phase == Phase::Sealing && status.sceneHandle == handle);
            CHECK(status.active && status.active->fromHelmetHold);
            CHECK(!runtime.redirects.empty() && runtime.redirects.back().plan.kind == RedirectKind::RaiseFromHand);
        }
    }

    void CheckBorrowedHelmetModels(std::span<const Grip::LibraryMatch> defaults)
    {
        constexpr auto ground = "Clothes\\Spacesuit_GroundCrew\\SpaceSuit_GroundCrew_01_Helmet_GO.nif";
        const std::string lights = "Clothes/Spacesuit_FaceLights/Spacesuit_GenericFaceLights_m.nif";
        const std::string original = "Data/Meshes/Clothes/Spacesuit_GroundCrew/Spacesuit_Groundcrew_Helmet_M.nif";
        const std::array<std::string, 1> custom{ "AnotherPack/Visor_F.nif" };
        const std::array<std::string, 2> skull{ "Clothes\\Tachy\\helmet_f.nif", lights };
        const std::array<std::string, 2> open{ lights, "Meshes/Clothes/Tachy/helmet_2_f.nif" };
        CHECK(Grip::UsesBorrowedHelmetModel(defaults, ground, skull));
        CHECK(Grip::UsesBorrowedHelmetModel(defaults, ground, open));
        CHECK(!Grip::UsesBorrowedHelmetModel(defaults, ground, std::array{ lights, original }));
        CHECK(!Grip::UsesBorrowedHelmetModel(defaults, "AnotherPack/Visor_GO.nif", skull));
        CHECK(!Grip::UsesBorrowedHelmetModel(defaults, "SpaceSuit_GroundCrew_01_Helmet_GO.nif", custom));
        CHECK(!Grip::UsesBorrowedHelmetModel(defaults, "", custom));
        CHECK(!Grip::UsesBorrowedHelmetModel(defaults, ground, {}));
        CHECK(!Grip::UsesBorrowedHelmetModel({}, ground, custom));

        // Exercise every shipped pairing, including shared ground paths, with
        // the normal mesh, an extra accessory and an unrelated replacement.
        for (const auto& entry : defaults) {
            auto withLight = entry.meshes;
            withLight.insert(withLight.begin(), lights);
            CHECK(!Grip::UsesBorrowedHelmetModel(defaults, entry.ground, entry.meshes));
            CHECK(!Grip::UsesBorrowedHelmetModel(defaults, entry.ground, withLight));
            CHECK(Grip::UsesBorrowedHelmetModel(defaults, entry.ground, custom) == !entry.ground.empty());
        }
    }

    TEST(TestCompiledGripLibraryBinaryRoundTrip)
    {
        const auto libraryPath = FindProjectRoot() / "authoring/grip-library.json";
        std::ifstream in(libraryPath);
        CHECK(in.good());
        const auto json = Grip::Json::parse(in);
        const auto fromJson = Grip::CompileLibrary(json);
        CHECK(static_cast<bool>(fromJson));
        CHECK(fromJson.HasEquipReference());

        std::vector<std::uint8_t> blob;
        CHECK(fromJson.Serialize(blob));
        CHECK(blob.size() > 1024);

        // Corrupted/truncated blobs must fail cleanly without throwing.
        CHECK(!Grip::CompiledLibrary::Deserialize({}).has_value());
        CHECK(!Grip::CompiledLibrary::Deserialize(std::span<const std::uint8_t>(blob.data(), 12)).has_value());
        auto badMagic = blob;
        badMagic[0] = 'X';
        CHECK(!Grip::CompiledLibrary::Deserialize(badMagic).has_value());

        const auto fromBin = Grip::CompiledLibrary::Deserialize(blob);
        CHECK(fromBin.has_value());
        CHECK(fromBin->HasEquipReference() == fromJson.HasEquipReference());

        // Shipped pre-compiled grip-library.bin must match authoring/grip-library.json byte-for-byte.
        const auto pkgFromJson = Grip::CompilePackage(json);
        std::vector<std::uint8_t> expectedPkgBlob;
        CHECK(pkgFromJson.Serialize(expectedPkgBlob));
        CHECK(!Grip::LibraryPackage::Deserialize({}).has_value());
        auto badPkgMagic = expectedPkgBlob;
        badPkgMagic[0] = 'X';
        CHECK(!Grip::LibraryPackage::Deserialize(badPkgMagic).has_value());

        const auto shippedPath = FindProjectRoot() / "dist/SFSE/Plugins/SuitProtocol/grip-library.bin";
        std::ifstream shippedIn(shippedPath, std::ios::binary | std::ios::ate);
        CHECK(shippedIn.good());
        const auto shippedSize = shippedIn.tellg();
        CHECK(shippedSize > 1024);
        std::vector<std::uint8_t> shippedBytes(static_cast<std::size_t>(shippedSize));
        shippedIn.seekg(0);
        CHECK(static_cast<bool>(shippedIn.read(reinterpret_cast<char*>(shippedBytes.data()), shippedSize)));
        CHECK(shippedBytes == expectedPkgBlob);

        const auto shippedPkg = Grip::LibraryPackage::Deserialize(shippedBytes);
        CHECK(shippedPkg.has_value());
        CHECK(shippedPkg->outputNames == pkgFromJson.outputNames);
        CHECK(shippedPkg->labels == pkgFromJson.labels);
        CHECK(shippedPkg->matches == pkgFromJson.matches);
        CheckBorrowedHelmetModels(shippedPkg->matches);

        for (const std::string& preset : { std::string("constellation-v1"), std::string("h00"), std::string("h05") }) {
            CHECK(fromBin->HasPreset(preset));
            Grip::Adjustment edit{};
            edit.hands[0][0] = 2.5;
            edit.hands[1][2] = -1.5;
            const auto mJson = fromJson.Prepare(preset, edit, true);
            const auto mBin = fromBin->Prepare(preset, edit, true);
            CHECK(mJson && mBin);
            CHECK(mJson->frames.size() == mBin->frames.size());
            CHECK(mJson->visorReach.size() == mBin->visorReach.size());
            CHECK(mJson->equip[0].size() == mBin->equip[0].size());
            CHECK(mJson->equip[1].size() == mBin->equip[1].size());
            for (std::size_t f = 0; f < mJson->frames.size(); ++f) {
                for (std::size_t b = 0; b < Grip::kOutputBones; ++b) {
                    for (std::size_t k = 0; k < 4; ++k) {
                        CHECK(mJson->frames[f][b].rotation[k] == mBin->frames[f][b].rotation[k]);
                    }
                    for (std::size_t k = 0; k < 3; ++k) {
                        CHECK(mJson->frames[f][b].position[k] == mBin->frames[f][b].position[k]);
                    }
                }
            }
        }
    }

    TEST(TestDeferredSuitHipMeasurePacesOneResourcePerStep)
    {
        Grip::DeferredSuitHipMeasure measure;
        CHECK(!measure.Busy());
        const std::vector<std::string> worn{ "armor/test/suit_a.nif", "armor/test/suit_b.nif" };
        CHECK(measure.Start("M|suit_a|suit_b", 0x1234U, false, worn));
        CHECK(measure.Busy());

        std::vector<std::string> calls;
        int steps = 0;
        while (measure.Busy() && steps < 32) {
            std::size_t nonEmptyThisStep = 0;
            measure.StepStage([&](const std::string& path) -> std::vector<std::uint8_t> {
                calls.push_back(path);
                // Return non-empty dummy bytes for NIFs (no hip parts -> cleanly advances 1 NIF/step).
                if (path.ends_with(".nif")) {
                    ++nonEmptyThisStep;
                    return { 1, 2, 3, 4 };
                }
                return {};
            });
            CHECK(nonEmptyThisStep <= 1U);
            if (auto res = measure.Poll()) {
                CHECK(res->suitForm == 0x1234U);
                CHECK(!res->error);
                break;
            }
            ++steps;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(!measure.Busy());
        CHECK(calls.size() == 2U);
    }

    TEST(TestStaleAirlockGuardClearedInFlight)
    {
        StaleAirlockGuard guard;
        CHECK(!guard.ClearedInFlight());
        CHECK(!guard.NeedsFreshConditions(false));
        const auto res = guard.Evaluate(10.0, true, true, [] { return true; });
        CHECK(res.overrideExposed && res.dispatchClear);
        CHECK(guard.ClearedInFlight());
        CHECK(guard.NeedsFreshConditions(false));
        CHECK(!guard.NeedsFreshConditions(true));
        (void)guard.Evaluate(10.5, true, false, [] { return false; });
        CHECK(!guard.ClearedInFlight());
    }

    TEST(TestEquippedArmorSelectionPrefersStandaloneOverOverlays)
    {
        const auto pickHelmet = [](const std::vector<HelmetCandidate>& items) {
            int bestRank = -1;
            int bestIndex = -1;
            for (int i = 0; i < static_cast<int>(items.size()); ++i) {
                const int rank = HelmetCandidateRank(items[static_cast<std::size_t>(i)]);
                if (rank > bestRank) {
                    bestRank = rank;
                    bestIndex = i;
                }
            }
            return std::pair{ bestIndex, bestRank };
        };

        const HelmetCandidate spacesuitBody{ .hasHelmet = false, .hasBody = true, .hasGroundModel = true, .hasWornModel = true };
        const HelmetCandidate standaloneHelmet{ .hasHelmet = true, .hasBody = false, .hasGroundModel = true, .hasWornModel = true };
        const HelmetCandidate dualKeywordShield{ .hasHelmet = true, .hasBody = true, .hasGroundModel = true, .hasWornModel = true };
        const HelmetCandidate emptyOverlay{ .hasHelmet = true, .hasBody = false, .hasGroundModel = false, .hasWornModel = false };
        const HelmetCandidate containerHelmet{ .hasHelmet = true, .hasBody = false, .hasGroundModel = true, .isSuitContainer = true, .hasWornModel = true };

        // Dual-keyword shield (e.g. N12 Energy Shields) before OR after standalone helmet never overrides it.
        {
            const auto [idx, rank] = pickHelmet({ dualKeywordShield, spacesuitBody, standaloneHelmet });
            CHECK(idx == 2);
            CHECK(!IsIntegratedHelmetRank(rank));
        }
        {
            const auto [idx, rank] = pickHelmet({ standaloneHelmet, dualKeywordShield, spacesuitBody });
            CHECK(idx == 0);
            CHECK(!IsIntegratedHelmetRank(rank));
        }
        // Real integrated suit (Starborn / Apollo / powered rig) with no standalone helmet stays excluded.
        {
            const auto [idx, rank] = pickHelmet({ dualKeywordShield });
            CHECK(idx == 0);
            CHECK(IsIntegratedHelmetRank(rank));
        }
        // Invisible / empty-model helmet-keyword overlay never shadows a real standalone helmet.
        {
            const auto [idx, rank] = pickHelmet({ emptyOverlay, standaloneHelmet });
            CHECK(idx == 1);
            CHECK(!IsIntegratedHelmetRank(rank));
        }
        // Even a suit-container standalone helmet still beats a dual-keyword overlay.
        {
            const auto [idx, rank] = pickHelmet({ dualKeywordShield, containerHelmet });
            CHECK(idx == 1);
            CHECK(!IsIntegratedHelmetRank(rank));
        }
        // No helmet items equipped yields no match and not integrated.
        {
            const auto [idx, rank] = pickHelmet({ spacesuitBody });
            CHECK(idx == -1);
            CHECK(!IsIntegratedHelmetRank(rank));
        }

        const auto pickSuit = [](const std::vector<SpacesuitBodyCandidate>& items) {
            int bestRank = -1;
            int bestIndex = -1;
            for (int i = 0; i < static_cast<int>(items.size()); ++i) {
                const int rank = SpacesuitBodyCandidateRank(items[static_cast<std::size_t>(i)]);
                if (rank > bestRank) {
                    bestRank = rank;
                    bestIndex = i;
                }
            }
            return bestIndex;
        };

        const SpacesuitBodyCandidate shieldBody{ .hasBody = true, .hasHelmet = true, .hasWornModel = true };
        const SpacesuitBodyCandidate realSuit{ .hasBody = true, .hasHelmet = false, .hasWornModel = true };
        const SpacesuitBodyCandidate invisibleSuit{ .hasBody = true, .hasHelmet = false, .hasWornModel = false };
        const SpacesuitBodyCandidate helmetOnly{ .hasBody = false, .hasHelmet = true, .hasWornModel = true };

        CHECK(pickSuit({ shieldBody, helmetOnly, realSuit }) == 2);
        CHECK(pickSuit({ invisibleSuit, realSuit }) == 1);
        CHECK(pickSuit({ shieldBody, helmetOnly }) == 0);
        CHECK(pickSuit({ helmetOnly }) == -1);
    }

    TEST(TestEvaluateApparelPresentationVanillaAndMods)
    {
        constexpr std::uint32_t kSealed = kSpacesuitBody | kSpacesuitHelmet | kSpacesuitPack;   // 0x07
        constexpr std::uint32_t kUnsealed = kSpacesuitBody | kSpacesuitPack | kHeadwear;        // 0x15
        constexpr std::uint32_t kCivilian = kCivilianApparel | kHeadwear;                       // 0x18

        // 1. Vanilla breathable air with "Hide Helmet in Breathable Areas" ON:
        //    suit shown, vanilla hides helmet, unsealing allowed.
        {
            const auto s = EvaluateApparelPresentation({ .vanillaMask = kUnsealed, .atmosphereSafe = true });
            CHECK(s.suitShown && !s.vanillaSealed && s.atmosphereSafe && s.canHideHelmet);
        }

        // 2. Breathable ship/interior with vanilla "Hide Helmet" OFF (or Better Auto-Hide keeping helmet visible):
        //    suit shown, vanilla shows helmet, pure atmosphere safety STILL permits manual & automatic unsealing.
        {
            const auto s = EvaluateApparelPresentation({ .vanillaMask = kSealed, .atmosphereSafe = true });
            CHECK(s.suitShown && s.vanillaSealed && s.atmosphereSafe && s.canHideHelmet);
        }

        // 3. Vacuum or hazardous environment:
        //    suit shown, vanilla shows helmet, atmosphere unsafe -> blocks unsealing ("EXTERNAL ENVIRONMENT UNSAFE").
        {
            const auto s = EvaluateApparelPresentation({ .vanillaMask = kSealed, .atmosphereSafe = false });
            CHECK(s.suitShown && s.vanillaSealed && !s.atmosphereSafe && !s.canHideHelmet);
        }

        // 4. Settlement / Hide Spacesuit in Breathable Areas / Linked Companion Spacesuit hiding suit:
        //    suitShown == false -> player yields to vanilla and companions stay in normal clothes without enrolling.
        //    atmosphereSafe == true keeps exposure tracking aware the area is breathable.
        {
            const auto s = EvaluateApparelPresentation({ .vanillaMask = kCivilian, .atmosphereSafe = true });
            CHECK(!s.suitShown && !s.vanillaSealed && s.atmosphereSafe && s.canHideHelmet);
        }

        // 5. Mod or quest explicitly hides the helmet while showing the spacesuit (e.g. B120D=1 or custom 000B1209):
        //    respected as hide-permitted while keeping atmospheric safety independently false.
        {
            const auto s = EvaluateApparelPresentation({ .vanillaMask = kUnsealed, .atmosphereSafe = false });
            CHECK(s.suitShown && !s.vanillaSealed && !s.atmosphereSafe && s.canHideHelmet);
        }
    }

    TEST(TestCompanionCleanupSuitHiddenDoesNotSuppressRebind)
    {
        constexpr std::uint32_t actor = 0x5986;
        CompanionCleanup cleanup;
        cleanup.Request(CompanionReleaseReason::SuitHidden);
        CHECK(cleanup.Requested() && !cleanup.SuppressRebind());
        CHECK(cleanup.SuppressedActor(actor, true) == 0);

        // If an explicit or external-write conflict was already recorded, a later
        // SuitHidden tick must not clear that suppression.
        cleanup.Request(CompanionReleaseReason::PresentationConflict);
        CHECK(cleanup.SuppressRebind());
        cleanup.Request(CompanionReleaseReason::SuitHidden);
        CHECK(cleanup.SuppressRebind());
        CHECK(cleanup.SuppressedActor(actor, true) == actor);
    }

    TEST(TestFavoriteHelmetSnapshotPacking)
    {
        for (const FavoriteHelmetSnapshot sample : {
            FavoriteHelmetSnapshot{},
            FavoriteHelmetSnapshot{ .ready = true, .excluded = false, .equippedHelmet = 0U },
            FavoriteHelmetSnapshot{ .ready = true, .excluded = false, .equippedHelmet = 0x001E2B17U },
            FavoriteHelmetSnapshot{ .ready = true, .excluded = true, .equippedHelmet = 0xFE01ABCDU },
            FavoriteHelmetSnapshot{ .ready = false, .excluded = true, .equippedHelmet = 0xFFFFFFFFU }
        }) {
            CHECK(UnpackFavoriteHelmetSnapshot(PackFavoriteHelmetSnapshot(sample)) == sample);
        }
    }

    TEST(TestFavoriteHelmetQuickkeyRouting)
    {
        constexpr std::uint32_t kHelmetA = 0x001E2B17U;
        constexpr std::uint32_t kHelmetB = 0x0022B8F6U;

        const FavoriteHelmetSnapshot wearingA{ .ready = true, .excluded = false, .equippedHelmet = kHelmetA };
        const FavoriteHelmetSnapshot excludedA{ .ready = true, .excluded = true, .equippedHelmet = kHelmetA };
        const FavoriteHelmetSnapshot noHelmet{ .ready = true, .excluded = false, .equippedHelmet = 0U };
        const FavoriteHelmetSnapshot notReady{ .ready = false, .excluded = false, .equippedHelmet = kHelmetA };

        // World not ready, empty slot, weapon, or integrated suit always pass through silently.
        CHECK(DecideFavoriteQuickkey({ true, true, true, 0U, noHelmet }) == FavoriteQuickkeyAction::PassThrough);
        CHECK(DecideFavoriteQuickkey({ true, true, true, kHelmetA, notReady }) == FavoriteQuickkeyAction::PassThrough);
        CHECK(DecideFavoriteQuickkey({ false, false, false, 0U, wearingA }) == FavoriteQuickkeyAction::PassThrough);
        CHECK(DecideFavoriteQuickkey({ true, false, true, kHelmetA, wearingA }) == FavoriteQuickkeyAction::PassThrough);
        CHECK(DecideFavoriteQuickkey({ true, false, false, kHelmetB, wearingA }) == FavoriteQuickkeyAction::PassThrough);

        // Currently equipped standalone helmet toggles head <-> belt when not excluded.
        CHECK(DecideFavoriteQuickkey({ true, true, true, kHelmetA, wearingA }) == FavoriteQuickkeyAction::ToggleEquipped);

        // Excluded states (integrated suit or hidden spacesuit in settlement) pass through silently.
        CHECK(DecideFavoriteQuickkey({ true, true, true, kHelmetA, excludedA }) == FavoriteQuickkeyAction::PassThrough);

        // Equipped item whose form differs from tracked primary helmet passes through.
        CHECK(DecideFavoriteQuickkey({ true, true, true, kHelmetB, wearingA }) == FavoriteQuickkeyAction::PassThrough);
        CHECK(DecideFavoriteQuickkey({ true, true, true, kHelmetA, noHelmet }) == FavoriteQuickkeyAction::PassThrough);

        // Unequipped standalone helmet (no helmet worn, different helmet worn, or second copy of same base)
        // lets vanilla equip it while arming stow-to-head staging.
        CHECK(DecideFavoriteQuickkey({ true, true, false, kHelmetA, noHelmet }) == FavoriteQuickkeyAction::EquipUnequipped);
        CHECK(DecideFavoriteQuickkey({ true, true, false, kHelmetB, wearingA }) == FavoriteQuickkeyAction::EquipUnequipped);
        CHECK(DecideFavoriteQuickkey({ true, true, false, kHelmetA, wearingA }) == FavoriteQuickkeyAction::EquipUnequipped);
        CHECK(DecideFavoriteQuickkey({ true, true, false, kHelmetB, excludedA }) == FavoriteQuickkeyAction::EquipUnequipped);
    }

    TEST(TestPendingFavoriteEquipLifecycle)
    {
        constexpr std::uint32_t kHelmetA = 0x001E2B17U;
        constexpr std::uint32_t kHelmetB = 0x0022B8F6U;

        PendingFavoriteEquip pending;
        CHECK(!pending.Active());
        CHECK(pending.Arm(0U, 10.0) == 0U);
        CHECK(!pending.Active());

        const auto token1 = pending.Arm(kHelmetB, 10.0);
        CHECK(token1 != 0U && pending.Active() && pending.FormID() == kHelmetB);

        // An unequip/equip for a different helmet (e.g. old Helmet A) must not consume Helmet B's intent.
        CHECK(!pending.Consume(kHelmetA, 10.1));
        CHECK(pending.Active() && pending.FormID() == kHelmetB);

        // Matching equip within TTL consumes once and clears.
        CHECK(pending.Consume(kHelmetB, 10.2));
        CHECK(!pending.Active());
        CHECK(!pending.Consume(kHelmetB, 10.2));

        // Re-arming and cancelling checks exact token match.
        const auto token2 = pending.Arm(kHelmetA, 20.0);
        const auto token3 = pending.Arm(kHelmetB, 20.1);
        CHECK(token3 > token2);
        pending.Cancel(token2);
        CHECK(pending.Active() && pending.FormID() == kHelmetB);
        pending.Cancel(token3);
        CHECK(!pending.Active());

        // Non-consuming Matches lets an old-helmet unequip defer to the in-flight favorite equip.
        (void)pending.Arm(kHelmetB, 30.0);
        CHECK(!pending.Matches(kHelmetA, 30.05));
        CHECK(pending.Matches(kHelmetB, 30.05));
        CHECK(pending.Active() && pending.FormID() == kHelmetB);
        CHECK(pending.Consume(kHelmetB, 30.1));
        CHECK(!pending.Active());

        // Expired intent does not fire later (e.g., if the player later equips via Inventory).
        (void)pending.Arm(kHelmetA, 30.0);
        CHECK(!pending.Matches(kHelmetA, 30.0 + kPendingFavoriteEquipSeconds + 0.01));
        CHECK(!pending.Active());
        (void)pending.Arm(kHelmetA, 35.0);
        CHECK(!pending.Consume(kHelmetA, 35.0 + kPendingFavoriteEquipSeconds + 0.01));
        CHECK(!pending.Active());

        // Explicit reset (e.g., world reset or toggle) clears immediately.
        (void)pending.Arm(kHelmetA, 40.0);
        pending.Reset();
        CHECK(!pending.Active());
    }

    TEST(TestShouldStageFavoriteEquipRespectsBlockersAndEnvironment)
    {
        const FavoriteEquipPlanInput cleanBreathable{
            .excluded = false,
            .carriable = true,
            .animationAvailable = true,
            .fading = false,
            .breathable = true,
            .blocker = std::nullopt,
            .bodyBusy = BusyReason::None
        };
        CHECK(ShouldStageFavoriteEquip(cleanBreathable));

        // Clean unbreathable air still stages so the helmet animates straight onto the head.
        auto cleanVacuum = cleanBreathable;
        cleanVacuum.breathable = false;
        CHECK(ShouldStageFavoriteEquip(cleanVacuum));

        // Closing FavoritesMenu pause may last 1 frame: allow staging in safe air, snap in unsafe air.
        auto menuBreathable = cleanBreathable;
        menuBreathable.blocker = InterruptReason::Menu;
        CHECK(ShouldStageFavoriteEquip(menuBreathable));
        auto menuVacuum = menuBreathable;
        menuVacuum.breathable = false;
        CHECK(!ShouldStageFavoriteEquip(menuVacuum));

        // Physical / session blockers must snap sealed instead of stranding the helmet on the hip.
        for (const auto reason : { InterruptReason::WeaponDrawn, InterruptReason::Combat,
                                   InterruptReason::Furniture, InterruptReason::Dialogue,
                                   InterruptReason::PhotoMode, InterruptReason::Loading,
                                   InterruptReason::ExternalScene }) {
            auto blocked = cleanBreathable;
            blocked.blocker = reason;
            CHECK(!ShouldStageFavoriteEquip(blocked));
        }
        for (const auto busy : { BusyReason::Swimming, BusyReason::ScriptedScene }) {
            auto bodyBlocked = cleanBreathable;
            bodyBlocked.bodyBusy = busy;
            CHECK(!ShouldStageFavoriteEquip(bodyBlocked));
        }

        // Excluded, non-carriable, unavailable animation, or screen fade never stages to hip.
        auto excluded = cleanBreathable; excluded.excluded = true;
        CHECK(!ShouldStageFavoriteEquip(excluded));
        auto nonCarriable = cleanBreathable; nonCarriable.carriable = false;
        CHECK(!ShouldStageFavoriteEquip(nonCarriable));
        auto noAnim = cleanBreathable; noAnim.animationAvailable = false;
        CHECK(!ShouldStageFavoriteEquip(noAnim));
        auto fading = cleanBreathable; fading.fading = true;
        CHECK(!ShouldStageFavoriteEquip(fading));
    }

    TEST(TestFavoriteHelmetEquipFromStowProtocolSequence)
    {
        FakeRuntime runtime;
        runtime.visualSealed = true;
        Protocol protocol{ runtime };
        AutoPolicy policy;

        // Favorite-equip reconciliation snaps the newly equipped helmet into stow, then
        // immediately submits a manual seal so the player animates putting it on from the hip.
        protocol.Reconcile(TargetState::Unsealed);
        CHECK(!runtime.visualSealed);
        CHECK(runtime.stowedHelmetVisible);
        CHECK(protocol.GetStatus().stable == TargetState::Unsealed);

        policy.Reset();
        policy.SetManualOverride(TargetState::Sealed);
        protocol.Submit({ .target = TargetState::Sealed, .kind = RequestKind::Manual, .instant = false });

        // First clean frame starts the stow-to-head transition immediately.
        protocol.Tick({ .loading = false, .animationAvailable = true });
        CHECK(runtime.startedTransitions.size() == 1U);
        CHECK(runtime.startedTransitions.back().target == TargetState::Sealed);
        CHECK(protocol.GetStatus().phase == Phase::Sealing);

        const auto handle = protocol.GetStatus().sceneHandle;
        protocol.OnCue(handle, "suitprotocol.stow.suspend");
        CHECK(!runtime.stowedHelmetVisible);
        protocol.OnCue(handle, "suitprotocol.helmet.show_head");
        protocol.OnCue(handle, "suitprotocol.transition.commit");
        protocol.OnSceneEnd(handle, true);

        CHECK(protocol.GetStatus().stable == TargetState::Sealed);
        CHECK(runtime.visualSealed);
        CHECK(!runtime.stowedHelmetVisible);

        // In breathable air in Automatic mode, the manual override keeps the helmet on
        // until the player toggles it off or changes areas.
        const auto nextAuto = policy.Update({
            .now = 5.0,
            .breathable = true,
            .airlockSealing = false,
            .busy = false,
            .areaChanged = false,
            .carriable = true,
            .animationAvailable = true,
            .current = protocol.GetStatus().stable,
            .animating = false,
            .mode = BehaviorMode::Automatic
        });
        CHECK(nextAuto == AutoAction::None);

        // Pressing the favorite slot again toggles back to Unsealed (removes to belt clip).
        policy.SetManualOverride(TargetState::Unsealed);
        protocol.Submit({ .target = TargetState::Unsealed, .kind = RequestKind::Manual, .instant = false });
        protocol.Tick({ .loading = false, .animationAvailable = true });
        CHECK(runtime.startedTransitions.size() == 2U);
        CHECK(runtime.startedTransitions.back().target == TargetState::Unsealed);
    }

    TEST(TestVisorHUDMenuStateDeferredProbeAndInvokeBackoff)
    {
        constexpr std::uintptr_t kMenuA = 0x1000U;
        constexpr std::uintptr_t kMenuB = 0x2000U;

        // 1. Deferred SFSE mod attaches OnSuitProtocolHelmetState after MenuOpenCloseEvent:
        // initial probe misses, backs off, then connects on the retry window.
        {
            VisorHUDMenuState s;
            CHECK(!s.ShouldSkipPoll(10.0, 1U, true, true, false, true, true));
            CHECK(s.NeedsProbe(kMenuA, 1U, 10.0, false));
            s.RecordProbe(kMenuA, 1U, false, 10.0);
            CHECK(!s.supported && !s.ProbeExhausted());
            CHECK(!s.ShouldInvoke(true, true, 10.0, false));

            // Skipped until the first backoff deadline (10.10s).
            CHECK(s.ShouldSkipPoll(10.05, 1U, true, true, false, true, true));
            CHECK(!s.ShouldSkipPoll(10.10, 1U, true, true, false, true, true));
            CHECK(s.NeedsProbe(kMenuA, 1U, 10.10, false));

            // Mod callback appears on second probe -> connects and invokes immediately.
            s.RecordProbe(kMenuA, 1U, true, 10.10);
            CHECK(s.supported && !s.ProbeExhausted());
            CHECK(s.ShouldInvoke(true, true, 10.10, false));
            s.RecordInvoke(true, true, true, 10.10);
            CHECK(s.hasDelivered && s.ShouldSkipPoll(10.11, 1U, true, true, false, true, true));
            // State change wakes poll and invokes immediately.
            CHECK(!s.ShouldSkipPoll(10.11, 1U, true, false, false, true, true));
            CHECK(!s.NeedsProbe(kMenuA, 1U, 10.11, false));
            CHECK(s.ShouldInvoke(true, false, 10.11, false));
        }

        // 2. Vanilla menu with no visor HUD mod exhausts initial probes and stays idle,
        // while a later forced resync re-probes once without unlocking per-frame polling.
        {
            VisorHUDMenuState s;
            double t = 20.0;
            for (std::uint8_t i = 0; i < VisorHUDMenuState::kMaxInitialProbes; ++i) {
                CHECK(!s.ShouldSkipPoll(t, 1U, true, true, false, true, true));
                CHECK(s.NeedsProbe(kMenuA, 1U, t, false));
                s.RecordProbe(kMenuA, 1U, false, t);
                if (i < VisorHUDMenuState::kInitialProbeDelaysSec.size()) {
                    t += VisorHUDMenuState::kInitialProbeDelaysSec[i];
                }
            }
            CHECK(s.ProbeExhausted());
            CHECK(s.ShouldSkipPoll(t + 100.0, 1U, true, false, false, true, true));

            // Forced resync probes once; if still absent, remains exhausted.
            CHECK(!s.ShouldSkipPoll(t + 100.0, 1U, true, false, true, true, true));
            CHECK(s.NeedsProbe(kMenuA, 1U, t + 100.0, true));
            s.RecordProbe(kMenuA, 1U, false, t + 100.0);
            CHECK(s.ProbeExhausted());
            CHECK(s.ShouldSkipPoll(t + 100.1, 1U, true, false, false, true, true));

            // If a late mod registers it by the next forced resync, it connects.
            CHECK(s.NeedsProbe(kMenuA, 1U, t + 105.0, true));
            s.RecordProbe(kMenuA, 1U, true, t + 105.0);
            CHECK(s.supported && s.ShouldInvoke(true, false, t + 105.0, true));
        }

        // 3. Broken callback returning false backs off and pauses after kMaxInvokeFailures,
        // preventing infinite per-frame GFxInvoke loops; a new menu instance resets cleanly.
        {
            VisorHUDMenuState s;
            s.RecordProbe(kMenuA, 1U, true, 30.0);
            double t = 30.0;
            for (std::uint8_t i = 0; i < VisorHUDMenuState::kMaxInvokeFailures; ++i) {
                CHECK(!s.ShouldSkipPoll(t, 1U, true, true, false, true, true));
                CHECK(s.ShouldInvoke(true, true, t, false));
                s.RecordInvoke(false, true, true, t);
                if (i + 1U < VisorHUDMenuState::kMaxInvokeFailures) {
                    // Same-frame and sub-backoff calls are skipped.
                    CHECK(s.ShouldSkipPoll(t, 1U, true, true, false, true, true));
                    CHECK(s.ShouldSkipPoll(t + 0.10, 1U, true, true, false, true, true));
                    t += VisorHUDMenuState::kInvokeRetryDelaySec;
                }
            }
            CHECK(s.InvokeExhausted());
            CHECK(s.ShouldSkipPoll(t + 60.0, 1U, true, true, false, true, true));
            CHECK(!s.ShouldInvoke(true, true, t + 60.0, false));

            // New menu pointer or generation resets failure count and probes fresh.
            CHECK(s.NeedsProbe(kMenuB, 1U, t + 61.0, false));
            s.RecordProbe(kMenuB, 1U, true, t + 61.0);
            CHECK(!s.InvokeExhausted() && s.ShouldInvoke(true, true, t + 61.0, false));
        }
    }

    TEST(TestFrameUIClassifiesPauseAndPhotoModeHandoffWithoutStalePauseCancel)
    {
        // Freeze-by-default on non-blocking pausing menus (DataMenu, PauseMenu,
        // SkillsMenu, StarMap, etc.) and PhotoModeMenu, using live UI::pauseRequestCount
        // so 1-frame stale Main::isGameMenuPaused on close never triggers a cancel.
        {
            const auto pausingMenu = ClassifyFrameUI({
                .hasUIPauseCount = true,
                .uiPauseRequestCount = 1U,
                .mainGameMenuPaused = true
            });
            CHECK(!pausingMenu.blockingMenu && pausingMenu.pauseFrozen && !pausingMenu.photoMode);

            const auto handoffGap = ClassifyFrameUI({
                .hasUIPauseCount = true,
                .uiPauseRequestCount = 0U,
                .mainGameMenuPaused = true
            });
            CHECK(!handoffGap.blockingMenu && !handoffGap.pauseFrozen && !handoffGap.photoMode);

            const auto photoAdmitted = ClassifyFrameUI({
                .photoModeMenu = true,
                .photoCamera = true,
                .hasUIPauseCount = true,
                .uiPauseRequestCount = 0U,
                .mainGameMenuPaused = false
            });
            CHECK(!photoAdmitted.blockingMenu && photoAdmitted.pauseFrozen && photoAdmitted.photoMode);

            const auto photoPaused = ClassifyFrameUI({
                .photoModeMenu = true,
                .photoCamera = true,
                .hasUIPauseCount = true,
                .uiPauseRequestCount = 1U,
                .mainGameMenuPaused = true
            });
            CHECK(!photoPaused.blockingMenu && photoPaused.pauseFrozen && photoPaused.photoMode);

            const auto photoClosing = ClassifyFrameUI({
                .hasUIPauseCount = true,
                .uiPauseRequestCount = 0U,
                .mainGameMenuPaused = true
            });
            CHECK(!photoClosing.blockingMenu && !photoClosing.pauseFrozen && !photoClosing.photoMode);
        }

        // Only explicit conflicting menus (inventory/console/settings/etc.) cancel,
        // even if overlaid on PauseMenu or PhotoModeMenu. Fallback when UI singleton
        // is unavailable freezes on mainGameMenuPaused rather than cancelling.
        {
            const auto blockingOverPause = ClassifyFrameUI({
                .blockingMenu = true,
                .hasUIPauseCount = true,
                .uiPauseRequestCount = 1U,
                .mainGameMenuPaused = true
            });
            CHECK(blockingOverPause.blockingMenu && !blockingOverPause.pauseFrozen && !blockingOverPause.photoMode);

            const auto blockingOverPhoto = ClassifyFrameUI({
                .blockingMenu = true,
                .photoModeMenu = true,
                .photoCamera = true,
                .hasUIPauseCount = true,
                .uiPauseRequestCount = 1U,
                .mainGameMenuPaused = true
            });
            CHECK(blockingOverPhoto.blockingMenu && !blockingOverPhoto.pauseFrozen && !blockingOverPhoto.photoMode);

            const auto nonPausingBlocking = ClassifyFrameUI({
                .blockingMenu = true,
                .hasUIPauseCount = true,
                .uiPauseRequestCount = 0U,
                .mainGameMenuPaused = false
            });
            CHECK(nonPausingBlocking.blockingMenu && !nonPausingBlocking.pauseFrozen && !nonPausingBlocking.photoMode);

            const auto fallbackPaused = ClassifyFrameUI({
                .hasUIPauseCount = false,
                .mainGameMenuPaused = true
            });
            CHECK(!fallbackPaused.blockingMenu && fallbackPaused.pauseFrozen && !fallbackPaused.photoMode);
        }

        // End-to-end waist hold across DataMenu -> PauseMenu -> PhotoModeMenu -> gameplay,
        // then cancelled cleanly when entering InventoryMenu (blockingMenu).
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            CHECK(protocol.ToggleHelmetHold());
            const auto handle = protocol.GetStatus().helmetHoldSceneHandle;
            protocol.OnCue(handle, "suitprotocol.stow.suspend");
            protocol.OnCue(handle, "suitprotocol.hold.enter");
            CHECK(protocol.GetStatus().holdingHelmet && !runtime.stowedHelmetVisible);

            const auto stepFrame = [&](const FrameUISample& sample) {
                const auto ui = ClassifyFrameUI(sample);
                std::optional<InterruptReason> blocker;
                if (ui.loading || ui.fading) blocker = InterruptReason::Loading;
                else if (ui.blockingMenu) blocker = InterruptReason::Menu;
                else if (ui.pauseFrozen) blocker = InterruptReason::PhotoMode;
                else if (ui.dialogueOpen) blocker = InterruptReason::Dialogue;
                if (blocker && (protocol.GetStatus().active || protocol.GetStatus().helmetHoldSceneHandle)) {
                    protocol.Interrupt(*blocker);
                }
                protocol.Tick(Context{
                    .loading = ui.loading,
                    .playerStable = !blocker,
                    .animationAvailable = true,
                    .dialogue = blocker == InterruptReason::Dialogue,
                    .photoMode = blocker == InterruptReason::PhotoMode
                });
            };

            // 1. Open DataMenu or PauseMenu (TAB / ESC): hold freezes at speed 0.
            stepFrame({ .hasUIPauseCount = true, .uiPauseRequestCount = 1U, .mainGameMenuPaused = true });
            CHECK(protocol.GetStatus().helmetHoldSceneHandle == handle);
            CHECK(protocol.GetStatus().photoModeHeld);
            CHECK(runtime.sceneSpeed == 0.0F);
            CHECK(!runtime.stowedHelmetVisible);

            // 2. Click Photo Mode: PauseMenu closes while PhotoModeMenu loads asynchronously
            // and Main::isGameMenuPaused stays stale-true for one frame. Hold must NOT cancel.
            stepFrame({ .hasUIPauseCount = true, .uiPauseRequestCount = 0U, .mainGameMenuPaused = true });
            CHECK(protocol.GetStatus().helmetHoldSceneHandle == handle);
            CHECK(protocol.GetStatus().holdingHelmet);
            CHECK(!runtime.stowedHelmetVisible);
            CHECK(runtime.sceneSpeed == 1.0F);

            // 3. PhotoModeMenu opens and enters kPhotoMode camera, then engages kPausesGame.
            stepFrame({ .photoModeMenu = true, .photoCamera = true, .hasUIPauseCount = true, .uiPauseRequestCount = 0U, .mainGameMenuPaused = false });
            CHECK(protocol.GetStatus().helmetHoldSceneHandle == handle);
            CHECK(protocol.GetStatus().photoModeHeld);
            CHECK(runtime.sceneSpeed == 0.0F);
            stepFrame({ .photoModeMenu = true, .photoCamera = true, .hasUIPauseCount = true, .uiPauseRequestCount = 1U, .mainGameMenuPaused = true });
            CHECK(protocol.GetStatus().helmetHoldSceneHandle == handle);
            CHECK(protocol.GetStatus().photoModeHeld);
            CHECK(runtime.sceneSpeed == 0.0F);

            // 4. Exit Photo Mode: stale mainGameMenuPaused must NOT cancel the hold.
            stepFrame({ .hasUIPauseCount = true, .uiPauseRequestCount = 0U, .mainGameMenuPaused = true });
            CHECK(protocol.GetStatus().helmetHoldSceneHandle == handle);
            CHECK(protocol.GetStatus().holdingHelmet);
            CHECK(!protocol.GetStatus().photoModeHeld);
            CHECK(!runtime.stowedHelmetVisible);
            CHECK(runtime.sceneSpeed == 1.0F);

            // 5. Open InventoryMenu (conflicting blocking menu): cancels hold and restores hip stow.
            stepFrame({ .blockingMenu = true, .hasUIPauseCount = true, .uiPauseRequestCount = 1U, .mainGameMenuPaused = true });
            CHECK(protocol.GetStatus().helmetHoldSceneHandle == 0);
            CHECK(!protocol.GetStatus().holdingHelmet);
            CHECK(runtime.stowedHelmetVisible);
        }
    }

    TEST(TestAsyncNodeReplacementFailureFallsBackCleanly)
    {
        // 1. Exposure AbortUnseal promotes HelmetHold -> RaiseFromHand, then OSF refuses ReplaceNode
        //    asynchronously (resuming the infinite hold loop). Protocol must stop the hold and queue
        //    a fresh seal instead of stranding the helmet in hand indefinitely.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowRedirect = true;
            runtime.nodeTransitionState = NodeTransitionState::Pending;
            CHECK(protocol.ToggleHelmetHold());
            const auto holdHandle = protocol.GetStatus().helmetHoldSceneHandle;
            protocol.OnCue(holdHandle, "suitprotocol.stow.suspend");
            protocol.OnCue(holdHandle, "suitprotocol.hold.enter");
            CHECK(protocol.GetStatus().holdingHelmet);

            protocol.AbortUnseal();
            CHECK(protocol.GetStatus().active && protocol.GetStatus().sceneHandle == holdHandle);
            CHECK(protocol.GetStatus().redirecting && protocol.GetStatus().phase == Phase::Sealing);

            // OSF preparation fails without kNodeTransition; hold scene stays alive until stopped.
            runtime.nodeTransitionState = NodeTransitionState::Failed;
            runtime.currentActorScene = holdHandle;
            runtime.events.clear();
            protocol.Tick(Ctx(1.0));
            CHECK(Contains(runtime.events, "scene:stop"));
            CHECK(!protocol.GetStatus().redirecting);
            CHECK(!protocol.GetStatus().active);
            CHECK(protocol.GetStatus().helmetHoldSceneHandle == 0);
            CHECK(runtime.stowedHelmetVisible);
            CHECK(protocol.GetStatus().pending && protocol.GetStatus().pending->target == TargetState::Sealed);
            CHECK(!protocol.GetStatus().pending->fromHelmetHold);

            // Once OSF releases the actor from the stopped hold, fresh seal starts and completes.
            runtime.currentActorScene = 0;
            protocol.Tick(Ctx(1.1));
            const auto sealHandle = protocol.GetStatus().sceneHandle;
            CHECK(sealHandle != 0 && sealHandle != holdHandle);
            CHECK(protocol.GetStatus().phase == Phase::Sealing);
            protocol.OnCue(sealHandle, "suitprotocol.transition.commit");
            protocol.OnSceneEnd(sealHandle, true);
            CHECK(protocol.GetStatus().stable == TargetState::Sealed && runtime.visualSealed);
        }

        // 2. ToggleHelmetHold release (both AdvanceHelmetHold and pickup LowerToStow) failing
        //    asynchronously stops the hold and restores hip stow instead of sticking helmetHoldReleasing.
        for (const bool alreadyEntered : { true, false }) {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowRedirect = true;
            runtime.nodeTransitionState = NodeTransitionState::Pending;
            CHECK(protocol.ToggleHelmetHold());
            const auto holdHandle = protocol.GetStatus().helmetHoldSceneHandle;
            protocol.OnCue(holdHandle, "suitprotocol.stow.suspend");
            if (alreadyEntered) protocol.OnCue(holdHandle, "suitprotocol.hold.enter");

            CHECK(protocol.ToggleHelmetHold());
            CHECK(protocol.GetStatus().helmetHoldSceneHandle == holdHandle);
            CHECK(protocol.GetStatus().helmetHoldReleasing);
            CHECK(protocol.GetStatus().redirecting);

            runtime.nodeTransitionState = NodeTransitionState::Failed;
            runtime.events.clear();
            protocol.Tick(Ctx(2.0));
            CHECK(Contains(runtime.events, "scene:stop"));
            CHECK(protocol.GetStatus().helmetHoldSceneHandle == 0);
            CHECK(!protocol.GetStatus().helmetHoldReleasing);
            CHECK(!protocol.GetStatus().redirecting);
            CHECK(runtime.stowedHelmetVisible);
        }

        // 3. LowerToStow failing asynchronously without another tap stops the resumed equip clip
        //    and settles Unsealed (never letting the old equip clip seat the helmet on head).
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowRedirect = true;
            runtime.nodeTransitionState = NodeTransitionState::Pending;
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            protocol.OnCue(handle, "suitprotocol.stow.suspend");

            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            CHECK(protocol.GetStatus().redirecting && protocol.GetStatus().phase == Phase::Unsealing);

            runtime.nodeTransitionState = NodeTransitionState::Failed;
            runtime.events.clear();
            protocol.Tick(Ctx(1.1));
            CHECK(Contains(runtime.events, "scene:stop"));
            CHECK(!protocol.GetStatus().active && !protocol.GetStatus().pending && !protocol.GetStatus().redirecting);
            CHECK(protocol.GetStatus().stable == TargetState::Unsealed);
            CHECK(protocol.GetStatus().desired == TargetState::Unsealed);
            CHECK(!runtime.visualSealed && runtime.stowedHelmetVisible);
        }

        // 4. Urgent RaiseFromHand during committed unseal failing asynchronously stops the resumed
        //    unseal clip and queues an automatic seal.
        {
            auto [runtime, protocol] = Rig{ TargetState::Sealed };
            runtime.allowRedirect = true;
            runtime.nodeTransitionState = NodeTransitionState::Pending;
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            protocol.OnCue(handle, "suitprotocol.helmet.hide_head");
            protocol.OnCue(handle, "suitprotocol.transition.commit");
            protocol.OnCue(handle, "suitprotocol.hold.enter");

            protocol.AbortUnseal();
            CHECK(protocol.GetStatus().redirecting && protocol.GetStatus().phase == Phase::Sealing);

            runtime.nodeTransitionState = NodeTransitionState::Failed;
            runtime.currentActorScene = handle;
            runtime.events.clear();
            protocol.Tick(Ctx(1.1));
            CHECK(Contains(runtime.events, "scene:stop"));
            CHECK(!protocol.GetStatus().active && !protocol.GetStatus().redirecting);
            CHECK(runtime.stowedHelmetVisible);
            CHECK(protocol.GetStatus().pending && protocol.GetStatus().pending->target == TargetState::Sealed);
            CHECK(!protocol.GetStatus().pending->fromHelmetHold);
        }

        // 5. Perspective switch async failures:
        //    a) 1P -> 3P failure aborts the 1P scene cleanly (same as synchronous CameraChanged fallback).
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowPerspectiveSwitch = true;
            runtime.nodeTransitionState = NodeTransitionState::Pending;
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            CHECK(protocol.GetStatus().sceneHandle != 0);

            protocol.Interrupt(InterruptReason::CameraChanged);
            CHECK(protocol.GetStatus().active && protocol.GetStatus().redirecting);

            runtime.nodeTransitionState = NodeTransitionState::Failed;
            runtime.events.clear();
            protocol.Tick(Ctx(1.1));
            CHECK(Contains(runtime.events, "scene:stop"));
            CHECK(!protocol.GetStatus().active && !protocol.GetStatus().redirecting);
            CHECK(protocol.GetStatus().stable == TargetState::Unsealed);
            CHECK(!runtime.visualSealed && runtime.stowedHelmetVisible);
        }
        //    b) 3P -> 1P failure keeps the 3P scene running and declines repeat 3P->1P attempts on it.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowPerspectiveSwitch = true;
            runtime.nodeTransitionState = NodeTransitionState::Pending;
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;

            CHECK(protocol.TrySwitchPerspective(true));
            CHECK(protocol.GetStatus().redirecting);

            runtime.nodeTransitionState = NodeTransitionState::Failed;
            runtime.events.clear();
            protocol.Tick(Ctx(1.1));
            CHECK(!Contains(runtime.events, "scene:stop"));
            CHECK(protocol.GetStatus().active && protocol.GetStatus().sceneHandle == handle);
            CHECK(!protocol.GetStatus().redirecting);
            CHECK(!protocol.TrySwitchPerspective(true)); // Does not retry-spam on the same scene.
            protocol.OnCue(handle, "suitprotocol.transition.commit");
            protocol.OnSceneEnd(handle, true);
            CHECK(protocol.GetStatus().stable == TargetState::Sealed);
        }
    }

    TEST(TestReverseDuringFailingCameraChange)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed };
        runtime.allowPerspectiveSwitch = true;
        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
        protocol.Tick(Ctx(1.0));
        const auto handle = protocol.GetStatus().sceneHandle;
        CHECK(handle);
        protocol.OnCue(handle, "suitprotocol.helmet.hide_head");
        protocol.OnCue(handle, "suitprotocol.transition.commit");
        CHECK(protocol.GetStatus().committed);
        protocol.Interrupt(InterruptReason::CameraChanged);
        CHECK(protocol.GetStatus().redirecting);
        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
        CHECK(protocol.GetStatus().desired == TargetState::Sealed);
        runtime.nodeTransitionState = NodeTransitionState::Failed;
        protocol.Tick(Ctx(1.1));
        CHECK(protocol.GetStatus().desired == TargetState::Sealed);
        CHECK(protocol.GetStatus().active && protocol.GetStatus().sceneHandle != handle);
        CHECK(protocol.GetStatus().phase == Phase::Sealing);
    }

    TEST(TestSceneEndsBeforeFastRemovalCommits)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        runtime.allowRedirect = true;
        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
        protocol.Tick(Ctx(1.0));
        const auto handle = protocol.GetStatus().sceneHandle;
        for (const char* cue : { "suitprotocol.stow.suspend", "suitprotocol.hair.fade_out",
                "suitprotocol.helmet.show_head", "suitprotocol.transition.commit", "suitprotocol.seat.settled" })
            protocol.OnCue(handle, cue);
        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
        CHECK(runtime.redirects.size() == 1);
        CHECK(runtime.redirects[0].plan.kind == RedirectKind::FastRemoveFromHead);
        CHECK(protocol.GetStatus().redirecting);
        CHECK(runtime.unsealStartedCount == 0 && runtime.unsealAbortedCount == 0);
        // Failed preparation couldn't resume the outgoing scene. There was no kNodeTransition.
        protocol.OnSceneEnd(handle, false);
        const auto end = protocol.GetStatus();
        CHECK(!end.active && !end.redirecting && end.stable == TargetState::Sealed);
        CHECK(end.pending && end.pending->target == TargetState::Unsealed && !end.pending->fromHelmetHold);
        CHECK(!Contains(runtime.events, "scene:stop"));
        CHECK(runtime.unsealStartedCount == 0 && runtime.unsealAbortedCount == 0);
        protocol.Tick(Ctx(1.1));
        CHECK(protocol.GetStatus().phase == Phase::Unsealing && runtime.unsealStartedCount == 1);
    }

    TEST(TestSceneEndsDuringHoldPromotion)
    {
        for (bool reverse : { false, true }) {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowRedirect = true;
            CHECK(protocol.ToggleHelmetHold());
            const auto handle = protocol.GetStatus().helmetHoldSceneHandle;
            protocol.OnCue(handle, "suitprotocol.hold.enter");
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            CHECK(protocol.GetStatus().redirecting);
            if (reverse) protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            protocol.OnSceneEnd(handle, false);
            const auto end = protocol.GetStatus();
            CHECK(!end.active && !end.redirecting && !end.helmetHoldSceneHandle);
            CHECK(runtime.stowedHelmetVisible && !Contains(runtime.events, "scene:stop"));
            CHECK(bool(end.pending) == !reverse);
            if (end.pending) CHECK(!end.pending->fromHelmetHold && end.pending->target == TargetState::Sealed);
        }
    }

    TEST(TestSceneEndCancellationUsesCauseNotResult)
    {
        CHECK(IsSceneEndCompleted(0));
        CHECK(!IsSceneEndCompleted(1));  // cancelled
        CHECK(!IsSceneEndCompleted(2));  // interrupted
        CHECK(!IsSceneEndCompleted(-1)); // unset / invalid

        // A manual equip cancelled (cause=1) or interrupted (cause=2) before commit must
        // roll back to Unsealed rather than snapping the helmet onto the head.
        for (const std::int32_t cause : { 1, 2 }) {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            CHECK(handle != 0 && !protocol.GetStatus().committed);

            protocol.OnSceneEnd(handle, IsSceneEndCompleted(cause));
            CHECK(!protocol.GetStatus().active);
            CHECK(protocol.GetStatus().stable == TargetState::Unsealed);
            CHECK(!runtime.visualSealed && runtime.stowedHelmetVisible);
        }
    }

    TEST(TestAbortUnsealDropsBufferedRemoval)
    {
        // 1. Buffered removal queued during commit-locked seating must be cleared by AbortUnseal
        //    (e.g. stepping into unsafe air), restoring scene speed and preventing post-seal removal.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowRedirect = true;
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            protocol.OnCue(handle, "suitprotocol.stow.suspend");
            protocol.OnCue(handle, "suitprotocol.hair.fade_out");
            CHECK(protocol.GetStatus().commitLocked);

            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            CHECK(protocol.GetStatus().desired == TargetState::Unsealed);
            CHECK(runtime.sceneSpeed == 1.25F);

            protocol.AbortUnseal();
            CHECK(protocol.GetStatus().desired == TargetState::Sealed);
            CHECK(runtime.sceneSpeed == 1.0F);

            protocol.OnCue(handle, "suitprotocol.helmet.show_head");
            protocol.OnCue(handle, "suitprotocol.transition.commit");
            protocol.OnCue(handle, "suitprotocol.seat.settled");
            CHECK(runtime.redirects.empty());
            protocol.OnSceneEnd(handle, true);
            CHECK(!protocol.GetStatus().active && !protocol.GetStatus().pending);
            CHECK(protocol.GetStatus().stable == TargetState::Sealed);
            CHECK(protocol.GetStatus().desired == TargetState::Sealed);
            CHECK(runtime.visualSealed);
        }

        // 2. Buffered removal queued during an in-flight RaiseFromHand must also be cleared by AbortUnseal.
        {
            auto [runtime, protocol] = Rig{ TargetState::Sealed };
            runtime.allowRedirect = true;
            runtime.nodeTransitionState = NodeTransitionState::Pending;
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            protocol.OnCue(handle, "suitprotocol.helmet.hide_head");
            protocol.OnCue(handle, "suitprotocol.transition.commit");

            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            CHECK(protocol.GetStatus().redirecting && protocol.GetStatus().phase == Phase::Sealing);
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            CHECK(protocol.GetStatus().desired == TargetState::Unsealed);

            protocol.AbortUnseal();
            CHECK(protocol.GetStatus().desired == TargetState::Sealed);

            protocol.OnNodeTransition(handle);
            CHECK(runtime.redirects.size() == 1); // No LowerToStow flushed after RaiseFromHand commits!
            protocol.OnCue(handle, "suitprotocol.transition.commit");
            protocol.OnSceneEnd(handle, true);
            CHECK(!protocol.GetStatus().active && !protocol.GetStatus().pending);
            CHECK(protocol.GetStatus().stable == TargetState::Sealed);
            CHECK(runtime.visualSealed);
        }
    }

    TEST(TestInterruptPreservesLatestManualReversal)
    {
        // 1. Pre-commit manual seal with buffered manual reversal to Unsealed interrupted by combat:
        //    abort restores Unsealed and must NOT re-queue the superseded Seal request.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowRedirect = true;
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            protocol.OnCue(handle, "suitprotocol.stow.suspend");
            protocol.OnCue(handle, "suitprotocol.hair.fade_out");
            CHECK(!protocol.GetStatus().committed && protocol.GetStatus().commitLocked);

            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            CHECK(protocol.GetStatus().desired == TargetState::Unsealed);

            protocol.Interrupt(InterruptReason::Combat);
            CHECK(!protocol.GetStatus().active);
            CHECK(!protocol.GetStatus().pending);
            CHECK(protocol.GetStatus().stable == TargetState::Unsealed);
            CHECK(protocol.GetStatus().desired == TargetState::Unsealed);
            CHECK(!runtime.visualSealed && runtime.stowedHelmetVisible);

            // Leaving combat must keep the helmet Unsealed (not seal it).
            protocol.Tick(Ctx(2.0));
            CHECK(!protocol.GetStatus().active && protocol.GetStatus().stable == TargetState::Unsealed);
        }

        // 2. Post-commit commit-locked seal with buffered manual reversal to Unsealed interrupted by combat:
        //    abort finishes Sealed and MUST queue the manual Unsealed reversal to execute after combat.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowRedirect = true;
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            protocol.OnCue(handle, "suitprotocol.stow.suspend");
            protocol.OnCue(handle, "suitprotocol.hair.fade_out");
            protocol.OnCue(handle, "suitprotocol.helmet.show_head");
            protocol.OnCue(handle, "suitprotocol.transition.commit");
            CHECK(protocol.GetStatus().committed && protocol.GetStatus().commitLocked);

            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            CHECK(protocol.GetStatus().desired == TargetState::Unsealed);

            protocol.Interrupt(InterruptReason::Combat);
            CHECK(!protocol.GetStatus().active);
            CHECK(protocol.GetStatus().stable == TargetState::Sealed);
            CHECK(protocol.GetStatus().desired == TargetState::Unsealed);
            CHECK(protocol.GetStatus().pending && protocol.GetStatus().pending->target == TargetState::Unsealed);
            CHECK(protocol.GetStatus().pending->kind == RequestKind::Manual);

            // Leaving combat starts the requested Unseal animation.
            protocol.Tick(Ctx(2.0));
            CHECK(protocol.GetStatus().active && protocol.GetStatus().phase == Phase::Unsealing);
        }

        // 3. In-flight LowerToStow with buffered manual reversal back to Sealed interrupted by combat:
        //    abort finishes Unsealed and queues Sealed for recovery once combat clears.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowRedirect = true;
            runtime.nodeTransitionState = NodeTransitionState::Pending;
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            protocol.OnCue(handle, "suitprotocol.stow.suspend");

            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            CHECK(protocol.GetStatus().redirecting && protocol.GetStatus().desired == TargetState::Sealed);

            protocol.Interrupt(InterruptReason::Combat);
            CHECK(!protocol.GetStatus().active);
            CHECK(protocol.GetStatus().stable == TargetState::Unsealed);
            CHECK(protocol.GetStatus().desired == TargetState::Sealed);
            CHECK(protocol.GetStatus().pending && protocol.GetStatus().pending->target == TargetState::Sealed);
        }

        // 4. Automatic seal with manual buffered reversal to Unsealed interrupted by combat preserves the manual reversal.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            runtime.allowRedirect = true;
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Automatic));
            protocol.Tick(Ctx(1.0));
            const auto handle = protocol.GetStatus().sceneHandle;
            protocol.OnCue(handle, "suitprotocol.stow.suspend");
            protocol.OnCue(handle, "suitprotocol.hair.fade_out");
            protocol.OnCue(handle, "suitprotocol.transition.commit");
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));

            protocol.Interrupt(InterruptReason::Combat);
            CHECK(protocol.GetStatus().stable == TargetState::Sealed);
            CHECK(protocol.GetStatus().pending && protocol.GetStatus().pending->target == TargetState::Unsealed);
            CHECK(protocol.GetStatus().pending->kind == RequestKind::Manual);
        }
    }

    TEST(TestFollowerProximitySortStrictWeakOrderingAndManualRankNeed)
    {
        // Previously, an epsilon comparator (|sa - sb| > 1e-4) violated transitivity on chains of
        // closely spaced followers (1.00000, 1.00008, 1.00016 with descending actorIDs).
        std::vector<FollowerProximity> base{
            { .actorID = 3, .distanceM = 1.00000F, .inLineOfSight = false },
            { .actorID = 2, .distanceM = 1.00008F, .inLineOfSight = false },
            { .actorID = 1, .distanceM = 1.00016F, .inLineOfSight = false },
            { .actorID = 5, .distanceM = 2.3F,     .inLineOfSight = true },  // effective 1.7m, LOS wins tie
            { .actorID = 4, .distanceM = 1.7F,     .inLineOfSight = false }, // effective 1.7m
            { .actorID = 6, .distanceM = std::numeric_limits<float>::quiet_NaN(), .inLineOfSight = false }
        };
        std::vector<std::uint32_t> expectedOrder{ 3, 2, 1, 5, 4, 6 };

        // Every permutation must sort to the exact same deterministic order.
        std::vector<std::size_t> perm{ 0, 1, 2, 3, 4, 5 };
        do {
            std::vector<FollowerProximity> sample;
            sample.reserve(base.size());
            for (const auto idx : perm) sample.push_back(base[idx]);
            SortFollowersByProximity(sample);
            for (std::size_t i = 0; i < sample.size(); ++i) {
                CHECK(sample[i].actorID == expectedOrder[i]);
            }
        } while (std::next_permutation(perm.begin(), perm.end()));

        // ManualCompanionFollow::NeedsRank is true only while waiting to assign a stagger deadline.
        ManualCompanionFollow follow;
        CHECK(!follow.NeedsRank());
        follow.Queue(Request{ .target = TargetState::Unsealed, .kind = RequestKind::Manual, .instant = true });
        CHECK(!follow.NeedsRank());
        follow.Queue(Request{ .target = TargetState::Unsealed, .kind = RequestKind::Manual, .instant = false });
        CHECK(follow.NeedsRank());

        Status player{};
        player.desired = TargetState::Unsealed;
        Status companion{};
        companion.stable = companion.desired = TargetState::Sealed;
        // First TakeReady schedules m_startAfter; subsequent frames no longer need proximity rank.
        CHECK(!follow.TakeReady(10.0, player, companion, 1, 0x5986).has_value());
        CHECK(!follow.NeedsRank());
    }

    TEST(TestDoorClocksAcrossBlockingAndNonblockingPause)
    {
        const auto editor = ClassifyFrameUI({ .blockingMenu = true, .hasUIPauseCount = true, .uiPauseRequestCount = 1 });
        CHECK(editor.simulationPaused && editor.blockingMenu && !editor.pauseFrozen);
        const auto console = ClassifyFrameUI({ .blockingMenu = true });
        CHECK(!console.simulationPaused && console.blockingMenu);
        const auto photo = ClassifyFrameUI({ .photoCamera = true });
        CHECK(photo.simulationPaused && photo.pauseFrozen);

        LoadDoorSeal seal;
        AirlockCycle airlock;
        MenuPauseClock clock;
        CHECK(seal.TryArm(1, 2, {}, 2, false, 30.0));
        const auto frame = [&](double now, FrameUIState ui) {
            const double delta = clock.Update(now, ui.simulationPaused);
            seal.ShiftClock(delta);
            airlock.ShiftClock(delta);
        };
        frame(30.1, editor);
        frame(31.1, editor);
        CHECK(seal.Confirming() && !seal.Active(31.1));
        CHECK(airlock.TryStart(1, 3, { 2, 3, {}, 1, 3, true }, true, true, 31.1));
        frame(60.1, photo);
        frame(94.1, console);
        CHECK(airlock.Active(94.1) && !airlock.PollDue(94.1));
        CHECK(airlock.PollDue(94.4));
        seal.Observe(1, true, true, 2, false, 94.1);
        CHECK(seal.Confirming());
        seal.Observe(1, true, true, 1, false, 94.53);
        CHECK(!seal.PendingOrActive());
        CHECK(clock.Update(97.0, false) == 0.0);
    }

    TEST(TestLoadDoorTimingEdgeCases)
    {
        // 1. Expired closed-door confirmation window must reset even if openState=2 arrives at/after
        //    kConfirmWindowSeconds, and a fresh TryArm after expiry must re-arm with fresh state.
        {
            LoadDoorSeal seal;
            CHECK(seal.TryArm(0x10, 0x200, { 0x1 }, 3, false, 5.0));
            seal.Observe(0x10, true, true, 2, false, 5.0 + LoadDoorSeal::kConfirmWindowSeconds);
            CHECK(!seal.PendingOrActive());

            CHECK(seal.TryArm(0x10, 0x200, { 0x1 }, 3, false, 10.0));
            // Without an intervening Observe, a fresh activation past kConfirmWindowSeconds re-arms cleanly.
            CHECK(seal.TryArm(0x10, 0x200, { 0x2 }, 2, false, 10.0 + LoadDoorSeal::kConfirmWindowSeconds + 0.1));
            CHECK(seal.Confirming());
            CHECK(seal.Companions().size() == 1 && seal.Companions()[0] == 0x2);
        }

        // 2. Door closing/closed (openState 3 or 4) during Opening releases immediately instead of
        //    holding sealing for kReleaseGraceSeconds.
        for (const std::int32_t cancelledState : { 3, 4 }) {
            LoadDoorSeal seal;
            CHECK(seal.TryArm(0x10, 0x201, {}, 2, false, 20.0));
            seal.Observe(0x10, true, true, 2, false, 20.0 + LoadDoorSeal::kMinOpenDelaySeconds);
            CHECK(seal.Active(20.0 + LoadDoorSeal::kMinOpenDelaySeconds));
            seal.Observe(0x10, true, true, cancelledState, false, 21.0);
            CHECK(!seal.PendingOrActive() && !seal.Active(21.0));
        }

        // 3. Pausing menu time shifted via ShiftClock prevents a fast load door (0.53 s) from
        //    falsely crossing kMinOpenDelaySeconds (0.75 s) on unpause.
        {
            LoadDoorSeal seal;
            CHECK(seal.TryArm(0x10, 0x202, {}, 2, false, 30.0));
            seal.Observe(0x10, true, true, 2, false, 30.10);
            CHECK(seal.Confirming() && !seal.Active(30.10));

            // Simulate a 2.0 s pause menu while the door animation is frozen.
            seal.ShiftClock(2.0);
            seal.Observe(0x10, true, true, 2, false, 32.10); // Unpaused elapsed = 0.10 s
            CHECK(seal.Confirming() && !seal.Active(32.10));
            seal.Observe(0x10, true, true, 1, false, 32.53); // Fast door finishes at 0.53 s unpaused
            CHECK(!seal.PendingOrActive() && !seal.Active(32.53));
        }
    }

    TEST(TestManualDialogueToggleRunsThroughConversationAndRespectsHardBlockers)
    {
        const Context conversation{ .playerStable = false, .animationAvailable = true, .dialogue = true };

        // 1. Explicit dialogue manual unseal starts and runs to completion during DialogueMenu
        //    without being aborted or paused by Interrupt(Dialogue).
        {
            auto [runtime, protocol] = Rig{ TargetState::Sealed };
            protocol.Submit(Request{
                .target = TargetState::Unsealed,
                .kind = RequestKind::Manual,
                .allowInDialogue = true
            });
            protocol.Tick(conversation);
            CHECK(protocol.GetStatus().active.has_value());
            const auto handle = protocol.GetStatus().sceneHandle;
            CHECK(handle != 0);

            protocol.Interrupt(InterruptReason::Dialogue);
            protocol.Tick(conversation);
            CHECK(protocol.GetStatus().sceneHandle == handle);
            CHECK(!protocol.GetStatus().dialogueHeld);
            CHECK(runtime.sceneSpeed == 1.0F);

            protocol.OnCue(handle, "suitprotocol.transition.commit");
            protocol.OnCue(handle, "suitprotocol.hold.enter");
            protocol.Interrupt(InterruptReason::Dialogue);
            protocol.Tick(conversation);
            CHECK(protocol.GetStatus().sceneHandle == handle);
            CHECK(!protocol.GetStatus().dialogueHeld);
            CHECK(runtime.sceneSpeed == 1.0F);

            protocol.OnCue(handle, "suitprotocol.hold.exit");
            protocol.OnCue(handle, "suitprotocol.stow.handoff");
            protocol.OnSceneEnd(handle, true);
            CHECK(protocol.GetStatus().phase == Phase::Unsealed);
            CHECK(!protocol.GetStatus().active.has_value());
            CHECK(!runtime.visualSealed && runtime.stowedHelmetVisible);
        }

        // 2. Explicit dialogue manual seal also runs during dialogue, and a hard blocker (Combat)
        //    still aborts it cleanly.
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            protocol.Submit(Request{
                .target = TargetState::Sealed,
                .kind = RequestKind::Manual,
                .allowInDialogue = true
            });
            protocol.Tick(conversation);
            CHECK(protocol.GetStatus().active.has_value());
            const auto handle = protocol.GetStatus().sceneHandle;

            protocol.Interrupt(InterruptReason::Dialogue);
            CHECK(protocol.GetStatus().sceneHandle == handle);

            protocol.Interrupt(InterruptReason::Combat);
            CHECK(!protocol.GetStatus().active.has_value());
            CHECK(protocol.GetStatus().pending.has_value());
            CHECK(protocol.GetStatus().pending->allowInDialogue);
        }

        // 3. Pressing manual toggle while already paused in HoldForDialogue redirects straight
        //    onto the head, clears dialogueHeld, restores speed from 0, and stays active in dialogue.
        {
            FakeRuntime runtime;
            runtime.allowRedirect = true;
            Protocol protocol{ runtime };
            const auto handle = StartHeldRemoval(protocol);
            runtime.sceneSpeed = 0.8F;
            protocol.Interrupt(InterruptReason::Dialogue);
            CHECK(protocol.GetStatus().dialogueHeld);
            CHECK(runtime.sceneSpeed == 0.0F);

            protocol.Submit(Request{
                .target = TargetState::Sealed,
                .kind = RequestKind::Manual,
                .allowInDialogue = true
            });
            CHECK(!protocol.GetStatus().dialogueHeld);
            CHECK(protocol.GetStatus().active.has_value());
            CHECK(protocol.GetStatus().active->target == TargetState::Sealed);
            CHECK(protocol.GetStatus().active->allowInDialogue);
            CHECK(runtime.sceneSpeed == 0.8F);
            CHECK(runtime.redirects.size() == 1);
            CHECK(runtime.redirects[0].plan.kind == RedirectKind::RaiseFromHand);

            protocol.OnNodeTransition(handle);
            protocol.Interrupt(InterruptReason::Dialogue);
            protocol.Tick(conversation);
            CHECK(protocol.GetStatus().sceneHandle == handle);
            CHECK(!protocol.GetStatus().dialogueHeld);

            protocol.OnCue(handle, "suitprotocol.transition.commit");
            protocol.OnSceneEnd(handle, true);
            CHECK(protocol.GetStatus().phase == Phase::Sealed);
            CHECK(runtime.visualSealed);
        }

        // 4. Same redirect works from ToggleHelmetHold paused in dialogue.
        {
            FakeRuntime runtime;
            runtime.allowRedirect = true;
            Protocol protocol{ runtime };
            protocol.Reconcile(TargetState::Unsealed);
            CHECK(protocol.ToggleHelmetHold());
            const auto holdHandle = protocol.GetStatus().helmetHoldSceneHandle;
            protocol.OnCue(holdHandle, "suitprotocol.hold.enter");
            protocol.Interrupt(InterruptReason::Dialogue);
            CHECK(protocol.GetStatus().dialogueHeld);
            CHECK(runtime.sceneSpeed == 0.0F);

            protocol.Submit(Request{
                .target = TargetState::Sealed,
                .kind = RequestKind::Manual,
                .allowInDialogue = true
            });
            CHECK(!protocol.GetStatus().dialogueHeld);
            CHECK(protocol.GetStatus().sceneHandle == holdHandle);
            CHECK(runtime.sceneSpeed == 1.0F);
            protocol.OnNodeTransition(holdHandle);
            protocol.Interrupt(InterruptReason::Dialogue);
            CHECK(protocol.GetStatus().sceneHandle == holdHandle);
            protocol.OnCue(holdHandle, "suitprotocol.transition.commit");
            protocol.OnSceneEnd(holdHandle, true);
            CHECK(protocol.GetStatus().phase == Phase::Sealed);
        }

        // 5. Dialogue manual toggle still freezes cleanly in Photo Mode.
        {
            auto [runtime, protocol] = Rig{ TargetState::Sealed };
            protocol.Submit(Request{
                .target = TargetState::Unsealed,
                .kind = RequestKind::Manual,
                .allowInDialogue = true
            });
            protocol.Tick(conversation);
            const auto handle = protocol.GetStatus().sceneHandle;
            protocol.Interrupt(InterruptReason::PhotoMode);
            CHECK(protocol.GetStatus().photoModeHeld);
            CHECK(runtime.sceneSpeed == 0.0F);
            protocol.Tick(conversation);
            CHECK(!protocol.GetStatus().photoModeHeld);
            CHECK(runtime.sceneSpeed == 1.0F);
            CHECK(protocol.GetStatus().sceneHandle == handle);
        }
    }

    TEST(TestManualWeaponHolsterChoreographyAndEdgeCases)
    {
        const auto runEndToEnd = [](TargetState startState, TargetState endState, bool inDialogue) {
            auto [runtime, protocol] = Rig{ startState };
            ManualWeaponHolster holster;
            bool handled = false;
            const auto first = holster.OnManualToggle(endState, startState, inDialogue,
                WeaponDrawState::Drawn, true, 10.0, handled);
            CHECK(handled);
            CHECK(first == WeaponHolsterAction::SheatheWeapon);
            CHECK(holster.CurrentState() == ManualWeaponHolster::State::Holstering);
            CHECK(holster.PendingTarget() == endState);

            // Weapon transitions Drawn -> Sheathing -> Sheathed.
            WeaponHolsterFrame f{};
            f.now = 10.1;
            f.weapon = WeaponDrawState::Sheathing;
            f.blocker = InterruptReason::WeaponDrawn;
            f.protocol = protocol.GetStatus();
            CHECK(holster.UpdateBeforeProtocol(f) == WeaponHolsterAction::None);

            f.now = 10.7;
            f.weapon = WeaponDrawState::Sheathed;
            f.blocker = inDialogue ? std::optional{ InterruptReason::Dialogue } : std::nullopt;
            CHECK(holster.UpdateBeforeProtocol(f) == WeaponHolsterAction::SubmitToggle);
            CHECK(holster.CurrentState() == ManualWeaponHolster::State::WaitingForToggle);

            const auto req = holster.PendingRequest();
            CHECK(req.target == endState && req.kind == RequestKind::Manual && !req.instant && req.allowInDialogue == inDialogue);
            protocol.Submit(req);
            const Context ctx{
                .playerStable = !inDialogue,
                .animationAvailable = true,
                .dialogue = inDialogue
            };
            protocol.Tick(ctx);
            CHECK(protocol.GetStatus().active.has_value());
            const auto handle = protocol.GetStatus().sceneHandle;

            f.protocol = protocol.GetStatus();
            CHECK(holster.UpdateAfterProtocol(f) == WeaponHolsterAction::None);

            // Long 3P animation (5 s) runs cleanly, then scene finishes with 1 frame of OSF currentSceneBusy.
            f.now = 15.7;
            f.protocol = protocol.GetStatus();
            CHECK(holster.UpdateBeforeProtocol(f) == WeaponHolsterAction::None);
            CHECK(holster.UpdateAfterProtocol(f) == WeaponHolsterAction::None);

            protocol.OnCue(handle, "suitprotocol.transition.commit");
            protocol.OnSceneEnd(handle, true);
            CHECK(protocol.GetStatus().stable == endState);
            CHECK(!protocol.GetStatus().active.has_value());

            f.now = 15.8;
            f.protocol = protocol.GetStatus();
            f.currentSceneBusy = true;
            CHECK(holster.UpdateBeforeProtocol(f) == WeaponHolsterAction::None);
            CHECK(holster.UpdateAfterProtocol(f) == WeaponHolsterAction::None);
            CHECK(holster.Active());

            f.now = 15.85;
            f.currentSceneBusy = false;
            CHECK(holster.UpdateAfterProtocol(f) == WeaponHolsterAction::DrawWeapon);
            CHECK(!holster.Active());
        };

        // 1. Happy paths: Sealed -> Unsealed, Unsealed -> Sealed, normal gameplay & dialogue.
        runEndToEnd(TargetState::Sealed, TargetState::Unsealed, false);
        runEndToEnd(TargetState::Unsealed, TargetState::Sealed, false);
        runEndToEnd(TargetState::Sealed, TargetState::Unsealed, true);
        runEndToEnd(TargetState::Unsealed, TargetState::Sealed, true);

        // 2. Already sheathed or player-initiated sheathing does NOT hijack or re-draw weapon.
        for (const auto state : { WeaponDrawState::Sheathed, WeaponDrawState::WantToSheathe, WeaponDrawState::Sheathing }) {
            ManualWeaponHolster holster;
            bool handled = true;
            CHECK(holster.OnManualToggle(TargetState::Unsealed, TargetState::Sealed, false, state, true, 1.0, handled) ==
                WeaponHolsterAction::None);
            CHECK(!handled && !holster.Active());
        }

        // 3. Double-tap during Holstering cancels toggle and re-draws weapon once sheathing completes;
        //    a third tap during Rearming resumes Holstering cleanly.
        {
            ManualWeaponHolster holster;
            bool handled = false;
            CHECK(holster.OnManualToggle(TargetState::Unsealed, TargetState::Sealed, false,
                WeaponDrawState::Drawn, true, 1.0, handled) == WeaponHolsterAction::SheatheWeapon);
            CHECK(handled);

            // Second tap while Sheathing -> enters Rearming.
            CHECK(holster.OnManualToggle(TargetState::Sealed, TargetState::Sealed, false,
                WeaponDrawState::Sheathing, true, 1.2, handled) == WeaponHolsterAction::None);
            CHECK(handled && holster.CurrentState() == ManualWeaponHolster::State::Rearming);

            // Third tap while still Sheathing -> resumes Holstering without an extra SheatheWeapon call.
            CHECK(holster.OnManualToggle(TargetState::Unsealed, TargetState::Sealed, false,
                WeaponDrawState::Sheathing, true, 1.3, handled) == WeaponHolsterAction::None);
            CHECK(handled && holster.CurrentState() == ManualWeaponHolster::State::Holstering);

            // Fourth tap cancels again -> Rearming -> weapon reaches Sheathed -> DrawWeapon!
            CHECK(holster.OnManualToggle(TargetState::Sealed, TargetState::Sealed, false,
                WeaponDrawState::Sheathing, true, 1.4, handled) == WeaponHolsterAction::None);
            CHECK(holster.CurrentState() == ManualWeaponHolster::State::Rearming);

            WeaponHolsterFrame f{ .now = 1.8, .weapon = WeaponDrawState::Sheathed };
            CHECK(holster.UpdateBeforeProtocol(f) == WeaponHolsterAction::DrawWeapon);
            CHECK(!holster.Active());
        }

        // 4. Mid-animation manual countermand passes straight through to Protocol and still rearms once finished.
        {
            auto [runtime, protocol] = Rig{ TargetState::Sealed };
            runtime.allowRedirect = true;
            ManualWeaponHolster holster;
            bool handled = false;
            CHECK(holster.OnManualToggle(TargetState::Unsealed, TargetState::Sealed, false,
                WeaponDrawState::Drawn, true, 1.0, handled) == WeaponHolsterAction::SheatheWeapon);
            WeaponHolsterFrame f{ .now = 1.5, .weapon = WeaponDrawState::Sheathed, .protocol = protocol.GetStatus() };
            CHECK(holster.UpdateBeforeProtocol(f) == WeaponHolsterAction::SubmitToggle);
            protocol.Submit(holster.PendingRequest());
            protocol.Tick(Ctx(1.5));
            const auto handle = protocol.GetStatus().sceneHandle;
            f.protocol = protocol.GetStatus();
            CHECK(holster.UpdateAfterProtocol(f) == WeaponHolsterAction::None);

            // Second tap mid-animation: OnManualToggle lets Protocol handle countermand, keeps WaitingForToggle.
            CHECK(holster.OnManualToggle(TargetState::Sealed, TargetState::Sealed, false,
                WeaponDrawState::Sheathed, false, 2.0, handled) == WeaponHolsterAction::None);
            CHECK(!handled && holster.CurrentState() == ManualWeaponHolster::State::WaitingForToggle);
            protocol.Submit(Request{ .target = TargetState::Sealed, .kind = RequestKind::Manual });
            protocol.OnCue(handle, "suitprotocol.transition.commit");
            protocol.OnSceneEnd(handle, true);

            f.now = 3.0;
            f.protocol = protocol.GetStatus();
            CHECK(holster.UpdateAfterProtocol(f) == WeaponHolsterAction::DrawWeapon);
            CHECK(!holster.Active());
        }

        // 5. Combat eruption during Holstering or WaitingForToggle gives the player's weapon back.
        {
            ManualWeaponHolster holster;
            bool handled = false;
            CHECK(holster.OnManualToggle(TargetState::Unsealed, TargetState::Sealed, false,
                WeaponDrawState::Drawn, true, 1.0, handled) == WeaponHolsterAction::SheatheWeapon);
            WeaponHolsterFrame f{ .now = 1.2, .weapon = WeaponDrawState::Sheathing, .blocker = InterruptReason::Combat };
            CHECK(holster.UpdateBeforeProtocol(f) == WeaponHolsterAction::None);
            CHECK(holster.CurrentState() == ManualWeaponHolster::State::Rearming);
            f.now = 1.6;
            f.weapon = WeaponDrawState::Sheathed;
            CHECK(holster.UpdateBeforeProtocol(f) == WeaponHolsterAction::DrawWeapon);
            CHECK(!holster.Active());
        }
        {
            ManualWeaponHolster holster;
            bool handled = false;
            CHECK(holster.OnManualToggle(TargetState::Unsealed, TargetState::Sealed, false,
                WeaponDrawState::Drawn, true, 1.0, handled) == WeaponHolsterAction::SheatheWeapon);
            WeaponHolsterFrame f{ .now = 1.5, .weapon = WeaponDrawState::Sheathed };
            CHECK(holster.UpdateBeforeProtocol(f) == WeaponHolsterAction::SubmitToggle);
            f.now = 2.0;
            f.blocker = InterruptReason::Combat;
            CHECK(holster.UpdateBeforeProtocol(f) == WeaponHolsterAction::DrawWeapon);
            CHECK(!holster.Active());
        }

        // 6. Player manually drawing/aiming mid-holster or mid-toggle aborts cleanly without redundant DrawWeapon.
        {
            ManualWeaponHolster holster;
            bool handled = false;
            CHECK(holster.OnManualToggle(TargetState::Unsealed, TargetState::Sealed, false,
                WeaponDrawState::Drawn, true, 1.0, handled) == WeaponHolsterAction::SheatheWeapon);
            WeaponHolsterFrame f{ .now = 1.1, .weapon = WeaponDrawState::Sheathing, .blocker = InterruptReason::WeaponDrawn };
            CHECK(holster.UpdateBeforeProtocol(f) == WeaponHolsterAction::None);
            f.now = 1.3;
            f.weapon = WeaponDrawState::Drawing;
            CHECK(holster.UpdateBeforeProtocol(f) == WeaponHolsterAction::None);
            CHECK(!holster.Active());
        }

        // 7. Unsafe air rejection after holster immediately re-draws the weapon.
        {
            ManualWeaponHolster holster;
            bool handled = false;
            CHECK(holster.OnManualToggle(TargetState::Unsealed, TargetState::Sealed, false,
                WeaponDrawState::Drawn, true, 1.0, handled) == WeaponHolsterAction::SheatheWeapon);
            WeaponHolsterFrame f{ .now = 1.5, .weapon = WeaponDrawState::Sheathed };
            CHECK(holster.UpdateBeforeProtocol(f) == WeaponHolsterAction::SubmitToggle);
            CHECK(holster.OnToggleRejected(WeaponDrawState::Sheathed, 1.5) == WeaponHolsterAction::DrawWeapon);
            CHECK(!holster.Active());
        }

        // 8. Hard blockers (Loading/Menu/Furniture/ExternalScene) and unexpected Dialogue abort without drawing;
        //    Pause/PhotoMode shifts the clock so timeouts never expire while paused.
        for (const auto reason : { InterruptReason::Loading, InterruptReason::Menu,
            InterruptReason::Furniture, InterruptReason::ExternalScene, InterruptReason::Dialogue }) {
            ManualWeaponHolster holster;
            bool handled = false;
            CHECK(holster.OnManualToggle(TargetState::Unsealed, TargetState::Sealed, false,
                WeaponDrawState::Drawn, true, 1.0, handled) == WeaponHolsterAction::SheatheWeapon);
            WeaponHolsterFrame f{ .now = 1.2, .weapon = WeaponDrawState::Sheathing, .blocker = reason };
            CHECK(holster.UpdateBeforeProtocol(f) == WeaponHolsterAction::None);
            CHECK(!holster.Active());
        }
        {
            ManualWeaponHolster holster;
            bool handled = false;
            CHECK(holster.OnManualToggle(TargetState::Unsealed, TargetState::Sealed, false,
                WeaponDrawState::Drawn, true, 1.0, handled) == WeaponHolsterAction::SheatheWeapon);
            WeaponHolsterFrame f{ .now = 1.1, .weapon = WeaponDrawState::Sheathing, .blocker = InterruptReason::WeaponDrawn };
            CHECK(holster.UpdateBeforeProtocol(f) == WeaponHolsterAction::None);
            // Pause for 10 seconds -> ShiftClock keeps holster alive.
            holster.ShiftClock(10.0);
            f.now = 11.2;
            f.pauseFrozen = true;
            f.blocker = InterruptReason::PhotoMode;
            CHECK(holster.UpdateBeforeProtocol(f) == WeaponHolsterAction::None);
            CHECK(holster.CurrentState() == ManualWeaponHolster::State::Holstering);
            f.pauseFrozen = false;
            f.blocker = std::nullopt;
            f.weapon = WeaponDrawState::Sheathed;
            CHECK(holster.UpdateBeforeProtocol(f) == WeaponHolsterAction::SubmitToggle);
        }

        // 9. Refused holster (stays Drawn past kStartSheatheTimeoutSeconds) gives up cleanly without touching gun.
        {
            ManualWeaponHolster holster;
            bool handled = false;
            CHECK(holster.OnManualToggle(TargetState::Unsealed, TargetState::Sealed, false,
                WeaponDrawState::Drawn, true, 1.0, handled) == WeaponHolsterAction::SheatheWeapon);
            WeaponHolsterFrame f{ .now = 1.0 + ManualWeaponHolster::kStartSheatheTimeoutSeconds,
                .weapon = WeaponDrawState::Drawn, .blocker = InterruptReason::WeaponDrawn };
            CHECK(holster.UpdateBeforeProtocol(f) == WeaponHolsterAction::None);
            CHECK(!holster.Active());
        }
    }
}

int main()
{
    for (const auto& test : Tests()) Run(test.name, test.run);

    if (g_failures != 0) {
        std::cerr << "Suit Protocol core tests: " << g_failures
                  << " FAILURE(S)\n";
        return 1;
    }
    std::cout << "Suit Protocol core tests: PASS (" << Tests().size() << " tests)\n";
    return 0;
}
