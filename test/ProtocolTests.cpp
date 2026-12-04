#include "Core/Protocol.h"
#include "Core/AutomaticDeferral.h"
#include "Core/PollToken.h"
#include "Core/DoorTransit.h"
#include "Core/DepartureIntent.h"
#include "Core/AirlockCycle.h"
#include "Core/CockpitDeparture.h"
#include "Core/HairGeometryNames.h"
#include "Core/EnvironmentClassifier.h"
#include "Core/EnvironmentEvidenceTracker.h"
#include "Core/HelmetProfiles.h"
#include "Core/HelmetModelFits.h"
#include "Core/HelmetFitCatalog.h"
#include "Core/HelmetScenes.h"
#include "Core/HelmetPresentation.h"
#include "Core/HelmetPolicyCadence.h"
#include "Core/PresentationState.h"
#include "Core/FollowerDiscovery.h"
#include "Core/CompanionStagger.h"
#include "Core/CompanionCleanup.h"
#include "Core/SceneOwnership.h"
#include "Core/PlayerActivityTracker.h"
#include "Core/MotionDeferralTracker.h"
#include "Core/VanillaPresentation.h"
#include "Core/SettingsBridge.h"
#include "Util/FrameProfiler.h"
#include "Util/SceneGraphRead.h"
#include "Util/BoundedPointerSet.h"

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
#include <set>
#include <memory>
#include <limits>
#include <string>
#include <sstream>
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
        bool stowedHelmetVisible{};
        std::vector<Request> startedTransitions;
        std::function<void(std::int32_t)> onStart;
        std::vector<std::string> events;
        std::function<void(std::int32_t)> onHoldStart;
        std::function<void(std::int32_t)> onStop;
        float sceneSpeed{ 1.0F };
        bool failSpeedChange{};
        std::vector<std::pair<std::int32_t, float>> speedChanges;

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
        void Notify(std::string_view message) override
        {
            events.emplace_back(message);
        }
    };

    constexpr ProtocolConfig kNoDwell{ .safeDwellSeconds = 0.0 };
    struct Rig
    {
        FakeRuntime runtime;
        Protocol protocol;
        explicit Rig(TargetState state, ProtocolConfig config = {}) : protocol{ runtime, config }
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
                    for (const auto* lane : { "action", "cue", "sound", "camera" }) {
                        CHECK(!stage.contains(lane));
                        if (node.contains(lane)) stage[lane] = node.at(lane);
                    }
                    route["stages"].push_back(std::move(stage));
                    const auto edges = node.value("edges", nlohmann::json::array());
                    CHECK(edges.size() <= 1);
                    if (edges.empty()) current = "$end";
                    else {
                        CHECK(edges.at(0).at("when") == "end");
                        current = edges.at(0).at("to").get<std::string>();
                    }
                }
                result.push_back(std::move(route));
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

    bool HasCue(const nlohmann::json& stage, std::string_view id, std::int32_t frame)
    {
        for (const auto& cue : stage.value("cue", nlohmann::json::array())) {
            if (cue["id"].get_ref<const std::string&>() == id && cue["atFrame"] == frame) return true;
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

    Context Ctx(double time, bool unsafe = false, bool stable = true, bool animation = true)
    {
        return Context{
            .nowSeconds = time,
            .environment = unsafe ? EnvironmentClass::Exposed : EnvironmentClass::Breathable,
            .playerStable = stable,
            .animationAvailable = animation,
            .loading = false
        };
    }

    Context UnknownCtx(double time, bool stable = true, bool animation = true)
    {
        return Context{
            .nowSeconds = time,
            .environment = EnvironmentClass::Unknown,
            .playerStable = stable,
            .animationAvailable = animation,
            .loading = false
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
        protocol.Tick(Ctx(1.0));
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

    Context WithDeferral(Context context, DeferralReason reason)
    {
        context.deferral = reason;
        return context;
    }

    bool Notified(const FakeRuntime& runtime)
    {
        return std::any_of(runtime.events.begin(), runtime.events.end(),
            [](const std::string& event) {
                return !event.empty() &&
                       std::isupper(static_cast<unsigned char>(event[0])) != 0;
            });
    }

    VanillaEdge ObserveVanilla(VanillaPresentationObserver& vanilla,
        Protocol& protocol, FakeRuntime& runtime)
    {
        return vanilla.Observe(protocol, runtime,
            runtime.VisualSealed() ? TargetState::Sealed : TargetState::Unsealed);
    }

    void FinishActiveScene(Protocol& protocol)
    {
        const auto handle = protocol.GetStatus().sceneHandle;
        CHECK(handle != 0);
        protocol.OnCue(handle, "suitprotocol.transition.commit");
        protocol.OnSceneEnd(handle, true);
    }

    void SettleAnimated(Protocol& protocol, TargetState target)
    {
        protocol.Submit({ .target = target, .kind = RequestKind::Automatic });
        protocol.Tick(Ctx(1.0));
        FinishActiveScene(protocol);
    }

    // The real helmet stays equipped, so exposure animates the seal like any
    // automatic decision: it waits for a stable player, then swaps instantly
    // once the wait times out.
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

    TEST(TestExposureSealWaitsWhileUnstableThenSwaps)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed, ProtocolConfig{ .deferralTimeoutSeconds = 2.0 } };
        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Exposure));
        protocol.Tick(Ctx(1.0, true, false));
        CHECK(protocol.GetStatus().stable == TargetState::Unsealed);
        CHECK(protocol.GetStatus().pending);
        protocol.Tick(Ctx(2.9, true, false));
        CHECK(!runtime.visualSealed);
        protocol.Tick(Ctx(3.0, true, false));
        const auto status = protocol.GetStatus();
        CHECK(status.stable == TargetState::Sealed && !status.active && !status.pending);
        CHECK(runtime.visualSealed && !runtime.stowedHelmetVisible);
        CHECK(status.automaticFallbacks == 1);
    }

    TEST(TestExposureSealAnimatesWhenStable)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Exposure));
        protocol.Tick(Ctx(1.0, true));
        CHECK(protocol.GetStatus().active);
        CHECK(protocol.GetStatus().active->kind == RequestKind::Exposure);
        FinishActiveScene(protocol);
        CHECK(protocol.GetStatus().stable == TargetState::Sealed);
    }

    TEST(TestVanillaSealCannotDowngradePendingExposureSeal)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Exposure));
        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Automatic));
        const auto pending = protocol.GetStatus().pending;
        CHECK(pending.has_value());
        CHECK(pending->kind == RequestKind::Exposure);
    }

    // Exposure arriving mid-unseal cancels the unseal through the environment
    // change, so an animated seal needs no rank above the player's choice.
    TEST(TestExposureCancelsManualUnsealInProgress)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed };
        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
        protocol.Tick(Ctx(1.0));
        CHECK(protocol.GetStatus().active);
        protocol.SetEnvironment(EnvironmentClass::Exposed);
        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Exposure));
        const auto status = protocol.GetStatus();
        CHECK(!status.active);
        CHECK(status.stable == TargetState::Sealed);
        CHECK(!status.manualOverride);
    }

    TEST(TestAutomaticUnsealWaitsForDwell)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed, ProtocolConfig{ .safeDwellSeconds = 1.5 } };
        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Automatic));
        protocol.Tick(Ctx(10.0));
        CHECK(!protocol.GetStatus().active);
        protocol.Tick(Ctx(11.4));
        CHECK(!protocol.GetStatus().active);
        protocol.Tick(Ctx(11.6));
        CHECK(protocol.GetStatus().active);
        CHECK(protocol.GetStatus().phase == Phase::Unsealing);
    }

    TEST(TestCockpitDepartureRequiresFreshExposure)
    {
        const CockpitDeparture sample{ 1, 2, 3, 4, EnvironmentClass::Exposed, 10.0 };
        CHECK(sample.Accept(10.2, 10.3, 1, EnvironmentClass::Breathable));
        CHECK(sample.Accept(10.2, 11.1, 5, EnvironmentClass::Exposed)); // Arrival before drain.
        CHECK(!sample.Accept(10.2, 11.1, 5, EnvironmentClass::Breathable));
        CHECK(!sample.Accept(10.2, 11.1, 5, EnvironmentClass::Unknown));
        CHECK(!sample.Accept(10.6, 10.7, 1, EnvironmentClass::Breathable)); // Stale seated probe.
        CHECK(!sample.Accept(10.2, 15.3, 5, EnvironmentClass::Exposed)); // Old event.
        CHECK(!sample.Accept(9.9, 10.0, 1, EnvironmentClass::Breathable));
        CHECK(!sample.Accept(10.2, 10.1, 1, EnvironmentClass::Breathable));
        CHECK(!sample.Accept(10.2, 11.0, 0, EnvironmentClass::Exposed));
        CHECK(!sample.Accept(10.2, std::numeric_limits<double>::quiet_NaN(), 1, EnvironmentClass::Breathable));
        for (const auto environment : { EnvironmentClass::Unknown, EnvironmentClass::Breathable }) {
            auto changed = sample;
            changed.environment = environment;
            CHECK(!changed.Accept(10.2, 10.3, 1, EnvironmentClass::Breathable));
        }
        auto missing = sample;
        missing.marker = 0; // Includes unresolved/docked native destination.
        CHECK(!missing.Accept(10.2, 10.3, 1, EnvironmentClass::Breathable));
        CHECK(!CockpitDeparture{}.Accept(10.2, 10.3, 1, EnvironmentClass::Exposed));
    }

    TEST(TestCompanionCockpitArrivalRequiresSharedCabinAndExposure)
    {
        CompanionCockpitArrival arrival;
        arrival.Arm(1, 2, true, 10.0);
        CHECK(!arrival.Consume(3, EnvironmentClass::Exposed, 10.1, FollowerState::Following));
        arrival.Arm(1, 1, false, 10.0); // Unowned or released companion.
        CHECK(!arrival.Consume(3, EnvironmentClass::Exposed, 10.1, FollowerState::Following));
        arrival.Arm(1, 1, true, 10.0);
        CHECK(!arrival.Consume(1, EnvironmentClass::Exposed, 10.1, FollowerState::Following)); // Still inside.
        CHECK(!arrival.Consume(0, EnvironmentClass::Unknown, 10.2, FollowerState::Following)); // Unloaded.
        CHECK(!arrival.Consume(3, EnvironmentClass::Unknown, 10.3, FollowerState::Following));
        CHECK(arrival.Consume(3, EnvironmentClass::Exposed, 10.4, FollowerState::Following));
        CHECK(!arrival.Consume(3, EnvironmentClass::Exposed, 10.5, FollowerState::Following)); // One use.
        arrival.Arm(1, 1, true, 20.0);
        CHECK(!arrival.Consume(3, EnvironmentClass::Breathable, 20.1, FollowerState::Following));
        CHECK(!arrival.Consume(4, EnvironmentClass::Exposed, 20.2, FollowerState::Following)); // Safe arrival consumed it.
        arrival.Arm(1, 1, true, 30.0);
        arrival.Arm(1, 1, true, 34.0); // Duplicate cannot extend window.
        CHECK(!arrival.Consume(3, EnvironmentClass::Exposed, 35.1, FollowerState::Following));
        arrival.Arm(1, 1, true, 40.0);
        arrival.Reset(); // World replacement/settings/release boundary.
        CHECK(!arrival.Consume(3, EnvironmentClass::Exposed, 40.1, FollowerState::Following));
        arrival.Arm(1, 1, true, 50.0);
        CHECK(!arrival.Consume(3, EnvironmentClass::Exposed, 49.9, FollowerState::Following));
    }

    FollowerSnapshot SingleFollower(std::uint32_t actor, FollowerState state)
    {
        if (state == FollowerState::Unavailable) return std::nullopt;
        if (state == FollowerState::None) return FollowerMembers{};
        return FollowerMembers{ { actor, state } };
    }

    TEST(TestCompanionCockpitArrivalWaitsForFreshRoster)
    {
        enum class Delay { BeforeDrain, AfterArm, Loading };
        for (const auto delay : { Delay::BeforeDrain, Delay::AfterArm, Delay::Loading }) {
            FollowerDiscovery followers;
            FollowerRecovery recovery;
            constexpr std::uint32_t companion = 0x5986;
            CHECK(followers.Complete(*followers.Poll(10.0), FollowerMembers{ { companion, FollowerState::Following } }, 10.0));
            CompanionCockpitArrival arrival;
            const CockpitDeparture exit{ 1, 2, 3, 4, EnvironmentClass::Exposed, 10.0 };
            const double drainedAt = delay == Delay::BeforeDrain ? 13.2 : 10.3;
            CHECK(exit.Accept(10.2, drainedAt, 4, EnvironmentClass::Exposed));
            // A managed companion shared the source cabin. Its roster can be
            // stale already when Exit Ship is drained; that is not a dismissal.
            arrival.Arm(exit.source, 1, true, 10.2);
            CHECK(followers.StateFor(companion, drainedAt) ==
                (delay == Delay::BeforeDrain ? FollowerState::Unavailable : FollowerState::Following));
            CHECK(!arrival.Consume(1, EnvironmentClass::Breathable, drainedAt, followers.StateFor(companion, drainedAt)));
            if (delay == Delay::Loading) followers.Reset(); // Door load, same world/session.
            CHECK(recovery.Awaiting(13.2, true, delay == Delay::Loading, followers.StateFor(companion, 13.2)));
            CHECK(followers.StateFor(companion, 13.2) == FollowerState::Unavailable);
            CHECK(!arrival.Consume(0, EnvironmentClass::Unknown, 13.2, followers.StateFor(companion, 13.2)));
            CHECK(!arrival.Consume(4, EnvironmentClass::Exposed, 13.3, followers.StateFor(companion, 13.3)));
            CHECK(followers.Complete(*followers.Poll(13.4), FollowerMembers{ { companion, FollowerState::Following } }, 13.5));
            CHECK(!recovery.Awaiting(13.5, true, false, followers.StateFor(companion, 13.5)));

            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            CHECK(arrival.Consume(4, EnvironmentClass::Exposed, 13.5, followers.StateFor(companion, 13.5)));
            protocol.SealForCockpitDeparture();
            // The recovered arrival still uses the cockpit instant seal during
            // the fade, without waiting for movement or a companion stagger.
            protocol.Tick(Context{ .nowSeconds = 13.5, .environment = EnvironmentClass::Exposed,
                .playerStable = false, .deferral = DeferralReason::Loading, .automaticTransitionAfter = 15.5 });
            CHECK(runtime.visualSealed && runtime.startedTransitions.empty());
            CHECK(!protocol.GetStatus().active && !protocol.GetStatus().pending);
            CHECK(!arrival.Consume(4, EnvironmentClass::Exposed, 13.6, followers.StateFor(companion, 13.6)));
        }
    }

    TEST(TestDelayedCompanionArrivalRejectsChangedSelection)
    {
        for (const auto state : { FollowerState::Waiting, FollowerState::None, FollowerState::Following }) {
            FollowerDiscovery followers;
            constexpr std::uint32_t companion = 0x5986;
            CHECK(followers.Complete(*followers.Poll(10.0), FollowerMembers{ { companion, FollowerState::Following } }, 10.0));
            CompanionCockpitArrival arrival;
            arrival.Arm(1, 1, true, 10.2);
            CHECK(!arrival.Consume(0, EnvironmentClass::Unknown, 13.2, followers.StateFor(companion, 13.2)));
            const auto selected = state == FollowerState::Following ? 0x59A9U : state == FollowerState::Waiting ? companion : 0U;
            CHECK(followers.Complete(*followers.Poll(13.3), SingleFollower(selected, state), 13.4));
            CHECK(followers.StateFor(companion, 13.4) != FollowerState::Following);
            CHECK(!arrival.Consume(4, EnvironmentClass::Exposed, 13.4, followers.StateFor(companion, 13.4)));
            // Resuming the old follower cannot revive an exit already withdrawn
            // by a confirmed wait, dismissal or different selected companion.
            CHECK(followers.Complete(*followers.Poll(14.4), FollowerMembers{ { companion, FollowerState::Following } }, 14.5));
            CHECK(!arrival.Consume(4, EnvironmentClass::Exposed, 14.5, followers.StateFor(companion, 14.5)));
        }
    }

    TEST(TestDelayedCompanionArrivalCannotExtendDeadlineOrCrossReset)
    {
        for (const bool reset : { false, true }) {
            FollowerDiscovery followers;
            constexpr std::uint32_t companion = 0x5986;
            CHECK(followers.Complete(*followers.Poll(10.0), FollowerMembers{ { companion, FollowerState::Following } }, 10.0));
            CompanionCockpitArrival arrival;
            arrival.Arm(1, 1, true, 10.2);
            followers.Reset();
            if (reset) arrival.Reset(); // Saved-world replacement also discards the session.
            CHECK(!arrival.Consume(0, EnvironmentClass::Unknown, 11.0, followers.StateFor(companion, 11.0)));
            if (!reset) {
                arrival.Arm(1, 1, true, 14.0); // A duplicate never restarts five seconds.
                CHECK(!arrival.Consume(0, EnvironmentClass::Unknown, 15.3, followers.StateFor(companion, 15.3)));
            }
            const auto refreshedAt = reset ? 12.0 : 15.4;
            CHECK(followers.Complete(*followers.Poll(refreshedAt), FollowerMembers{ { companion, FollowerState::Following } }, refreshedAt));
            CHECK(!arrival.Consume(4, EnvironmentClass::Exposed, refreshedAt, followers.StateFor(companion, refreshedAt)));
        }
    }

    TEST(TestDelayedCompanionArrivalStillRequiresExposedDestination)
    {
        FollowerDiscovery followers;
        constexpr std::uint32_t companion = 0x5986;
        CHECK(followers.Complete(*followers.Poll(10.0), FollowerMembers{ { companion, FollowerState::Following } }, 10.0));
        CompanionCockpitArrival arrival;
        arrival.Arm(1, 1, true, 10.2);
        CHECK(!arrival.Consume(0, EnvironmentClass::Unknown, 13.2, followers.StateFor(companion, 13.2)));
        CHECK(followers.Complete(*followers.Poll(13.3), FollowerMembers{ { companion, FollowerState::Following } }, 13.4));
        const auto following = followers.StateFor(companion, 13.4);
        CHECK(!arrival.Consume(1, EnvironmentClass::Exposed, 13.4, following)); // Stayed in cabin.
        CHECK(!arrival.Consume(4, EnvironmentClass::Unknown, 13.5, following)); // Destination not classified yet.
        CHECK(!arrival.Consume(4, EnvironmentClass::Breathable, 13.6, following)); // Safe exit consumes it.
        CHECK(!arrival.Consume(5, EnvironmentClass::Exposed, 13.7, following));
    }

    TEST(TestCockpitDepartureSealsWithoutSeatedMotion)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        protocol.Submit({ .target = TargetState::Unsealed, .kind = RequestKind::Manual });
        CHECK(protocol.GetStatus().manualOverride.has_value());
        protocol.Submit({ .target = TargetState::Sealed, .kind = RequestKind::Exposure });
        auto context = Ctx(1.0);
        context.playerStable = false;
        context.deferral = DeferralReason::Furniture;
        protocol.Tick(context);
        CHECK(protocol.GetStatus().pending.has_value());
        protocol.SealForCockpitDeparture();
        const auto status = protocol.GetStatus();
        CHECK(status.stable == TargetState::Sealed && status.desired == TargetState::Sealed);
        CHECK(!status.active && !status.pending && !status.manualOverride);
        CHECK(runtime.visualSealed && !runtime.stowedHelmetVisible && runtime.startedTransitions.empty());
        context.deferral = DeferralReason::Loading;
        protocol.Tick(context);
        CHECK(runtime.visualSealed && runtime.startedTransitions.empty());
    }

    TEST(TestCockpitDepartureRetiresInFlightMotion)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed };
        protocol.Submit({ .target = TargetState::Unsealed, .kind = RequestKind::Manual });
        protocol.Tick(Ctx(1.0));
        CHECK(protocol.GetStatus().active);
        const auto handle = protocol.GetStatus().sceneHandle;
        protocol.SealForCockpitDeparture();
        CHECK(!protocol.GetStatus().active && runtime.visualSealed && !runtime.stowedHelmetVisible);
        protocol.OnSceneEnd(handle, true); // Retired scene cannot undo departure.
        CHECK(runtime.visualSealed && protocol.GetStatus().stable == TargetState::Sealed);
        CHECK(runtime.startedTransitions.size() == 1);
    }

    // Predicted and confirmed exposure share one kind. Releasing the
    // prediction withdraws it, but never a seal that exposure has confirmed.
    TEST(TestConfirmedExposureSurvivesAnticipationRelease)
    {
        for (const bool confirmed : { false, true }) {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Exposure));
            if (confirmed) protocol.SetEnvironment(EnvironmentClass::Exposed);
            protocol.CancelAnticipatedExposure();

            const auto status = protocol.GetStatus();
            CHECK(status.pending.has_value() == confirmed);
            CHECK(status.desired == (confirmed ? TargetState::Sealed : TargetState::Unsealed));
        }
    }

    TEST(TestAnticipatedExposureUsesNormalAnimation)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };

        protocol.Submit(Request{ .target = TargetState::Sealed, .kind = RequestKind::Exposure });

        const auto queued = protocol.GetStatus();
        CHECK(queued.pending.has_value());
        CHECK(queued.pending->kind == RequestKind::Exposure);
        CHECK(!queued.pending->instant);
        CHECK(queued.stable == TargetState::Unsealed);

        protocol.Tick(Ctx(1.0));
        const auto sealing = protocol.GetStatus();
        CHECK(sealing.active);
        CHECK(!sealing.pending.has_value());
        CHECK(sealing.phase == Phase::Sealing);
        CHECK(sealing.stable == TargetState::Unsealed);
        CHECK(!runtime.visualSealed);
        CHECK(runtime.startedTransitions.size() == 1);
        CHECK(!runtime.startedTransitions[0].instant);
        CHECK(runtime.startedTransitions[0].kind == RequestKind::Exposure);
    }

    // Walk a nominated exit from six metres to two, which clears the dwell,
    // the net-closing threshold and the trigger range together.
    void ArmDeparture(DepartureIntent& intent, std::uint32_t cell, std::uint32_t door, double start)
    {
        intent.Observe(cell, door, { 6.0F, 0.0F, 0.0F }, start);
        intent.Observe(cell, door, { 4.0F, 0.0F, 0.0F }, start + 0.6);
        intent.Observe(cell, door, { 2.0F, 0.0F, 0.0F }, start + 1.2);
        CHECK(intent.Armed());
    }

    TEST(TestDepartureRequiresApproachAndConfirmedExposure)
    {
        DepartureIntent intent;
        // Nominated at five metres and standing still. The dwell passes and
        // nothing arms: being near an exit is not leaving through it.
        for (const double now : { 0.0, 0.5, 1.0, 2.0 }) {
            intent.Observe(1, 2, { 5.0F, 0.0F, 0.0F }, now);
        }
        CHECK(!intent.Armed() && !intent.Poll(2.0));

        // Closing the distance is not enough on its own either.
        intent.Observe(1, 2, { 3.5F, 0.0F, 0.0F }, 2.4);
        CHECK(!intent.Armed()); // Gave up 1.5 m, but still outside trigger range.
        intent.Observe(1, 2, { 2.8F, 0.0F, 0.0F }, 2.8);
        CHECK(!intent.Armed()); // Less than one second of directed movement.
        intent.Observe(1, 2, { 2.6F, 0.0F, 0.0F }, 3.1);
        CHECK(intent.Armed());

        const auto token = intent.Poll(3.1);
        CHECK(token && !intent.Active(3.1));
        CHECK(!intent.Complete(*token, 1, 3, 4, EnvironmentClass::Exposed, 3.2));
        CHECK(intent.Complete(*token, 1, 2, 4, EnvironmentClass::Breathable, 3.2));
        CHECK(!intent.Active(3.2));

        intent.Observe(1, 2, { 2.6F, 0.0F, 0.0F }, 3.7);
        intent.Observe(1, 2, { 2.6F, 0.0F, 0.0F }, 4.3);
        const auto next = intent.Poll(4.3);
        CHECK(next);
        CHECK(intent.Complete(*next, 1, 2, 4, EnvironmentClass::Exposed, 4.4));
        CHECK(intent.Active(4.4));

        // A briefly missing nearby door does not abandon the approach.
        intent.Observe(1, 0, { 0.0F, 0.0F, 0.0F }, 4.6);
        CHECK(intent.Active(4.6));
        intent.Observe(1, 0, { 0.0F, 0.0F, 0.0F }, 5.4);
        CHECK(!intent.Active(5.4) && !intent.Armed());
    }

    TEST(TestDepartureRequiresSustainedApproachAndAllowsSmallStepBack)
    {
        DepartureIntent intent;
        // Drifting outward earns nothing; returning needs a full approach.
        intent.Observe(1, 2, { 2.5F, 0.0F, 0.0F }, 0.0);
        intent.Observe(1, 2, { 5.0F, 0.0F, 0.0F }, 0.2);
        CHECK(!intent.Armed());
        intent.Observe(1, 2, { 4.0F, 0.0F, 0.0F }, 0.6);
        intent.Observe(1, 2, { 3.0F, 0.0F, 0.0F }, 1.0);
        CHECK(!intent.Armed());
        intent.Observe(1, 2, { 2.5F, 0.0F, 0.0F }, 1.3);
        CHECK(intent.Armed());

        // A small step back to open the door preserves the recognized approach.
        intent.Observe(1, 2, { 3.5F, 0.0F, 0.0F }, 1.6);
        CHECK(intent.Armed());
    }

    TEST(TestDepartureRetreatRequiresFreshApproachAndEvidence)
    {
        DepartureIntent intent;
        ArmDeparture(intent, 1, 2, 0.0);
        const auto old = intent.Poll(1.2);
        CHECK(old && intent.Complete(*old, 1, 2, 4, EnvironmentClass::Exposed, 1.3));
        // Remaining beside the exit keeps it armed, regardless of where the
        // camera points. A pending refresh must not survive walking away.
        intent.Observe(1, 2, { 2.0F, 0.0F, 0.0F }, 1.6);
        intent.Observe(1, 2, { 2.0F, 0.0F, 0.0F }, 2.2);
        CHECK(intent.Active(2.2));
        const auto pending = intent.Poll(2.3);
        CHECK(pending);
        intent.Observe(1, 2, { 3.6F, 0.0F, 0.0F }, 2.4);
        CHECK(!intent.Armed() && !intent.Active(2.4) && !intent.Poll(2.4));
        CHECK(!intent.Complete(*pending, 1, 2, 4, EnvironmentClass::Exposed, 2.5));
        intent.Observe(1, 2, { 3.6F, 0.0F, 0.0F }, 2.8);
        CHECK(!intent.Armed()); // Standing still cannot reuse the old approach.
        ArmDeparture(intent, 1, 2, 3.0);
        CHECK(intent.Armed() && !intent.Active(4.2));
        const auto fresh = intent.Poll(4.2);
        CHECK(fresh && *fresh != *pending);
        CHECK(intent.Complete(*fresh, 1, 2, 4, EnvironmentClass::Exposed, 4.3));
        CHECK(intent.Active(4.3));
        // Retreat is measured from the closest point, not the arming range.
        intent.Observe(1, 2, { 0.5F, 0.0F, 0.0F }, 4.4);
        intent.Observe(1, 2, { 2.1F, 0.0F, 0.0F }, 4.5);
        CHECK(!intent.Armed() && !intent.Active(4.5));
    }

    TEST(TestDepartureNoCandidateRetainsCellAndCannotArm)
    {
        DepartureIntent intent;
        intent.Observe(1, 0, { 0.0F, 0.0F, 0.0F }, 0.0);
        intent.Observe(1, 0, { 0.0F, 0.0F, 0.0F }, 5.0);
        CHECK(intent.Cell() == 1 && !intent.Armed() && !intent.Poll(5.0));
        ArmDeparture(intent, 1, 2, 6.0);
        intent.Observe(3, 0, { 0.0F, 0.0F, 0.0F }, 7.3);
        CHECK(intent.Cell() == 3 && intent.Door() == 0 && !intent.Armed());
    }

    TEST(TestDepartureRejectsStaleRepliesAndExpires)
    {
        DepartureIntent intent;
        ArmDeparture(intent, 1, 2, 1.0);
        const auto old = intent.Poll(2.2);
        CHECK(old);
        intent.Reset();
        ArmDeparture(intent, 1, 2, 3.0);
        const auto fresh = intent.Poll(4.2);
        CHECK(fresh && fresh != old);
        CHECK(!intent.Complete(*old, 1, 2, 4, EnvironmentClass::Exposed, 4.3));
        CHECK(intent.Complete(*fresh, 1, 2, 4, EnvironmentClass::Exposed, 4.3));
        for (double now : { 4.8, 5.4, 6.0, 6.6, 6.9 }) intent.Observe(1, 2, { 2.0F, 0.0F, 0.0F }, now);
        CHECK(!intent.Active(6.9)); // An approach alone never renews environment evidence.
        const auto late = intent.Poll(6.9);
        CHECK(late);
        CHECK(!intent.Complete(*late, 1, 2, 4, EnvironmentClass::Exposed, 9.0));
        intent.Observe(1, 3, { 2.0F, 0.0F, 0.0F }, 9.1);
        CHECK(!intent.Active(9.1) && !intent.Armed()); // A new door restarts the approach.
        CHECK(!intent.Complete(*late, 1, 2, 4, EnvironmentClass::Exposed, 9.2));
    }

    TEST(TestDepartureRejectsPassingBesideExit)
    {
        for (const float side : { -2.0F, -1.0F, 1.0F, 2.0F }) {
            DepartureIntent intent;
            for (int step = 0; step <= 20; ++step) {
                // Range falls below three metres, but this path misses the
                // doorway. It must never even request destination/LOS evidence.
                const double now = step * 0.2;
                intent.Observe(1, 2, { 5.0F - step * 0.5F, side, 0.0F }, now);
                CHECK(!intent.Armed() && !intent.Poll(now) && !intent.Active(now));
            }
        }
    }

    TEST(TestDepartureAcceptsDiagonalApproachWithoutFacingInput)
    {
        DepartureIntent intent;
        intent.Observe(1, 2, { 3.6F, 4.8F, 0.0F }, 0.0);
        intent.Observe(1, 2, { 2.4F, 3.2F, 0.0F }, 0.6);
        intent.Observe(1, 2, { 1.2F, 1.6F, 0.0F }, 1.2);
        CHECK(intent.Armed());
        const auto token = intent.Poll(1.2);
        CHECK(token && intent.Complete(*token, 1, 2, 4, EnvironmentClass::Exposed, 1.3));
        CHECK(intent.Active(1.3));
    }

    TEST(TestDepartureTurningAwayRejectsPendingClearance)
    {
        for (const bool confirmed : { false, true }) {
            DepartureIntent intent;
            ArmDeparture(intent, 1, 2, 0.0);
            const auto token = intent.Poll(1.2);
            CHECK(token);
            if (confirmed) CHECK(intent.Complete(*token, 1, 2, 4, EnvironmentClass::Exposed, 1.3));
            intent.Observe(1, 2, { 2.0F, 0.6F, 0.0F }, 1.4);
            CHECK(!intent.Armed() && !intent.Active(1.4));
            CHECK(!intent.Complete(*token, 1, 2, 4, EnvironmentClass::Exposed, 1.5));
            CHECK(!intent.Poll(1.5));
        }
    }

    TEST(TestDepartureStopAndSamplingGapCannotEarnApproach)
    {
        DepartureIntent intent;
        intent.Observe(1, 2, { 5.0F, 0.0F, 0.0F }, 0.0);
        intent.Observe(1, 2, { 3.0F, 0.0F, 0.0F }, 0.6);
        for (int step = 1; step <= 10; ++step) intent.Observe(1, 2, { 3.0F, 0.0F, 0.0F }, 0.6 + step * 0.2);
        CHECK(!intent.Armed()); // An unfinished approach cannot mature while idle.
        intent.Observe(1, 2, { 2.0F, 0.0F, 0.0F }, 5.0);
        CHECK(!intent.Armed() && !intent.Poll(5.0)); // Do not bridge a paused sampler.
    }

    TEST(TestDepartureDeniedClearanceFailsClosed)
    {
        DepartureIntent intent;
        ArmDeparture(intent, 1, 2, 0.0);
        const auto blocked = intent.Poll(1.2);
        CHECK(blocked);
        // An inaccessible/occluded Papyrus reply produces no destination.
        CHECK(intent.Complete(*blocked, 1, 2, 0, EnvironmentClass::Unknown, 1.3));
        CHECK(!intent.Active(1.3));
        intent.Observe(1, 2, { 2.0F, 0.0F, 0.0F }, 1.6);
        intent.Observe(1, 2, { 2.0F, 0.0F, 0.0F }, 2.2);
        const auto clear = intent.Poll(2.2);
        CHECK(clear && intent.Complete(*clear, 1, 2, 4, EnvironmentClass::Exposed, 2.3));
        CHECK(intent.Active(2.3));
        intent.Observe(1, 2, { 2.0F, 0.0F, 0.0F }, 2.8);
        intent.Observe(1, 2, { 2.0F, 0.0F, 0.0F }, 3.4);
        const auto obstructed = intent.Poll(3.4);
        CHECK(obstructed && intent.Complete(*obstructed, 1, 2, 0, EnvironmentClass::Unknown, 3.5));
        CHECK(!intent.Active(3.5)); // Refresh revokes previous clear evidence.
    }

    TEST(TestActivatedDepartureRejectsPendingClearance)
    {
        DepartureIntent intent;
        ArmDeparture(intent, 1, 2, 1.0);
        const auto first = intent.Poll(2.2);
        CHECK(first && intent.Complete(*first, 1, 2, 4, EnvironmentClass::Exposed, 2.3));
        intent.Observe(1, 2, { 2.0F, 0.0F, 0.0F }, 2.8);
        intent.Observe(1, 2, { 2.0F, 0.0F, 0.0F }, 3.3);
        const auto pending = intent.Poll(3.3);
        CHECK(pending);

        intent.Activate(1, 2, 3.4);
        // The door may close or its geometry unload after activation. A ray
        // requested before travel cannot revoke the confirmed transit hold.
        const bool accepted = intent.Complete(*pending, 1, 2, 0, EnvironmentClass::Unknown, 3.5);
        CHECK(intent.Active(3.5) && intent.Destination() == 4);
        CHECK(!accepted);
        CHECK(!intent.Poll(4.0));
        intent.Observe(1, 0, {}, 20.0);
        intent.Activate(1, 2, 20.0); // A repeat must not extend the hold.
        CHECK(intent.Active(33.3));
        CHECK(!intent.Active(33.5));

        intent.Reset(); // Loading discards the hold and its in-flight reply.
        CHECK(!intent.Active(3.6));
        CHECK(!intent.Complete(*pending, 1, 2, 4, EnvironmentClass::Exposed, 3.6));
    }

    TEST(TestUnconfirmedOrUnrelatedActivationKeepsClearanceLive)
    {
        for (const bool wrongCell : { false, true }) {
            DepartureIntent intent;
            ArmDeparture(intent, 1, 2, 1.0);
            const auto first = intent.Poll(2.2);
            CHECK(first && intent.Complete(*first, 1, 2, 4, EnvironmentClass::Exposed, 2.3));
            intent.Observe(1, 2, { 2.0F, 0.0F, 0.0F }, 2.8);
            intent.Observe(1, 2, { 2.0F, 0.0F, 0.0F }, 3.3);
            const auto pending = intent.Poll(3.3);
            CHECK(pending);
            intent.Activate(wrongCell ? 9 : 1, wrongCell ? 2 : 9, 3.4);
            CHECK(intent.Complete(*pending, 1, 2, 0, EnvironmentClass::Unknown, 3.5));
            CHECK(!intent.Active(3.5));
            intent.Activate(1, 2, 3.6); // Clearance was already withdrawn.
            CHECK(!intent.Active(3.6));
        }
    }

    TEST(TestDepartureActivationIsBoundedAndCellScoped)
    {
        DepartureIntent intent;
        ArmDeparture(intent, 1, 2, 1.0);
        const auto token = intent.Poll(2.2);
        CHECK(token);
        CHECK(intent.Complete(*token, 1, 2, 4, EnvironmentClass::Exposed, 2.3));
        intent.Activate(1, 2, 2.4);
        intent.Observe(1, 0, { 0.0F, 0.0F, 0.0F }, 20.0);
        intent.Activate(1, 2, 20.0);
        CHECK(intent.Active(20.0));
        CHECK(!intent.Poll(20.0));
        CHECK(!intent.Active(32.5));
        intent.Observe(4, 0, { 0.0F, 0.0F, 0.0F }, 33.0);
        CHECK(!intent.Active(33.0) && intent.Door() == 0);
    }

    TEST(TestCancelDepartureFinishesMotionBeforeIndoorRemoval)
    {
        for (const bool commit : { false, true }) {
            FakeRuntime runtime;
            Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0, .transitionCooldownSeconds = 0.0 } };
            VanillaPresentationObserver vanilla;
            protocol.Reconcile(TargetState::Unsealed);
            vanilla.Observe(protocol, runtime, TargetState::Unsealed);
            protocol.Submit({ .target = TargetState::Sealed, .kind = RequestKind::Exposure });
            protocol.Tick(Ctx(1.0));
            const auto seal = protocol.GetStatus().sceneHandle;
            protocol.OnCue(seal, "suitprotocol.stow.suspend");
            if (commit) {
                protocol.OnCue(seal, "suitprotocol.hair.fade_out");
                protocol.OnCue(seal, "suitprotocol.transition.commit");
            }
            const auto events = runtime.events;
            protocol.CancelAnticipatedExposure();
            protocol.CancelAnticipatedExposure(); // Repeated withdrawal is harmless.
            CHECK(vanilla.Observe(protocol, runtime, TargetState::Unsealed) == VanillaEdge::None);
            protocol.Tick(Ctx(2.0));
            CHECK(protocol.GetStatus().sceneHandle == seal);
            CHECK(protocol.GetStatus().active && !protocol.GetStatus().pending);
            CHECK(runtime.events == events); // No stop, prop swap, or hair reset on withdrawal.
            CHECK(runtime.visualSealed == commit && !runtime.stowedHelmetVisible);

            protocol.OnCue(seal, "suitprotocol.transition.commit");
            protocol.OnSceneEnd(seal, true);
            CHECK(runtime.visualSealed && !runtime.stowedHelmetVisible);
            // Vanilla's own intent never changed, so this is a re-assertion,
            // not a decision, and it must not clear a manual override.
            CHECK(vanilla.Observe(protocol, runtime, TargetState::Unsealed) == VanillaEdge::Reasserted);

            // The seal reached its commit cue, so it earned a settle. The
            // indoor removal is held, not started, and the paused deferral
            // clock must not snap the helmet instead.
            protocol.Tick(Ctx(3.0));
            CHECK(protocol.GetStatus().phase == Phase::Sealed);
            CHECK(!protocol.GetStatus().active);
            CHECK(protocol.GetStatus().pending && protocol.GetStatus().pending->target == TargetState::Unsealed);
            CHECK(runtime.startedTransitions.size() == 1);
            CHECK(protocol.GetStatus().automaticFallbacks == 0);
            CHECK(runtime.visualSealed && !runtime.stowedHelmetVisible);

            protocol.Tick(Ctx(4.5));
            CHECK(protocol.GetStatus().phase == Phase::Unsealing);
            CHECK(runtime.startedTransitions.size() == 2);
            CHECK(!runtime.startedTransitions.back().instant);
            CHECK(runtime.visualSealed); // Worn helmet remains until the removal cue.
            const auto remove = protocol.GetStatus().sceneHandle;
            protocol.OnCue(remove, "suitprotocol.transition.commit");
            protocol.OnSceneEnd(remove, true);
            CHECK(!runtime.visualSealed && runtime.stowedHelmetVisible);
            CHECK(protocol.GetStatus().stable == TargetState::Unsealed);
            CHECK(protocol.GetStatus().automaticFallbacks == 0);
        }
    }

    // A beat that reached its commit cue settles before automatic policy may
    // reverse it. The settle pauses the deferral clock, so the timeout must not
    // snap the helmet partway through the window.
    TEST(TestCommitmentHoldsAutomaticReversalThenReleases)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed, ProtocolConfig{ .safeDwellSeconds = 0.0, .transitionCooldownSeconds = 0.0,
            .deferralTimeoutSeconds = 1.0, .commitmentSeconds = 2.0 } };
        SettleAnimated(protocol, TargetState::Sealed);
        CHECK(protocol.GetStatus().stable == TargetState::Sealed);

        protocol.Submit({ .target = TargetState::Unsealed, .kind = RequestKind::Automatic });
        for (const double now : { 1.1, 1.5, 2.0, 2.9 }) {
            protocol.Tick(Ctx(now));
            CHECK(!protocol.GetStatus().active);
            CHECK(protocol.GetStatus().pending && protocol.GetStatus().pending->target == TargetState::Unsealed);
            CHECK(runtime.startedTransitions.size() == 1);
            CHECK(protocol.GetStatus().automaticFallbacks == 0);
            CHECK(runtime.visualSealed);
        }

        protocol.Tick(Ctx(3.1));
        CHECK(protocol.GetStatus().phase == Phase::Unsealing);
        CHECK(runtime.startedTransitions.size() == 2);
        CHECK(protocol.GetStatus().automaticFallbacks == 0);
    }

    TEST(TestCommitmentIgnoredByManualRequests)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed, ProtocolConfig{ .safeDwellSeconds = 0.0, .transitionCooldownSeconds = 0.0 } };
        SettleAnimated(protocol, TargetState::Unsealed);
        CHECK(protocol.GetStatus().stable == TargetState::Unsealed);

        protocol.Submit({ .target = TargetState::Sealed, .kind = RequestKind::Manual });
        protocol.Tick(Ctx(1.2));
        // An explicit press animates at once. Confirmed exposure is covered
        // by the new-information test below: the classification clears it.
        CHECK(protocol.GetStatus().active && protocol.GetStatus().active->target == TargetState::Sealed);
        CHECK(runtime.startedTransitions.size() == 2);
    }

    TEST(TestCommitmentClearedByNewInformation)
    {
        // A new classification releases the settle: this is what lets a real
        // door transit seal at once instead of waiting out the indoor window.
        for (const bool unknown : { false, true }) {
            auto [runtime, protocol] = Rig{ TargetState::Sealed, ProtocolConfig{ .safeDwellSeconds = 0.0, .transitionCooldownSeconds = 0.0 } };
            SettleAnimated(protocol, TargetState::Unsealed);
            CHECK(protocol.GetStatus().stable == TargetState::Unsealed);

            protocol.Submit({ .target = TargetState::Sealed, .kind = RequestKind::Automatic });
            protocol.Tick(unknown ? UnknownCtx(1.2) : Ctx(1.2, true));
            CHECK(protocol.GetStatus().active && protocol.GetStatus().active->target == TargetState::Sealed);
            CHECK(runtime.startedTransitions.size() == 2);
        }

        // Reconciliation adopts an observed state rather than performing one,
        // and leaves the classification alone, so it clears on its own.
        auto [runtime, protocol] = Rig{ TargetState::Unsealed, ProtocolConfig{ .safeDwellSeconds = 0.0, .transitionCooldownSeconds = 0.0 } };
        SettleAnimated(protocol, TargetState::Sealed);
        protocol.Reconcile();
        CHECK(protocol.GetStatus().stable == TargetState::Sealed);
        protocol.Submit({ .target = TargetState::Unsealed, .kind = RequestKind::Automatic });
        protocol.Tick(Ctx(1.2));
        CHECK(protocol.GetStatus().active && protocol.GetStatus().active->target == TargetState::Unsealed);
    }

    // Only the commit cue proves the helmet visibly changed hands. A swap or a
    // forced finish writes the state without one and earns no settle.
    TEST(TestFinishesWithoutCommitCueEarnNoCommitment)
    {
        enum class Path { InstantFallback, UncuedSceneEnd, ForcedFinish };
        for (const auto path : { Path::InstantFallback, Path::UncuedSceneEnd, Path::ForcedFinish }) {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed, ProtocolConfig{ .safeDwellSeconds = 0.0, .transitionCooldownSeconds = 0.0 } };
            protocol.Submit({ .target = TargetState::Sealed, .kind = RequestKind::Automatic });

            if (path == Path::InstantFallback) {
                auto unfitted = Ctx(1.0);
                unfitted.deferral = DeferralReason::NoFittedProfile;
                protocol.Tick(unfitted);
                CHECK(protocol.GetStatus().automaticFallbacks == 1);
                CHECK(runtime.startedTransitions.empty());
            } else {
                protocol.Tick(Ctx(1.0));
                const auto seal = protocol.GetStatus().sceneHandle;
                CHECK(seal);
                if (path == Path::UncuedSceneEnd) protocol.OnSceneEnd(seal, true);
                else protocol.Interrupt(InterruptReason::CellChanged, true);
            }
            CHECK(protocol.GetStatus().stable == TargetState::Sealed && !protocol.GetStatus().active);

            const auto scenes = runtime.startedTransitions.size();
            protocol.Submit({ .target = TargetState::Unsealed, .kind = RequestKind::Automatic });
            protocol.Tick(Ctx(1.1));
            CHECK(protocol.GetStatus().active && protocol.GetStatus().active->target == TargetState::Unsealed);
            CHECK(runtime.startedTransitions.size() == scenes + 1);
        }
    }

    // Looking back at the exit during the settle: the queued indoor removal is
    // superseded and never plays, so the glance costs one beat, not three.
    TEST(TestRenewedIntentSupersedesHeldReversal)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed, ProtocolConfig{ .safeDwellSeconds = 0.0, .transitionCooldownSeconds = 0.0 } };
        const Request departure{ .target = TargetState::Sealed, .kind = RequestKind::Exposure };
        protocol.Submit(departure);
        protocol.Tick(Ctx(1.0));
        const auto seal = protocol.GetStatus().sceneHandle;
        protocol.OnCue(seal, "suitprotocol.transition.commit");
        protocol.OnSceneEnd(seal, true);
        protocol.CancelAnticipatedExposure();

        protocol.Submit({ .target = TargetState::Unsealed, .kind = RequestKind::Automatic });
        protocol.Tick(Ctx(1.5));
        CHECK(protocol.GetStatus().pending && !protocol.GetStatus().active);

        protocol.Submit(departure);
        CHECK(!protocol.GetStatus().pending);
        protocol.Tick(Ctx(5.0));
        CHECK(!protocol.GetStatus().active && runtime.startedTransitions.size() == 1);
        CHECK(protocol.GetStatus().stable == TargetState::Sealed && runtime.visualSealed);
    }

    TEST(TestWithdrawnDepartureDoesNotRetryAfterInterruption)
    {
        for (const auto reason : { InterruptReason::WeaponDrawn, InterruptReason::Menu, InterruptReason::Dialogue }) {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            protocol.Submit({ .target = TargetState::Sealed, .kind = RequestKind::Exposure });
            protocol.Tick(Ctx(1.0));
            protocol.OnCue(protocol.GetStatus().sceneHandle, "suitprotocol.stow.suspend");
            protocol.CancelAnticipatedExposure();
            protocol.Interrupt(reason);
            protocol.Tick(Ctx(3.0));
            CHECK(!protocol.GetStatus().active && !protocol.GetStatus().pending);
            CHECK(runtime.startedTransitions.size() == 1);
            CHECK(!runtime.visualSealed && runtime.stowedHelmetVisible);
        }
    }

    TEST(TestFailedWithdrawnDepartureRestoresUnsealedPresentation)
    {
        for (const auto environment : { EnvironmentClass::Breathable, EnvironmentClass::Unknown }) {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            protocol.Submit({ .target = TargetState::Sealed, .kind = RequestKind::Exposure });
            protocol.Tick(Ctx(1.0));
            const auto seal = protocol.GetStatus().sceneHandle;
            CHECK(seal);
            protocol.OnCue(seal, "suitprotocol.stow.suspend");
            protocol.CancelAnticipatedExposure(); // Turned away or lost doorway clearance.
            CHECK(protocol.GetStatus().sceneHandle == seal); // Cancellation alone lets motion finish.
            protocol.SetEnvironment(environment);
            protocol.OnSceneEnd(seal, false); // Runtime abort before the helmet was put on.
            const auto status = protocol.GetStatus();
            CHECK(status.stable == TargetState::Unsealed && status.desired == TargetState::Unsealed);
            CHECK(!status.active && !status.pending && status.automaticFallbacks == 0);
            CHECK(!runtime.visualSealed && runtime.stowedHelmetVisible);
            protocol.OnCue(seal, "suitprotocol.transition.commit"); // Retired cues cannot seal later.
            protocol.OnSceneEnd(seal, true);
            protocol.Tick(Context{ .nowSeconds = 4.0, .environment = environment });
            CHECK(!runtime.visualSealed && runtime.startedTransitions.size() == 1);
        }
    }

    TEST(TestWithdrawnDepartureStillSealsWhenRequiredOrCompleted)
    {
        enum class Outcome { Exposed, Renewed, Committed, Succeeded };
        for (const auto outcome : { Outcome::Exposed, Outcome::Renewed, Outcome::Committed, Outcome::Succeeded }) {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            const Request departure{ .target = TargetState::Sealed, .kind = RequestKind::Exposure };
            protocol.Submit(departure);
            protocol.Tick(Ctx(1.0));
            const auto seal = protocol.GetStatus().sceneHandle;
            CHECK(seal);
            protocol.CancelAnticipatedExposure();
            if (outcome == Outcome::Exposed) protocol.SetEnvironment(EnvironmentClass::Exposed);
            if (outcome == Outcome::Renewed) protocol.Submit(departure);
            if (outcome == Outcome::Committed) protocol.OnCue(seal, "suitprotocol.transition.commit");
            protocol.OnSceneEnd(seal, outcome == Outcome::Succeeded);
            const auto status = protocol.GetStatus();
            CHECK(status.stable == TargetState::Sealed && status.desired == TargetState::Sealed);
            CHECK(!status.active && !status.pending);
            CHECK(runtime.visualSealed && !runtime.stowedHelmetVisible);
            CHECK(status.automaticFallbacks == (outcome == Outcome::Exposed || outcome == Outcome::Renewed ? 1U : 0U));
        }
    }

    TEST(TestRenewedDepartureRetainsSceneAndCanRetry)
    {
        for (const bool interrupt : { false, true }) {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            const Request departure{ .target = TargetState::Sealed, .kind = RequestKind::Exposure };
            protocol.Submit(departure);
            protocol.Tick(Ctx(1.0));
            const auto seal = protocol.GetStatus().sceneHandle;
            protocol.CancelAnticipatedExposure();
            protocol.Submit(departure);
            CHECK(protocol.GetStatus().sceneHandle == seal && !protocol.GetStatus().pending);
            if (interrupt) {
                protocol.Interrupt(InterruptReason::WeaponDrawn);
                CHECK(protocol.GetStatus().pending && protocol.GetStatus().pending->target == TargetState::Sealed);
                protocol.Tick(Ctx(2.0));
                CHECK(runtime.startedTransitions.size() == 2);
            }
            const auto current = protocol.GetStatus().sceneHandle;
            protocol.OnCue(current, "suitprotocol.transition.commit");
            protocol.OnSceneEnd(current, true);
            protocol.Tick(Ctx(3.0));
            CHECK(runtime.visualSealed && !runtime.stowedHelmetVisible);
            CHECK(!protocol.GetStatus().active && !protocol.GetStatus().pending);
            CHECK(protocol.GetStatus().stable == TargetState::Sealed);
        }
    }

    TEST(TestCancelDeparturePreservesForeignWork)
    {
        for (const bool commit : { false, true }) {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            protocol.Submit({ .target = TargetState::Sealed, .kind = RequestKind::Exposure });
            protocol.Tick(Ctx(1.0));
            if (commit) protocol.OnCue(protocol.GetStatus().sceneHandle, "suitprotocol.transition.commit");
            protocol.CancelAnticipatedExposure();
            CHECK(protocol.GetStatus().active && !protocol.GetStatus().pending);
            CHECK(runtime.visualSealed == commit);
            protocol.Submit({ .target = TargetState::Unsealed, .kind = RequestKind::Manual });
            protocol.Tick(Ctx(2.0));
            const auto status = protocol.GetStatus();
            protocol.CancelAnticipatedExposure();
            CHECK(protocol.GetStatus().sceneHandle == status.sceneHandle);
            CHECK(protocol.GetStatus().manualOverride == TargetState::Unsealed);
        }
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        protocol.Submit({ .target = TargetState::Sealed, .kind = RequestKind::Exposure });
        protocol.CancelAnticipatedExposure();
        CHECK(!protocol.GetStatus().pending && protocol.GetStatus().desired == TargetState::Unsealed);
        // Once exposure is confirmed the seal is no longer a prediction.
        protocol.SetEnvironment(EnvironmentClass::Exposed);
        protocol.Submit({ .target = TargetState::Sealed, .kind = RequestKind::Exposure });
        protocol.CancelAnticipatedExposure();
        CHECK(protocol.GetStatus().pending && protocol.GetStatus().pending->kind == RequestKind::Exposure);
    }

    TEST(TestExposureRenewsWithdrawnDeparture)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        protocol.Submit({ .target = TargetState::Sealed, .kind = RequestKind::Exposure });
        protocol.Tick(Ctx(1.0));
        const auto handle = protocol.GetStatus().sceneHandle;
        protocol.CancelAnticipatedExposure();
        protocol.SetEnvironment(EnvironmentClass::Exposed);
        // Confirmed exposure renews the seal already playing instead of
        // restarting it, and a later look-away cannot withdraw it again.
        protocol.Submit({ .target = TargetState::Sealed, .kind = RequestKind::Exposure });
        protocol.CancelAnticipatedExposure();
        CHECK(protocol.GetStatus().active && protocol.GetStatus().sceneHandle == handle);
        FinishActiveScene(protocol);
        CHECK(runtime.visualSealed && !runtime.stowedHelmetVisible);
        CHECK(!protocol.GetStatus().active && !protocol.GetStatus().pending);
        VanillaPresentationObserver vanilla;
        vanilla.Observe(protocol, runtime, TargetState::Sealed);
        protocol.Tick(Ctx(10.0, true));
        CHECK(runtime.startedTransitions.size() == 1);
        CHECK(protocol.GetStatus().stable == TargetState::Sealed);
    }

    TEST(TestNonInstantRequestsUseNormalPlayback)
    {
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
            protocol.Tick(Ctx(1.0));
            CHECK(protocol.GetStatus().active);
            CHECK(!protocol.GetStatus().active->instant);
        }

        {
            FakeRuntime runtime;
            runtime.visualSealed = true;
            Protocol protocol{ runtime,
                kNoDwell };
            protocol.Reconcile(TargetState::Sealed);
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Automatic));
            protocol.Tick(Ctx(1.0));
            CHECK(!protocol.GetStatus().active->instant);
        }
    }

    TEST(TestCombatCalmDelaysOnlyAutomaticUnseal)
    {
        FakeRuntime runtime;
        runtime.visualSealed = true;
        Protocol protocol{ runtime,
            kNoDwell };
        protocol.Reconcile(TargetState::Sealed);
        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Automatic));
        auto held = Ctx(1.0);
        held.automaticUnsealHeld = true;
        protocol.Tick(held);
        CHECK(!protocol.GetStatus().active);
        CHECK(protocol.GetStatus().pending.has_value());

        held.nowSeconds = 1.1;
        held.automaticUnsealHeld = false;
        protocol.Tick(held);
        CHECK(protocol.GetStatus().active);
        CHECK(!protocol.GetStatus().active->instant);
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
        Protocol companion{ runtime, {}, Protocol::Actor::Companion };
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

    TEST(TestUnsafeManualUnsealIsRejected)
    {
        for (const bool alreadyExposed : { false, true }) {
            auto [runtime, protocol] = Rig{ TargetState::Sealed };
            if (alreadyExposed) protocol.Tick(Ctx(0.0, true));
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            if (!alreadyExposed) protocol.Tick(Ctx(1.0, true));
            CHECK(protocol.GetStatus().stable == TargetState::Sealed);
            CHECK(!protocol.GetStatus().pending);
            CHECK(!protocol.GetStatus().manualOverride);
            CHECK(runtime.events.back() == "EXTERNAL ENVIRONMENT UNSAFE");

        }
    }

    TEST(TestUnknownEnvironmentNeverStartsAutomaticUnseal)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed, kNoDwell };
        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Automatic, true));
        protocol.Tick(UnknownCtx(10.0));

        const auto status = protocol.GetStatus();
        CHECK(status.stable == TargetState::Sealed);
        CHECK(status.pending.has_value());
        CHECK(!status.active);
    }

    TEST(TestUnknownManualUnsealIsAllowed)
    {
        // UNKNOWN was never reported unsafe: the explicit player toggle works
        // even though the exposure guard is always enabled.
        auto [runtime, protocol] = Rig{ TargetState::Sealed };
        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual, true));
        protocol.Tick(UnknownCtx(1.0));

        const auto status = protocol.GetStatus();
        CHECK(status.stable == TargetState::Unsealed);
        CHECK(!status.pending.has_value());
        CHECK(status.manualOverride.has_value());
        CHECK(*status.manualOverride == TargetState::Unsealed);
    }

    TEST(TestManualOverrideBlocksAmbientPolicy)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed };
        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual, true));
        protocol.Tick(Ctx(1.0));
        const auto afterManual = protocol.GetStatus();
        CHECK(afterManual.stable == TargetState::Unsealed);
        CHECK(afterManual.manualOverride == TargetState::Unsealed);

        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Automatic, true));
        const auto status = protocol.GetStatus();
        CHECK(status.stable == TargetState::Unsealed);
        CHECK(status.desired == TargetState::Unsealed);
        CHECK(!status.pending.has_value());
    }

    TEST(TestExposureClearsManualOverride)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed };
        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual, true));
        protocol.Tick(Ctx(1.0));
        CHECK(protocol.GetStatus().manualOverride == TargetState::Unsealed);
        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Exposure));
        CHECK(!protocol.GetStatus().manualOverride.has_value());
        protocol.Tick(Ctx(2.0, true));
        const auto status = protocol.GetStatus();
        CHECK(status.active && status.active->target == TargetState::Sealed);
        FinishActiveScene(protocol);
        CHECK(protocol.GetStatus().stable == TargetState::Sealed);
        CHECK(runtime.visualSealed);
    }

    TEST(TestReconciliationClearsManualOverride)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed };
        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual, true));
        protocol.Tick(Ctx(1.0));
        CHECK(protocol.GetStatus().manualOverride == TargetState::Unsealed);
        protocol.Reconcile(TargetState::Sealed);
        const auto status = protocol.GetStatus();
        CHECK(status.stable == TargetState::Sealed);
        CHECK(status.desired == TargetState::Sealed);
        CHECK(!status.pending.has_value());
        CHECK(!status.manualOverride.has_value());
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
        protocol.Tick(Context{ .nowSeconds = 1.2, .environment = EnvironmentClass::Breathable, .playerStable = false });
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
            CHECK(!status.active && !status.pending && !status.manualOverride);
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
        auto conversation = Context{ .nowSeconds = 20.0, .environment = EnvironmentClass::Breathable, .playerStable = false };
        conversation.dialogue = true;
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
        auto conversation = Context{ .nowSeconds = 2.0, .environment = EnvironmentClass::Breathable, .playerStable = false };
        conversation.dialogue = true;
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
        player.SetEnvironment(EnvironmentClass::Breathable);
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

    TEST(TestDialogueHeldSealAndExposureTakePrecedence)
    {
        for (bool exposure : { false, true }) {
            FakeRuntime runtime;
            Protocol protocol{ runtime };
            StartHeldRemoval(protocol);
            protocol.Interrupt(InterruptReason::Dialogue);
            if (exposure) protocol.SetEnvironment(EnvironmentClass::Exposed);
            protocol.Submit(RequestFor(TargetState::Sealed, exposure ? RequestKind::Exposure : RequestKind::Manual, true));
            protocol.Tick(Context{ .nowSeconds = 2.0, .environment = (exposure ? EnvironmentClass::Exposed : EnvironmentClass::Breathable) });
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
        CHECK(runtime.stowedHelmetVisible);
        CHECK(runtime.events.size() == 1);
        CHECK(runtime.events[0] == "start:hold");

        protocol.OnCue(100, "suitprotocol.stow.suspend");
        CHECK(!runtime.stowedHelmetVisible);
        protocol.OnCue(100, "suitprotocol.hold.enter");
        CHECK(protocol.GetStatus().holdingHelmet);
        runtime.onStop = [&protocol](std::int32_t stopped) {
            protocol.OnSceneEnd(stopped, true);
        };
        runtime.events.clear();
        CHECK(protocol.ToggleHelmetHold());
        CHECK(protocol.GetStatus().helmetHoldSceneHandle == 0);
        CHECK(!protocol.GetStatus().holdingHelmet);
        CHECK(runtime.stowedHelmetVisible);
        CHECK(runtime.events.size() == 2);
        CHECK(runtime.events[0] == "stow:visible");
        CHECK(runtime.events[1] == "scene:stop");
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

    // Ambient policy cannot end a hold the player chose by unsealing; only a
    // real interruption does, and it keeps the manual choice.
    TEST(TestAmbientSealKeepsManualHoldUntilInterrupted)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed };
        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual, true));
        protocol.Tick(Ctx(1.0));
        CHECK(protocol.ToggleHelmetHold());
        protocol.OnCue(100, "suitprotocol.hold.enter");
        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Automatic));
        CHECK(protocol.GetStatus().helmetHoldSceneHandle == 100);
        protocol.Interrupt(InterruptReason::Combat, false);
        CHECK(protocol.GetStatus().stable == TargetState::Unsealed);
        CHECK(protocol.GetStatus().manualOverride == TargetState::Unsealed);
        CHECK(runtime.stowedHelmetVisible);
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
            const bool remove = id.starts_with("suitprotocol.route.helmet.head_to_");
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
                        if (action.at("atFrame") == frame) hand = action.at("type") == "osf.prop.attach";
                    }
                    for (const auto& cue : stage.value("cue", nlohmann::json::array())) {
                        if (cue.at("atFrame") == frame) protocol.OnCue(handle, cue.at("id").get<std::string>());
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
            { { "name", "player" }, { "mask", "upperBody" } } }));
        CHECK(SceneRoutes().size() == HelmetScenes::All.size());
        CHECK(!document.contains("routes"));
        const auto& sceneIDs = HelmetScenes::All;
        std::size_t maskedHoldCount = 0;
        for (std::size_t index = 0; index < SceneRoutes().size(); ++index) {
            CHECK(sceneIDs[index] == SceneRoutes()[index]["id"]);
            for (const auto& stage : SceneRoutes()[index]["stages"]) {
                const auto& clip = stage["clips"][0];
                CHECK(clip.is_string() || clip.is_object());
                const auto file = clip.is_string() ? clip.get<std::string>() : clip.at("file").get<std::string>();
                CHECK(clip.is_object());
                const bool contact = file.ends_with("helmet_head_to_held.af") || file.ends_with("helmet_held_to_head.af") ||
                    file.ends_with("helmet_held_to_head_heller.af");
                CHECK(clip.at("mask") == (contact ? "upperBody" : "rightArm"));
                if (file.ends_with("helmet_hold.af")) ++maskedHoldCount;
                CHECK(file.find('/') != std::string::npos);
                if (file.starts_with("OSF/")) {
                    CHECK(std::filesystem::exists(root / "dist" / file));
                }
            }
        }
        CHECK(maskedHoldCount == 5);
        CHECK(HelmetScenes::Remove(true) == HelmetScenes::UnsealHold);
        CHECK(HelmetScenes::Remove(false) == HelmetScenes::Unseal);

        constexpr auto kHeadToHeldClip =
            "OSF/SuitProtocol/Animations/helmet_head_to_held.af";
        constexpr auto kHeldToStowClip =
            "OSF/SuitProtocol/Animations/helmet_held_to_stow.af";
        constexpr auto kStowToHeldClip =
            "OSF/SuitProtocol/Animations/helmet_stow_to_held.af";
        constexpr auto kHeldToHeadClip =
            "OSF/SuitProtocol/Animations/helmet_held_to_head.af";
        constexpr auto kHeldLoopClip =
            "OSF/SuitProtocol/Animations/helmet_hold.af";

        const std::pair<const char*, std::vector<const char*>> layouts[]{
            { HelmetScenes::Seal, { kStowToHeldClip, kHeldToHeadClip } },
            { HelmetScenes::SealFromHold, { kHeldToHeadClip } },
            { HelmetScenes::Unseal, { kHeadToHeldClip, kHeldLoopClip, kHeldToStowClip } },
            { HelmetScenes::UnsealHold, { kHeadToHeldClip, kHeldLoopClip, kHeldToStowClip } },
            { HelmetScenes::UnsealConstellation, { kHeadToHeldClip, kHeldLoopClip, kHeldToStowClip } },
            { HelmetScenes::UnsealHoldConstellation, { kHeadToHeldClip, kHeldLoopClip, kHeldToStowClip } },
            { HelmetScenes::Hold, { kStowToHeldClip, kHeldLoopClip, kHeldToStowClip } },
        };
        for (const auto& [id, clips] : layouts) {
            const auto& stages = FindScene(id).at("stages");
            CHECK(stages.size() == clips.size());
            for (std::size_t index = 0; index < clips.size(); ++index) CHECK(stages[index]["clips"][0]["file"] == clips[index]);
        }

        const auto& seal = FindScene(
            "suitprotocol.route.helmet.stowed_to_head");
        CHECK(CountActions(seal["stages"][0], "osf.prop.destroy") == 0);
        CHECK(seal["stages"][1]["action"][0]["atFrame"] == 0);
        CHECK(!HasCue(seal["stages"][0], "suitprotocol.hold.enter", 0));

        const auto& heldToHead = FindScene(
            "suitprotocol.route.helmet.held_to_head");
        CHECK(HasCue(heldToHead["stages"][0], "suitprotocol.helmet.show_head", 71));
        CHECK(heldToHead["stages"][0]["action"][1]["type"] == "osf.prop.destroy");
        CHECK(heldToHead["stages"][0]["action"][1]["atFrame"] == 73);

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
        CHECK(hold["stages"][1]["loops"] == 1);
        CHECK(hold["stages"][1]["clips"][0]["mask"] == "rightArm");
        CHECK(HasCue(hold["stages"][1], "suitprotocol.hold.enter", 0));
        CHECK(HasCue(hold["stages"][2], "suitprotocol.hold.exit", 0));
        CHECK(HasCue(hold["stages"][2], "suitprotocol.stow.handoff", 16));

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
                        if (action.at("atFrame") == frame) handVisible = action.at("type") == "osf.prop.attach";
                    }
                    for (const auto& cue : stage.value("cue", nlohmann::json::array())) {
                        if (cue.at("atFrame") == frame) protocol.OnCue(handle, cue.at("id").get<std::string>());
                    }
                    CHECK(runtime.visualSealed || handVisible || runtime.stowedHelmetVisible);
                }
            }
            CHECK(!handVisible);
            protocol.OnSceneEnd(handle, true);
        };
        protocol.Submit(Request{ .target = TargetState::Unsealed, .kind = RequestKind::Manual });
        protocol.Tick(Context{ .nowSeconds = 1, .environment = EnvironmentClass::Breathable, .playerStable = true, .animationAvailable = true });
        play("suitprotocol.route.helmet.head_to_held");
        CHECK(protocol.GetStatus().stable == TargetState::Unsealed);
        CHECK(!runtime.visualSealed && runtime.stowedHelmetVisible);
        protocol.Submit(Request{ .target = TargetState::Sealed, .kind = RequestKind::Manual });
        protocol.Tick(Context{ .nowSeconds = 10, .environment = EnvironmentClass::Breathable, .playerStable = true, .animationAvailable = true });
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
            if (scene["id"].get<std::string>().starts_with(HelmetScenes::Hold)) continue;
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
                        if (cue.at("atFrame") != frame) continue;
                        const auto id = cue.at("id").get<std::string>();
                        if (id == (removing ? "suitprotocol.helmet.hide_head" : "suitprotocol.helmet.show_head")) {
                            CHECK(frame == (removing ? 63 : scene["id"].get<std::string>().ends_with(".heller") ? 73 : 71));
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
        CHECK(contactScenes == 8);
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
                        protocol.Interrupt(static_cast<InterruptReason>(exit));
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
        protocol.Tick(Context{ .nowSeconds = 1, .environment = EnvironmentClass::Breathable, .playerStable = true, .animationAvailable = true });
        const auto handle = protocol.GetStatus().sceneHandle;
        protocol.OnCue(handle, "suitprotocol.transition.commit");
        runtime.events.clear();
        protocol.ResetForLoad();
        protocol.OnCue(handle, "suitprotocol.helmet.hide_head");
        protocol.OnSceneEnd(handle, true);
        CHECK(runtime.events.empty());
        CHECK(!protocol.GetStatus().active && !protocol.GetStatus().pending);
        CHECK(!protocol.GetStatus().manualOverride);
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
        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual, true));
        CHECK(protocol.GetStatus().manualOverride == TargetState::Unsealed);
        CHECK(protocol.ToggleHelmetHold());
        protocol.OnCue(100, "suitprotocol.hold.enter");
        CHECK(protocol.GetStatus().holdingHelmet);
        auto loading = Ctx(1.0);
        loading.loading = true;
        protocol.Tick(loading);
        CHECK(!runtime.stowedHelmetVisible);
        CHECK(protocol.GetStatus().phase == Phase::Reconciling);
        CHECK(!protocol.GetStatus().holdingHelmet);
        CHECK(!protocol.GetStatus().manualOverride.has_value());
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

    TEST(TestDoorTransitResumesWithoutANewHelmetDecision)
    {
        for (const auto state : { TargetState::Sealed, TargetState::Unsealed }) {
            auto [runtime, protocol] = Rig{ state };
            auto loading = Ctx(1.0);
            loading.loading = true;
            protocol.Tick(loading);
            protocol.Tick(loading);
            CHECK(protocol.GetStatus().phase == Phase::Reconciling);
            CHECK(!runtime.stowedHelmetVisible);

            // The outside exposure request is already satisfied after pre-sealing.
            // Indoors, vanilla may also leave a previously stowed helmet alone.
            const auto arrival = Ctx(2.0, IsSealed(state));
            if (IsSealed(state)) protocol.Submit(RequestFor(state, RequestKind::Exposure));
            protocol.Tick(arrival);
            const auto status = protocol.GetStatus();
            CHECK(status.phase == StablePhase(state));
            CHECK(status.stable == state && status.desired == state);
            CHECK(!status.pending && !status.active && !status.automaticFallbacks);
            CHECK(runtime.visualSealed == IsSealed(state));
            CHECK(runtime.stowedHelmetVisible == !IsSealed(state));
            runtime.events.clear();
            protocol.Tick(arrival);
            CHECK(runtime.events.empty() && runtime.startedTransitions.empty());
        }
    }

    TEST(TestDoorTransitKeepsNewArrivalRequest)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed };
        auto loading = Ctx(1.0);
        loading.loading = true;
        protocol.Tick(loading);
        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Automatic));
        protocol.Tick(Ctx(2.0));
        CHECK(protocol.GetStatus().phase == Phase::Sealed);
        CHECK(protocol.GetStatus().pending && protocol.GetStatus().desired == TargetState::Unsealed);
        protocol.Tick(Ctx(3.0));
        CHECK(protocol.GetStatus().phase == Phase::Unsealing);
        CHECK(runtime.startedTransitions.size() == 1);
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
                    const auto actionAt = action.at("atFrame").get<std::int32_t>();
                    CHECK(actionAt >= 0 && actionAt < frameCount);
                    CHECK(actionAt >= previousActionAt);
                    previousActionAt = actionAt;
                    if (action.at("type") != "osf.prop.destroy") {
                        continue;
                    }

                    ++destroyCount;
                    std::int32_t replacementAt = -1;
                    for (const auto& cue : cues) {
                        if (!cue.at("atFrame").is_number_integer()) {
                            continue;
                        }
                        const auto cueAt = cue.at("atFrame").get<std::int32_t>();
                        if (cueAt <= actionAt) {
                            replacementAt = std::max(replacementAt, cueAt);
                        }
                    }
                    CHECK(replacementAt >= 0);
                    CHECK(actionAt > replacementAt);
                }

                std::int32_t previousCueAt = -1;
                for (const auto& cue : cues) {
                    if (!cue.at("atFrame").is_number_integer()) {
                        continue;
                    }
                    const auto cueAt = cue.at("atFrame").get<std::int32_t>();
                    CHECK(cueAt >= 0 && cueAt < frameCount);
                    CHECK(cueAt >= previousCueAt);
                    previousCueAt = cueAt;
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
                    const bool unstow = spec == "Sound/OSF/SuitProtocol/helmet_unstow_foley.wav";
                    const bool stow = spec == "Sound/OSF/SuitProtocol/helmet_stow_foley.wav";
                    CHECK(seal || unseal || unstow || stow);
                    sealSoundCount += seal ? 1 : 0;
                    linSoundCount += lin ? 1 : 0;
                    hellerSoundCount += heller ? 1 : 0;
                    unsealSoundCount += unseal ? 1 : 0;
                    CHECK(sound.at("emitter") == "role");
                    if (!seal) CHECK(std::filesystem::is_regular_file(root / "dist" / spec));
                    if (unstow || stow) {
                        CHECK(clip.at("file") == (unstow ?
                            "OSF/SuitProtocol/Animations/helmet_stow_to_held.af" :
                            "OSF/SuitProtocol/Animations/helmet_held_to_stow.af"));
                        CHECK(sound.at("atFrame") == 0);
                        continue; // The WAV's internal contact follows the hip handoff cue.
                    }
                    if (seal) {
                        CHECK(clip.at("file") == (lin ?
                            "OSF/SuitProtocol/Animations/helmet_held_to_head.af" :
                            "OSF/SuitProtocol/Animations/helmet_held_to_head_heller.af"));
                        // Seated handoff minus the recording's measured contact peak.
                        CHECK(sound.at("atFrame") == (lin ? 71 - 56 : 73 - 35));
                    } else {
                        CHECK(clip.at("file") == "OSF/SuitProtocol/Animations/helmet_head_to_held.af");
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
        CHECK(destroyCount == 9);
        CHECK(sealSoundCount == 4);
        CHECK(linSoundCount == 2);
        CHECK(hellerSoundCount == 2);
        CHECK(unsealSoundCount == 4);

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
        applied.helmetProxyEnabled = false;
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
        CHECK(!schema.at("hotkeys").at("holdHelmet").contains("default"));

        const std::vector<std::string> expectedKeys{
            "mode",
            "companion.enabled",
            "proxy.enabled"
        };
        CHECK(schemaKeys.size() == expectedKeys.size());
        for (const auto& key : expectedKeys) {
            CHECK(Contains(schemaKeys, key));
        }
        const auto ordered = nlohmann::ordered_json::parse(ProjectText("dist/SFSE/Plugins/OSF/Settings/schemas/osf.suit-protocol.json"));
        CHECK(ordered["groups"].size() == 1);
        CHECK(ordered["groups"].begin().key() == "General");
        CHECK(ordered["groups"]["General"].size() == 3);
        CHECK(ordered["groups"]["General"][0]["key"] == "mode");
        for (const auto& hotkey : ordered["hotkeys"]) CHECK(hotkey["group"] == "General");
        for (const auto wrapped : SchemaControls()) {
            const auto& item = wrapped.get();
            CHECK(item["type"] != "float");
        }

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
        constexpr ProtocolConfig builtIn{};
        CHECK(builtIn.deferralTimeoutSeconds == 5.0);
        CHECK(kPostCombatCalmSeconds == 4.0);
        CHECK(builtIn.safeDwellSeconds == 0.6);
        CHECK(builtIn.transitionCooldownSeconds == 0.25);
        CHECK(builtIn.commitmentSeconds == 2.0);
        expect("companion.enabled", true);
        expect("proxy.enabled", true);
        // Both modes stay selectable.
        bool sawMode = false;
        for (const auto wrapped : SchemaControls()) {
            const auto& item = wrapped.get();
            if (item.value("key", "") != "mode") {
                continue;
            }
            sawMode = true;
            const auto& options = item.at("options");
            CHECK(options.size() == 2);
            CHECK(options.at("automatic") == "Automatic");
            CHECK(options.at("manual") == "Manual");
            CHECK(ParseBehaviorMode("automatic") == BehaviorMode::Automatic);
            CHECK(ParseBehaviorMode("manual") == BehaviorMode::Manual);

        }
        CHECK(sawMode);
    }

    TEST(TestUISettingValueParsing)
    {
        LiveSettings settings;
        CHECK(ApplySetting("mode", "manual", settings) == SettingApply::Applied);
        CHECK(settings.mode == BehaviorMode::Manual);
        CHECK(ApplySetting("mode", "follow_game", settings) == SettingApply::BadValue);
        CHECK(ApplySetting("mode", false, settings) == SettingApply::BadValue);
        CHECK(settings.mode == BehaviorMode::Manual);
        CHECK(ApplySetting("mode", "automatic", settings) == SettingApply::Applied);
        CHECK(settings.mode == BehaviorMode::Automatic);

        CHECK(ApplySetting("proxy.enabled", false, settings) == SettingApply::Applied);
        CHECK(!settings.helmetProxyEnabled);
        CHECK(ApplySetting("proxy.enabled", "yes", settings) == SettingApply::BadValue);
        CHECK(!settings.helmetProxyEnabled);
        CHECK(ApplySetting("proxy.enabled", true, settings) == SettingApply::Applied);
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
        // Anything outside the three controls is rejected without effect; the
        // format is unreleased, so retired names get no special handling.
        CHECK(ApplySetting("behavior.departureAnticipation", false, settings) == SettingApply::UnknownKey);
        CHECK(ApplySetting("nonsense.key", 8.0, settings) == SettingApply::UnknownKey);
        CHECK(settings == LiveSettings{});
    }

    TEST(TestSceneGraphReadsRejectInaccessibleMemory)
    {
        namespace Read = OSF::RE::GraphRead;
        SYSTEM_INFO system{};
        GetSystemInfo(&system);
        const auto page = static_cast<std::size_t>(system.dwPageSize);
        const auto release = [](unsigned char* p) { if (p) VirtualFree(p, 0, MEM_RELEASE); };
        const std::unique_ptr<unsigned char, decltype(release)> memory{
            static_cast<unsigned char*>(VirtualAlloc(nullptr, 3 * page,
                MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)), release };
        CHECK(memory != nullptr);
        std::memset(memory.get(), 0x5A, 3 * page);
        const auto base = reinterpret_cast<std::uintptr_t>(memory.get());
        std::uint16_t small{};
        std::uint32_t word{};
        std::uintptr_t pointer{};
        CHECK(Read::U16(base + 1, small) && small == 0x5A5A);
        CHECK(Read::U32(base + 1, word) && word == 0x5A5A5A5A);
        CHECK(Read::Pointer(base + 1, pointer) && pointer == 0x5A5A5A5A5A5A5A5AULL);

        CHECK(!Read::Pointer(0, pointer));
        CHECK(!Read::Pointer(1, pointer));
        CHECK(!Read::Pointer(std::numeric_limits<std::uintptr_t>::max() - 2, pointer));
        CHECK(pointer == 0x5A5A5A5A5A5A5A5AULL);

        DWORD oldProtect{};
        CHECK(VirtualProtect(memory.get(), page, PAGE_READONLY, &oldProtect));
        CHECK(Read::Pointer(base, pointer));
        CHECK(VirtualProtect(memory.get() + page, page, PAGE_NOACCESS, &oldProtect));
        // The actual read must reject a span crossing into an inaccessible page.
        CHECK(!Read::U16(base + page - 1, small));
        CHECK(!Read::U32(base + page - 2, word));
        CHECK(!Read::Pointer(base + page - 4, pointer));
        CHECK(small == 0x5A5A && word == 0x5A5A5A5A);
        CHECK(pointer == 0x5A5A5A5A5A5A5A5AULL);
        CHECK(VirtualFree(memory.get() + page, page, MEM_DECOMMIT));
        CHECK(!Read::Pointer(base + page, pointer));
    }

#ifdef SUIT_PROTOCOL_TEST_HOOKS
    TEST(TestPrivateLatencyHistogram)
    {
        PerfHistogram samples;
        CHECK(samples.UpperPercentile(0.99) == 0);
        for (int i = 0; i < 100; ++i) samples.Record(i < 95 ? 0.01 : 2.0);
        samples.Record(-1);
        samples.Record(std::numeric_limits<double>::infinity());
        CHECK(samples.Count() == 100);
        CHECK(samples.UpperPercentile(0.95) >= 0.01 && samples.UpperPercentile(0.95) < 0.011);
        CHECK(samples.UpperPercentile(0.99) >= 2.0 && samples.UpperPercentile(0.99) < 2.19);
        samples.Record(2000);
        CHECK(samples.Overflow() == 1);
        CHECK(samples.UpperPercentile(1.0) == 2000);
        // Out-of-tick events and the diagnostic frame are distinct from tick counts.
        FrameProfiler profiler;
        profiler.Record(PerfZone::SceneStart, 1);
        profiler.BeginFrameAt(0);
        profiler.EndFrameAt(0.02);
        CHECK(std::ranges::any_of(profiler.SummaryLines(), [](const auto& line) { return line.starts_with("test latency tick: samples 1,"); }));
        profiler.Reset();
        profiler.BeginFrameAt(1);
        profiler.EndFrameAt(1.01);
        CHECK(std::ranges::none_of(profiler.SummaryLines(), [](const auto& line) { return line.starts_with("test latency sceneStart:"); }));
    }
#endif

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

    TEST(TestAutomaticDeferralPrecedenceAndLazyBodyRead)
    {
        struct Body {
            int reads{};
            DeferralReason ReadBodyDeferral() { ++reads; return DeferralReason::Swimming; }
        } body;
        PlayerActivityTracker activity;
        MotionDeferralTracker motion;
        activity.UpdateAutomatic(true, true, true, 0, 2);
        motion.Observe(0, { 0, 0, 0 }, 1);
        motion.Observe(0.2, { 2, 0, 0 }, 1);
        CHECK(AutomaticDeferral(InterruptReason::Dialogue, activity, motion, body, 0.2) == DeferralReason::Dialogue);
        CHECK(AutomaticDeferral({}, activity, motion, body, 0.2) == DeferralReason::Combat);
        CHECK(body.reads == 0);
        CHECK(activity.UpdateAutomatic(true, false, true, 0.3, 2));
        CHECK(AutomaticDeferral({}, activity, motion, body, 1) == DeferralReason::Combat);
        activity.CancelPostCombatHold();
        CHECK(AutomaticDeferral({}, activity, motion, body, 0.3) == DeferralReason::Sprinting);
        CHECK(body.reads == 0);
        CHECK(AutomaticDeferral({}, activity, motion, body, 1) == DeferralReason::Swimming);
        CHECK(body.reads == 1);
        activity.UpdateAutomatic(true, true, false, 2, 2);
        CHECK(!activity.UpdateAutomatic(true, false, false, 3, 2));
        CHECK(!activity.AutomaticUnsealHeld(3));
    }

    TEST(TestAirlockRequiresOutwardActivationAndOccupancy)
    {
        AirlockCycle cycle;
        CHECK(!cycle.Poll(0)); // Merely approaching/passing never starts it.
        CHECK(!cycle.Activate(1, 3, false, 0)); // Inbound from vacuum.
        auto query = cycle.Activate(1, 3, true, 0).value();
        AirlockSnapshot sample{ 2, 3, {}, 1, 3, false };
        CHECK(cycle.Complete(query.token, 1, sample, EnvironmentClass::Exposed, true, true, 0.1));
        CHECK(!cycle.Active(0.1)); // Behind the chamber wall/outside trigger.
        query = cycle.Activate(1, 4, true, 0.2).value();
        sample.inChamber = true;
        cycle.Complete(query.token, 1, sample, EnvironmentClass::Exposed, true, true, 0.3);
        CHECK(!cycle.Active(0.3)); // Inner door or unrelated reference.
        for (const auto environment : { EnvironmentClass::Unknown, EnvironmentClass::Breathable }) {
            query = cycle.Activate(1, 3, true, 0.4).value();
            cycle.Complete(query.token, 1, sample, environment, true, true, 0.5);
            CHECK(!cycle.Active(0.5));
        }
    }

    TEST(TestAirlockPairedActivationRepliesAreIndependent)
    {
        for (const bool innerFirst : { true, false }) {
            AirlockCycle cycle;
            const auto inner = cycle.Activate(1, 4, true, 0).value();
            const auto outer = cycle.Activate(1, 3, true, 0).value();
            CHECK(inner.token != outer.token);
            CHECK(!cycle.Activate(1, 3, true, 0.1));
            const AirlockSnapshot sample{ 2, 3, {}, 4, 3, true };
            if (innerFirst) {
                CHECK(cycle.Complete(inner.token, 1, {}, EnvironmentClass::Unknown, true, true, 0.1));
                CHECK(!cycle.Active(0.1));
            }
            CHECK(cycle.Complete(outer.token, 1, sample, EnvironmentClass::Exposed, true, true, 0.2));
            CHECK(cycle.Active(0.2));
            CHECK(!cycle.Complete(inner.token, 1, {}, EnvironmentClass::Unknown, true, true, 0.3));
            CHECK(cycle.Active(0.3));
        }
        AirlockCycle cycle;
        for (std::uint32_t door = 1; door <= 4; ++door) CHECK(cycle.Activate(1, door, true, 0).has_value());
        CHECK(!cycle.Activate(1, 5, true, 0.1));
        CHECK(cycle.Activate(1, 5, true, 2.1).has_value());
    }

    TEST(TestAirlockHoldsCycleUntilConfirmedReturn)
    {
        AirlockCycle cycle;
        auto query = cycle.Activate(1, 3, true, 0).value();
        AirlockSnapshot sample{ 2, 3, { 9, 10 }, 1, 3, true };
        cycle.Complete(query.token, 1, sample, EnvironmentClass::Exposed, true, true, 0.1);
        CHECK(cycle.Active(0.1));
        CHECK(cycle.Companions() == sample.companions);
        CHECK(!cycle.Activate(1, 8, true, 0.2));
        query = cycle.Poll(0.4).value();
        sample.insideState = 4;
        cycle.Complete(query.token, 1, sample, EnvironmentClass::Exposed, true, true, 0.5);
        CHECK(cycle.Active(0.5) && cycle.Progress());
        query = cycle.Poll(0.8).value();
        sample.insideState = 3; // Both closed is not proof of breathable return.
        cycle.Complete(query.token, 1, sample, EnvironmentClass::Exposed, true, true, 0.9);
        CHECK(cycle.Active(0.9));
        query = cycle.Poll(1.2).value();
        sample.outsideState = 2;
        cycle.Complete(query.token, 1, sample, EnvironmentClass::Exposed, false, false, 1.3);
        CHECK(cycle.Active(1.3));
        query = cycle.Poll(1.6).value();
        sample.insideState = 2; sample.outsideState = 3;
        cycle.Complete(query.token, 1, sample, EnvironmentClass::Exposed, false, false, 1.7);
        CHECK(cycle.Active(1.7)); // Wait for vanilla's inside/safety evidence.
        query = cycle.Poll(2.0).value();
        cycle.Complete(query.token, 1, sample, EnvironmentClass::Exposed, true, true, 2.1);
        CHECK(!cycle.Active(2.1));
    }

    TEST(TestAirlockRejectsStaleRepliesAndBoundsHolds)
    {
        AirlockCycle cycle;
        auto query = cycle.Activate(1, 3, true, 0).value();
        AirlockSnapshot sample{ 2, 3, {}, 4, 3, true };
        CHECK(!cycle.Complete(query.token, 2, sample, EnvironmentClass::Exposed, true, true, 0.1));
        cycle.Reset();
        CHECK(!cycle.Complete(query.token, 1, sample, EnvironmentClass::Exposed, true, true, 0.1));
        auto next = cycle.Activate(1, 3, true, 0.2).value();
        CHECK(next.token != query.token);
        cycle.Complete(next.token, 1, sample, EnvironmentClass::Exposed, true, true, 0.3);
        CHECK(cycle.Active(0.3));
        CHECK(!cycle.Active(3.3)); // Lost Papyrus polling expires.
        cycle.Observe(1, true, 3.3);
        CHECK(cycle.Volume() == 0);
        query = cycle.Activate(1, 3, true, 4).value();
        cycle.Complete(query.token, 1, sample, EnvironmentClass::Exposed, true, true, 4.1);
        cycle.Observe(2, true, 4.2);
        CHECK(!cycle.Active(4.2));
        query = cycle.Activate(2, 3, true, 5).value();
        cycle.Complete(query.token, 2, sample, EnvironmentClass::Exposed, true, true, 5.1);
        cycle.Observe(2, false, 5.2);
        CHECK(!cycle.Active(5.2));
        query = cycle.Activate(2, 3, true, 6).value();
        cycle.Complete(query.token, 2, sample, EnvironmentClass::Exposed, true, true, 6.1);
        for (double now = 7; now < 66; ++now) {
            query = cycle.Poll(now).value();
            cycle.Complete(query.token, 2, sample, EnvironmentClass::Exposed, false, false, now + 0.1);
        }
        CHECK(!cycle.Active(66.1)); // Even a stuck door cannot hold forever.
    }

    TEST(TestAirlockRejectedRequestAndExteriorHandoff)
    {
        AirlockCycle cycle;
        auto query = cycle.Activate(1, 3, true, 0).value();
        AirlockSnapshot sample{ 2, 3, {}, 1, 3, true };
        cycle.Complete(query.token, 1, sample, EnvironmentClass::Exposed, true, true, 0.1);
        for (double now = 1; now < 5; ++now) {
            query = cycle.Poll(now).value();
            cycle.Complete(query.token, 1, sample, EnvironmentClass::Exposed, true, true, now + 0.1);
            if (now >= 3) break;
        }
        CHECK(!cycle.Active(3.1));
        query = cycle.Activate(1, 3, true, 5).value();
        sample.insideState = 4;
        cycle.Complete(query.token, 1, sample, EnvironmentClass::Exposed, true, true, 5.1);
        query = cycle.Poll(6).value();
        sample.inChamber = false; sample.insideState = 3; sample.outsideState = 1;
        cycle.Complete(query.token, 1, sample, EnvironmentClass::Exposed, false, false, 6.1);
        CHECK(!cycle.Active(6.1)); // Actual exposure policy takes over.
    }

    TEST(TestAirlockInteriorOverridesExteriorButNotExplicitSafety)
    {
        auto evidence = EnvironmentEvidence{ .notSealedEnvironment = true, .exterior = true,
            .breathablePlanetAtmosphere = false, .sealedAirlockInterior = true };
        CHECK(ClassifyEnvironment(evidence).environment == EnvironmentClass::Breathable);
        CHECK(ClassifyEnvironment(evidence).source == EnvironmentSource::AirlockInterior);
        evidence.explicitReport = EnvironmentClass::Exposed;
        CHECK(ClassifyEnvironment(evidence).environment == EnvironmentClass::Exposed);
        evidence.explicitReport.reset();
        evidence.sealedAirlockInterior = false;
        CHECK(ClassifyEnvironment(evidence).environment == EnvironmentClass::Exposed);
    }

    TEST(TestEnvironmentClassifierIsConservative)
    {
        auto classified = ClassifyEnvironment({});
        CHECK(classified.environment == EnvironmentClass::Unknown);
        CHECK(classified.source == EnvironmentSource::Unknown);

        classified = ClassifyEnvironment(EnvironmentEvidence{
            .exterior = false,
            .breathablePlanetAtmosphere = false
        });
        CHECK(classified.environment == EnvironmentClass::Unknown);

        classified = ClassifyEnvironment(EnvironmentEvidence{
            .exterior = true,
            .breathablePlanetAtmosphere = false
        });
        CHECK(classified.environment == EnvironmentClass::Exposed);
        CHECK(classified.source == EnvironmentSource::PlanetAtmosphere);

        classified = ClassifyEnvironment(EnvironmentEvidence{
            .exterior = true,
            .breathablePlanetAtmosphere = true
        });
        CHECK(classified.environment == EnvironmentClass::Breathable);
        CHECK(classified.source == EnvironmentSource::PlanetAtmosphere);

        classified = ClassifyEnvironment(EnvironmentEvidence{
            .vanillaBreathablePolicy = true
        });
        CHECK(classified.environment == EnvironmentClass::Breathable);
        CHECK(classified.source == EnvironmentSource::VanillaPolicy);

        classified = ClassifyEnvironment(EnvironmentEvidence{
            .notSealedEnvironment = true,
            .vanillaBreathablePolicy = true
        });
        CHECK(classified.environment == EnvironmentClass::Exposed);
        CHECK(classified.source == EnvironmentSource::NotSealedKeyword);

        classified = ClassifyEnvironment(EnvironmentEvidence{
            .explicitReport = EnvironmentClass::Breathable,
            .notSealedEnvironment = true
        });
        CHECK(classified.environment == EnvironmentClass::Breathable);
        CHECK(classified.source == EnvironmentSource::Explicit);

        classified = ClassifyEnvironment(EnvironmentEvidence{
            .explicitReport = EnvironmentClass::Unknown,
            .notSealedEnvironment = true
        });
        CHECK(classified.environment == EnvironmentClass::Exposed);
        CHECK(classified.source == EnvironmentSource::NotSealedKeyword);
    }

    TEST(TestEvidenceTrackerRejectsStaleReportsAcrossIdentityChange)
    {
        EnvironmentEvidenceTracker tracker;
        const auto generation = tracker.Generation();

        EnvironmentProbe probe;
        probe.playerPresent = true;
        probe.identity = { .cellFormID = 0x1000 };
        tracker.UpdateProbe(probe, false);
        CHECK(tracker.Generation() == generation);

        // A report stamped before the identity change must not land after it.
        probe.identity = { .cellFormID = 0x2000 };
        tracker.UpdateProbe(probe, true);
        CHECK(tracker.Generation() == generation + 1);
        CHECK(!tracker.ApplyExplicitReport(
            EnvironmentClass::Breathable, generation));
        CHECK(tracker.Classify().environment == EnvironmentClass::Unknown);

        CHECK(tracker.ApplyExplicitReport(
            EnvironmentClass::Breathable, tracker.Generation()));
        CHECK(tracker.Classify().environment == EnvironmentClass::Breathable);
        CHECK(tracker.Classify().source == EnvironmentSource::Explicit);
    }

    TEST(TestEvidenceTrackerIdentityChangeInvalidatesEvidence)
    {
        EnvironmentEvidenceTracker tracker;
        EnvironmentProbe probe;
        probe.playerPresent = true;
        probe.identity = { .cellFormID = 0x1000 };
        tracker.UpdateProbe(probe, false);

        CHECK(tracker.ApplyExplicitReport(
            EnvironmentClass::Exposed, tracker.Generation()));
        tracker.SetVanillaBreathableEvidence(true);
        CHECK(tracker.Classify().environment == EnvironmentClass::Exposed);
        CHECK(tracker.Classify().source == EnvironmentSource::Explicit);

        // Crossing a cell boundary drops both the explicit report and the
        // vanilla-policy evidence; the new cell starts from the probe alone.
        probe.identity = { .cellFormID = 0x2000 };
        tracker.UpdateProbe(probe, true);
        CHECK(tracker.Classify().environment == EnvironmentClass::Unknown);

        // Unknown releases an explicit report without invalidating the rest.
        tracker.SetVanillaBreathableEvidence(true);
        CHECK(tracker.ApplyExplicitReport(
            EnvironmentClass::Exposed, tracker.Generation()));
        CHECK(tracker.Classify().environment == EnvironmentClass::Exposed);
        CHECK(tracker.ApplyExplicitReport(
            EnvironmentClass::Unknown, tracker.Generation()));
        CHECK(tracker.Classify().environment == EnvironmentClass::Breathable);
        CHECK(tracker.Classify().source == EnvironmentSource::VanillaPolicy);
    }

    TEST(TestEvidenceTrackerResetClearsEverythingAndAdvancesGeneration)
    {
        EnvironmentEvidenceTracker tracker;
        EnvironmentProbe probe;
        probe.playerPresent = true;
        probe.locationNotSealed = true;
        tracker.UpdateProbe(probe, false);
        CHECK(tracker.HaveProbe());
        CHECK(tracker.Classify().environment == EnvironmentClass::Exposed);

        const auto generation = tracker.Generation();
        tracker.Reset();
        CHECK(tracker.Generation() == generation + 1);
        CHECK(!tracker.HaveProbe());
        CHECK(tracker.Identity() == EnvironmentIdentity{});
        CHECK(tracker.Classify().environment == EnvironmentClass::Unknown);

        // A probe without the player carries no usable evidence.
        EnvironmentProbe empty;
        empty.locationNotSealed = true;
        tracker.UpdateProbe(empty, false);
        CHECK(!tracker.HaveProbe());
        CHECK(tracker.Classify().environment == EnvironmentClass::Unknown);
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

    TEST(TestBoundedSnapshotIdentitiesRejectDuplicatesAndSaturation)
    {
        Util::BoundedPointerSet<8> pointers;
        CHECK(!pointers.Insert(0));
        // These deliberately collide after alignment bits are discarded.
        for (std::uintptr_t i = 1; i <= 8; ++i) CHECK(pointers.Insert(i * 128));
        for (std::uintptr_t i = 1; i <= 8; ++i) CHECK(!pointers.Insert(i * 128));
        CHECK(!pointers.Insert(9 * 128));
        pointers = {};
        CHECK(pointers.Insert(128));
        Util::BoundedPointerSet<1024> snapshot;
        for (std::uintptr_t i = 1; i <= 512; ++i) CHECK(snapshot.Insert(i * 16));
        for (std::uintptr_t i = 1; i <= 512; ++i) CHECK(!snapshot.Insert(i * 16));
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
        profiler.CountFollowerEvent();
        profiler.EndFrameAt(4.0);
        CHECK(profiler.Frames() == 1);
        CHECK(profiler.Spikes() == 1);
        CHECK(std::ranges::any_of(profiler.SummaryLines(), [](const auto& line) {
            return line == "helmet policy reads 2, follower roster reads 1, follower change notifications 1";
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
            return line == "helmet policy reads 0, follower roster reads 0, follower change notifications 0";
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
                return follow.TakeReady(now, player.protocol.GetStatus(), follower.protocol.GetStatus(), true);
            };
            CHECK(!ready(0.0));
            CHECK(!ready(5.0));
            player.protocol.Tick(Context{ .nowSeconds = 5.0, .environment = EnvironmentClass::Breathable });
            CHECK(player.protocol.GetStatus().active);
            CHECK(!ready(5.0));
            CHECK(!ready(5.34));
            const auto mirrored = ready(5.91);
            CHECK(mirrored && mirrored->target == target && mirrored->kind == RequestKind::Manual);
            CHECK(!ready(6.0));
            follower.protocol.Submit(*mirrored);
            follower.protocol.Tick(Context{ .nowSeconds = 6.0, .environment = EnvironmentClass::Breathable });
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

    TEST(TestManualCompanionDropsReplacedUnsafeAndRetiredCommands)
    {
        Rig player{ TargetState::Sealed }, follower{ TargetState::Sealed };
        ManualCompanionFollow follow;
        const Request remove{ .target = TargetState::Unsealed, .kind = RequestKind::Manual };
        const Request equip{ .target = TargetState::Sealed, .kind = RequestKind::Manual };
        const auto ready = [&](double now, bool safe = true) {
            return follow.TakeReady(now, player.protocol.GetStatus(), follower.protocol.GetStatus(), safe);
        };
        player.protocol.Submit(remove);
        player.protocol.Tick(Context{ .environment = EnvironmentClass::Breathable });
        follow.Queue(remove);
        CHECK(!ready(1.0));
        player.protocol.Submit(equip);
        follow.Queue(equip);
        CHECK(!ready(1.1));
        CHECK(!ready(2.0));

        player.protocol.Submit(remove);
        player.protocol.Tick(Context{ .nowSeconds = 3.0, .environment = EnvironmentClass::Breathable });
        follow.Queue(remove);
        CHECK(!ready(3.0));
        CHECK(!ready(4.0, false));
        CHECK(!ready(5.0));
        follow.Queue(remove);
        CHECK(!ready(6.0));
        follow.Reset();
        CHECK(!ready(7.0));
        follow.Queue(remove);
        CHECK(!ready(8.0));
        player.protocol.SetEnvironment(EnvironmentClass::Exposed);
        CHECK(!ready(9.0));
    }

    TEST(TestSharedAutomaticMotionsStaggerByTargetAndCell)
    {
        for (const auto target : { TargetState::Unsealed, TargetState::Sealed }) {
            CompanionStagger stagger;
            Status player;
            player.sceneHandle = 12;
            player.active = Request{ .target = target, .kind = target == TargetState::Sealed ? RequestKind::Exposure : RequestKind::Automatic };
            stagger.Observe(10.0, 7, player);
            CHECK(stagger.Until(7, target) == 12.0);
            CHECK(stagger.Until(8, target) == 0.0);
            CHECK(stagger.Until(7, TargetFor(!IsSealed(target))) == 0.0);
            stagger.Observe(10.5, 7, player);
            CHECK(stagger.Until(7, target) == 12.0);

            auto [runtime, protocol] = Rig{ TargetFor(!IsSealed(target)), ProtocolConfig{ .safeDwellSeconds = 0.0, .deferralTimeoutSeconds = 0.1 } };
            protocol.Submit(*player.active);
            protocol.Tick(Context{ .nowSeconds = 10.0, .environment = EnvironmentClass::Breathable,
                .automaticTransitionAfter = stagger.Until(7, target) });
            protocol.Tick(Context{ .nowSeconds = 11.9, .environment = EnvironmentClass::Breathable,
                .automaticTransitionAfter = stagger.Until(7, target) });
            CHECK(runtime.startedTransitions.empty());
            CHECK(protocol.GetStatus().automaticFallbacks == 0);
            protocol.Tick(Context{ .nowSeconds = 12.0, .environment = EnvironmentClass::Breathable,
                .automaticTransitionAfter = stagger.Until(7, target) });
            CHECK(runtime.startedTransitions.size() == 1);
            CHECK(runtime.startedTransitions.back().target == target);

            stagger.Reset();
            CHECK(stagger.Until(7, target) == 0.0);
            player.sceneHandle = 13;
            player.active->kind = RequestKind::Manual;
            stagger.Observe(40.0, 7, player);
            CHECK(stagger.Until(7, target) == 0.0);
        }
    }

    TEST(TestStaggerBypassesManualInstantAndExposure)
    {
        for (const auto environment : { EnvironmentClass::Exposed, EnvironmentClass::Unknown }) {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            protocol.Submit({ .target = TargetState::Sealed, .kind = RequestKind::Exposure });
            protocol.Tick(Context{ .nowSeconds = 10.0, .environment = environment, .automaticTransitionAfter = 12.0 });
            CHECK(runtime.startedTransitions.size() == 1);
        }
        for (const auto target : { TargetState::Unsealed, TargetState::Sealed }) {
            for (const bool instant : { false, true }) {
                auto [runtime, protocol] = Rig{ TargetFor(!IsSealed(target)), kNoDwell };
                protocol.Submit({ .target = target,
                    .kind = instant ? RequestKind::Automatic : RequestKind::Manual,
                    .instant = instant });
                protocol.Tick(Context{ .nowSeconds = 10.0, .environment = EnvironmentClass::Breathable,
                    .automaticTransitionAfter = 12.0 });
                if (instant) CHECK(protocol.GetStatus().stable == target);
                else CHECK(runtime.startedTransitions.size() == 1);
            }
        }
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        protocol.Submit({ .target = TargetState::Sealed, .kind = RequestKind::Exposure, .instant = true });
        protocol.Tick(Context{ .nowSeconds = 10.0, .environment = EnvironmentClass::Breathable,
            .automaticTransitionAfter = 12.0 });
        CHECK(runtime.visualSealed && !protocol.GetStatus().active);
    }

    TEST(TestDepartureCancellationDuringCompanionStagger)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        protocol.Submit({ .target = TargetState::Sealed, .kind = RequestKind::Exposure });
        protocol.Tick(Context{ .nowSeconds = 10.0, .environment = EnvironmentClass::Breathable,
            .automaticTransitionAfter = 12.0 });
        CHECK(protocol.GetStatus().pending && !protocol.GetStatus().active);
        protocol.CancelAnticipatedExposure();
        protocol.Tick(Ctx(13.0));
        CHECK(runtime.startedTransitions.empty());
        CHECK(!runtime.visualSealed && runtime.stowedHelmetVisible);
    }

    TEST(TestStaggerDoesNotConsumeDeferralTimeout)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed, ProtocolConfig{ .safeDwellSeconds = 0.0, .deferralTimeoutSeconds = 1.0 } };
        protocol.Submit({ .target = TargetState::Unsealed });
        protocol.Tick(Context{ .nowSeconds = 9.0, .environment = EnvironmentClass::Breathable,
            .deferral = DeferralReason::WeaponDrawn });
        protocol.Tick(Context{ .nowSeconds = 9.5, .environment = EnvironmentClass::Breathable,
            .deferral = DeferralReason::WeaponDrawn, .automaticTransitionAfter = 11.5 });
        protocol.Tick(Context{ .nowSeconds = 11.5, .environment = EnvironmentClass::Breathable,
            .deferral = DeferralReason::WeaponDrawn, .automaticTransitionAfter = 11.5 });
        CHECK(protocol.GetStatus().pending && protocol.GetStatus().automaticFallbacks == 0);
        protocol.Tick(Context{ .nowSeconds = 12.5, .environment = EnvironmentClass::Breathable,
            .deferral = DeferralReason::WeaponDrawn });
        CHECK(!protocol.GetStatus().pending && protocol.GetStatus().automaticFallbacks == 1);
    }

    TEST(TestCompanionRemovalWaitsThroughBoardingUntilReady)
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime, {}, Protocol::Actor::Companion };
        protocol.Reconcile(TargetState::Sealed);
        VanillaPresentationObserver vanilla;
        const auto tick = [&](double now, DeferralReason reason, bool stable) {
            vanilla.Observe(protocol, runtime, TargetState::Unsealed);
            protocol.Tick(Context{ .nowSeconds = now, .environment = EnvironmentClass::Breathable,
                .playerStable = stable, .deferral = reason, .automaticTransitionAfter = 2.0 });
        };
        tick(0.0, DeferralReason::Loading, false);
        tick(2.0, DeferralReason::Sprinting, true);
        tick(7.1, DeferralReason::Furniture, false);
        tick(16.0, DeferralReason::None, true); // First free frame starts the breathable dwell.
        CHECK(protocol.GetStatus().pending && protocol.GetStatus().automaticFallbacks == 0);
        CHECK(runtime.visualSealed && !runtime.stowedHelmetVisible && runtime.startedTransitions.empty());
        tick(16.7, DeferralReason::None, true);
        const auto handle = protocol.GetStatus().sceneHandle;
        CHECK(handle && runtime.startedTransitions.size() == 1 && runtime.visualSealed);
        protocol.OnCue(handle, "suitprotocol.helmet.hide_head");
        protocol.OnCue(handle, "suitprotocol.transition.commit");
        protocol.OnSceneEnd(handle, true);
        CHECK(protocol.GetStatus().stable == TargetState::Unsealed && runtime.stowedHelmetVisible);
        CHECK(protocol.GetStatus().automaticFallbacks == 0);
    }

    TEST(TestPendingCompanionRemovalIsCanceledOnExposure)
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime, {}, Protocol::Actor::Companion };
        protocol.Reconcile(TargetState::Sealed);
        VanillaPresentationObserver vanilla;
        vanilla.Observe(protocol, runtime, TargetState::Unsealed);
        protocol.Tick(WithDeferral(Ctx(1.0), DeferralReason::WeaponDrawn));
        protocol.Tick(WithDeferral(Ctx(10.0), DeferralReason::WeaponDrawn));
        CHECK(protocol.GetStatus().pending && runtime.visualSealed);
        protocol.SetEnvironment(EnvironmentClass::Exposed);
        vanilla.Observe(protocol, runtime, TargetState::Sealed);
        protocol.Tick(Ctx(11.0, true));
        CHECK(!protocol.GetStatus().pending && protocol.GetStatus().desired == TargetState::Sealed);
        CHECK(runtime.visualSealed && !runtime.stowedHelmetVisible && runtime.startedTransitions.empty());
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

    TEST(TestFollowerEventRegistrationTracksLoadsSelectionAndRecovery)
    {
        FollowerWatch watch{ 0x7FFFFFFE };
        const auto first = watch.Begin(0.0);
        CHECK(first && *first == 0x7FFFFFFF);
        CHECK(!watch.AcceptEvent(*first, { 0x5986 }));
        CHECK(watch.ReadInterval() == 0.25 && !watch.Begin(4.0));
        const auto retry = watch.Begin(5.0);
        CHECK(retry && *retry == 1); // Always a positive Papyrus int.
        CHECK(!watch.Acknowledge(*first, { 0x5986 }, 5.1));
        CHECK(watch.Acknowledge(*retry, { 0x5986 }, 5.1));
        CHECK(!watch.Begin(50.0) && watch.ReadInterval() == 2.0);
        CHECK(!watch.AcceptEvent(*first, { 0x59A9 }));
        CHECK(watch.AcceptEvent(*retry, { 0x59A9 }));
        CHECK(!watch.RepairActors({ { 0x59A9, FollowerState::Following } }, 50.0)); // Correct event binding.

        const FollowerMembers party{ { 0x5986, FollowerState::Following }, { 0x59A9, FollowerState::Waiting } };
        CHECK(watch.RepairActors(party, 50.1)); // The second member was already subscribed.
        CHECK(!watch.AcceptEvent(*retry, { 0x59A9 }));
        const auto repaired = watch.Begin(50.1);
        CHECK(repaired && *repaired != *retry && watch.Acknowledge(*repaired, {}, 50.2));
        CHECK(!watch.RepairActors({ { 0x5986, FollowerState::Following } }, 50.3)); // VM alias still catching up.
        CHECK(watch.RepairActors({ { 0x5986, FollowerState::Following } }, 52.2));
        const auto loading = watch.Begin(52.2);
        CHECK(loading);
        watch.Reset();
        CHECK(!watch.Acknowledge(*loading, { 0x5986 }, 52.3));
        const auto loaded = watch.Begin(52.3);
        CHECK(loaded && *loaded != *loading);
        CHECK(watch.Acknowledge(*loaded, { 0x59A9, 0x5986 }, 52.4));
        CHECK(!watch.RepairActors(party, 52.5));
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
            PresentationState ownership;
            CHECK(followers.Complete(*followers.Poll(10.0), FollowerMembers{ { actor, FollowerState::Following } }, 10.0));
            CHECK(ownership.BindCompanion(actor, true));
            std::uint32_t bits{};
            std::uint64_t epoch{};
            CHECK(ownership.TakeLoaded(actor, bits, epoch));
            CHECK(ownership.Publish(actor, 0x140, epoch));
            cleanup.Request(reason);

            // The actor remains owned while 3D restoration is pending. The
            // roster expires independently and does not authorize reacquisition.
            CHECK(recovery.Awaiting(14.0, true, false, followers.StateFor(actor, 14.0)));
            CHECK(!recovery.Awaiting(19.0, true, false, followers.StateFor(actor, 19.0)));
            cleanup.Request(CompanionReleaseReason::RosterUnavailable);
            CHECK(followers.StateFor(actor, 19.0) == FollowerState::Unavailable);
            CHECK(!ownership.ClearCompanion(actor, epoch));
            CHECK(ownership.Publish(actor, 0, epoch));
            CHECK(ownership.ClearCompanion(actor, epoch));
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

    TEST(TestAutomaticCompanionOwnershipSurvivesLoadUntilCleanup)
    {
        PresentationState state;
        CHECK(state.BindCompanion(0x5986, true));
        std::uint32_t bits{};
        std::uint64_t epoch{};
        CHECK(state.TakeLoaded(0x5986, bits, epoch));
        CHECK(state.Publish(0x5986, 0x140, epoch));
        const auto saved = state.Save();
        state.Load(saved);
        CHECK(state.Save().companions.at(0x5986).automatic);
        CHECK(!state.ClearCompanion(0x5986, epoch));
        CHECK(state.TakeLoaded(0x5986, bits, epoch));
        CHECK(bits == 0x140);
        CHECK(state.BindCompanion(0x59A9));
        CHECK(!state.ClearCompanion(0x5986, epoch));
        CHECK(state.Publish(0x5986, 0, epoch));
        CHECK(state.ClearCompanion(0x5986, epoch));
        CHECK(!state.Save().companions.contains(0x5986));
        CHECK(!state.Save().companions.at(0x59A9).automatic);
        CHECK(!state.BindCompanion(0x59A9, true));
    }

    TEST(TestPresentationOwnershipIsIndependentAcrossActorsAndLoads)
    {
        PresentationState store;
        constexpr std::uint32_t companion = 0x1234;
        std::uint32_t playerBits{}, companionBits{};
        std::uint64_t playerEpoch{}, companionEpoch{};
        CHECK(store.BindCompanion(companion));
        CHECK(!store.BindCompanion(0) && !store.BindCompanion(0x14));
        CHECK(store.TakeLoaded(0x14, playerBits, playerEpoch));
        CHECK(store.TakeLoaded(companion, companionBits, companionEpoch));
        CHECK(store.Publish(0x14, 3, playerEpoch));
        CHECK(store.Publish(companion, 40, companionEpoch));
        CHECK(store.Save().player == 3 && store.Save().companions.at(companion).bits == 40);
        CHECK(!store.ClearCompanion(companion, companionEpoch)); // Restoration still owed.
        std::uint64_t otherEpoch{};
        std::uint32_t otherBits{};
        CHECK(store.BindCompanion(0x5678, true));
        CHECK(store.TakeLoaded(0x5678, otherBits, otherEpoch));
        CHECK(store.Publish(0x5678, 0x140, otherEpoch));
        const auto saved = store.Save();
        store.Load(saved);
        CHECK(!store.Publish(0x5678, 0, otherEpoch));
        CHECK(store.TakeLoaded(0x5678, otherBits, otherEpoch) && otherBits == 0x140);
        CHECK(!store.Publish(0x14, 0, playerEpoch));
        CHECK(!store.Publish(companion, 0, companionEpoch));
        CHECK(store.TakeLoaded(0x14, playerBits, playerEpoch) && playerBits == 3);
        CHECK(!store.TakeLoaded(0x14, playerBits, playerEpoch));
        CHECK(store.TakeLoaded(companion, companionBits, companionEpoch) && companionBits == 40);
        CHECK(store.Publish(companion, 0, companionEpoch));
        CHECK(store.ClearCompanion(companion, companionEpoch));
        CHECK(!store.Publish(companion, 40, companionEpoch));
        CHECK(store.Save().companions.at(0x5678).bits == 0x140);
        CHECK(store.Save().player == 3);
        // A save with only a player record removes the companion without borrowing its bits.
        store.Load({ .player = 5 });
        CHECK(store.TakeLoaded(0x14, playerBits, playerEpoch) && playerBits == 5);
        CHECK(!store.TakeLoaded(companion, companionBits, companionEpoch));
        CHECK(store.Save().companions.empty());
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
    }

    // Notifications are the only uppercase FakeRuntime events. Automatic
    // fallbacks must stay silent.

    // Vanilla's actor-value decision is the only trigger. The committed state
    // is held until the motion commits; the final state is always vanilla's.
    TEST(TestAutomaticVanillaFlipTriggersRemovalAndEquip)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed, kNoDwell };
        VanillaPresentationObserver vanilla;

        CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::None);
        CHECK(vanilla.Intent() == TargetState::Sealed);
        protocol.Tick(Ctx(1.0));
        CHECK(!protocol.GetStatus().active && !protocol.GetStatus().pending);

        // Breathable air: vanilla hides the helmet.
        runtime.visualSealed = false;
        CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::Decision);
        CHECK(runtime.visualSealed);
        CHECK(vanilla.Intent() == TargetState::Unsealed);
        protocol.Tick(Ctx(1.1));
        auto status = protocol.GetStatus();
        CHECK(status.active.has_value());
        CHECK(status.active->target == TargetState::Unsealed);
        CHECK(status.active->kind == RequestKind::Automatic);
        CHECK(!status.active->instant);
        CHECK(runtime.visualSealed);
        // The running scene's cues own the actor value.
        CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::None);
        FinishActiveScene(protocol);
        status = protocol.GetStatus();
        CHECK(!status.active && status.stable == TargetState::Unsealed);
        CHECK(!runtime.visualSealed && runtime.stowedHelmetVisible);
        CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::None);

        // Far side of a load door: vanilla shows the helmet on exposure.
        runtime.visualSealed = true;
        CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::Decision);
        CHECK(!runtime.visualSealed);
        protocol.Tick(Ctx(3.0, true));
        status = protocol.GetStatus();
        CHECK(status.active.has_value());
        CHECK(status.active->target == TargetState::Sealed);
        CHECK(!status.active->instant);
        FinishActiveScene(protocol);
        status = protocol.GetStatus();
        CHECK(status.stable == TargetState::Sealed && runtime.visualSealed);
        CHECK(!runtime.stowedHelmetVisible);
        CHECK(status.automaticFallbacks == 0);
        CHECK(runtime.startedTransitions.size() == 2);
        CHECK(!Notified(runtime));
    }

    TEST(TestHelmetPreferenceSurvivesArrivalRoundTrip)
    {
        HelmetPresentation presentation;
        HelmetPresentation::Values actual{ true, false };
        presentation.Observe(actual);
        CHECK(!presentation.VanillaSealed(true));
        // Hold the helmet on indoors before the removal cue.
        actual = presentation.Present(true, true);
        CHECK(!actual.hideInBreathable && !actual.forceHide);
        presentation.Observe(actual);
        CHECK(!presentation.VanillaSealed(true));
        actual = presentation.Present(false, true);
        CHECK(actual.hideInBreathable && !actual.forceHide);
        CHECK(presentation.Snapshot() == 0);
        // Outside, preference stays ON but vanilla's decision is SEALED.
        presentation.Observe(actual);
        CHECK(presentation.VanillaSealed(false));
        actual = presentation.Present(false, false);
        CHECK(actual.hideInBreathable && actual.forceHide);
        presentation.Observe(actual);
        CHECK(presentation.VanillaSealed(false));
        actual = presentation.Present(true, false);
        CHECK(actual.hideInBreathable && !actual.forceHide);
        CHECK(presentation.Snapshot() == 0);
        presentation.Observe(actual);
        CHECK(!presentation.VanillaSealed(true)); // Arrival works again.
        // An unowned inventory preference change is respected.
        presentation.Observe({ false, false });
        CHECK(presentation.VanillaSealed(true));
    }

    TEST(TestCompanionSuitOwnershipAndInterruptedRestoration)
    {
        for (const bool originalSuit : { false, true }) {
            HelmetPresentation presentation;
            presentation.Observe({ true, false, originalSuit });
            const auto sealed = presentation.Present(true, true, true);
            CHECK(sealed.showSuit && !sealed.hideInBreathable && !sealed.forceHide);
            presentation.Observe(sealed);
            const auto stowed = presentation.Present(false, true, true);
            CHECK(stowed.showSuit && stowed.hideInBreathable);
            presentation.Observe(stowed);
            const auto before = presentation.Snapshot();
            const auto released = presentation.Present(false, true);
            CHECK(released.showSuit == originalSuit && presentation.Snapshot() == 0);
            const auto journal = HelmetPresentation::WriteSnapshot(before, presentation.Snapshot());
            // Saves on either side of the suit restoration must recover its
            // original value, independently from the player's six-bit record.
            for (const auto actual : { stowed, released }) {
                HelmetPresentation loaded;
                loaded.Restore(journal);
                loaded.Observe(actual);
                const auto restored = loaded.Present(false, true);
                CHECK(restored.showSuit == originalSuit && loaded.Snapshot() == 0);
            }
        }
        HelmetPresentation external;
        external.Observe({ false, false, false });
        const auto held = external.Present(true, true, true);
        external.Observe(held);
        CHECK(!external.SuitOverrideChanged(true));
        CHECK(external.SuitOverrideChanged(false));
        external.Observe({ false, false, false });
        CHECK(!external.Present(true, true).showSuit);
        CHECK(external.Snapshot() == 0);

        PresentationState store;
        std::uint32_t bits{};
        std::uint64_t epoch{};
        CHECK(store.BindCompanion(0x5986));
        CHECK(store.TakeLoaded(0x5986, bits, epoch));
        CHECK(store.Publish(0x5986, 0x140, epoch));
        CHECK(!store.Publish(0x14, 0x140, epoch));
        CHECK(!store.ClearCompanion(0x5986, epoch));
        store.Load(store.Save());
        CHECK(store.TakeLoaded(0x5986, bits, epoch) && bits == 0x140);
        CHECK(store.Publish(0x5986, 0, epoch));
        CHECK(store.ClearCompanion(0x5986, epoch));
    }

    TEST(TestCompanionSaveBetweenShipExitAndCleanupWrites)
    {
        constexpr std::uint32_t companion = 0x5986;
        // 8 preferences x 4 binary input choices x 4 write checkpoints x 2
        // loaded-cell policies. Flatten the complete product to 1,024 cases.
        for (unsigned scenario = 0; scenario < 1024; ++scenario) {
            const CaseContext caseContext{ "save interleaving " + std::to_string(scenario) };
            const HelmetPresentation::Values original{ (scenario & 1) != 0, (scenario & 2) != 0, (scenario & 4) != 0 };
            const bool sourceCanHide = (scenario & 8) != 0;
            const bool sourceSealed = (scenario & 16) != 0;
            const bool destinationCanHide = (scenario & 32) != 0;
            const bool releasing = (scenario & 64) != 0;
            const auto checkpoint = (scenario >> 7) & 3;
            const bool loadedCanHide = (scenario & 512) != 0;
            HelmetPresentation presentation;
            presentation.Observe(original);
            const auto before = presentation.Present(sourceSealed, sourceCanHide, true);
            presentation.Observe(before);
            const auto ownedBefore = presentation.Snapshot();
            const auto after = presentation.Present(releasing ? presentation.VanillaSealed(destinationCanHide) :
                !sourceSealed, destinationCanHide, !releasing);
            const auto journal = HelmetPresentation::WriteSnapshot(ownedBefore, presentation.Snapshot());
            // The native adapter writes preference, force-hide,
            // then show-suit. Save at every point in that sequence.
            const HelmetPresentation::Values stages[]{ before,
                { after.hideInBreathable, before.forceHide, before.showSuit },
                { after.hideInBreathable, after.forceHide, before.showSuit }, after };
            const auto actual = stages[checkpoint];
            PresentationState store;
            std::uint32_t bits{};
            std::uint64_t epoch{};
            CHECK(store.BindCompanion(companion, true));
            CHECK(store.TakeLoaded(companion, bits, epoch));
            CHECK(store.Publish(companion, journal, epoch));
            store.Load(store.Save());
            CHECK(!store.Publish(companion, 0, epoch)); // Outgoing session cannot erase the loaded debt.
            CHECK(!store.ClearCompanion(companion, epoch));
            CHECK(store.BindCompanion(0x59A9, true)); // Other actors can enroll during cleanup.
            CHECK(store.TakeLoaded(companion, bits, epoch));
            HelmetPresentation loaded;
            loaded.Restore(bits);
            loaded.Observe(actual);
            CHECK(loaded.VanillaSealed(loadedCanHide) == HelmetPresentation::Sealed(original, loadedCanHide));
            const auto restored = loaded.Present(loaded.VanillaSealed(loadedCanHide), loadedCanHide);
            CHECK(restored.hideInBreathable == original.hideInBreathable);
            CHECK(restored.forceHide == original.forceHide && restored.showSuit == original.showSuit);
            CHECK(loaded.Snapshot() == 0);
            CHECK(store.Publish(companion, loaded.Snapshot(), epoch));
            CHECK(store.ClearCompanion(companion, epoch));
            CHECK(store.BindCompanion(0x59A9, true));
        }
    }

    TEST(TestHelmetPresentationSaveAndExternalOwnership)
    {
        for (const bool canHide : { false, true }) {
            HelmetPresentation before;
            before.Observe({ true, false });
            const auto actual = before.Present(canHide, canHide);
            const auto snapshot = before.Snapshot();
            CHECK(snapshot != 0);
            HelmetPresentation after;
            after.Restore(snapshot);
            after.Observe(actual);
            CHECK(after.VanillaSealed(canHide) == !canHide);
            const auto released = after.Present(!canHide, canHide);
            CHECK(released.hideInBreathable && !released.forceHide);
            CHECK(after.Snapshot() == 0);
        }
        HelmetPresentation presentation;
        presentation.Observe({ false, true }); // Another owner hides the helmet.
        const auto sealed = presentation.Present(true, true);
        CHECK(sealed.forceHide); // Never clear another owner's force-hide.
        CHECK(!presentation.VanillaSealed(false));
        presentation.Restore(0); // A save without our record carries no old ownership.
        presentation.Observe({ false, false });
        CHECK(presentation.VanillaSealed(true));
        presentation.Present(false, false);
        presentation.Observe({ true, false }); // External writes supersede ours.
        CHECK(presentation.Snapshot() == 0);
        CHECK(!presentation.VanillaSealed(true));
    }

    TEST(TestSaveBetweenCosmeticWritesKeepsPreference)
    {
        HelmetPresentation before;
        before.Observe({ true, false });
        const auto openOutside = before.Present(false, false);
        const auto prior = before.Snapshot();
        const auto closedInside = before.Present(true, true);
        const auto journal = HelmetPresentation::WriteSnapshot(prior, before.Snapshot());
        for (const auto saved : { openOutside,
            HelmetPresentation::Values{closedInside.hideInBreathable, openOutside.forceHide},
            closedInside }) {
            HelmetPresentation loaded;
            loaded.Restore(journal);
            loaded.Observe(saved);
            CHECK(!loaded.VanillaSealed(true));
            const auto natural = loaded.Present(false, true);
            CHECK(natural.hideInBreathable && !natural.forceHide);
        }
    }

    TEST(TestArrivalPolicyIndependentOfPresentation)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed, kNoDwell };
        VanillaPresentationObserver observer;
        HelmetPresentation presentation;
        presentation.Observe({ true, false });
        double now = 0.0;
        for (const bool indoors : { true, false, true }) {
            const auto desired = presentation.VanillaSealed(indoors) ? TargetState::Sealed : TargetState::Unsealed;
            observer.Forget();
            CHECK(observer.Observe(protocol, runtime, desired) == VanillaEdge::Decision);
            auto actual = presentation.Present(IsSealed(protocol.GetStatus().stable), indoors);
            presentation.Observe(actual);
            CHECK(presentation.VanillaSealed(indoors) == !indoors);
            protocol.Tick(Ctx(now += 10.0, !indoors));
            CHECK(protocol.GetStatus().active.has_value());
            FinishActiveScene(protocol);
            actual = presentation.Present(IsSealed(desired), indoors);
            presentation.Observe(actual);
            CHECK(actual.hideInBreathable && !actual.forceHide);
            CHECK(protocol.GetStatus().stable == desired);
        }
        CHECK(runtime.startedTransitions.size() == 3);
    }

    TEST(TestDoorReturnCancelsDeferredAutomaticDecision)
    {
        for (const bool initiallySealed : { false, true }) {
            FakeRuntime runtime;
            Protocol protocol{ runtime, kNoDwell };
            const auto initial = initiallySealed ? TargetState::Sealed : TargetState::Unsealed;
            const auto other = initiallySealed ? TargetState::Unsealed : TargetState::Sealed;
            protocol.Reconcile(initial);
            VanillaPresentationObserver observer;
            observer.Observe(protocol, runtime, initial);
            observer.Observe(protocol, runtime, other);
            protocol.Tick(WithDeferral(Ctx(1.0), DeferralReason::Sprinting));
            CHECK(protocol.GetStatus().pending.has_value());
            observer.Forget();
            CHECK(observer.Observe(protocol, runtime, initial) == VanillaEdge::Decision);
            CHECK(!protocol.GetStatus().pending);
            protocol.Tick(Ctx(10.0));
            CHECK(!protocol.GetStatus().active && runtime.startedTransitions.empty());
            CHECK(protocol.GetStatus().automaticFallbacks == 0);
        }
    }

    TEST(TestConfirmedExposureSealSurvivesVanillaStayingUnsealed)
    {
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        VanillaPresentationObserver observer;
        observer.Observe(protocol, runtime, TargetState::Unsealed);
        protocol.SetEnvironment(EnvironmentClass::Exposed);
        protocol.Submit({ .target = TargetState::Sealed, .kind = RequestKind::Exposure });
        protocol.Tick(WithDeferral(Ctx(1.0, true), DeferralReason::Sprinting));
        // Vanilla still hides the helmet. That weaker decision cannot withdraw
        // the seal, and reports no edge while nothing changes.
        for (int frame = 0; frame < 2; ++frame) {
            CHECK(observer.Observe(protocol, runtime, TargetState::Unsealed) == VanillaEdge::None);
            const auto pending = protocol.GetStatus().pending;
            CHECK(pending && pending->kind == RequestKind::Exposure && protocol.GetStatus().desired == TargetState::Sealed);
        }
        protocol.Submit({ .target = TargetState::Unsealed, .kind = RequestKind::Automatic });
        CHECK(protocol.GetStatus().pending.has_value());
        // Once the exposure is gone, the same decision is an ordinary door return.
        protocol.SetEnvironment(EnvironmentClass::Breathable);
        CHECK(observer.Observe(protocol, runtime, TargetState::Unsealed) == VanillaEdge::Decision);
        CHECK(!protocol.GetStatus().pending && protocol.GetStatus().desired == TargetState::Unsealed);
        protocol.Tick(Ctx(10.0));
        CHECK(runtime.startedTransitions.empty() && protocol.GetStatus().stable == TargetState::Unsealed);
    }

    TEST(TestDoorTransitCannotExpirePendingRemoval)
    {
        {
            auto [runtime, protocol] = Rig{ TargetState::Sealed };
            VanillaPresentationObserver observer;
            observer.Observe(protocol, runtime, TargetState::Sealed);
            observer.Observe(protocol, runtime, TargetState::Unsealed);
            // The old indoor policy can persist throughout a ten-second fade.
            // Even an already-expired timeout cannot swap during transit.
            protocol.Tick(WithDeferral(Ctx(1.0), DeferralReason::WeaponDrawn));
            DoorTransit transit;
            transit.Begin(0x123, 1.1);
            for (const double time : { 1.1, 6.1, 11.0 }) {
                const bool waiting = transit.Waiting(0x123, time);
                CHECK(waiting);
                protocol.Tick(WithDeferral(Ctx(time), waiting ? DeferralReason::Loading : DeferralReason::None));
                CHECK(runtime.visualSealed);
                CHECK(protocol.GetStatus().pending.has_value());
                CHECK(protocol.GetStatus().automaticFallbacks == 0);
            }
            CHECK(!transit.Waiting(0x456, 11.1));
            observer.Forget();
            observer.Observe(protocol, runtime, TargetState::Sealed);
            protocol.Tick(WithDeferral(Ctx(11.1, true), DeferralReason::WeaponDrawn));
            protocol.Tick(Ctx(20.0, true));
            CHECK(runtime.visualSealed && !protocol.GetStatus().pending);
            CHECK(!protocol.GetStatus().active && runtime.startedTransitions.empty());
            CHECK(protocol.GetStatus().automaticFallbacks == 0);
        }
    }

    TEST(TestDoorTransitReleasesOnArrivalExpiryAndReset)
    {
        DoorTransit transit;
        transit.Begin(0, 0.0);
        CHECK(!transit.Waiting(0, 0.1));
        transit.Begin(0x123, 1.0);
        CHECK(transit.Waiting(0x123, 11.0));
        transit.Begin(0x123, 20.0); // A repeated activation cannot extend the hold.
        CHECK(transit.Waiting(0x123, 30.99));
        CHECK(!transit.Waiting(0x123, 31.0));
        transit.Begin(0x123, 40.0);
        CHECK(!transit.Waiting(0x456, 41.0));
        CHECK(!transit.Waiting(0x123, 42.0)); // Returning to the old cell stays clear.
        transit.Begin(0x123, 50.0);
        transit.Reset(); // Load, reconciliation, mode change, or manual cancellation.
        CHECK(!transit.Waiting(0x123, 51.0));
    }

    TEST(TestDeferralTimeoutRestartsAfterTransit)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed };
        protocol.Submit(Request{ .target = TargetState::Unsealed });
        protocol.Tick(WithDeferral(Ctx(1.0), DeferralReason::WeaponDrawn));
        protocol.Tick(WithDeferral(Ctx(2.0), DeferralReason::Loading));
        protocol.Tick(WithDeferral(Ctx(12.0), DeferralReason::Loading));
        CHECK(runtime.visualSealed && protocol.GetStatus().automaticFallbacks == 0);
        // A cancelled fade / same breathable destination must still time out,
        // but only after five seconds of usable destination observations.
        protocol.Tick(WithDeferral(Ctx(13.0), DeferralReason::WeaponDrawn));
        protocol.Tick(WithDeferral(Ctx(17.99), DeferralReason::WeaponDrawn));
        CHECK(runtime.visualSealed && protocol.GetStatus().pending);
        protocol.Tick(WithDeferral(Ctx(18.0), DeferralReason::WeaponDrawn));
        CHECK(!runtime.visualSealed && !protocol.GetStatus().pending);
        CHECK(protocol.GetStatus().automaticFallbacks == 1);
        CHECK(runtime.startedTransitions.empty());
    }

    // Automatic mode mirrors vanilla's exposure rule as ordinary automatic
    // motion: it animates, defers, and only then swaps instantly.
    TEST(TestAutomaticExposureSealIsAnimatedAndDeferrable)
    {
        const Request exposure{
            .target = TargetState::Sealed,
            .kind = RequestKind::Exposure
        };
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed };
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            CHECK(protocol.GetStatus().manualOverride == TargetState::Unsealed);
            protocol.Submit(exposure);
            CHECK(!protocol.GetStatus().manualOverride);
            protocol.Tick(Ctx(1.0, true));
            const auto status = protocol.GetStatus();
            CHECK(status.active.has_value());
            CHECK(!status.active->instant);
        }
        {
            auto [runtime, protocol] = Rig{ TargetState::Unsealed, ProtocolConfig{ .deferralTimeoutSeconds = 2.0 } };
            protocol.Submit(exposure);
            protocol.Tick(WithDeferral(Ctx(1.0, true), DeferralReason::Sprinting));
            protocol.Tick(WithDeferral(Ctx(2.9, true), DeferralReason::Sprinting));
            CHECK(!runtime.visualSealed && protocol.GetStatus().pending);
            protocol.Tick(WithDeferral(Ctx(3.0, true), DeferralReason::Sprinting));
            const auto status = protocol.GetStatus();
            CHECK(status.stable == TargetState::Sealed && runtime.visualSealed);
            CHECK(status.automaticFallbacks == 1);
            CHECK(runtime.startedTransitions.empty());
        }
    }

    // Every DESIGN.md deferral holds automatic motion in both directions and
    // releases it, still animated, once the window is clean.
    TEST(TestAutomaticMotionWaitsOutEachDeferral)
    {
        constexpr std::array reasons{
            DeferralReason::Combat, DeferralReason::WeaponDrawn,
            DeferralReason::Sprinting, DeferralReason::Airborne,
            DeferralReason::Swimming, DeferralReason::Menu,
            DeferralReason::Loading, DeferralReason::Dialogue,
            DeferralReason::Furniture, DeferralReason::ScriptedScene,
            DeferralReason::ExternalScene
        };
        // None and the permanent NoFittedProfile are covered separately.
        static_assert(reasons.size() + 2 ==
            static_cast<std::size_t>(DeferralReason::Count));

        for (const auto reason : reasons) {
            CHECK(!IsPermanentDeferral(reason));
            for (const bool removal : { true, false }) {
                FakeRuntime runtime;
                runtime.visualSealed = removal;
                Protocol protocol{ runtime, kNoDwell };
                protocol.Reconcile(removal ? TargetState::Sealed : TargetState::Unsealed);
                VanillaPresentationObserver vanilla;
                CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::None);

                runtime.visualSealed = !removal;
                CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::Decision);
                protocol.Tick(WithDeferral(Ctx(1.0), reason));
                protocol.Tick(WithDeferral(Ctx(5.9), reason));
                auto status = protocol.GetStatus();
                CHECK(!status.active && status.pending.has_value());
                CHECK(runtime.visualSealed == removal);
                CHECK(runtime.startedTransitions.empty());

                protocol.Tick(Ctx(5.95));
                status = protocol.GetStatus();
                CHECK(status.active.has_value());
                CHECK(status.active->target ==
                    (removal ? TargetState::Unsealed : TargetState::Sealed));
                CHECK(!status.active->instant);
                CHECK(status.automaticFallbacks == 0);
            }
        }

        // Availability blockers shared with interruption map onto the list.
        CHECK(DeferralFromInterrupt(InterruptReason::Combat) == DeferralReason::Combat);
        CHECK(DeferralFromInterrupt(InterruptReason::WeaponDrawn) == DeferralReason::WeaponDrawn);
        CHECK(DeferralFromInterrupt(InterruptReason::Menu) == DeferralReason::Menu);
        CHECK(DeferralFromInterrupt(InterruptReason::Dialogue) == DeferralReason::Dialogue);
        CHECK(DeferralFromInterrupt(InterruptReason::Furniture) == DeferralReason::Furniture);
        CHECK(DeferralFromInterrupt(InterruptReason::ExternalScene) == DeferralReason::ExternalScene);
        CHECK(DeferralFromInterrupt(InterruptReason::Loading) == DeferralReason::Loading);

        // The player's own toggle is never deferred.
        {
            auto [runtime, protocol] = Rig{ TargetState::Sealed };
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
            protocol.Tick(WithDeferral(Ctx(1.0), DeferralReason::Sprinting));
            CHECK(protocol.GetStatus().active.has_value());
        }
        // An Instant automatic style has nothing to wait for.
        {
            auto [runtime, protocol] = Rig{ TargetState::Sealed, kNoDwell };
            protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Automatic, true));
            protocol.Tick(WithDeferral(Ctx(1.0), DeferralReason::Combat));
            const auto status = protocol.GetStatus();
            CHECK(status.stable == TargetState::Unsealed && !runtime.visualSealed);
            CHECK(runtime.startedTransitions.empty());
            CHECK(status.automaticFallbacks == 0);
        }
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

    TEST(TestIntegratedStarbornSuitYieldsToVanillaAcrossHelmetChanges)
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
        VanillaPresentationObserver observer;
        CHECK(observer.Observe(protocol, runtime, TargetState::Sealed) == VanillaEdge::None);
        for (auto kind : { RequestKind::Manual, RequestKind::Automatic, RequestKind::Exposure })
            protocol.Submit(RequestFor(TargetState::Sealed, kind, true));
        protocol.SealForCockpitDeparture();
        CHECK(!protocol.ToggleHelmetHold());
        protocol.Tick(Ctx(50.0, true));
        CHECK(!protocol.GetStatus().pending && !protocol.GetStatus().active);
        CHECK(runtime.events.empty());

        runtime.excluded = false;
        protocol.Reconcile(TargetState::Sealed);
        protocol.Submit(RequestFor(TargetState::Unsealed, RequestKind::Manual));
        protocol.Tick(Ctx(51.0));
        CHECK(protocol.GetStatus().active);
    }

    TEST(TestStarbornOptOutReleasesSavedHelmetAndSuitOverrides)
    {
        HelmetPresentation before;
        const HelmetPresentation::Values baseline{ false, false, false };
        before.Observe(baseline);
        const auto written = before.Present(false, false, true);
        CHECK(written.forceHide && written.showSuit);

        HelmetPresentation loaded;
        loaded.Restore(before.Snapshot());
        loaded.Observe(written);
        CHECK(loaded.Release() == baseline);
        CHECK(loaded.Snapshot() == 0);
        const HelmetPresentation::Values newUserSettings{ true, true, true };
        loaded.Observe(newUserSettings);
        CHECK(loaded.Release() == newUserSettings);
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
                std::vector<int> attachments, cues;
                for (const auto& action : stage.value("action", nlohmann::json::array())) {
                    if (action.at("type") != "osf.prop.attach") continue;
                    CHECK(action.at("prop") == "helmet");
                    for (const auto key : { "source", "node", "attachmentNode", "position", "rotation", "scale", "use" })
                        CHECK(!action.contains(key));
                    attachments.push_back(action.at("atFrame").get<int>());
                }
                for (const auto& cue : stage.value("cue", nlohmann::json::array())) {
                    if (cue.at("id") == "suitprotocol.helmet.apply_appearance") cues.push_back(cue.at("atFrame").get<int>());
                }
                CHECK(attachments == cues); // Includes same-object reattachments at stage boundaries.
            }
        }
        for (const auto& fit : HelmetModelFits()) {
            const auto fitted = AlignHelmetPlacement(ProxyAttachment{}, &fit);
            CHECK(fitted.rotation == fit.rotation);
            CHECK(fitted.translation == fit.translation);
            CHECK(fitted.scale == 1.0F);
        }
    }

    // Waiting cannot fit a helmet, so an unfitted one swaps instantly at once.
    TEST(TestAutomaticWithoutFittedProfileUsesInstantSwap)
    {
        CHECK(!HasFittedProfile(nullptr));
        CHECK(HasFittedProfile(nullptr, true));
        HelmetProfile fitted;
        CHECK(HasFittedProfile(&fitted));
        HelmetProfile unsupported;
        unsupported.kind = HelmetProfileKind::Unsupported;
        CHECK(!HasFittedProfile(&unsupported));
        CHECK(!HasFittedProfile(&unsupported, true));
        CHECK(IsPermanentDeferral(DeferralReason::NoFittedProfile));

        for (const bool removal : { true, false }) {
            FakeRuntime runtime;
            runtime.visualSealed = removal;
            Protocol protocol{ runtime, kNoDwell };
            protocol.Reconcile(removal ? TargetState::Sealed : TargetState::Unsealed);
            VanillaPresentationObserver vanilla;
            ObserveVanilla(vanilla, protocol, runtime);
            runtime.visualSealed = !removal;
            CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::Decision);
            protocol.Tick(WithDeferral(Ctx(1.0), DeferralReason::NoFittedProfile));

            const auto status = protocol.GetStatus();
            const auto target = removal ? TargetState::Unsealed : TargetState::Sealed;
            CHECK(!status.active && !status.pending);
            CHECK(status.stable == target);
            CHECK(runtime.visualSealed == !removal);
            CHECK(runtime.stowedHelmetVisible == removal);
            CHECK(status.automaticFallbacks == 1);
            CHECK(runtime.startedTransitions.empty());
            CHECK(!Notified(runtime));
            CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::None);
        }
    }

    // A deferral that outlasts the timeout yields to the silent instant swap;
    // vanilla reasserting its decision does not restart the clock.
    TEST(TestAutomaticDeferralTimeoutFallsBackToInstantSwap)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed, ProtocolConfig{
            .safeDwellSeconds = 0.0, .deferralTimeoutSeconds = 5.0 } };
        VanillaPresentationObserver vanilla;
        ObserveVanilla(vanilla, protocol, runtime);

        runtime.visualSealed = false;
        CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::Decision);
        protocol.Tick(WithDeferral(Ctx(10.0), DeferralReason::Sprinting));
        runtime.visualSealed = false;
        CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::Reasserted);
        CHECK(runtime.visualSealed);
        protocol.Tick(WithDeferral(Ctx(12.0), DeferralReason::Airborne));
        protocol.Tick(WithDeferral(Ctx(14.9), DeferralReason::Combat));
        CHECK(protocol.GetStatus().pending.has_value());
        CHECK(runtime.visualSealed);

        protocol.Tick(WithDeferral(Ctx(15.0), DeferralReason::Combat));
        auto status = protocol.GetStatus();
        CHECK(!status.active && !status.pending);
        CHECK(status.stable == TargetState::Unsealed);
        CHECK(!runtime.visualSealed && runtime.stowedHelmetVisible);
        CHECK(status.automaticFallbacks == 1);
        CHECK(runtime.startedTransitions.empty());
        CHECK(!Notified(runtime));
        CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::None);

        // The equip direction times out the same way.
        runtime.visualSealed = true;
        CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::Decision);
        protocol.Tick(WithDeferral(Ctx(20.0), DeferralReason::Dialogue));
        protocol.Tick(WithDeferral(Ctx(25.0), DeferralReason::Dialogue));
        status = protocol.GetStatus();
        CHECK(status.stable == TargetState::Sealed && runtime.visualSealed);
        CHECK(status.automaticFallbacks == 2);
        CHECK(runtime.startedTransitions.empty());

        // The fallback never unseals without a confirmed breathable reading.
        {
            FakeRuntime unknown;
            unknown.visualSealed = true;
            Protocol guarded{ unknown, ProtocolConfig{
                .safeDwellSeconds = 0.0, .deferralTimeoutSeconds = 1.0 } };
            guarded.Reconcile(TargetState::Sealed);
            guarded.Submit(RequestFor(TargetState::Unsealed, RequestKind::Automatic));
            guarded.Tick(WithDeferral(UnknownCtx(1.0), DeferralReason::Sprinting));
            guarded.Tick(WithDeferral(UnknownCtx(10.0), DeferralReason::Sprinting));
            CHECK(unknown.visualSealed);
            CHECK(guarded.GetStatus().stable == TargetState::Sealed);
            CHECK(guarded.GetStatus().automaticFallbacks == 0);
        }
    }

    // Failed or unavailable automatic motion never leaves a half state and
    // never disagrees with vanilla: it performs vanilla's instant swap, silently.
    // Manual unseal failures keep their refusal (TestFailedUnsealKeepsHelmetOnHead).
    TEST(TestAutomaticFailuresUseInstantSwap)
    {
        const Request removal{
            .target = TargetState::Unsealed,
            .kind = RequestKind::Automatic
        };
        for (const int failure : { 0, 1, 2 }) {
            FakeRuntime runtime;
            runtime.visualSealed = true;
            runtime.failStart = failure == 0;
            Protocol protocol{ runtime, kNoDwell };
            protocol.Reconcile(TargetState::Sealed);
            protocol.Submit(removal);
            protocol.Tick(Context{ .nowSeconds = 1.0, .environment = EnvironmentClass::Breathable, .playerStable = true, .animationAvailable = failure != 1 });
            if (failure == 2) {
                const auto handle = protocol.GetStatus().sceneHandle;
                CHECK(handle != 0);
                protocol.OnSceneEnd(handle, false);
            }
            const auto status = protocol.GetStatus();
            CHECK(!status.active && !status.pending);
            CHECK(status.stable == TargetState::Unsealed && !runtime.visualSealed);
            CHECK(runtime.stowedHelmetVisible);
            CHECK(status.automaticFallbacks == 1);
            CHECK(!Notified(runtime));
        }

        // A failed automatic equip lands sealed as well.
        auto [runtime, protocol] = Rig{ TargetState::Unsealed };
        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Automatic));
        protocol.Tick(Ctx(1.0));
        protocol.OnSceneEnd(protocol.GetStatus().sceneHandle, false);
        CHECK(protocol.GetStatus().stable == TargetState::Sealed && runtime.visualSealed);
        CHECK(protocol.GetStatus().automaticFallbacks == 1);
    }

    // The toggle remains an override while Automatic is active: it
    // countermands running motion, cancels deferred motion, and survives
    // vanilla reasserting the overridden decision until vanilla decides anew.
    TEST(TestManualOverrideWhileAutomaticIsActive)
    {
        auto [runtime, protocol] = Rig{ TargetState::Sealed, kNoDwell };
        VanillaPresentationObserver vanilla;
        CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::None);

        runtime.visualSealed = false;
        CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::Decision);
        protocol.Tick(Ctx(1.0));
        auto status = protocol.GetStatus();
        CHECK(status.active && status.active->target == TargetState::Unsealed);

        // Countermand before the commit restores the helmet and holds it.
        protocol.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
        status = protocol.GetStatus();
        CHECK(!status.active);
        CHECK(status.stable == TargetState::Sealed && runtime.visualSealed);
        CHECK(status.manualOverride == TargetState::Sealed);
        CHECK(vanilla.Observe(protocol, runtime,
            TargetState::Unsealed) == VanillaEdge::Reasserted);

        // Vanilla reasserting the overridden decision is held off.
        runtime.visualSealed = false;
        CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::Reasserted);
        CHECK(runtime.visualSealed);
        protocol.Tick(Ctx(2.0));
        status = protocol.GetStatus();
        CHECK(!status.active && !status.pending);
        CHECK(status.manualOverride == TargetState::Sealed);

        // After an area change vanilla's next decision supersedes the override.
        vanilla.Forget();
        runtime.visualSealed = false;
        CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::Decision);
        CHECK(!protocol.GetStatus().manualOverride);
        protocol.Tick(Ctx(3.0));
        status = protocol.GetStatus();
        CHECK(status.active && status.active->target == TargetState::Unsealed);
        FinishActiveScene(protocol);
        CHECK(protocol.GetStatus().stable == TargetState::Unsealed);

        // A press while automatic motion is still deferred wins at once and
        // cancels it; no timeout fallback follows.
        FakeRuntime deferredRuntime;
        deferredRuntime.visualSealed = true;
        Protocol deferred{ deferredRuntime, kNoDwell };
        deferred.Reconcile(TargetState::Sealed);
        VanillaPresentationObserver deferredVanilla;
        ObserveVanilla(deferredVanilla, deferred, deferredRuntime);
        deferredRuntime.visualSealed = false;
        CHECK(ObserveVanilla(deferredVanilla, deferred, deferredRuntime) ==
            VanillaEdge::Decision);
        deferred.Tick(WithDeferral(Ctx(1.0), DeferralReason::Sprinting));
        CHECK(deferred.GetStatus().pending.has_value());
        deferred.Submit(RequestFor(TargetState::Sealed, RequestKind::Manual));
        status = deferred.GetStatus();
        CHECK(!status.pending && !status.active);
        CHECK(status.manualOverride == TargetState::Sealed);
        deferred.Tick(WithDeferral(Ctx(10.0), DeferralReason::Sprinting));
        CHECK(deferredRuntime.visualSealed);
        CHECK(deferred.GetStatus().automaticFallbacks == 0);
    }

    TEST(TestHelmetPolicyIdleDeadlinesAndInvalidation)
    {
        HelmetPolicyCadence cadence;
        CHECK(cadence.Due(0.0, true));
        cadence.Sampled(1.0);
        CHECK(!cadence.Due(1.049, false));
        CHECK(cadence.Due(1.05, false));
        CHECK(!cadence.Due(1.199, true));
        CHECK(cadence.Due(1.2, true));
        CHECK(cadence.Due(120.0, true));
        cadence.Sampled(120.0);
        cadence.Invalidate();
        CHECK(cadence.Due(120.0, true));
    }

    TEST(TestMotionKeepsEnvironmentProbeDeadlineUnlessEvidenceChanges)
    {
        HelmetPolicyCadence evidence;
        evidence.Sampled(10.0);
        CHECK(!evidence.NeedsEnvironmentProbe(10.01, true, false, EnvironmentSampling::Motion));
        CHECK(evidence.NeedsEnvironmentProbe(10.01, true, true, EnvironmentSampling::Idle));
        CHECK(evidence.NeedsEnvironmentProbe(10.01, true, false, EnvironmentSampling::Immediate));
        CHECK(evidence.NeedsEnvironmentProbe(10.05, false, false, EnvironmentSampling::Motion));
        CHECK(evidence.NeedsEnvironmentProbe(10.20, true, false, EnvironmentSampling::Motion));
        evidence.Invalidate();
        CHECK(evidence.NeedsEnvironmentProbe(10.01, true, false, EnvironmentSampling::Motion));
    }

    TEST(TestHelmetPolicySamplesWhileTransitionOrHoldCanWrite)
    {
        Status status;
        CHECK(HelmetPolicyCadence::NeedsFreshPolicy(status));
        status.phase = Phase::Sealed;
        CHECK(!HelmetPolicyCadence::NeedsFreshPolicy(status));
        status.pending.emplace();
        CHECK(HelmetPolicyCadence::NeedsFreshPolicy(status));
        status.pending.reset();
        status.active.emplace();
        CHECK(HelmetPolicyCadence::NeedsFreshPolicy(status));
        status.active.reset();
        status.helmetHoldSceneHandle = 7;
        CHECK(HelmetPolicyCadence::NeedsFreshPolicy(status));
    }

    // Sprinting and airborne movement come from position deltas in meters.
    TEST(TestMotionDeferralTrackerClassifiesMovement)
    {
        MotionDeferralTracker tracker;
        std::array<float, 3> position{ 0.0F, 0.0F, 0.0F };
        double now = 0.0;
        const auto move = [&](double seconds, float horizontal,
            float vertical, std::uint32_t cell = 1) {
            const int frames = static_cast<int>(seconds * 60.0);
            for (int i = 0; i < frames; ++i) {
                now += 1.0 / 60.0;
                position[0] += horizontal / 60.0F;
                position[2] += vertical / 60.0F;
                tracker.Observe(now, position, cell);
            }
        };

        move(1.0, 2.0F, 0.0F);
        CHECK(tracker.Deferral(now) == DeferralReason::None);
        CHECK(std::fabs(tracker.HorizontalSpeed() - 2.0) < 0.15);

        // Running down a ship ramp is not a deferral.
        move(1.0, 4.5F, -1.5F);
        CHECK(tracker.Deferral(now) == DeferralReason::None);

        move(1.0, 8.0F, 0.0F);
        CHECK(tracker.Deferral(now) == DeferralReason::Sprinting);
        move(0.3, 0.0F, 0.0F);
        CHECK(tracker.Deferral(now) == DeferralReason::Sprinting);
        move(0.5, 0.0F, 0.0F);
        CHECK(tracker.Deferral(now) == DeferralReason::None);

        // Jump or jetpack boost, then landing.
        move(0.4, 1.0F, 4.0F);
        CHECK(tracker.Deferral(now) == DeferralReason::Airborne);
        move(0.4, 1.0F, -4.0F);
        CHECK(tracker.Deferral(now) == DeferralReason::Airborne);
        move(1.0, 0.0F, 0.0F);
        CHECK(tracker.Deferral(now) == DeferralReason::None);

        // Warps, cell changes, and stalled frames are not movement.
        position[0] += 500.0F;
        move(0.3, 0.0F, 0.0F);
        CHECK(tracker.Deferral(now) == DeferralReason::None);
        position[0] += 3.0F;
        move(0.3, 0.0F, 0.0F, 2);
        CHECK(tracker.Deferral(now) == DeferralReason::None);
        now += 2.0;
        position[0] += 30.0F;
        tracker.Observe(now, position, 2);
        move(0.3, 0.0F, 0.0F, 2);
        CHECK(tracker.Deferral(now) == DeferralReason::None);

        move(1.0, 8.0F, 0.0F, 2);
        CHECK(tracker.Deferral(now) == DeferralReason::Sprinting);
        tracker.Reset();
        CHECK(tracker.Deferral(now) == DeferralReason::None);
        CHECK(tracker.HorizontalSpeed() == 0.0);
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
