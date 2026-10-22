#include "Core/Protocol.h"
#include "Core/DoorTransit.h"
#include "Core/DepartureIntent.h"
#include "Core/AirlockCycle.h"
#include "Core/CockpitDeparture.h"
#include "Core/HairGeometryNames.h"
#include "Core/EnvironmentClassifier.h"
#include "Core/EnvironmentEvidenceTracker.h"
#include "Core/HelmetProfiles.h"
#include "Core/HelmetModelFits.h"
#include "Core/HelmetPresentation.h"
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

#include <Windows.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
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
        bool visualSealed{};
        std::int32_t nextHandle{ 100 };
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
            if (failStart) {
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

    // Deliberately NOT fatal. std::exit on the first failure meant one broken
    // assertion hid every later test in the file -- the schema/default parity
    // guards sit at the very end and never ran while an unrelated helmet-profile
    // check was red. A failing CHECK aborts its own test and the run still
    // exits nonzero, but the remaining tests report.
    int g_failures{};

    struct TestAborted
    {};

    [[noreturn]] void Fail(const char* expression, int line)
    {
        std::cerr << "FAIL line " << line << ": " << expression << '\n';
        ++g_failures;
        throw TestAborted{};
    }

#define CHECK(expr) do { if (!(expr)) Fail(#expr, __LINE__); } while (false)

    template <class Fn>
    void Run(const char* name, Fn test)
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

    // The test binary may be run from the project root or from its build output
    // directory, so locate the tree by the only file guaranteed to sit at its top.
    std::filesystem::path FindProjectRoot()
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

    // Returns every number assigned to a top-level Python constant, so that both
    // scalars and tuples are handled by one reader.
    std::vector<double> PythonConstant(const std::string& source, std::string_view name)
    {
        std::vector<double> values;

        std::size_t at = 0;
        while (true) {
            at = source.find(name, at);
            if (at == std::string::npos) {
                return values;
            }
            const auto after = at + name.size();
            const bool ownsLine = at == 0 || source[at - 1] == '\n';
            if (ownsLine && after < source.size() && source[after] == ' ') {
                break;
            }
            at = after;
        }

        auto end = source.find('\n', at);
        if (end == std::string::npos) {
            end = source.size();
        }
        const auto assignment = source.find('=', at);
        if (assignment == std::string::npos || assignment > end) {
            return values;
        }

        for (auto i = assignment + 1; i < end;) {
            const auto character = static_cast<unsigned char>(source[i]);
            const bool signedNumber =
                (character == '-' || character == '+' || character == '.') && i + 1 < end &&
                std::isdigit(static_cast<unsigned char>(source[i + 1])) != 0;
            if (std::isdigit(character) != 0 || signedNumber) {
                const char* begin = source.c_str() + i;
                char*       stop = nullptr;
                values.push_back(std::strtod(begin, &stop));
                i += static_cast<std::size_t>(stop - begin);
            } else {
                ++i;
            }
        }
        return values;
    }

    // The authoring script stores degrees and meters as decimal text, so compare
    // against the runtime floats with a tolerance rather than for equality.
    bool Matches(const std::vector<double>& values, const std::array<float, 3>& expected)
    {
        if (values.size() != expected.size()) {
            return false;
        }
        for (std::size_t i = 0; i < expected.size(); ++i) {
            if (std::fabs(values[i] - static_cast<double>(expected[i])) > 1e-4) {
                return false;
            }
        }
        return true;
    }

    bool Matches(const std::vector<double>& values, float expected)
    {
        return values.size() == 1 &&
               std::fabs(values[0] - static_cast<double>(expected)) <= 1e-4;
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

    void TestCriticalSealIsImmediateWhenUnstable()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::UnsafeEnvironment,
            .priority = Priority::Critical,
            .style = AnimationStyle::Full
        });
        protocol.Tick(Ctx(1.0, true, false));
        CHECK(protocol.GetStatus().stable == TargetState::Sealed);
        CHECK(runtime.visualSealed);
        CHECK(!runtime.stowedHelmetVisible);
        CHECK(!protocol.GetStatus().active);
    }

    void TestLowerPrioritySealCannotDowngradePendingCriticalSeal()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::UnsafeEnvironment,
            .priority = Priority::Critical,
            .style = AnimationStyle::Quick
        });
        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::Combat,
            .priority = Priority::MediumHigh,
            .style = AnimationStyle::Full
        });

        const auto pending = protocol.GetStatus().pending;
        CHECK(pending.has_value());
        CHECK(pending->priority == Priority::Critical);
        CHECK(pending->reason == RequestReason::UnsafeEnvironment);

        protocol.Tick(Ctx(1.0, true));
        CHECK(protocol.GetStatus().stable == TargetState::Sealed);
        CHECK(std::find(runtime.events.begin(), runtime.events.end(), "start:seal") ==
            runtime.events.end());
    }

    void TestCriticalSealPreemptsActiveUnseal()
    {
        FakeRuntime runtime;
        runtime.visualSealed = true;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Sealed);
        protocol.Submit(Request{
            .target = TargetState::Unsealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Full
        });
        protocol.Tick(Ctx(1.0));
        CHECK(protocol.GetStatus().active);

        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::UnsafeEnvironment,
            .priority = Priority::Critical,
            .style = AnimationStyle::Quick
        });

        const auto status = protocol.GetStatus();
        CHECK(!status.active);
        CHECK(!status.pending);
        CHECK(status.stable == TargetState::Sealed);
        CHECK(runtime.visualSealed);
    }

    void TestCriticalSealAcceleratesActiveSeal()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Full
        });
        protocol.Tick(Ctx(1.0));
        CHECK(protocol.GetStatus().active);

        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::UnsafeEnvironment,
            .priority = Priority::Critical,
            .style = AnimationStyle::Quick
        });

        const auto status = protocol.GetStatus();
        CHECK(!status.active);
        CHECK(status.stable == TargetState::Sealed);
        CHECK(runtime.visualSealed);
    }

    void TestAutomaticUnsealWaitsForDwell()
    {
        FakeRuntime runtime;
        runtime.visualSealed = true;
        Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 1.5 } };
        protocol.Reconcile(TargetState::Sealed);
        protocol.Submit(Request{
            .target = TargetState::Unsealed,
            .reason = RequestReason::AutomaticSafeArea,
            .priority = Priority::Low,
            .style = AnimationStyle::Full
        });
        protocol.Tick(Ctx(10.0));
        CHECK(!protocol.GetStatus().active);
        protocol.Tick(Ctx(11.4));
        CHECK(!protocol.GetStatus().active);
        protocol.Tick(Ctx(11.6));
        CHECK(protocol.GetStatus().active);
        CHECK(protocol.GetStatus().phase == Phase::Unsealing);
    }

    void TestCockpitDepartureRequiresFreshExposure()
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

    void TestCompanionCockpitArrivalRequiresSharedCabinAndExposure()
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

    void TestCompanionCockpitArrivalWaitsForFreshRoster()
    {
        enum class Delay { BeforeDrain, AfterArm, Loading };
        for (const auto delay : { Delay::BeforeDrain, Delay::AfterArm, Delay::Loading }) {
            FollowerDiscovery followers;
            constexpr std::uint32_t companion = 0x5986;
            CHECK(followers.Complete(*followers.Poll(10.0), companion, FollowerState::Following, 10.0));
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
            CHECK(followers.AwaitingRoster(13.2, true, delay == Delay::Loading));
            CHECK(followers.StateFor(companion, 13.2) == FollowerState::Unavailable);
            CHECK(!arrival.Consume(0, EnvironmentClass::Unknown, 13.2, followers.StateFor(companion, 13.2)));
            CHECK(!arrival.Consume(4, EnvironmentClass::Exposed, 13.3, followers.StateFor(companion, 13.3)));
            CHECK(followers.Complete(*followers.Poll(13.4), companion, FollowerState::Following, 13.5));
            CHECK(!followers.AwaitingRoster(13.5, true, false));

            FakeRuntime runtime;
            Protocol protocol{ runtime };
            protocol.Reconcile(TargetState::Unsealed);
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

    void TestDelayedCompanionArrivalRejectsChangedSelection()
    {
        for (const auto state : { FollowerState::Waiting, FollowerState::None, FollowerState::Following }) {
            FollowerDiscovery followers;
            constexpr std::uint32_t companion = 0x5986;
            CHECK(followers.Complete(*followers.Poll(10.0), companion, FollowerState::Following, 10.0));
            CompanionCockpitArrival arrival;
            arrival.Arm(1, 1, true, 10.2);
            CHECK(!arrival.Consume(0, EnvironmentClass::Unknown, 13.2, followers.StateFor(companion, 13.2)));
            const auto selected = state == FollowerState::Following ? 0x59A9U : state == FollowerState::Waiting ? companion : 0U;
            CHECK(followers.Complete(*followers.Poll(13.3), selected, state, 13.4));
            CHECK(followers.StateFor(companion, 13.4) != FollowerState::Following);
            CHECK(!arrival.Consume(4, EnvironmentClass::Exposed, 13.4, followers.StateFor(companion, 13.4)));
            // Resuming the old follower cannot revive an exit already withdrawn
            // by a confirmed wait, dismissal or different selected companion.
            CHECK(followers.Complete(*followers.Poll(14.4), companion, FollowerState::Following, 14.5));
            CHECK(!arrival.Consume(4, EnvironmentClass::Exposed, 14.5, followers.StateFor(companion, 14.5)));
        }
    }

    void TestDelayedCompanionArrivalCannotExtendDeadlineOrCrossReset()
    {
        for (const bool reset : { false, true }) {
            FollowerDiscovery followers;
            constexpr std::uint32_t companion = 0x5986;
            CHECK(followers.Complete(*followers.Poll(10.0), companion, FollowerState::Following, 10.0));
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
            CHECK(followers.Complete(*followers.Poll(refreshedAt), companion, FollowerState::Following, refreshedAt));
            CHECK(!arrival.Consume(4, EnvironmentClass::Exposed, refreshedAt, followers.StateFor(companion, refreshedAt)));
        }
    }

    void TestDelayedCompanionArrivalStillRequiresExposedDestination()
    {
        FollowerDiscovery followers;
        constexpr std::uint32_t companion = 0x5986;
        CHECK(followers.Complete(*followers.Poll(10.0), companion, FollowerState::Following, 10.0));
        CompanionCockpitArrival arrival;
        arrival.Arm(1, 1, true, 10.2);
        CHECK(!arrival.Consume(0, EnvironmentClass::Unknown, 13.2, followers.StateFor(companion, 13.2)));
        CHECK(followers.Complete(*followers.Poll(13.3), companion, FollowerState::Following, 13.4));
        const auto following = followers.StateFor(companion, 13.4);
        CHECK(!arrival.Consume(1, EnvironmentClass::Exposed, 13.4, following)); // Stayed in cabin.
        CHECK(!arrival.Consume(4, EnvironmentClass::Unknown, 13.5, following)); // Destination not classified yet.
        CHECK(!arrival.Consume(4, EnvironmentClass::Breathable, 13.6, following)); // Safe exit consumes it.
        CHECK(!arrival.Consume(5, EnvironmentClass::Exposed, 13.7, following));
    }

    void TestCockpitDepartureSealsWithoutSeatedMotion()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit({ .target = TargetState::Unsealed, .reason = RequestReason::Manual });
        CHECK(protocol.GetStatus().manualOverride.has_value());
        protocol.Submit({ .target = TargetState::Sealed, .reason = RequestReason::AnticipatedExposure });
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

    void TestCockpitDepartureRetiresInFlightMotion()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Sealed);
        protocol.Submit({ .target = TargetState::Unsealed, .reason = RequestReason::Manual });
        protocol.Tick(Ctx(1.0));
        CHECK(protocol.GetStatus().active);
        const auto handle = protocol.GetStatus().sceneHandle;
        protocol.SealForCockpitDeparture();
        CHECK(!protocol.GetStatus().active && runtime.visualSealed && !runtime.stowedHelmetVisible);
        protocol.OnSceneEnd(handle, true); // Retired scene cannot undo departure.
        CHECK(runtime.visualSealed && protocol.GetStatus().stable == TargetState::Sealed);
        CHECK(runtime.startedTransitions.size() == 1);
    }

    void TestAnticipatedExposureUsesNormalAnimation()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);

        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::AnticipatedExposure,
            .priority = Priority::VeryLow,
            .style = AnimationStyle::Full
        });

        const auto queued = protocol.GetStatus();
        CHECK(queued.pending.has_value());
        CHECK(queued.pending->priority == Priority::MediumHigh);
        CHECK(queued.pending->style == AnimationStyle::Full);
        CHECK(queued.stable == TargetState::Unsealed);

        protocol.Tick(Ctx(1.0));
        const auto sealing = protocol.GetStatus();
        CHECK(sealing.active);
        CHECK(!sealing.pending.has_value());
        CHECK(sealing.phase == Phase::Sealing);
        CHECK(sealing.stable == TargetState::Unsealed);
        CHECK(!runtime.visualSealed);
        CHECK(runtime.startedTransitions.size() == 1);
        CHECK(runtime.startedTransitions[0].style == AnimationStyle::Full);
        CHECK(runtime.startedTransitions[0].reason == RequestReason::AnticipatedExposure);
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

    void TestDepartureRequiresApproachAndConfirmedExposure()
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

    void TestDepartureRequiresSustainedApproachAndAllowsSmallStepBack()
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

    void TestDepartureRetreatRequiresFreshApproachAndEvidence()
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

    void TestDepartureNoCandidateRetainsCellAndCannotArm()
    {
        DepartureIntent intent;
        intent.Observe(1, 0, { 0.0F, 0.0F, 0.0F }, 0.0);
        intent.Observe(1, 0, { 0.0F, 0.0F, 0.0F }, 5.0);
        CHECK(intent.Cell() == 1 && !intent.Armed() && !intent.Poll(5.0));
        ArmDeparture(intent, 1, 2, 6.0);
        intent.Observe(3, 0, { 0.0F, 0.0F, 0.0F }, 7.3);
        CHECK(intent.Cell() == 3 && intent.Door() == 0 && !intent.Armed());
    }

    void TestDepartureRejectsStaleRepliesAndExpires()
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

    void TestDepartureRejectsPassingBesideExit()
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

    void TestDepartureAcceptsDiagonalApproachWithoutFacingInput()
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

    void TestDepartureTurningAwayRejectsPendingClearance()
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

    void TestDepartureStopAndSamplingGapCannotEarnApproach()
    {
        DepartureIntent intent;
        intent.Observe(1, 2, { 5.0F, 0.0F, 0.0F }, 0.0);
        intent.Observe(1, 2, { 3.0F, 0.0F, 0.0F }, 0.6);
        for (int step = 1; step <= 10; ++step) intent.Observe(1, 2, { 3.0F, 0.0F, 0.0F }, 0.6 + step * 0.2);
        CHECK(!intent.Armed()); // An unfinished approach cannot mature while idle.
        intent.Observe(1, 2, { 2.0F, 0.0F, 0.0F }, 5.0);
        CHECK(!intent.Armed() && !intent.Poll(5.0)); // Do not bridge a paused sampler.
    }

    void TestDepartureDeniedClearanceFailsClosed()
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

    void TestActivatedDepartureRejectsPendingClearance()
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

    void TestUnconfirmedOrUnrelatedActivationKeepsClearanceLive()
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

    void TestDepartureActivationIsBoundedAndCellScoped()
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

    void TestCancelDepartureFinishesMotionBeforeIndoorRemoval()
    {
        for (const bool commit : { false, true }) {
            FakeRuntime runtime;
            Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0, .transitionCooldownSeconds = 0.0 } };
            VanillaPresentationObserver vanilla;
            protocol.Reconcile(TargetState::Unsealed);
            vanilla.Observe(protocol, runtime, AnimationStyle::Full, TargetState::Unsealed);
            protocol.Submit({ .target = TargetState::Sealed, .reason = RequestReason::AnticipatedExposure,
                .priority = Priority::MediumHigh });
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
            CHECK(vanilla.Observe(protocol, runtime, AnimationStyle::Full, TargetState::Unsealed) == VanillaEdge::None);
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
            CHECK(vanilla.Observe(protocol, runtime, AnimationStyle::Full, TargetState::Unsealed) == VanillaEdge::Reasserted);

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
            CHECK(runtime.startedTransitions.back().style == AnimationStyle::Full);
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
    void TestCommitmentHoldsAutomaticReversalThenReleases()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0, .transitionCooldownSeconds = 0.0,
            .deferralTimeoutSeconds = 1.0, .commitmentSeconds = 2.0 } };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit({ .target = TargetState::Sealed, .reason = RequestReason::ExternalPolicy });
        protocol.Tick(Ctx(1.0));
        const auto seal = protocol.GetStatus().sceneHandle;
        CHECK(seal);
        protocol.OnCue(seal, "suitprotocol.transition.commit");
        protocol.OnSceneEnd(seal, true);
        CHECK(protocol.GetStatus().stable == TargetState::Sealed);

        protocol.Submit({ .target = TargetState::Unsealed, .reason = RequestReason::ExternalPolicy });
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

    void TestCommitmentIgnoredByManualAndCriticalRequests()
    {
        for (const bool manual : { true, false }) {
            FakeRuntime runtime;
            Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0, .transitionCooldownSeconds = 0.0 } };
            protocol.Reconcile(TargetState::Sealed);
            protocol.Submit({ .target = TargetState::Unsealed, .reason = RequestReason::ExternalPolicy });
            protocol.Tick(Ctx(1.0));
            const auto removal = protocol.GetStatus().sceneHandle;
            protocol.OnCue(removal, "suitprotocol.transition.commit");
            protocol.OnSceneEnd(removal, true);
            CHECK(protocol.GetStatus().stable == TargetState::Unsealed);

            if (manual) {
                protocol.Submit({ .target = TargetState::Sealed, .reason = RequestReason::Manual, .priority = Priority::High });
                protocol.Tick(Ctx(1.2));
                // An explicit press animates at once.
                CHECK(protocol.GetStatus().active && protocol.GetStatus().active->target == TargetState::Sealed);
                CHECK(runtime.startedTransitions.size() == 2);
            } else {
                protocol.Submit({ .target = TargetState::Sealed, .reason = RequestReason::UnsafeEnvironment,
                    .priority = Priority::Critical });
                protocol.Tick(Ctx(1.2));
                // Confirmed exposure seals instantly, so no scene is started.
                CHECK(protocol.GetStatus().stable == TargetState::Sealed && !protocol.GetStatus().active);
                CHECK(runtime.startedTransitions.size() == 1);
            }
        }
    }

    void TestCommitmentClearedByNewInformation()
    {
        // A new classification releases the settle: this is what lets a real
        // door transit seal at once instead of waiting out the indoor window.
        for (const bool unknown : { false, true }) {
            FakeRuntime runtime;
            Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0, .transitionCooldownSeconds = 0.0 } };
            protocol.Reconcile(TargetState::Sealed);
            protocol.Submit({ .target = TargetState::Unsealed, .reason = RequestReason::ExternalPolicy });
            protocol.Tick(Ctx(1.0));
            const auto removal = protocol.GetStatus().sceneHandle;
            protocol.OnCue(removal, "suitprotocol.transition.commit");
            protocol.OnSceneEnd(removal, true);
            CHECK(protocol.GetStatus().stable == TargetState::Unsealed);

            protocol.Submit({ .target = TargetState::Sealed, .reason = RequestReason::ExternalPolicy });
            protocol.Tick(unknown ? UnknownCtx(1.2) : Ctx(1.2, true));
            CHECK(protocol.GetStatus().active && protocol.GetStatus().active->target == TargetState::Sealed);
            CHECK(runtime.startedTransitions.size() == 2);
        }

        // Reconciliation adopts an observed state rather than performing one,
        // and leaves the classification alone, so it clears on its own.
        FakeRuntime runtime;
        Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0, .transitionCooldownSeconds = 0.0 } };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit({ .target = TargetState::Sealed, .reason = RequestReason::ExternalPolicy });
        protocol.Tick(Ctx(1.0));
        const auto seal = protocol.GetStatus().sceneHandle;
        protocol.OnCue(seal, "suitprotocol.transition.commit");
        protocol.OnSceneEnd(seal, true);
        protocol.Reconcile();
        CHECK(protocol.GetStatus().stable == TargetState::Sealed);
        protocol.Submit({ .target = TargetState::Unsealed, .reason = RequestReason::ExternalPolicy });
        protocol.Tick(Ctx(1.2));
        CHECK(protocol.GetStatus().active && protocol.GetStatus().active->target == TargetState::Unsealed);
    }

    // Only the commit cue proves the helmet visibly changed hands. A swap or a
    // forced finish writes the state without one and earns no settle.
    void TestFinishesWithoutCommitCueEarnNoCommitment()
    {
        enum class Path { InstantFallback, UncuedSceneEnd, ForcedFinish };
        for (const auto path : { Path::InstantFallback, Path::UncuedSceneEnd, Path::ForcedFinish }) {
            FakeRuntime runtime;
            Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0, .transitionCooldownSeconds = 0.0 } };
            protocol.Reconcile(TargetState::Unsealed);
            protocol.Submit({ .target = TargetState::Sealed, .reason = RequestReason::ExternalPolicy });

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
            protocol.Submit({ .target = TargetState::Unsealed, .reason = RequestReason::ExternalPolicy });
            protocol.Tick(Ctx(1.1));
            CHECK(protocol.GetStatus().active && protocol.GetStatus().active->target == TargetState::Unsealed);
            CHECK(runtime.startedTransitions.size() == scenes + 1);
        }
    }

    void TestZeroCommitmentSecondsDisablesHold()
    {
        const ProtocolConfig held{ .safeDwellSeconds = 0.0, .transitionCooldownSeconds = 0.0, .commitmentSeconds = 2.0 };
        FakeRuntime runtime;
        Protocol protocol{ runtime, held };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit({ .target = TargetState::Sealed, .reason = RequestReason::ExternalPolicy });
        protocol.Tick(Ctx(1.0));
        const auto seal = protocol.GetStatus().sceneHandle;
        protocol.OnCue(seal, "suitprotocol.transition.commit");
        protocol.OnSceneEnd(seal, true);
        protocol.Submit({ .target = TargetState::Unsealed, .reason = RequestReason::ExternalPolicy });
        protocol.Tick(Ctx(1.2));
        CHECK(!protocol.GetStatus().active);

        // Zero is read from the live config, not from the stored deadline, so
        // it releases a window that is already running.
        auto off = held;
        off.commitmentSeconds = 0.0;
        protocol.SetConfig(off);
        protocol.Tick(Ctx(1.3));
        CHECK(protocol.GetStatus().active && protocol.GetStatus().active->target == TargetState::Unsealed);
        CHECK(runtime.startedTransitions.size() == 2);
    }

    // Looking back at the exit during the settle: the queued indoor removal is
    // superseded and never plays, so the glance costs one beat, not three.
    void TestRenewedIntentSupersedesHeldReversal()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0, .transitionCooldownSeconds = 0.0 } };
        protocol.Reconcile(TargetState::Unsealed);
        const Request departure{ .target = TargetState::Sealed, .reason = RequestReason::AnticipatedExposure,
            .priority = Priority::MediumHigh };
        protocol.Submit(departure);
        protocol.Tick(Ctx(1.0));
        const auto seal = protocol.GetStatus().sceneHandle;
        protocol.OnCue(seal, "suitprotocol.transition.commit");
        protocol.OnSceneEnd(seal, true);
        protocol.CancelAnticipatedExposure();

        protocol.Submit({ .target = TargetState::Unsealed, .reason = RequestReason::ExternalPolicy });
        protocol.Tick(Ctx(1.5));
        CHECK(protocol.GetStatus().pending && !protocol.GetStatus().active);

        protocol.Submit(departure);
        CHECK(!protocol.GetStatus().pending);
        protocol.Tick(Ctx(5.0));
        CHECK(!protocol.GetStatus().active && runtime.startedTransitions.size() == 1);
        CHECK(protocol.GetStatus().stable == TargetState::Sealed && runtime.visualSealed);
    }

    void TestWithdrawnDepartureDoesNotRetryAfterInterruption()
    {
        for (const auto reason : { InterruptReason::WeaponDrawn, InterruptReason::Menu, InterruptReason::Dialogue }) {
            FakeRuntime runtime;
            Protocol protocol{ runtime };
            protocol.Reconcile(TargetState::Unsealed);
            protocol.Submit({ .target = TargetState::Sealed, .reason = RequestReason::AnticipatedExposure,
                .priority = Priority::MediumHigh });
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

    void TestFailedWithdrawnDepartureRestoresUnsealedPresentation()
    {
        for (const auto environment : { EnvironmentClass::Breathable, EnvironmentClass::Unknown }) {
            FakeRuntime runtime;
            Protocol protocol{ runtime };
            protocol.Reconcile(TargetState::Unsealed);
            protocol.Submit({ .target = TargetState::Sealed, .reason = RequestReason::AnticipatedExposure });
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

    void TestWithdrawnDepartureStillSealsWhenRequiredOrCompleted()
    {
        enum class Outcome { Exposed, Renewed, Committed, Succeeded };
        for (const auto outcome : { Outcome::Exposed, Outcome::Renewed, Outcome::Committed, Outcome::Succeeded }) {
            FakeRuntime runtime;
            Protocol protocol{ runtime };
            protocol.Reconcile(TargetState::Unsealed);
            const Request departure{ .target = TargetState::Sealed, .reason = RequestReason::AnticipatedExposure };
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

    void TestRenewedDepartureRetainsSceneAndCanRetry()
    {
        for (const bool interrupt : { false, true }) {
            FakeRuntime runtime;
            Protocol protocol{ runtime };
            protocol.Reconcile(TargetState::Unsealed);
            const Request departure{ .target = TargetState::Sealed, .reason = RequestReason::AnticipatedExposure,
                .priority = Priority::MediumHigh };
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

    void TestCancelDeparturePreservesForeignWork()
    {
        for (const bool commit : { false, true }) {
            FakeRuntime runtime;
            Protocol protocol{ runtime };
            protocol.Reconcile(TargetState::Unsealed);
            protocol.Submit({ .target = TargetState::Sealed, .reason = RequestReason::AnticipatedExposure,
                .priority = Priority::MediumHigh });
            protocol.Tick(Ctx(1.0));
            if (commit) protocol.OnCue(protocol.GetStatus().sceneHandle, "suitprotocol.transition.commit");
            protocol.CancelAnticipatedExposure();
            CHECK(protocol.GetStatus().active && !protocol.GetStatus().pending);
            CHECK(runtime.visualSealed == commit);
            protocol.Submit({ .target = TargetState::Unsealed, .reason = RequestReason::Manual, .priority = Priority::High });
            protocol.Tick(Ctx(2.0));
            const auto status = protocol.GetStatus();
            protocol.CancelAnticipatedExposure();
            CHECK(protocol.GetStatus().sceneHandle == status.sceneHandle);
            CHECK(protocol.GetStatus().manualOverride == TargetState::Unsealed);
        }
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit({ .target = TargetState::Sealed, .reason = RequestReason::AnticipatedExposure });
        protocol.CancelAnticipatedExposure();
        CHECK(!protocol.GetStatus().pending && protocol.GetStatus().desired == TargetState::Unsealed);
        protocol.Submit({ .target = TargetState::Sealed, .reason = RequestReason::UnsafeEnvironment, .priority = Priority::Critical });
        protocol.CancelAnticipatedExposure();
        CHECK(protocol.GetStatus().pending && protocol.GetStatus().pending->priority == Priority::Critical);
    }

    void TestExposurePreemptsWithdrawnDeparture()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit({ .target = TargetState::Sealed, .reason = RequestReason::AnticipatedExposure,
            .priority = Priority::MediumHigh });
        protocol.Tick(Ctx(1.0));
        protocol.CancelAnticipatedExposure();
        protocol.SetEnvironment(EnvironmentClass::Exposed);
        protocol.Submit({ .target = TargetState::Sealed, .reason = RequestReason::UnsafeEnvironment,
            .priority = Priority::Critical });
        CHECK(runtime.visualSealed && !runtime.stowedHelmetVisible);
        CHECK(!protocol.GetStatus().active && !protocol.GetStatus().pending);
        protocol.CancelAnticipatedExposure();
        VanillaPresentationObserver vanilla;
        vanilla.Observe(protocol, runtime, AnimationStyle::Full, TargetState::Sealed);
        protocol.Tick(Ctx(10.0, true));
        CHECK(runtime.startedTransitions.size() == 1);
        CHECK(protocol.GetStatus().stable == TargetState::Sealed);
    }

    void TestAdaptiveStyleUsesNormalPlayback()
    {
        {
            FakeRuntime runtime;
            Protocol protocol{ runtime };
            protocol.Reconcile(TargetState::Unsealed);
            protocol.Submit(Request{
                .target = TargetState::Sealed,
                .reason = RequestReason::Manual,
                .priority = Priority::High,
                .style = AnimationStyle::Adaptive
            });
            protocol.Tick(Ctx(1.0));
            CHECK(protocol.GetStatus().active->style == AnimationStyle::Full);
        }

        {
            FakeRuntime runtime;
            runtime.visualSealed = true;
            Protocol protocol{ runtime,
                ProtocolConfig{ .safeDwellSeconds = 0.0 } };
            protocol.Reconcile(TargetState::Sealed);
            protocol.Submit(Request{
                .target = TargetState::Unsealed,
                .reason = RequestReason::AutomaticSafeArea,
                .priority = Priority::Low,
                .style = AnimationStyle::Adaptive
            });
            protocol.Tick(Ctx(1.0));
            CHECK(protocol.GetStatus().active->style == AnimationStyle::Full);
        }
    }

    void TestLegacyQuickStyleUsesNormalPlayback()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Quick
        });
        protocol.Tick(Ctx(1.0));

        CHECK(protocol.GetStatus().active);
        CHECK(protocol.GetStatus().active->style == AnimationStyle::Full);
    }

    void TestAdaptiveCombatSealUsesInstantFallback()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::Combat,
            .priority = Priority::MediumHigh,
            .style = AnimationStyle::Adaptive
        });
        auto combat = Ctx(1.0, false, false);
        combat.inCombat = true;
        protocol.Tick(combat);

        CHECK(protocol.GetStatus().stable == TargetState::Sealed);
        CHECK(!protocol.GetStatus().active);
        CHECK(runtime.visualSealed);
        CHECK(std::find(runtime.events.begin(), runtime.events.end(), "start:seal") ==
            runtime.events.end());
    }

    void TestTacticalHoldDelaysOnlyAutomaticUnseal()
    {
        FakeRuntime runtime;
        runtime.visualSealed = true;
        Protocol protocol{ runtime,
            ProtocolConfig{ .safeDwellSeconds = 0.0 } };
        protocol.Reconcile(TargetState::Sealed);
        protocol.Submit(Request{
            .target = TargetState::Unsealed,
            .reason = RequestReason::AutomaticSafeArea,
            .priority = Priority::Low,
            .style = AnimationStyle::Adaptive
        });
        auto held = Ctx(1.0);
        held.automaticUnsealHeld = true;
        protocol.Tick(held);
        CHECK(!protocol.GetStatus().active);
        CHECK(protocol.GetStatus().pending.has_value());

        held.nowSeconds = 1.1;
        held.automaticUnsealHeld = false;
        protocol.Tick(held);
        CHECK(protocol.GetStatus().active);
        CHECK(protocol.GetStatus().active->style == AnimationStyle::Full);
    }

    void TestManualCountermandCancelsBeforeCommit()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Full
        });
        protocol.Tick(Ctx(1.0));
        CHECK(protocol.GetStatus().active);

        protocol.Submit(Request{
            .target = TargetState::Unsealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Adaptive
        });
        const auto status = protocol.GetStatus();
        CHECK(!status.active);
        CHECK(!status.pending.has_value());
        CHECK(status.stable == TargetState::Unsealed);
        CHECK(status.desired == TargetState::Unsealed);
        CHECK(runtime.events.back() == "stow:visible");
        CHECK(std::find(runtime.events.begin(), runtime.events.end(), "scene:stop") !=
            runtime.events.end());
    }

    void TestManualCountermandReversesAfterCommitWithoutCooldown()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Full
        });
        protocol.Tick(Ctx(1.0));
        const auto handle = protocol.GetStatus().sceneHandle;
        protocol.OnCue(handle, "suitprotocol.transition.commit");

        protocol.Submit(Request{
            .target = TargetState::Unsealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Adaptive
        });
        CHECK(protocol.GetStatus().stable == TargetState::Sealed);
        CHECK(protocol.GetStatus().pending.has_value());

        protocol.Tick(Ctx(1.05));
        CHECK(protocol.GetStatus().active);
        CHECK(protocol.GetStatus().phase == Phase::Unsealing);
        CHECK(protocol.GetStatus().active->style == AnimationStyle::Full);
    }

    void TestPreCommitInterruptRollsBack()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Full
        });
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

    void TestPostCommitInterruptFinalizes()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Full
        });
        protocol.Tick(Ctx(1.0));
        const auto handle = protocol.GetStatus().sceneHandle;
        protocol.OnCue(handle, "suitprotocol.transition.commit");
        protocol.OnCue(handle, "suitprotocol.transition.commit");
        protocol.Interrupt(InterruptReason::Hit);
        CHECK(protocol.GetStatus().stable == TargetState::Sealed);
        CHECK(runtime.visualSealed);
        CHECK(!runtime.stowedHelmetVisible);
    }

    void TestUnsafeManualUnsealIsRejected()
    {
        FakeRuntime runtime;
        runtime.visualSealed = true;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Sealed);
        protocol.Submit(Request{
            .target = TargetState::Unsealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Full
        });
        protocol.Tick(Ctx(1.0, true));
        CHECK(protocol.GetStatus().stable == TargetState::Sealed);
        CHECK(!protocol.GetStatus().pending);
        CHECK(!protocol.GetStatus().manualOverride);
        CHECK(runtime.events.back() == "EXTERNAL ENVIRONMENT UNSAFE");
    }

    void TestManualUnsealIsRejectedBeforeInstallingOverrideWhenAlreadyExposed()
    {
        FakeRuntime runtime;
        runtime.visualSealed = true;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Sealed);
        protocol.Tick(Ctx(0.0, true));

        protocol.Submit(Request{
            .target = TargetState::Unsealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Full
        });

        const auto status = protocol.GetStatus();
        CHECK(status.stable == TargetState::Sealed);
        CHECK(!status.pending);
        CHECK(!status.manualOverride);
        CHECK(runtime.events.back() == "EXTERNAL ENVIRONMENT UNSAFE");
    }

    void TestUnknownEnvironmentNeverStartsAutomaticUnseal()
    {
        FakeRuntime runtime;
        runtime.visualSealed = true;
        Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0 } };
        protocol.Reconcile(TargetState::Sealed);
        protocol.Submit(Request{
            .target = TargetState::Unsealed,
            .reason = RequestReason::AutomaticSafeArea,
            .priority = Priority::Low,
            .style = AnimationStyle::Instant
        });
        protocol.Tick(UnknownCtx(10.0));

        const auto status = protocol.GetStatus();
        CHECK(status.stable == TargetState::Sealed);
        CHECK(status.pending.has_value());
        CHECK(!status.active);
    }

    void TestUnknownManualUnsealIsAllowed()
    {
        // UNKNOWN was never reported unsafe: the explicit player toggle works
        // even with the default rejectUnsafeUnseal guard enabled.
        FakeRuntime runtime;
        runtime.visualSealed = true;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Sealed);
        protocol.Submit(Request{
            .target = TargetState::Unsealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Instant
        });
        protocol.Tick(UnknownCtx(1.0));

        const auto status = protocol.GetStatus();
        CHECK(status.stable == TargetState::Unsealed);
        CHECK(!status.pending.has_value());
        CHECK(status.manualOverride.has_value());
        CHECK(*status.manualOverride == TargetState::Unsealed);
    }

    void TestUnknownManualUnsealAllowedWhenGuardDisabled()
    {
        FakeRuntime runtime;
        runtime.visualSealed = true;
        Protocol protocol{ runtime,
            ProtocolConfig{ .rejectUnsafeUnseal = false } };
        protocol.Reconcile(TargetState::Sealed);
        protocol.Submit(Request{
            .target = TargetState::Unsealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Instant
        });
        protocol.Tick(UnknownCtx(1.0));

        const auto status = protocol.GetStatus();
        CHECK(status.stable == TargetState::Unsealed);
        CHECK(!status.pending.has_value());
        CHECK(status.manualOverride.has_value());
        CHECK(*status.manualOverride == TargetState::Unsealed);
    }

    void TestExternalPolicyUnsealWaitsForDwell()
    {
        FakeRuntime runtime;
        runtime.visualSealed = true;
        Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 1.5 } };
        protocol.Reconcile(TargetState::Sealed);
        protocol.Submit(Request{
            .target = TargetState::Unsealed,
            .reason = RequestReason::ExternalPolicy,
            .priority = Priority::Medium,
            .style = AnimationStyle::Full
        });
        protocol.Tick(Ctx(10.0));
        CHECK(!protocol.GetStatus().active);
        protocol.Tick(Ctx(11.4));
        CHECK(!protocol.GetStatus().active);
        protocol.Tick(Ctx(11.6));
        CHECK(protocol.GetStatus().active);
        CHECK(protocol.GetStatus().phase == Phase::Unsealing);
    }

    void TestManualOverrideBlocksAmbientPolicy()
    {
        FakeRuntime runtime;
        runtime.visualSealed = true;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Sealed);
        protocol.Submit(Request{
            .target = TargetState::Unsealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Instant
        });
        protocol.Tick(Ctx(1.0));
        const auto afterManual = protocol.GetStatus();
        CHECK(afterManual.stable == TargetState::Unsealed);
        CHECK(afterManual.manualOverride == TargetState::Unsealed);

        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::ExternalPolicy,
            .priority = Priority::Medium,
            .style = AnimationStyle::Instant
        });
        const auto status = protocol.GetStatus();
        CHECK(status.stable == TargetState::Unsealed);
        CHECK(status.desired == TargetState::Unsealed);
        CHECK(!status.pending.has_value());
    }

    void TestSafetyClearsManualOverride()
    {
        FakeRuntime runtime;
        runtime.visualSealed = true;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Sealed);
        protocol.Submit(Request{
            .target = TargetState::Unsealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Instant
        });
        protocol.Tick(Ctx(1.0));
        CHECK(protocol.GetStatus().manualOverride == TargetState::Unsealed);
        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::UnsafeEnvironment,
            .priority = Priority::Critical,
            .style = AnimationStyle::Quick
        });
        protocol.Tick(Ctx(2.0, true, false));
        const auto status = protocol.GetStatus();
        CHECK(status.stable == TargetState::Sealed);
        CHECK(!status.manualOverride.has_value());
        CHECK(runtime.visualSealed);
    }

    void TestReconciliationClearsManualOverride()
    {
        FakeRuntime runtime;
        runtime.visualSealed = true;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Sealed);
        protocol.Submit(Request{
            .target = TargetState::Unsealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Instant
        });
        protocol.Tick(Ctx(1.0));
        CHECK(protocol.GetStatus().manualOverride == TargetState::Unsealed);
        protocol.Reconcile(TargetState::Sealed);
        const auto status = protocol.GetStatus();
        CHECK(status.stable == TargetState::Sealed);
        CHECK(status.desired == TargetState::Sealed);
        CHECK(!status.pending.has_value());
        CHECK(!status.manualOverride.has_value());
    }

    void TestTransientAvailabilityInterruptRetriesPreCommit()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Full
        });
        protocol.Tick(Ctx(1.0));
        CHECK(protocol.GetStatus().active);
        protocol.Interrupt(InterruptReason::Menu, false);
        const auto interrupted = protocol.GetStatus();
        CHECK(!interrupted.active);
        CHECK(interrupted.stable == TargetState::Unsealed);
        CHECK(interrupted.pending.has_value());
        protocol.Tick(Ctx(1.2, false, false));
        CHECK(!protocol.GetStatus().active);
        protocol.Tick(Ctx(1.5));
        CHECK(protocol.GetStatus().active);
        CHECK(protocol.GetStatus().phase == Phase::Sealing);
    }

    void TestSceneFailureFallsBack()
    {
        FakeRuntime runtime;
        runtime.failStart = true;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Full
        });
        protocol.Tick(Ctx(1.0));
        CHECK(protocol.GetStatus().stable == TargetState::Sealed);
        CHECK(runtime.visualSealed);
        CHECK(!runtime.stowedHelmetVisible);
    }

    void TestFailedUnsealKeepsHelmetOnHead()
    {
        for (const bool available : { false, true }) {
            FakeRuntime runtime;
            runtime.failStart = true;
            Protocol protocol{ runtime };
            protocol.Reconcile(TargetState::Sealed);
            protocol.Submit(Request{ .target = TargetState::Unsealed,
                .reason = RequestReason::Manual, .style = AnimationStyle::Full });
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

    void TestCountermandAfterHeldDwellUsesHipPickup()
    {
        for (const bool standalone : { false, true }) {
            FakeRuntime runtime;
            Protocol protocol{ runtime };
            protocol.Reconcile(standalone ? TargetState::Unsealed : TargetState::Sealed);
            std::int32_t handle;
            if (standalone) {
                CHECK(protocol.ToggleHelmetHold());
                handle = protocol.GetStatus().helmetHoldSceneHandle;
            } else {
                protocol.Submit(Request{ .target = TargetState::Unsealed, .reason = RequestReason::Manual });
                protocol.Tick(Ctx(1.0));
                handle = protocol.GetStatus().sceneHandle;
                protocol.OnCue(handle, "suitprotocol.helmet.hide_head");
                protocol.OnCue(handle, "suitprotocol.transition.commit");
            }
            protocol.OnCue(handle, "suitprotocol.hold.enter");
            CHECK(protocol.GetStatus().holdingHelmet);
            protocol.OnCue(handle, "suitprotocol.hold.exit");
            CHECK(!protocol.GetStatus().holdingHelmet);
            protocol.Submit(Request{ .target = TargetState::Sealed, .reason = RequestReason::Manual });
            CHECK(runtime.stowedHelmetVisible);
            protocol.Tick(Ctx(1.1));
            CHECK(protocol.GetStatus().phase == Phase::Sealing);
            CHECK(!runtime.startedTransitions.back().fromHelmetHold);
        }
    }

    void TestSynchronousStartEventsReplayAfterHandleBinding()
    {
        FakeRuntime runtime;
        runtime.visualSealed = true;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Sealed);
        runtime.onStart = [&protocol](std::int32_t handle) {
            protocol.OnCue(handle, "suitprotocol.helmet.hide_head");
            protocol.OnCue(handle, "suitprotocol.transition.commit");
            protocol.OnSceneEnd(handle, true);
        };

        protocol.Submit(Request{
            .target = TargetState::Unsealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Full
        });
        protocol.Tick(Ctx(1.0));

        const auto status = protocol.GetStatus();
        CHECK(status.stable == TargetState::Unsealed);
        CHECK(!status.active);
        CHECK(!runtime.visualSealed);
        CHECK(runtime.stowedHelmetVisible);
    }


    std::int32_t StartHeldRemoval(Protocol& protocol)
    {
        protocol.Reconcile(TargetState::Sealed);
        protocol.Submit(Request{ .target = TargetState::Unsealed, .reason = RequestReason::Manual,
            .priority = Priority::High });
        protocol.Tick(Ctx(1.0));
        const auto handle = protocol.GetStatus().sceneHandle;
        CHECK(handle != 0);
        protocol.OnCue(handle, "suitprotocol.transition.commit");
        protocol.OnCue(handle, "suitprotocol.hold.enter");
        return handle;
    }

    void TestDialogueKeepsHeldRemovalAndResumesOriginalSpeed()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        const auto handle = StartHeldRemoval(protocol);
        runtime.sceneSpeed = 0.75F;
        protocol.Interrupt(InterruptReason::Dialogue);
        CHECK(protocol.GetStatus().dialogueHeld);
        CHECK(runtime.sceneSpeed == 0.0F);
        CHECK(!runtime.visualSealed && !runtime.stowedHelmetVisible);
        auto conversation = Ctx(20.0, false, false);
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

    void TestDialogueDoesNotFreezeRemovalBeforeTheHeldPose()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Sealed);
        protocol.Submit(Request{ .target = TargetState::Unsealed, .reason = RequestReason::Manual,
            .priority = Priority::High });
        protocol.Tick(Ctx(1.0));
        protocol.Interrupt(InterruptReason::Dialogue);
        CHECK(!protocol.GetStatus().active);
        CHECK(protocol.GetStatus().pending);
        CHECK(runtime.visualSealed);
        CHECK(runtime.speedChanges.empty());
        auto conversation = Ctx(2.0, false, false);
        conversation.dialogue = true;
        protocol.Tick(conversation);
        CHECK(!protocol.GetStatus().active);
        protocol.Tick(Ctx(3.0));
        CHECK(protocol.GetStatus().active);
    }

    void TestDialogueHoldIsIndependentPerActorAndSupportsTheGesture()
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

    void TestHardInterruptionsAndLoadDiscardDialogueOwnership()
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

    void TestDialoguePauseAndResumeFailuresSettleSafely()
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

    void TestDialogueHeldSealAndExposureTakePrecedence()
    {
        for (bool exposure : { false, true }) {
            FakeRuntime runtime;
            Protocol protocol{ runtime };
            StartHeldRemoval(protocol);
            protocol.Interrupt(InterruptReason::Dialogue);
            if (exposure) protocol.SetEnvironment(EnvironmentClass::Exposed);
            protocol.Submit(Request{ .target = TargetState::Sealed, .reason = RequestReason::UnsafeEnvironment,
                .priority = Priority::Critical, .style = AnimationStyle::Instant });
            protocol.Tick(Ctx(2.0, exposure, false));
            CHECK(!protocol.GetStatus().dialogueHeld);
            CHECK(protocol.GetStatus().phase == Phase::Sealed);
            CHECK(runtime.visualSealed && !runtime.stowedHelmetVisible);
        }
    }

    void TestLateHeldExitAndSceneEndCannotLeaveDialoguePaused()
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

    void TestHelmetHoldTogglesAndRestoresStow()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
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

    void TestHelmetHoldRejectsSealedStateAndFailedStart()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Sealed);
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

    void TestHelmetHoldSynchronousEndReplaysAfterBinding()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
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

    void TestSealBeforeHeldUsesStowedRoute()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        CHECK(protocol.ToggleHelmetHold());
        CHECK(!protocol.GetStatus().holdingHelmet);

        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Full
        });
        CHECK(runtime.stowedHelmetVisible);
        protocol.Tick(Ctx(1.0));

        CHECK(protocol.GetStatus().active);
        CHECK(!runtime.startedTransitions.back().fromHelmetHold);
    }

    void TestHelmetHoldCompletesThroughNativeStowHandoff()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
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

    void TestHeldInterruptDoesNotResumeOrRetry()
    {
        constexpr std::array reasons{
            InterruptReason::EquipmentChanged,
            InterruptReason::WeaponDrawn,
            InterruptReason::Movement,
            InterruptReason::ExternalScene
        };
        for (const auto reason : reasons) {
            FakeRuntime runtime;
            runtime.visualSealed = true;
            Protocol protocol{ runtime };
            protocol.Reconcile(TargetState::Sealed);
            protocol.Submit(Request{
                .target = TargetState::Unsealed,
                .reason = RequestReason::Manual,
                .priority = Priority::High,
                .style = AnimationStyle::Full
            });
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

    void TestTacticalCombatReplacesHoldAccordingToManualOverride()
    {
        {
            FakeRuntime runtime;
            Protocol protocol{ runtime };
            protocol.Reconcile(TargetState::Unsealed);
            CHECK(protocol.ToggleHelmetHold());
            protocol.OnCue(100, "suitprotocol.hold.enter");
            protocol.Submit(Request{
                .target = TargetState::Sealed,
                .reason = RequestReason::Combat,
                .priority = Priority::MediumHigh,
                .style = AnimationStyle::Adaptive
            });
            auto combat = Ctx(1.0, false, false);
            combat.inCombat = true;
            protocol.Tick(combat);
            CHECK(protocol.GetStatus().stable == TargetState::Sealed);
            CHECK(!protocol.GetStatus().active);
            CHECK(runtime.visualSealed);
            CHECK(!runtime.stowedHelmetVisible);
        }

        {
            FakeRuntime runtime;
            runtime.visualSealed = true;
            Protocol protocol{ runtime };
            protocol.Reconcile(TargetState::Sealed);
            protocol.Submit(Request{
                .target = TargetState::Unsealed,
                .reason = RequestReason::Manual,
                .priority = Priority::High,
                .style = AnimationStyle::Instant
            });
            protocol.Tick(Ctx(1.0));
            CHECK(protocol.ToggleHelmetHold());
            protocol.OnCue(100, "suitprotocol.hold.enter");
            protocol.Submit(Request{
                .target = TargetState::Sealed,
                .reason = RequestReason::Combat,
                .priority = Priority::MediumHigh,
                .style = AnimationStyle::Adaptive
            });
            CHECK(protocol.GetStatus().helmetHoldSceneHandle == 100);
            protocol.Interrupt(InterruptReason::Combat, false);
            CHECK(protocol.GetStatus().stable == TargetState::Unsealed);
            CHECK(protocol.GetStatus().manualOverride == TargetState::Unsealed);
            CHECK(runtime.stowedHelmetVisible);
        }
    }

    void TestCriticalExposureReplacesHeldPresentationImmediately()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        CHECK(protocol.ToggleHelmetHold());
        protocol.OnCue(100, "suitprotocol.hold.enter");
        protocol.SetEnvironment(EnvironmentClass::Exposed);
        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::UnsafeEnvironment,
            .priority = Priority::Critical,
            .style = AnimationStyle::Full
        });
        protocol.Tick(Ctx(1.0, true, false));

        CHECK(protocol.GetStatus().stable == TargetState::Sealed);
        CHECK(!protocol.GetStatus().holdingHelmet);
        CHECK(!protocol.GetStatus().manualOverride);
        CHECK(runtime.visualSealed);
        CHECK(!runtime.stowedHelmetVisible);
    }

    void TestSealRequestEndsHelmetHoldBeforeTransition()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        CHECK(protocol.ToggleHelmetHold());
        protocol.OnCue(100, "suitprotocol.hold.enter");
        CHECK(protocol.GetStatus().holdingHelmet);
        runtime.events.clear();

        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Full
        });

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

    void TestManualHoldCountermandSealsDirectlyFromHand()
    {
        FakeRuntime runtime;
        runtime.visualSealed = true;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Sealed);
        protocol.Submit(Request{
            .target = TargetState::Unsealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Full
        });
        protocol.Tick(Ctx(1.0));

        const auto unsealHandle = protocol.GetStatus().sceneHandle;
        CHECK(runtime.startedTransitions.size() == 1);
        CHECK(runtime.startedTransitions[0].reason == RequestReason::Manual);
        protocol.OnCue(unsealHandle, "suitprotocol.helmet.hide_head");
        protocol.OnCue(unsealHandle, "suitprotocol.transition.commit");
        protocol.OnCue(unsealHandle, "suitprotocol.hold.enter");
        CHECK(!runtime.stowedHelmetVisible);

        runtime.events.clear();
        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Full
        });

        const auto handoff = protocol.GetStatus();
        CHECK(handoff.stable == TargetState::Unsealed);
        CHECK(handoff.pending.has_value());
        CHECK(handoff.pending->fromHelmetHold);
        CHECK(!runtime.stowedHelmetVisible);
        CHECK(std::find(runtime.events.begin(), runtime.events.end(), "stow:visible") ==
            runtime.events.end());

        protocol.Tick(Ctx(1.05));
        CHECK(protocol.GetStatus().phase == Phase::Sealing);
        CHECK(runtime.startedTransitions.size() == 2);
        CHECK(runtime.startedTransitions[1].fromHelmetHold);
    }

    void TestSceneDocumentShape()
    {
        const auto root = FindProjectRoot();
        CHECK(!root.empty());

        std::string text;
        CHECK(ReadFileText(
            root / "dist" / "OSF" / "SuitProtocol" /
                "suitprotocol.osf.json",
            text));
        const auto document = nlohmann::json::parse(text);

        CHECK(document["schema"] == 1);
        CHECK(document["unlisted"] == true);
        CHECK(!document.contains("clipRoot"));
        CHECK(document["stripActors"] == false);
        CHECK(document["clearHeldItems"] == false);
        CHECK(document["lockPlayer"] == false);
        CHECK(document["fade"] == false);
        CHECK(document["camera"] == "none");
        CHECK(document["playerControl"] == false);
        CHECK(document["inPlace"] == true);
        CHECK(document["tags"] == nlohmann::json::array({ "suitprotocol", "helmet" }));
        CHECK(document["roles"] == nlohmann::json::array({
            { { "name", "player" }, { "mask", "upperBody" } } }));
        CHECK(document["scenes"].size() == 5);
        std::string settingsText;
        CHECK(ReadFileText(
            root / "dist" / "SFSE" / "Plugins" / "SuitProtocol" /
                "settings.json",
            settingsText));
        const auto settings = nlohmann::json::parse(settingsText, nullptr, true, true);
        CHECK(!document.contains("routes"));
        CHECK(!settings["integration"].contains("helmetRoute"));
        const std::array<const char*, 5> settingKeys{
            "sealScene", "sealFromHoldScene", "unsealScene",
            "unsealHoldScene", "helmetHoldScene"
        };
        std::size_t maskedHoldCount = 0;
        for (std::size_t index = 0; index < document["scenes"].size(); ++index) {
            CHECK(settings["integration"][settingKeys[index]] == document["scenes"][index]["id"]);
            for (const auto& stage : document["scenes"][index]["stages"]) {
                const auto& clip = stage["clips"][0];
                CHECK(clip.is_string() || clip.is_object());
                const auto file = clip.is_string() ? clip.get<std::string>() : clip.at("file").get<std::string>();
                CHECK(clip.is_object());
                const bool contact = file.ends_with("helmet_head_to_held.af") || file.ends_with("helmet_held_to_head.af");
                CHECK(clip.at("mask") == (contact ? "upperBody" : "rightArm"));
                if (file.ends_with("helmet_hold.af")) ++maskedHoldCount;
                CHECK(file.find('/') != std::string::npos);
                if (file.starts_with("OSF/")) {
                    CHECK(std::filesystem::exists(root / "dist" / file));
                }
            }
        }
        CHECK(maskedHoldCount == 3);

        const auto findScene = [&](std::string_view id) -> const nlohmann::json& {
            for (const auto& scene : document["scenes"]) {
                if (scene["id"].get_ref<const std::string&>() == id) {
                    return scene;
                }
            }
            CHECK(false);
            return document;
        };
        const auto countAction = [](const nlohmann::json& stage, std::string_view type) {
            const auto actions = stage.value("action", nlohmann::json::array());
            return std::count_if(
                actions.begin(), actions.end(),
                [&](const auto& action) {
                    return action["type"].template get_ref<const std::string&>() == type;
                });
        };
        const auto hasCue = [](const nlohmann::json& stage, std::string_view id,
            std::int32_t frame) {
            for (const auto& cue : stage.value("cue", nlohmann::json::array())) {
                if (cue["id"].get_ref<const std::string&>() == id &&
                    cue["atFrame"] == frame) {
                    return true;
                }
            }
            return false;
        };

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

        const auto& seal = findScene(
            "suitprotocol.route.helmet.stowed_to_head");
        CHECK(seal["stages"].size() == 2);
        CHECK(seal["stages"][0]["clips"][0]["file"] == kStowToHeldClip);
        CHECK(seal["stages"][1]["clips"][0]["file"] == kHeldToHeadClip);
        CHECK(countAction(seal["stages"][0], "osf.prop.destroy") == 0);
        CHECK(seal["stages"][1]["action"][0]["atFrame"] == 0);
        CHECK(!hasCue(seal["stages"][0], "suitprotocol.hold.enter", 0));

        const auto& heldToHead = findScene(
            "suitprotocol.route.helmet.held_to_head");
        CHECK(heldToHead["stages"].size() == 1);
        CHECK(heldToHead["stages"][0]["clips"][0]["file"] == kHeldToHeadClip);
        CHECK(hasCue(heldToHead["stages"][0], "suitprotocol.helmet.show_head", 71));
        CHECK(heldToHead["stages"][0]["action"][1]["type"] == "osf.prop.destroy");
        CHECK(heldToHead["stages"][0]["action"][1]["atFrame"] == 73);

        const auto& unseal = findScene(
            "suitprotocol.route.helmet.head_to_stowed");
        CHECK(unseal["stages"].size() == 3);
        CHECK(unseal["stages"][0]["clips"][0]["file"] == kHeadToHeldClip);
        CHECK(unseal["stages"][1]["clips"][0]["file"] == kHeldLoopClip);
        CHECK(unseal["stages"][1]["clips"][0]["mask"] == "rightArm");
        CHECK(unseal["stages"][1]["loops"] == 1);
        CHECK(unseal["stages"][2]["clips"][0]["file"] == kHeldToStowClip);
        CHECK(countAction(unseal["stages"][0], "osf.prop.destroy") == 0);
        CHECK(hasCue(unseal["stages"][0], "suitprotocol.transition.commit", 63));
        CHECK(hasCue(unseal["stages"][1], "suitprotocol.hold.enter", 0));
        CHECK(hasCue(unseal["stages"][2], "suitprotocol.stow.handoff", 16));
        CHECK(unseal["stages"][2]["action"][1]["atFrame"] == 17);

        const auto& carried = findScene(
            "suitprotocol.route.helmet.head_to_held");
        CHECK(carried["stages"].size() == 3);
        CHECK(carried["stages"] == unseal["stages"]);
        const auto& carriedFrom = carried["stages"][0];
        const auto& carriedLoop = carried["stages"][1];
        const auto& carriedTo = carried["stages"][2];
        CHECK(carriedFrom["clips"][0]["file"] == kHeadToHeldClip);
        CHECK(countAction(carriedFrom, "osf.prop.attach") == 1);
        CHECK(countAction(carriedFrom, "osf.prop.destroy") == 0);
        CHECK(carriedLoop["loops"] == 1);
        CHECK(carriedLoop["clips"][0]["file"] == kHeldLoopClip);
        CHECK(carriedLoop["clips"][0]["mask"] == "rightArm");
        CHECK(countAction(carriedLoop, "osf.prop.destroy") == 0);
        CHECK(carriedTo["clips"][0]["file"] == kHeldToStowClip);
        CHECK(countAction(carriedTo, "osf.prop.attach") == 1);
        CHECK(countAction(carriedTo, "osf.prop.destroy") == 1);
        CHECK(carriedTo["action"][0]["atFrame"] == 0);

        auto firstAttach = carriedFrom["action"][0];
        auto secondAttach = carriedLoop["action"][0];
        auto thirdAttach = carriedTo["action"][0];
        firstAttach.erase("atFrame");
        secondAttach.erase("atFrame");
        thirdAttach.erase("atFrame");
        CHECK(firstAttach == secondAttach);
        CHECK(secondAttach == thirdAttach);

        const auto& hold = findScene("suitprotocol.route.helmet.hold");
        CHECK(hold["stages"].size() == 3);
        CHECK(hold["stages"][0]["clips"][0]["file"] == kStowToHeldClip);
        CHECK(hold["stages"][1]["loops"] == 1);
        CHECK(hold["stages"][1]["clips"][0]["file"] == kHeldLoopClip);
        CHECK(hold["stages"][1]["clips"][0]["mask"] == "rightArm");
        CHECK(hold["stages"][2]["clips"][0]["file"] == kHeldToStowClip);
        CHECK(hasCue(hold["stages"][1], "suitprotocol.hold.enter", 0));
        CHECK(hasCue(hold["stages"][2], "suitprotocol.hold.exit", 0));
        CHECK(hasCue(hold["stages"][2], "suitprotocol.stow.handoff", 16));

        CHECK(text.find("helmet_equip.af") == std::string::npos);
        CHECK(text.find("helmet_unequip.af") == std::string::npos);
    }
    void TestManualCycleFromShippedScenes()
    {
        std::string text;
        CHECK(ReadFileText(FindProjectRoot() / "dist/OSF/SuitProtocol/suitprotocol.osf.json", text));
        const auto document = nlohmann::json::parse(text);
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Sealed);
        bool handVisible = false;
        const auto play = [&](const char* id) {
            const auto handle = protocol.GetStatus().sceneHandle;
            CHECK(handle != 0);
            const auto scene = std::find_if(document["scenes"].begin(), document["scenes"].end(),
                [&](const auto& value) { return value["id"] == id; });
            CHECK(scene != document["scenes"].end());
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
        protocol.Submit(Request{ .target = TargetState::Unsealed, .reason = RequestReason::Manual });
        protocol.Tick(Context{ .nowSeconds = 1, .environment = EnvironmentClass::Breathable, .playerStable = true, .animationAvailable = true });
        play("suitprotocol.route.helmet.head_to_held");
        CHECK(protocol.GetStatus().stable == TargetState::Unsealed);
        CHECK(!runtime.visualSealed && runtime.stowedHelmetVisible);
        protocol.Submit(Request{ .target = TargetState::Sealed, .reason = RequestReason::Manual });
        protocol.Tick(Context{ .nowSeconds = 10, .environment = EnvironmentClass::Breathable, .playerStable = true, .animationAvailable = true });
        play("suitprotocol.route.helmet.stowed_to_head");
        CHECK(protocol.GetStatus().stable == TargetState::Sealed);
        CHECK(runtime.visualSealed && !runtime.stowedHelmetVisible);
    }

    void TestScalpHairGeometryNames()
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

    void TestHairCueBinding()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.OnCue(123, "suitprotocol.hair.fade_out");
        CHECK(runtime.hairFade == 1.0F);
        runtime.onStart = [&](std::int32_t handle) {
            protocol.OnCue(handle, "suitprotocol.hair.fade_out");
            protocol.OnCue(handle + 1, "suitprotocol.hair.fade_in");
        };
        protocol.Submit(Request{ .target = TargetState::Sealed, .reason = RequestReason::Manual });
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

    void TestNativeHairVisibilityFromShippedScenes()
    {
        std::string text;
        CHECK(ReadFileText(FindProjectRoot() / "dist/OSF/SuitProtocol/suitprotocol.osf.json", text));
        const auto document = nlohmann::json::parse(text);
        int contactScenes = 0;
        for (const auto& scene : document["scenes"]) {
            if (scene["id"] == "suitprotocol.route.helmet.hold") continue;
            ++contactScenes;
            const bool removing = scene["tags"][0] == "unseal";
            FakeRuntime runtime;
            Protocol protocol{ runtime };
            protocol.Reconcile(removing ? TargetState::Sealed : TargetState::Unsealed);
            protocol.Submit(Request{ .target = removing ? TargetState::Unsealed : TargetState::Sealed,
                .reason = RequestReason::Manual });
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
                            CHECK(frame == (removing ? 63 : 71));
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
        CHECK(contactScenes == 4);
    }

    void TestHairFadeRestoresOnInterruptionAndLoad()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit(Request{ .target = TargetState::Sealed, .reason = RequestReason::Manual });
        protocol.Tick(Ctx(1));
        auto handle = protocol.GetStatus().sceneHandle;
        CHECK(handle != 0);
        protocol.OnCue(handle + 1, "suitprotocol.hair.fade_out"); // Foreign scene: ignored.
        CHECK(runtime.hairFade == 1.0F);
        protocol.OnCue(handle, "suitprotocol.hair.fade_out");
        CHECK(runtime.hairFade == 0.0F);
        protocol.Interrupt(InterruptReason::Movement, false);
        CHECK(runtime.hairFade == 1.0F);

        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit(Request{ .target = TargetState::Sealed, .reason = RequestReason::Manual });
        protocol.Tick(Ctx(5));
        handle = protocol.GetStatus().sceneHandle;
        CHECK(handle != 0);
        protocol.OnCue(handle, "suitprotocol.hair.fade_hidden");
        CHECK(runtime.hairFade == 0.0F);
        runtime.events.clear();
        auto loading = Ctx(6);
        loading.loading = true;
        protocol.Tick(loading);
        CHECK(runtime.hairFade == 1.0F);
        CHECK(std::ranges::find(runtime.events, "hair:fade:in:now") != runtime.events.end());
    }

    void TestHairCleanupPaths()
    {
        const int interruptCount = static_cast<int>(InterruptReason::Count);
        for (const bool removing : { false, true }) {
            for (const bool committed : { false, true }) {
                // Every interruption reason, failure, completion without a release
                // cue, reconcile, safety seal, countermand, loading, and world reset.
                for (int exit = 0; exit < interruptCount + 7; ++exit) {
                    FakeRuntime runtime;
                    Protocol protocol{ runtime };
                    const auto initial = removing ? TargetState::Sealed : TargetState::Unsealed;
                    const auto target = removing ? TargetState::Unsealed : TargetState::Sealed;
                    protocol.Reconcile(initial);
                    protocol.Submit(Request{ .target = target, .reason = RequestReason::Manual });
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
                        switch (exit - interruptCount) {
                        case 0: protocol.OnSceneEnd(handle, false); break;
                        case 1: protocol.OnSceneEnd(handle, true); break;
                        case 2: protocol.Reconcile(); break;
                        case 3:
                            protocol.Submit(Request{ .target = TargetState::Sealed,
                                .reason = RequestReason::UnsafeEnvironment, .priority = Priority::Critical });
                            CHECK(runtime.visualSealed);
                            break;
                        case 4:
                            protocol.Submit(Request{ .target = initial, .reason = RequestReason::Manual });
                            break;
                        case 5: {
                            auto context = Ctx(2);
                            context.loading = true;
                            protocol.Tick(context);
                            break;
                        }
                        case 6:
                            protocol.ResetForLoad();
                            protocol.OnCue(handle, "suitprotocol.hair.fade_in");
                            protocol.OnSceneEnd(handle, true);
                            CHECK(runtime.events.empty()); // No old-world mutation.
                            // Runtime separately defers restoring/discarding retained nodes
                            // until the first permitted frame; core reconciles there too.
                            protocol.Reconcile();
                            break;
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

    void TestWorldResetDiscardsOldSceneWithoutEngineMutation()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Sealed);
        protocol.Submit(Request{ .target = TargetState::Unsealed, .reason = RequestReason::Manual });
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

    void TestStaleCueIsIgnored()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.OnCue(999, "suitprotocol.helmet.show_head");
        CHECK(!runtime.visualSealed);
    }

    void TestPersistentStowFollowsReconciledState()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        CHECK(runtime.stowedHelmetVisible);
        protocol.Reconcile(TargetState::Sealed);
        CHECK(!runtime.stowedHelmetVisible);
    }

    void TestLoadingSuspendsStowUntilReconciliation()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        CHECK(runtime.stowedHelmetVisible);
        protocol.Submit(Request{
            .target = TargetState::Unsealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Instant
        });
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

    void TestLoadingDiscardsPendingGameplayRequest()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Full
        });
        CHECK(protocol.GetStatus().pending.has_value());

        auto loading = Ctx(1.0);
        loading.loading = true;
        protocol.Tick(loading);
        CHECK(!protocol.GetStatus().pending.has_value());
        CHECK(protocol.GetStatus().phase == Phase::Reconciling);
    }

    void TestStowCueControlsOnlyPersistentStow()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        CHECK(runtime.stowedHelmetVisible);
        protocol.Submit(Request{
            .target = TargetState::Sealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Full
        });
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

    void TestCommittedUnsealRestoresPersistentStow()
    {
        FakeRuntime runtime;
        runtime.visualSealed = true;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Sealed);
        CHECK(!runtime.stowedHelmetVisible);
        protocol.Submit(Request{
            .target = TargetState::Unsealed,
            .reason = RequestReason::Manual,
            .priority = Priority::High,
            .style = AnimationStyle::Full
        });
        protocol.Tick(Ctx(1.0));
        const auto handle = protocol.GetStatus().sceneHandle;
        protocol.OnCue(handle, "suitprotocol.transition.commit");
        protocol.OnSceneEnd(handle, true);
        CHECK(protocol.GetStatus().stable == TargetState::Unsealed);
        CHECK(runtime.stowedHelmetVisible);
    }

    void TestHelmetProfilesLoadLegacyStowPlacement()
    {
        std::istringstream input{ R"json(
        {
          "schema": 1,
          "profiles": [
            {
              "form": "Starfield.esm|001234",
              "profile": "oversized",
              "stow": "boostpack_right",
              "position": [0.1, 0.2, 0.3],
              "rotation": [10.0, 20.0, 30.0],
              "scale": 1.25
            }
          ]
        })json" };
        HelmetProfileSet profiles;
        std::string error;
        CHECK(profiles.Load(input, error));
        CHECK(error.empty());
        CHECK(profiles.Profiles().size() == 1);
        const auto& profile = profiles.Profiles().front();
        CHECK(profile.kind == HelmetProfileKind::Oversized);
        CHECK(profile.SupportsProxy());
        CHECK(profile.stow.node == "C_BackPack");
        CHECK(profile.stow.rotation[1] == 20.0F);
        CHECK(profile.stow.scale == 1.25F);
    }

    void TestDefaultHelmetProfileUsesNativeStowAxes()
    {
        const auto& profile = HelmetProfileSet::Default();
        CHECK(profile.stow.node == "C_Hips");
        CHECK(profile.stow.position[0] == 0.168112F);
        CHECK(profile.stow.position[1] == 0.234543F);
        CHECK(profile.stow.position[2] == -0.108735F);
        CHECK(profile.stow.rotation[0] == 180.0F);
        CHECK(profile.stow.rotation[1] == -90.0F);
        CHECK(profile.stow.rotation[2] == 0.0F);
        CHECK(profile.stow.scale == 1.0F);

        std::istringstream input{ R"json(
        {
          "schema": 1,
          "profiles": [
            { "form": "Starfield.esm|005678", "stow": "hip_right" }
          ]
        })json" };
        HelmetProfileSet profiles;
        std::string error;
        CHECK(profiles.Load(input, error));
        CHECK(profiles.Profiles().front().stow.node == "C_Hips");
        CHECK(profiles.Profiles().front().stow.scale == 1.0F);
    }

    // The default stow placement is duplicated in two sources the compiler never
    // sees: the shipped example profile and the Blender authoring script. Pin all
    // three copies together here.
    void TestAuthoringSourcesMatchDefaultProfile()
    {
        const auto root = FindProjectRoot();
        CHECK(!root.empty());

        const auto& expected = HelmetProfileSet::Default();

        HelmetProfileSet example;
        std::string error;
        CHECK(example.Load(
            root / "dist" / "SFSE" / "Plugins" / "SuitProtocol" / "profiles.example.json",
            error));
        CHECK(error.empty());
        CHECK(example.Profiles().size() == 1);

        const auto& shipped = example.Profiles().front();
        CHECK(shipped.stow.node == expected.stow.node);
        CHECK(shipped.stow.position == expected.stow.position);
        CHECK(shipped.stow.rotation == expected.stow.rotation);
        CHECK(shipped.stow.scale == expected.stow.scale);

        std::string script;
        CHECK(ReadFileText(root / "authoring" / "build_blender_scene.py", script));
        CHECK(script.find("retime_action()") != std::string::npos);
        CHECK(Matches(PythonConstant(script, "STOW_TRANSLATION"), expected.stow.position));
        CHECK(Matches(PythonConstant(script, "STOW_ROTATION_DEG"), expected.stow.rotation));
        CHECK(Matches(PythonConstant(script, "STOW_SCALE"), expected.stow.scale));

        std::string retimer;
        CHECK(ReadFileText(root / "authoring" / "retime_helmet_handoff.py", retimer));
        CHECK(Matches(PythonConstant(retimer, "HANDOFF_SOURCE_FRAME"), 24.0F));
        CHECK(Matches(PythonConstant(retimer, "HANDOFF_SWAP_FRAME"), 36.0F));
        CHECK(Matches(PythonConstant(retimer, "ALIGN_RELEASE_FRAME"), 48.0F));
        CHECK(Matches(PythonConstant(retimer, "LAST_FRAME"), 98.0F));
        CHECK(Matches(PythonConstant(retimer, "HELMET_ALIGN_LOCAL_OFFSET"),
                      std::array<float, 3>{ -0.0084F, 0.1284F, -0.2235F }));
    }

    void TestSceneLaneOrdering()
    {
        const auto root = FindProjectRoot();
        CHECK(!root.empty());

        std::ifstream stream{
            root / "dist" / "OSF" / "SuitProtocol" /
                "suitprotocol.osf.json"
        };
        CHECK(stream.good());

        nlohmann::json document;
        stream >> document;
        CHECK(document.at("clearHeldItems") == false);

        // OSF executes actions before cues at a shared frame, so the native
        // replacement cue must precede prop destruction by at least one frame.
        std::size_t destroyCount = 0;
        std::size_t sealSoundCount = 0;
        std::size_t unsealSoundCount = 0;
        for (const auto& scene : document.at("scenes")) {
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
                    CHECK(sound.at("emitter") == "listener");
                    const auto spec = sound.at("spec").get<std::string>();
                    const bool seal = spec == "Sound/OSF/SuitProtocol/seal.wav";
                    const bool unseal = spec == "Sound/OSF/SuitProtocol/unseal.wav";
                    CHECK(seal || unseal);
                    sealSoundCount += seal ? 1 : 0;
                    unsealSoundCount += unseal ? 1 : 0;
                    CHECK(std::filesystem::is_regular_file(root / "dist" / spec));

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
        CHECK(destroyCount == 5);
        CHECK(sealSoundCount == 2);
        CHECK(unsealSoundCount == 2);

        // On the composed automatic unseal, the action lane must create the OSF
        // prop at the exact mark where the cue lane hides the equipped helmet.
        const nlohmann::json* unsealStage = nullptr;
        for (const auto& scene : document.at("scenes")) {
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
    void TestHelmetProfilesDefaultBlockRehomesFallback()
    {
        std::istringstream input{ R"json(
        {
          "schema": 1,
          "default": {
            "handoffAttachment": {
              "node": "C_BackPack",
              "position": [0.25, 0.125, -0.5],
              "rotation": [15.0, 30.0, 45.0],
              "scale": 0.8
            },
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
            { "form": "OverridesOneField", "rotation": [0.0, 0.0, 90.0] }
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
        CHECK(fallback.handoff.node == "C_BackPack");
        CHECK(fallback.handoff.position[2] == -0.5F);
        CHECK(fallback.handoff.scale == 0.8F);
        CHECK(fallback.handoffHoldMs == 133);
        CHECK(fallback.handoffSettleMs == 167);

        CHECK(profiles.Profiles().size() == 2);
        const auto& inherited = profiles.Profiles()[0];
        CHECK(inherited.stow.node == "C_BackPack");
        CHECK(inherited.stow.position == fallback.stow.position);
        CHECK(inherited.stow.scale == 0.75F);
        CHECK(inherited.handoff.position == fallback.handoff.position);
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
    void TestRejectedHelmetProfileLoadKeepsPreviousValues()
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

    // The shipped profiles.json is the file the live-reload loop tells people to
    // edit, so it must parse and must actually carry the `default` block the
    // docs point at - a file shipped without one silently sends every edit to a
    // key nothing reads. The transform values are deliberately NOT pinned here:
    // this file is the tuning surface, and it is expected to differ from the
    // built-in until the numbers settle and get baked back into the header.
    void TestShippedProfilesFileCarriesADefaultBlock()
    {
        const auto root = FindProjectRoot();
        const auto path =
            root / "dist" / "SFSE" / "Plugins" / "SuitProtocol" / "profiles.json";
        CHECK(!root.empty());

        HelmetProfileSet shipped;
        std::string error;
        CHECK(shipped.Load(path, error));
        CHECK(error.empty());
        CHECK(shipped.Profiles().empty());
        CHECK(!shipped.Fallback().stow.node.empty());
        CHECK(shipped.Fallback().SupportsProxy());

        std::string text;
        CHECK(ReadFileText(path, text));
        const auto document = nlohmann::json::parse(text, nullptr, true, true);
        CHECK(document.contains("default"));
        CHECK(document["default"]["stowAttachment"]["node"].is_string());
        CHECK(document["default"]["handoffAttachment"]["node"].is_string());
        CHECK(document["default"]["handoffHoldMs"] == 133);
        CHECK(document["default"]["handoffSettleMs"] == 167);
    }

    void TestHelmetProfilesRejectDuplicates()
    {
        std::istringstream input{ R"json(
        {
          "schema": 1,
          "profiles": [
            { "form": "HelmetA", "profile": "standard" },
            { "form": "HelmetA", "profile": "integrated" }
          ]
        })json" };
        HelmetProfileSet profiles;
        std::string error;
        CHECK(!profiles.Load(input, error));
        CHECK(error.find("duplicate") != std::string::npos);
    }


    bool Contains(const std::vector<std::string>& keys, std::string_view key)
    {
        return std::find(keys.begin(), keys.end(), key) != keys.end();
    }

    // Every tunable moved into the OSF UI settings menu. A settings.json left
    // over from an older install must be detected key by key, and a clean file
    // must never trip the warning.
    void TestRetiredSettingKeysAreDetected()
    {
        const auto legacy = nlohmann::json::parse(R"json({
          "mode": "follow_game",
          "behavior": {
            "autoUnsealWhenSafe": false,
            "safeDwellSeconds": 1.5,
            "transitionCooldownSeconds": 0.4,
            "rejectUnsafeUnseal": true
          },
          "animation": {
            "automaticStyle": "full",
            "manualStyle": "full",
            "fullSpeed": 1.0,
            "quickSpeed": 3.5
          },
          "proxy": {
            "enabled": true,
            "profilesFile": "Data/SFSE/Plugins/SuitProtocol/profiles.json",
            "spring": {
              "enabled": true,
              "stiffness": 24.0,
              "damping": 6.5,
              "movementResponse": 0.55,
              "accelerationSmoothing": 12.0,
              "maxAngleDegrees": 22.0,
              "teleportDistance": 2.0,
              "resetDeltaSeconds": 0.25
            }
          },
          "integration": {
            "hideHelmetActorValue": "ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV",
            "sealScene": "suitprotocol.route.helmet.stowed_to_head",
            "unsealScene": "suitprotocol.route.helmet.head_to_stowed"
          }
        })json",
            nullptr, true, true);

        const auto retired = FindRetiredSettingKeys(legacy);
        CHECK(retired.size() == 10);
        CHECK(retired.size() == RetiredSettingKeys().size());
        CHECK(Contains(retired, "mode"));
        CHECK(Contains(retired, "behavior.safeDwellSeconds"));
        CHECK(Contains(retired, "animation.quickSpeed"));
        CHECK(Contains(retired, "proxy.enabled"));
        // The procedural stow spring was removed outright, so its keys are not
        // "moved to the OSF UI menu" and must not be named by that warning.
        CHECK(!Contains(retired, "proxy.spring.movementResponse"));
        CHECK(!Contains(retired, "proxy.profilesFile"));
        CHECK(!Contains(retired, "integration.sealScene"));

        const auto reduced = nlohmann::json::parse(R"json({
          "proxy": { "profilesFile": "Data/SFSE/Plugins/SuitProtocol/profiles.json" },
          "integration": {
            "hideHelmetActorValue": "ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV",
            "sealScene": "suitprotocol.route.helmet.stowed_to_head",
            "unsealScene": "suitprotocol.route.helmet.head_to_stowed"
          }
        })json",
            nullptr, true, true);
        CHECK(FindRetiredSettingKeys(reduced).empty());
    }

    // The shipped file must stay load-time-only: OSF UI owns every tunable, and
    // a stray key here would both warn on a clean install and read as authority.
    void TestShippedSettingsFileIsLoadTimeOnly()
    {
        const auto root = FindProjectRoot();
        CHECK(!root.empty());

        std::string text;
        CHECK(ReadFileText(
            root / "dist" / "SFSE" / "Plugins" / "SuitProtocol" / "settings.json", text));

        // Same flags LoadSettings uses: the shipped file carries // comments.
        const auto document = nlohmann::json::parse(text, nullptr, true, true);
        CHECK(FindRetiredSettingKeys(document).empty());

        CHECK(document["proxy"]["profilesFile"] ==
            "Data/SFSE/Plugins/SuitProtocol/profiles.json");
        CHECK(document["proxy"]["profilesHotReload"] == false);
        CHECK(document["integration"]["hideHelmetActorValue"] ==
            "ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV");
        CHECK(!document["integration"].contains("helmetRoute"));
        CHECK(document["integration"]["sealScene"] ==
            "suitprotocol.route.helmet.stowed_to_head");
        CHECK(document["integration"]["unsealScene"] ==
            "suitprotocol.route.helmet.head_to_stowed");
        CHECK(document["integration"]["sealFromHoldScene"] ==
            "suitprotocol.route.helmet.held_to_head");
        CHECK(document["integration"]["unsealHoldScene"] ==
            "suitprotocol.route.helmet.head_to_held");
        CHECK(document["integration"]["helmetHoldScene"] ==
            "suitprotocol.route.helmet.hold");
    }

    nlohmann::json ReadSettingsSchema()
    {
        std::string text;
        CHECK(ReadFileText(FindProjectRoot() / "dist/SFSE/Plugins/OSF/Settings/schemas/osf.suit-protocol.json", text));
        return nlohmann::json::parse(text);
    }

    // The schema defaults are now the ONLY source of truth for every tunable, so
    // drift between them and the C++ defaults silently changes behavior for a
    // user who never opened the menu. Pin them together.
    void TestSettingsSchemaDefaultsMatchRuntimeDefaults()
    {
        const auto schema = ReadSettingsSchema();
        CHECK(schema["schemaVersion"] == 1);

        // Start from a deliberately wrong state: only a complete set of applied
        // defaults can bring it back to a default-constructed LiveSettings.
        LiveSettings applied;
        applied.mode = BehaviorMode::Manual;
        applied.protocol.safeDwellSeconds = 9.0;
        applied.protocol.transitionCooldownSeconds = 3.0;
        applied.protocol.rejectUnsafeUnseal = false;
        applied.protocol.deferralTimeoutSeconds = 20.0;
        applied.protocol.commitmentSeconds = 7.0;
        applied.departureAnticipation = false;
        applied.automaticStyle = AnimationStyle::Instant;
        applied.manualStyle = AnimationStyle::Quick;
        applied.combatUnsealHoldSeconds = 9.0F;
        applied.helmetProxyEnabled = false;
        CHECK(!(applied == LiveSettings{}));

        std::vector<std::string> schemaKeys;
        std::size_t keyControls{};
        for (const auto& group : schema["groups"]) {
            for (const auto& item : group) {
                const std::string type = item.value("type", "");
                if (type == "note" || type == "image" || type == "action") {
                    continue;
                }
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
        }

        CHECK(applied == LiveSettings{});

        // allowUnbound is the only thing that makes an empty key default legal.
        // Both action hotkeys intentionally start unbound.
        CHECK(keyControls == 0);
        CHECK(schema.at("hotkeys").size() == 2);
        CHECK(!schema.at("hotkeys").at("toggle").contains("default"));
        CHECK(!schema.at("hotkeys").at("holdHelmet").contains("default"));

        // Every live tunable appears exactly once. The two retired speed keys
        // remain in settings.json diagnostics but deliberately have no UI
        // control, and Smart mode's own seal/unseal rules were retired with it.
        const std::vector<std::string> expectedKeys{
            "mode",
            "companion.enabled",
            "animation.manualStyle",
            "behavior.deferralTimeoutSeconds",
            "behavior.combatUnsealHoldSeconds",
            "behavior.safeDwellSeconds",
            "animation.automaticStyle",
            "behavior.rejectUnsafeUnseal",
            "behavior.transitionCooldownSeconds",
            "behavior.commitmentSeconds",
            "behavior.departureAnticipation",
            "proxy.enabled"
        };
        CHECK(schemaKeys.size() == expectedKeys.size());
        for (const auto& key : expectedKeys) {
            CHECK(Contains(schemaKeys, key));
        }
        for (const auto* retired : { "animation.fullSpeed", "animation.quickSpeed",
                 "behavior.autoUnsealWhenSafe", "behavior.tacticalSealInCombat",
                 "behavior.shipExitAnticipation" }) {
            CHECK(!Contains(schemaKeys, retired));
        }

        // The stowed helmet's procedural spring was removed, and with it the
        // only presets the schema had. An empty preset list would still render
        // a dead control, so the key itself must be gone.
        CHECK(!schema.contains("presets"));
    }

    // Pin the deliberate Automatic defaults independently so changing both
    // sources together cannot silently weaken fresh-install behavior.
    void TestSettingsDefaultsArePinned()
    {
        const auto schema = ReadSettingsSchema();

        std::map<std::string, nlohmann::json> defaults;
        for (const auto& group : schema["groups"]) {
            for (const auto& item : group) {
                const std::string type = item.value("type", "");
                if (type == "note" || type == "image" || type == "action") {
                    continue;
                }
                defaults.emplace(
                    item.at("key").get<std::string>(), item.at("default"));
            }
        }

        const auto expect = [&defaults](const char* key,
            const nlohmann::json& value) {
            const auto it = defaults.find(key);
            CHECK(it != defaults.end());
            CHECK(it->second == value);
        };

        // Automatic keeps the former Smart option id so saved selections carry
        // over; a saved "manual" stays Manual.
        expect("mode", "follow_game");
        expect("behavior.deferralTimeoutSeconds", 5.0);
        expect("behavior.combatUnsealHoldSeconds", 4.0);
        expect("behavior.safeDwellSeconds", 0.6);
        expect("behavior.transitionCooldownSeconds", 0.25);
        expect("behavior.commitmentSeconds", 2.0);
        expect("behavior.departureAnticipation", true);
        expect("behavior.rejectUnsafeUnseal", true);
        expect("animation.automaticStyle", "adaptive");
        expect("animation.manualStyle", "adaptive");
        expect("proxy.enabled", true);
        CHECK(defaults.find("animation.fullSpeed") == defaults.end());
        CHECK(defaults.find("animation.quickSpeed") == defaults.end());
        CHECK(defaults.find("behavior.autoUnsealWhenSafe") == defaults.end());
        CHECK(defaults.find("behavior.tacticalSealInCombat") == defaults.end());
        CHECK(defaults.find("behavior.shipExitAnticipation") == defaults.end());

        // Both modes stay selectable, Automatic first.
        bool sawMode = false;
        for (const auto& group : schema["groups"]) {
            for (const auto& item : group) {
                if (item.value("key", "") != "mode") {
                    continue;
                }
                sawMode = true;
                const auto& options = item.at("options");
                CHECK(options.size() == 2);
                CHECK(options.at("follow_game") == "Automatic");
                CHECK(options.at("manual") == "Manual");
                CHECK(ParseBehaviorMode("follow_game") == BehaviorMode::Automatic);
                CHECK(ParseBehaviorMode("manual") == BehaviorMode::Manual);
            }
        }
        CHECK(sawMode);
        std::string schemaText;
        CHECK(ReadFileText(FindProjectRoot() /
            "dist/SFSE/Plugins/OSF/Settings/schemas/osf.suit-protocol.json", schemaText));
        CHECK(schemaText.find("\"follow_game\": \"Automatic\"") <
            schemaText.find("\"manual\": \"Manual\""));

        // The pre-migration file also shipped a proxy.spring block. That
        // feature was removed outright, so there is nothing left to anchor.
        CHECK(defaults.find("proxy.spring.enabled") == defaults.end());
    }

    // The delivery format has two traps: a float default can arrive
    // integer-shaped, and string-shaped values arrive quoted.
    void TestUISettingValueParsing()
    {
        LiveSettings settings;

        CHECK(ApplySetting("behavior.deferralTimeoutSeconds", 8, settings) ==
            SettingApply::Applied);
        CHECK(settings.protocol.deferralTimeoutSeconds == 8.0);
        CHECK(ApplySetting("behavior.deferralTimeoutSeconds", 0.5, settings) ==
            SettingApply::BadValue);
        CHECK(ApplySetting("behavior.deferralTimeoutSeconds", 31, settings) ==
            SettingApply::BadValue);
        CHECK(settings.protocol.deferralTimeoutSeconds == 8.0);

        // Smart mode's own rules were retired. A replayed saved value is not
        // an error, and it changes nothing.
        const LiveSettings beforeRetired = settings;
        for (const auto* retired : { "behavior.autoUnsealWhenSafe",
                 "behavior.tacticalSealInCombat",
                 "behavior.shipExitAnticipation" }) {
            CHECK(ApplySetting(retired, false, settings) ==
                SettingApply::Ignored);
        }
        CHECK(settings == beforeRetired);

        CHECK(ApplySetting("animation.fullSpeed", 8.0, settings) ==
            SettingApply::Ignored);
        CHECK(ApplySetting("animation.quickSpeed", 8.0, settings) ==
            SettingApply::Ignored);
        CHECK(ApplySetting("hotkeys.holdHelmet", "", settings) ==
            SettingApply::Ignored);

        CHECK(ApplySetting("animation.manualStyle", "quick", settings) ==
            SettingApply::Applied);
        CHECK(settings.manualStyle == AnimationStyle::Quick);
        CHECK(ApplySetting("animation.manualStyle", 1, settings) ==
            SettingApply::BadValue);
        CHECK(settings.manualStyle == AnimationStyle::Quick);

        CHECK(ApplySetting("mode", "manual", settings) ==
            SettingApply::Applied);
        CHECK(settings.mode == BehaviorMode::Manual);
        // An unrecognized option string must NOT silently hand a Manual-mode
        // user back to Smart; it is a bad value like every other key's.
        CHECK(ApplySetting("mode", "garbage", settings) ==
            SettingApply::BadValue);
        CHECK(settings.mode == BehaviorMode::Manual);
        CHECK(!ParseBehaviorMode("garbage").has_value());
        CHECK(ParseBehaviorMode("follow_game") == BehaviorMode::Automatic);
        CHECK(!ParseBehaviorMode("automatic").has_value());
        // The style keys report an unrecognized option the same way "mode"
        // does; they used to keep the current value and return kApplied, so
        // a renamed schema option produced a silent no-op with no log line.
        CHECK(!ParseAnimationStyle("Quick").has_value());
        CHECK(ParseAnimationStyle("quick") == AnimationStyle::Quick);
        CHECK(ParseAnimationStyle("adaptive") == AnimationStyle::Adaptive);
        CHECK(ApplySetting("animation.manualStyle", "garbage", settings) ==
            SettingApply::BadValue);
        CHECK(settings.manualStyle == AnimationStyle::Quick);
        CHECK(ApplySetting("animation.automaticStyle", "garbage", settings) ==
            SettingApply::BadValue);
        CHECK(ApplySetting("mode", "follow_game", settings) ==
            SettingApply::Applied);
        CHECK(settings.mode == BehaviorMode::Automatic);
        CHECK(ApplySetting("behavior.combatUnsealHoldSeconds", 2.5, settings) ==
            SettingApply::Applied);
        CHECK(settings.combatUnsealHoldSeconds == 2.5F);
        CHECK(ApplySetting("behavior.combatUnsealHoldSeconds", 16.0, settings) ==
            SettingApply::BadValue);
        CHECK(settings.combatUnsealHoldSeconds == 2.5F);
        CHECK(ApplySetting("behavior.safeDwellSeconds", -0.1, settings) ==
            SettingApply::BadValue);
        CHECK(ApplySetting("behavior.transitionCooldownSeconds", 6.0, settings) ==
            SettingApply::BadValue);

        CHECK(ApplySetting("proxy.enabled", false, settings) ==
            SettingApply::Applied);
        CHECK(!settings.helmetProxyEnabled);
        CHECK(ApplySetting("proxy.enabled", true, settings) ==
            SettingApply::Applied);
        CHECK(settings.helmetProxyEnabled);

        // The hotkey is delivered as a setting too; treating it as unknown
        // would log a spurious warning on every boot.
        CHECK(ApplySetting("hotkeys.toggle", "F10", settings) ==
            SettingApply::Ignored);
        CHECK(ApplySetting("hotkeys.toggle", "", settings) ==
            SettingApply::Ignored);

        // A stored value for the removed spring is just an unknown key now.
        CHECK(ApplySetting("proxy.spring.stiffness", 24.0, settings) ==
            SettingApply::UnknownKey);

        CHECK(ApplySetting("nonsense.key", 1, settings) ==
            SettingApply::UnknownKey);
        CHECK(ApplySetting("proxy.enabled", "yes", settings) ==
            SettingApply::BadValue);
        CHECK(settings.helmetProxyEnabled);
        CHECK(ApplySetting("behavior.deferralTimeoutSeconds", "8", settings) ==
            SettingApply::BadValue);
        CHECK(settings.protocol.deferralTimeoutSeconds == 8.0);
        CHECK(ApplySetting("behavior.rampDownAnticipation", true, settings) ==
            SettingApply::UnknownKey);

    }

    void TestSceneGraphReadsRejectInaccessibleMemory()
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

    void TestFrameProfilerAccumulatesZoneStats()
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

    void TestFrameProfilerSpikeAndWorstFrame()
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

    void TestAirlockRequiresOutwardActivationAndOccupancy()
    {
        AirlockCycle cycle;
        CHECK(!cycle.Poll(0)); // Merely approaching/passing never starts it.
        CHECK(!cycle.Activate(1, 3, false, 0)); // Inbound from vacuum.
        auto query = cycle.Activate(1, 3, true, 0).value();
        AirlockSnapshot sample{ 2, 3, 0, 1, 3, false };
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

    void TestAirlockPairedActivationRepliesAreIndependent()
    {
        for (const bool innerFirst : { true, false }) {
            AirlockCycle cycle;
            const auto inner = cycle.Activate(1, 4, true, 0).value();
            const auto outer = cycle.Activate(1, 3, true, 0).value();
            CHECK(inner.token != outer.token);
            CHECK(!cycle.Activate(1, 3, true, 0.1));
            const AirlockSnapshot sample{ 2, 3, 0, 4, 3, true };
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

    void TestAirlockHoldsCycleUntilConfirmedReturn()
    {
        AirlockCycle cycle;
        auto query = cycle.Activate(1, 3, true, 0).value();
        AirlockSnapshot sample{ 2, 3, 9, 1, 3, true };
        cycle.Complete(query.token, 1, sample, EnvironmentClass::Exposed, true, true, 0.1);
        CHECK(cycle.Active(0.1));
        CHECK(cycle.Companion() == 9);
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

    void TestAirlockRejectsStaleRepliesAndBoundsHolds()
    {
        AirlockCycle cycle;
        auto query = cycle.Activate(1, 3, true, 0).value();
        AirlockSnapshot sample{ 2, 3, 0, 4, 3, true };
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

    void TestAirlockRejectedRequestAndExteriorHandoff()
    {
        AirlockCycle cycle;
        auto query = cycle.Activate(1, 3, true, 0).value();
        AirlockSnapshot sample{ 2, 3, 0, 1, 3, true };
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

    void TestAirlockInteriorOverridesExteriorButNotExplicitSafety()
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

    void TestEnvironmentClassifierIsConservative()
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

    void TestEvidenceTrackerRejectsStaleReportsAcrossIdentityChange()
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

    void TestEvidenceTrackerIdentityChangeInvalidatesEvidence()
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

    void TestEvidenceTrackerResetClearsEverythingAndAdvancesGeneration()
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

    void TestActivityTrackerCombatEdgesAndHoldWindow()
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

    std::string SourceText(std::string_view relative)
    {
        std::string source;
        CHECK(ReadFileText(FindProjectRoot() / "src" / relative, source));
        return source;
    }

    // One member function's text, from its signature to its closing brace.
    std::string FunctionBody(const std::string& source, std::string_view signature)
    {
        const auto begin = source.find(signature);
        CHECK(begin != std::string::npos);
        const auto end = source.find("\n    }\n", begin);
        CHECK(end != std::string::npos);
        return source.substr(begin, end - begin);
    }

    void TestEnvironmentProbeUsesVerifiedLocationAccessor()
    {
        // Direct access compiled to PlayerCharacter+0xF20 and caused the
        // 1.16.244 crash. Keep both environment reads on the verified engine
        // accessor instead.
        const auto source = SourceText("Integration/StarfieldRuntime.cpp");
        CHECK(!source.contains("actor->currentLocation"));
        CHECK(source.contains("kGetCurrentLocationID{ 63412 }"));
        CHECK(FunctionBody(source, "EnvironmentIdentity StarfieldRuntime::ReadEnvironmentIdentity()").contains("ResolveCurrentLocation(actor)"));
        CHECK(FunctionBody(source, "EnvironmentProbe StarfieldRuntime::ProbeEnvironment()").contains("ResolveCurrentLocation(actor)"));
    }

    void TestProxyHitchGuardsStayOffHotPath()
    {
        const auto source = SourceText("Integration/StarfieldRuntime.cpp");
        const auto maintenance = FunctionBody(source, "void StarfieldRuntime::TickProxyMaintenance(bool loading)");
        CHECK(!maintenance.contains("LogTransform("));
        CHECK(maintenance.contains("EnsureProxy(loading)"));
        CHECK(maintenance.contains("AttachStowedProxy(loading)"));
        // An equipment change destroys the clone; a regenerated player 3D only rebinds it.
        const auto equipment = maintenance.find("if (helmetForm != m_proxyHelmetForm ||");
        const auto rebind = maintenance.find("if (m_proxyActorRoot && ", equipment);
        const auto rootReady = maintenance.find("if (!root) return;", rebind);
        CHECK(equipment != std::string::npos && rebind != std::string::npos && rootReady != std::string::npos);
        CHECK(maintenance.substr(equipment, rebind - equipment).contains("DestroyProxy()"));
        const auto rebindBody = maintenance.substr(rebind, rootReady - rebind);
        CHECK(rebindBody.contains("DetachProxyForRebind()") && !rebindBody.contains("DestroyProxy()"));

        const auto ensure = FunctionBody(source, "bool StarfieldRuntime::EnsureProxy(bool loading)");
        CHECK(!ensure.contains("ResolveActorRoot") && ensure.contains("ClearProxyBinding()"));
        CHECK(ensure.contains("loading ? \"loading\" : \"gameplay\""));
        const auto visibility = FunctionBody(source, "void StarfieldRuntime::SetStowedHelmetVisible(bool visible)");
        CHECK(visibility.contains("alreadyResolved") && !visibility.contains("EquippedHelmetForm"));
        CHECK(FunctionBody(source, "void StarfieldRuntime::LogHelmetDiagnostics() const").contains("LogTransform(\"actor root world\""));
        CHECK(source.contains("PerfZone::ProxyTargetLookup"));

        const auto service = SourceText("RuntimeService.cpp");
        CHECK(service.contains("\"LoadReconciliation\"") && service.contains("\"ForceReconciliation\""));
        const auto load = FunctionBody(service, "RuntimeService::ProcessEvent(const RE::TESLoadGameEvent&");
        CHECK(load.contains("ReconcileOrigin::Load") && !load.contains("ReconcileOrigin::Forced"));
        // Equipment events can arrive on workers: copy only, resolve on the frame drain.
        const auto equip = FunctionBody(service, "RuntimeService::ProcessEvent(const RE::TESEquipEvent& event");
        CHECK(equip.contains("event.equipped") && equip.contains("actorID == 0x14") && equip.contains("m_companionActorID.load") && equip.contains("Enqueue(EquipmentCommand{"));
        CHECK(!equip.contains("LookupByID") && !equip.contains("EquippedHelmetForm"));
        CHECK(service.contains("RE::TESEquipEvent::GetEventSource()"));
        CHECK(service.contains("HANDS BUSY"));
    }

    void TestFrameProfilerResetClears()
    {
        FrameProfiler profiler{ 1.0 };
        profiler.BeginFrameAt(0.0);
        profiler.Record(PerfZone::SceneStart, 3.0);
        profiler.EndFrameAt(4.0);
        CHECK(profiler.Frames() == 1);
        CHECK(profiler.Spikes() == 1);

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
    }

    void TestHairSnapshotHotPathAndAttribution()
    {
        // Regression: diagnostic VirtualQuery calls per object/RTTI field
        // turned the facegen scan into 160-804 ms of game-thread work.
        std::string source;
        CHECK(ReadFileText(FindProjectRoot() / "src/Util/SceneGraph.cpp", source));
        const auto begin = source.find("bool ReadObjectType(");
        const auto end = source.find("std::uintptr_t NodeVirtual(", begin);
        CHECK(begin != std::string::npos && end != std::string::npos);
        const auto snapshot = source.substr(begin, end - begin);
        for (const auto* expensive : { "VirtualQuery(", "IsReadableRange(",
            "GraphRead::", "ReadChildArray(" }) {
            CHECK(snapshot.find(expensive) == std::string::npos);
        }
        CHECK(snapshot.find("__except (EXCEPTION_EXECUTE_HANDLER)") != std::string::npos);
        CHECK(snapshot.find("r.InImage(getRtti)") != std::string::npos);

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

    // 2026-10-16 crash: the engine's lock-free cached read of the hide value
    // faulted while an equipment change rebuilt the cache. Every per-frame
    // read must go through the guarded helper, never the bare accessor.
    void TestHideValueReadsAreGuarded()
    {
        const auto source = SourceText("Integration/StarfieldRuntime.cpp");
        CHECK(!source.contains("actor->GetActorValue("));
        CHECK(FunctionBody(source, "void StarfieldRuntime::RefreshHelmetPresentation()").contains("ReadHideActorValue(*actor, *m_hideHelmetAV)"));
        CHECK(FunctionBody(source, "EnvironmentProbe StarfieldRuntime::ProbeEnvironment()").contains("ReadHideActorValue(*actor, *m_hideHelmetAV)"));
        // The fast path is trusted only where vslot 1 is the verified function.
        CHECK(source.contains("kGetActorValueRVA = 0x19776F0"));
        CHECK(source.contains("function == REL::Offset(kGetActorValueRVA).address()"));
    }

    void TestSharedAutomaticMotionsStaggerByTargetAndCell()
    {
        for (const auto target : { TargetState::Unsealed, TargetState::Sealed }) {
            CompanionStagger stagger;
            Status player;
            player.sceneHandle = 12;
            player.active = Request{ .target = target, .reason = target == TargetState::Sealed ?
                RequestReason::AnticipatedExposure : RequestReason::ExternalPolicy };
            stagger.Observe(10.0, 7, player);
            CHECK(stagger.Until(7, target) == 12.0);
            CHECK(stagger.Until(8, target) == 0.0);
            CHECK(stagger.Until(7, TargetFor(!IsSealed(target))) == 0.0);
            stagger.Observe(10.5, 7, player);
            CHECK(stagger.Until(7, target) == 12.0);

            FakeRuntime runtime;
            Protocol protocol(runtime, ProtocolConfig{ .safeDwellSeconds = 0.0, .deferralTimeoutSeconds = 0.1 });
            protocol.Reconcile(TargetFor(!IsSealed(target)));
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
            player.active->reason = RequestReason::Manual;
            stagger.Observe(40.0, 7, player);
            CHECK(stagger.Until(7, target) == 0.0);
        }
    }

    void TestStaggerBypassesManualInstantAndExposure()
    {
        for (const auto environment : { EnvironmentClass::Exposed, EnvironmentClass::Unknown }) {
            FakeRuntime runtime;
            Protocol protocol(runtime);
            protocol.Reconcile(TargetState::Unsealed);
            protocol.Submit({ .target = TargetState::Sealed, .reason = RequestReason::AnticipatedExposure });
            protocol.Tick(Context{ .nowSeconds = 10.0, .environment = environment, .automaticTransitionAfter = 12.0 });
            CHECK(runtime.startedTransitions.size() == 1);
        }
        for (const auto target : { TargetState::Unsealed, TargetState::Sealed }) {
            for (const bool instant : { false, true }) {
                FakeRuntime runtime;
                Protocol protocol(runtime, ProtocolConfig{ .safeDwellSeconds = 0.0 });
                protocol.Reconcile(TargetFor(!IsSealed(target)));
                protocol.Submit({ .target = target,
                    .reason = instant ? RequestReason::ExternalPolicy : RequestReason::Manual,
                    .style = instant ? AnimationStyle::Instant : AnimationStyle::Full });
                protocol.Tick(Context{ .nowSeconds = 10.0, .environment = EnvironmentClass::Breathable,
                    .automaticTransitionAfter = 12.0 });
                if (instant) CHECK(protocol.GetStatus().stable == target);
                else CHECK(runtime.startedTransitions.size() == 1);
            }
        }
        FakeRuntime runtime;
        Protocol protocol(runtime);
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit({ .target = TargetState::Sealed, .reason = RequestReason::UnsafeEnvironment,
            .priority = Priority::Critical });
        protocol.Tick(Context{ .nowSeconds = 10.0, .environment = EnvironmentClass::Breathable,
            .automaticTransitionAfter = 12.0 });
        CHECK(runtime.visualSealed && !protocol.GetStatus().active);
    }

    void TestDepartureCancellationDuringCompanionStagger()
    {
        FakeRuntime runtime;
        Protocol protocol(runtime);
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit({ .target = TargetState::Sealed, .reason = RequestReason::AnticipatedExposure });
        protocol.Tick(Context{ .nowSeconds = 10.0, .environment = EnvironmentClass::Breathable,
            .automaticTransitionAfter = 12.0 });
        CHECK(protocol.GetStatus().pending && !protocol.GetStatus().active);
        protocol.CancelAnticipatedExposure();
        protocol.Tick(Ctx(13.0));
        CHECK(runtime.startedTransitions.empty());
        CHECK(!runtime.visualSealed && runtime.stowedHelmetVisible);
    }

    void TestStaggerDoesNotConsumeDeferralTimeout()
    {
        FakeRuntime runtime;
        Protocol protocol(runtime, ProtocolConfig{ .safeDwellSeconds = 0.0, .deferralTimeoutSeconds = 1.0 });
        protocol.Reconcile(TargetState::Sealed);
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

    void TestFollowerRecoverySurvivesAnUnobservedLoadingPause()
    {
        FollowerDiscovery followers;
        CHECK(followers.Complete(*followers.Poll(0), 0x5986, FollowerState::Following, 0));
        CHECK(!followers.AwaitingRoster(0, true, false));
        // No loading frames ran while a door transition blocked the drain.
        CHECK(followers.Target(20) == 0);
        CHECK(followers.AwaitingRoster(20, true, false));
        CHECK(followers.Complete(*followers.Poll(21), 0, FollowerState::Unavailable, 21));
        CHECK(followers.AwaitingRoster(24.9, true, false));
        CHECK(!followers.AwaitingRoster(25, true, false));
        CHECK(!followers.AwaitingRoster(26, true, false)); // No indefinite renewal.
        CHECK(followers.Complete(*followers.Poll(26), 0x5986, FollowerState::Following, 26));
        CHECK(!followers.AwaitingRoster(26, true, false));
        CHECK(followers.Target(26) == 0x5986);
        CHECK(followers.AwaitingRoster(40, true, false));
        CHECK(followers.Complete(*followers.Poll(40), 0x5986, FollowerState::Waiting, 40));
        CHECK(!followers.AwaitingRoster(40, true, false));
        CHECK(followers.Target(40) == 0);
        CHECK(followers.AwaitingRoster(50, true, false));
        CHECK(followers.Complete(*followers.Poll(50), 0, FollowerState::None, 50));
        CHECK(!followers.AwaitingRoster(50, true, false));
        CHECK(followers.AwaitingRoster(60, true, false));
        CHECK(!followers.AwaitingRoster(60, false, false)); // Settings off is immediate.
        followers.Reset();
        CHECK(followers.AwaitingRoster(70, true, true));
        CHECK(followers.AwaitingRoster(74, true, false));
        CHECK(!followers.AwaitingRoster(75, true, false));
    }

    void TestFollowerReportsExpireAndCannotCrossLoads()
    {
        FollowerDiscovery followers;
        const auto old = *followers.Poll(0.0);
        CHECK(!followers.Poll(0.5));
        followers.Reset();
        const auto current = *followers.Poll(1.0);
        CHECK(current != old);
        CHECK(!followers.Complete(old, 0x5986, FollowerState::Following, 1.1));
        CHECK(followers.Target(1.1) == 0);
        CHECK(followers.Complete(current, 0x5986, FollowerState::Following, 1.2));
        CHECK(followers.Target(1.2) == 0x5986);
        CHECK(!followers.Complete(current, 0x59A9, FollowerState::Following, 1.3));
        CHECK(followers.Target(4.3) == 0);
        const auto timedOut = *followers.Poll(5.0);
        CHECK(!followers.Complete(timedOut, 0x5986, FollowerState::Following, 10.0));
        const auto retried = *followers.Poll(10.0);
        CHECK(retried != timedOut);
        CHECK(followers.Complete(retried, 0x59A9, FollowerState::Following, 10.1));
        CHECK(followers.Target(10.1) == 0x59A9);
    }

    void TestFollowerWaitDismissAndAmbiguityWithdrawSelection()
    {
        FollowerDiscovery followers;
        const auto report = [&](double now, std::uint32_t actor, FollowerState state) {
            CHECK(followers.Complete(*followers.Poll(now), actor, state, now));
        };
        report(0, 0x5986, FollowerState::Following);
        CHECK(followers.Target(0) == 0x5986);
        report(1, 0x5986, FollowerState::Waiting);
        CHECK(followers.Target(1) == 0);
        CHECK(followers.Actor(1) == 0x5986);
        report(2, 0x5986, FollowerState::Following);
        CHECK(followers.Target(2) == 0x5986);
        report(3, 0, FollowerState::None);
        CHECK(followers.Target(3) == 0);
        report(4, 0, FollowerState::Unavailable);
        CHECK(followers.Target(4) == 0);
        report(5, 0x14, FollowerState::Following);
        CHECK(followers.Target(5) == 0);
        report(6, 0, FollowerState::Following);
        CHECK(followers.State(6) == FollowerState::Unavailable);
    }

    void TestCompanionCleanupKeepsSuppressionThroughMissingRoster()
    {
        for (const auto reason : { CompanionReleaseReason::Explicit, CompanionReleaseReason::PresentationConflict }) {
            CompanionCleanup cleanup;
            FollowerDiscovery followers;
            constexpr std::uint32_t actor = 0x5986;
            CHECK(followers.Complete(*followers.Poll(10.0), actor, FollowerState::Following, 10.0));
            cleanup.Request(reason);
            CHECK(cleanup.Requested() && cleanup.SuppressRebind());
            // Cleanup is still waiting on unloaded 3D when the roster expires.
            CHECK(followers.AwaitingRoster(14.0, true, false));
            CHECK(!followers.AwaitingRoster(19.0, true, false));
            CHECK(followers.State(19.0) == FollowerState::Unavailable);
            cleanup.Request(CompanionReleaseReason::RosterUnavailable);
            cleanup.Request(CompanionReleaseReason::RosterUnavailable);
            CHECK(cleanup.SuppressRebind());
            CHECK(followers.Complete(*followers.Poll(20.0), actor, FollowerState::Following, 20.1));
            CHECK(followers.Target(20.1) == actor);
            // The same follower returned; no selection change authorized a new
            // session after the existing presentation is finally restored.
            CHECK(cleanup.Requested() && cleanup.SuppressRebind());
        }
    }

    void TestCompanionCleanupAllowsConfirmedSelectionRetry()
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

    void TestCompanionCleanupFinishesBeforeRosterRecovery()
    {
        constexpr std::uint32_t actor = 0x5986;
        for (const auto reason : { CompanionReleaseReason::Explicit, CompanionReleaseReason::PresentationConflict }) {
            CompanionCleanup cleanup;
            FollowerDiscovery followers;
            PresentationState ownership;
            CHECK(followers.Complete(*followers.Poll(10.0), actor, FollowerState::Following, 10.0));
            CHECK(ownership.BindCompanion(actor, true));
            std::uint32_t bits{};
            std::uint64_t epoch{};
            CHECK(ownership.TakeLoaded(actor, bits, epoch));
            CHECK(ownership.Publish(actor, 0x140, epoch));
            cleanup.Request(reason);

            // The actor remains owned while 3D restoration is pending. The
            // roster expires independently and does not authorize reacquisition.
            CHECK(followers.AwaitingRoster(14.0, true, false));
            CHECK(!followers.AwaitingRoster(19.0, true, false));
            cleanup.Request(CompanionReleaseReason::RosterUnavailable);
            CHECK(followers.Target(19.0) == 0);
            CHECK(!ownership.ClearCompanion(actor, epoch));
            CHECK(ownership.Publish(actor, 0, epoch));
            CHECK(ownership.ClearCompanion(actor, epoch));
            const auto suppressed = cleanup.SuppressedActor(actor, true);
            CHECK(suppressed == actor);

            CHECK(followers.Complete(*followers.Poll(20.0), actor, FollowerState::Following, 20.1));
            CHECK(!followers.AwaitingRoster(20.1, true, false));
            CHECK(followers.Target(20.1) == suppressed); // Same follower stays excluded.
            CHECK(cleanup.SuppressedActor(actor, false) == 0); // Manual cleanup adds no automatic suppression.
            cleanup.Request(CompanionReleaseReason::SelectionChanged);
            CHECK(cleanup.SuppressedActor(actor, true) == 0);
        }
    }

    void TestAutomaticCompanionOwnershipSurvivesLoadUntilCleanup()
    {
        PresentationState state;
        CHECK(state.BindCompanion(0x5986, true));
        std::uint32_t bits{};
        std::uint64_t epoch{};
        CHECK(state.TakeLoaded(0x5986, bits, epoch));
        CHECK(state.Publish(0x5986, 0x140, epoch));
        const auto saved = state.Save();
        state.Load(saved);
        CHECK(state.Save().companionAutomatic);
        CHECK(!state.ClearCompanion(0x5986, epoch));
        CHECK(state.TakeLoaded(0x5986, bits, epoch));
        CHECK(bits == 0x140);
        CHECK(!state.BindCompanion(0x59A9, true));
        CHECK(!state.ClearCompanion(0x5986, epoch));
        CHECK(state.Publish(0x5986, 0, epoch));
        CHECK(state.ClearCompanion(0x5986, epoch));
        CHECK(!state.Save().companionAutomatic);
        CHECK(state.BindCompanion(0x59A9));
        CHECK(!state.Save().companionAutomatic);
    }

    void TestPresentationOwnershipIsIndependentAcrossActorsAndLoads()
    {
        PresentationState store;
        constexpr std::uint32_t companion = 0x1234;
        std::uint32_t playerBits{}, companionBits{};
        std::uint64_t playerEpoch{}, companionEpoch{};
        CHECK(store.BindCompanion(companion));
        CHECK(!store.BindCompanion(0) && !store.BindCompanion(0x14) && !store.BindCompanion(0x5678));
        CHECK(store.TakeLoaded(0x14, playerBits, playerEpoch));
        CHECK(store.TakeLoaded(companion, companionBits, companionEpoch));
        CHECK(store.Publish(0x14, 3, playerEpoch));
        CHECK(store.Publish(companion, 40, companionEpoch));
        CHECK(store.Save().player == 3 && store.Save().companion == 40);
        CHECK(!store.ClearCompanion(companion, companionEpoch)); // Restoration still owed.
        const auto saved = store.Save();
        store.Load(saved);
        CHECK(!store.Publish(0x14, 0, playerEpoch));
        CHECK(!store.Publish(companion, 0, companionEpoch));
        CHECK(store.TakeLoaded(0x14, playerBits, playerEpoch) && playerBits == 3);
        CHECK(!store.TakeLoaded(0x14, playerBits, playerEpoch));
        CHECK(store.TakeLoaded(companion, companionBits, companionEpoch) && companionBits == 40);
        CHECK(store.Publish(companion, 0, companionEpoch));
        CHECK(store.ClearCompanion(companion, companionEpoch));
        CHECK(!store.Publish(companion, 40, companionEpoch));
        CHECK(store.Save().player == 3);
        // A legacy player-only save removes the companion without borrowing its bits.
        store.Load({ .player = 5 });
        CHECK(store.TakeLoaded(0x14, playerBits, playerEpoch) && playerBits == 5);
        CHECK(!store.TakeLoaded(companion, companionBits, companionEpoch));
        CHECK(store.Save().companionForm == 0);
    }

    void TestTwoActorsKeepSceneCuesHairAndPropsIndependent()
    {
        FakeRuntime playerRuntime, companionRuntime;
        playerRuntime.visualSealed = companionRuntime.visualSealed = true;
        companionRuntime.nextHandle = 200;
        Protocol player{ playerRuntime }, companion{ companionRuntime };
        SceneOwnership playerScene, companionScene;
        player.Reconcile(TargetState::Sealed);
        companion.Reconcile(TargetState::Sealed);
        const auto cue = [&](std::int32_t handle, std::string_view value, std::int32_t currentPlayer, std::int32_t currentCompanion) {
            // Actor-less lifecycle cues still route only by owned scene identity.
            if (playerScene.Accepts(handle, true, currentPlayer)) player.OnCue(handle, value);
            if (companionScene.Accepts(handle, true, currentCompanion)) companion.OnCue(handle, value);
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
        const Request unseal{ .target = TargetState::Unsealed, .reason = RequestReason::Manual, .priority = Priority::High };
        player.Submit(unseal);
        player.Tick(Ctx(1.0));
        CHECK(playerRuntime.hairFade == 0 && companionRuntime.hairFade == 1);
        companion.Submit(unseal);
        companion.Tick(Ctx(1.0));
        CHECK(companionRuntime.hairFade == 0);
        cue(100, "suitprotocol.transition.commit", 100, 200);
        cue(100, "suitprotocol.stow.handoff", 100, 200);
        CHECK(!playerRuntime.visualSealed && companionRuntime.visualSealed);
        CHECK(playerRuntime.stowedHelmetVisible && !companionRuntime.stowedHelmetVisible);
        CHECK(!playerScene.Accepts(100, false, 100));
        companion.Interrupt(InterruptReason::EquipmentChanged);
        CHECK(companionRuntime.visualSealed && companionRuntime.hairFade == 1);
        CHECK(player.GetStatus().active && playerRuntime.hairFade == 0);
        player.OnSceneEnd(100, true);
        playerScene.Reset();
        CHECK(!player.GetStatus().active && playerRuntime.stowedHelmetVisible && playerRuntime.hairFade == 1);
        CHECK(!playerScene.Accepts(100, true, 100));
        companion.ResetForLoad();
        companionScene.Reset();
        cue(200, "suitprotocol.helmet.hide_head", 0, 0);
        CHECK(companionRuntime.visualSealed);
        CHECK(!playerScene.Accepts(0, true, 0));
        // A previous scene's late end cannot clear ownership during a new start.
        playerScene.EndStart(100);
        playerScene.BeginStart();
        CHECK(!playerScene.Accepts(100, true, 101));
        CHECK(playerScene.Accepts(101, true, 101));
        CHECK(!playerScene.Accepts(101, false, 101));
        playerScene.EndStart(101);
        CHECK(playerScene.Accepts(101, true, 0)); // End callbacks can follow roster removal.
    }

    void TestRuntimeShutdownGuardsPrecedeEngineMutation()
    {
        const auto runtime = SourceText("Integration/StarfieldRuntime.cpp");
        CHECK(runtime.contains("return !main || main->quitGame || main->resetGame;"));
        // Quit can begin between the two actor-value writes: each needs a fresh check.
        const auto setter = FunctionBody(runtime, "void StarfieldRuntime::SetVisualSealed(bool sealed)");
        const auto firstWrite = setter.find("actor->SetActorValue");
        const auto secondWrite = setter.find("actor->SetActorValue", firstWrite + 1);
        CHECK(firstWrite != std::string::npos && secondWrite != std::string::npos);
        CHECK(setter.find("EngineMutationBlocked()") < firstWrite);
        CHECK(setter.find("EngineMutationBlocked()", firstWrite) < secondWrite);
        const auto tick = FunctionBody(SourceText("RuntimeService.cpp"), "void RuntimeService::Tick()");
        CHECK(tick.find("EngineMutationBlocked()") < tick.find("m_protocol->Tick("));
    }

    Context WithDeferral(Context context, DeferralReason reason)
    {
        context.deferral = reason;
        return context;
    }

    // Notifications are the only uppercase FakeRuntime events. Automatic
    // fallbacks must stay silent.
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
        return vanilla.Observe(protocol, runtime, AnimationStyle::Adaptive,
            runtime.VisualSealed() ? TargetState::Sealed : TargetState::Unsealed);
    }

    void FinishActiveScene(Protocol& protocol)
    {
        const auto handle = protocol.GetStatus().sceneHandle;
        CHECK(handle != 0);
        protocol.OnCue(handle, "suitprotocol.transition.commit");
        protocol.OnSceneEnd(handle, true);
    }

    // Vanilla's actor-value decision is the only trigger. The committed state
    // is held until the motion commits; the final state is always vanilla's.
    void TestAutomaticVanillaFlipTriggersRemovalAndEquip()
    {
        FakeRuntime runtime;
        runtime.visualSealed = true;
        Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0 } };
        protocol.Reconcile(TargetState::Sealed);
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
        CHECK(status.active->reason == RequestReason::ExternalPolicy);
        CHECK(status.active->style == AnimationStyle::Full);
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
        CHECK(status.active->style == AnimationStyle::Full);
        FinishActiveScene(protocol);
        status = protocol.GetStatus();
        CHECK(status.stable == TargetState::Sealed && runtime.visualSealed);
        CHECK(!runtime.stowedHelmetVisible);
        CHECK(status.automaticFallbacks == 0);
        CHECK(runtime.startedTransitions.size() == 2);
        CHECK(!Notified(runtime));
    }

    void TestHelmetPreferenceSurvivesArrivalRoundTrip()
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

    void TestCompanionSuitOwnershipAndInterruptedRestoration()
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

    void TestCompanionSaveBetweenShipExitAndCleanupWrites()
    {
        constexpr std::uint32_t companion = 0x5986;
        // All baseline preferences, both sides of a ship door, and either an
        // active presentation change or restoration of the companion's outfit.
        for (unsigned baseline = 0; baseline < 8; ++baseline) {
            const HelmetPresentation::Values original{ (baseline & 1) != 0, (baseline & 2) != 0, (baseline & 4) != 0 };
            for (const bool sourceCanHide : { false, true }) {
                for (const bool sourceSealed : { false, true }) {
                    for (const bool destinationCanHide : { false, true }) {
                        for (const bool releasing : { false, true }) {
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
                            for (const auto actual : stages) {
                                for (const bool loadedCanHide : { false, true }) {
                                    PresentationState store;
                                    std::uint32_t bits{};
                                    std::uint64_t epoch{};
                                    CHECK(store.BindCompanion(companion, true));
                                    CHECK(store.TakeLoaded(companion, bits, epoch));
                                    CHECK(store.Publish(companion, journal, epoch));
                                    store.Load(store.Save());
                                    CHECK(!store.Publish(companion, 0, epoch)); // Outgoing session cannot erase the loaded debt.
                                    CHECK(!store.ClearCompanion(companion, epoch));
                                    CHECK(!store.BindCompanion(0x59A9, true)); // Cleanup retains the slot.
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
                        }
                    }
                }
            }
        }
    }

    void TestHelmetPresentationSaveAndExternalOwnership()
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

    void TestSaveBetweenCosmeticWritesKeepsPreference()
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

    void TestArrivalPolicyIndependentOfPresentation()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0 } };
        protocol.Reconcile(TargetState::Sealed);
        VanillaPresentationObserver observer;
        HelmetPresentation presentation;
        presentation.Observe({ true, false });
        double now = 0.0;
        for (const bool indoors : { true, false, true }) {
            const auto desired = presentation.VanillaSealed(indoors) ? TargetState::Sealed : TargetState::Unsealed;
            observer.Forget();
            CHECK(observer.Observe(protocol, runtime, AnimationStyle::Full, desired) == VanillaEdge::Decision);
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

    void TestDoorReturnCancelsDeferredAutomaticDecision()
    {
        for (const bool initiallySealed : { false, true }) {
            FakeRuntime runtime;
            Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0 } };
            const auto initial = initiallySealed ? TargetState::Sealed : TargetState::Unsealed;
            const auto other = initiallySealed ? TargetState::Unsealed : TargetState::Sealed;
            protocol.Reconcile(initial);
            VanillaPresentationObserver observer;
            observer.Observe(protocol, runtime, AnimationStyle::Full, initial);
            observer.Observe(protocol, runtime, AnimationStyle::Full, other);
            protocol.Tick(WithDeferral(Ctx(1.0), DeferralReason::Sprinting));
            CHECK(protocol.GetStatus().pending.has_value());
            observer.Forget();
            CHECK(observer.Observe(protocol, runtime, AnimationStyle::Full, initial) == VanillaEdge::Decision);
            CHECK(!protocol.GetStatus().pending);
            protocol.Tick(Ctx(10.0));
            CHECK(!protocol.GetStatus().active && runtime.startedTransitions.empty());
            CHECK(protocol.GetStatus().automaticFallbacks == 0);
        }
    }

    void TestDoorTransitCannotExpirePendingRemoval()
    {
        for (const auto style : { AnimationStyle::Adaptive, AnimationStyle::Instant }) {
            FakeRuntime runtime;
            Protocol protocol{ runtime };
            protocol.Reconcile(TargetState::Sealed);
            VanillaPresentationObserver observer;
            observer.Observe(protocol, runtime, style, TargetState::Sealed);
            observer.Observe(protocol, runtime, style, TargetState::Unsealed);
            // The old indoor policy can persist throughout a ten-second fade.
            // Even an already-expired timeout cannot swap during transit.
            protocol.Tick(WithDeferral(Ctx(1.0), DeferralReason::WeaponDrawn));
            DoorTransit transit;
            transit.Begin(0x123, 1.1);
            for (const double time : { 1.1, 6.1, 11.0 }) {
                CHECK(transit.Waiting(0x123, time));
                protocol.Tick(WithDeferral(Ctx(time), DeferralReason::Loading));
                CHECK(runtime.visualSealed);
                CHECK(protocol.GetStatus().pending.has_value());
                CHECK(protocol.GetStatus().automaticFallbacks == 0);
            }
            CHECK(!transit.Waiting(0x456, 11.1));
            observer.Forget();
            observer.Observe(protocol, runtime, style, TargetState::Sealed);
            protocol.Tick(WithDeferral(Ctx(11.1, true), DeferralReason::WeaponDrawn));
            protocol.Tick(Ctx(20.0, true));
            CHECK(runtime.visualSealed && !protocol.GetStatus().pending);
            CHECK(!protocol.GetStatus().active && runtime.startedTransitions.empty());
            CHECK(protocol.GetStatus().automaticFallbacks == 0);
        }
    }

    void TestDoorTransitReleasesOnArrivalExpiryAndReset()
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

    void TestDeferralTimeoutRestartsAfterTransit()
    {
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Sealed);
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
    void TestAutomaticExposureSealIsAnimatedAndDeferrable()
    {
        const Request exposure{
            .target = TargetState::Sealed,
            .reason = RequestReason::UnsafeEnvironment,
            .priority = Priority::High,
            .style = AnimationStyle::Adaptive
        };
        {
            FakeRuntime runtime;
            Protocol protocol{ runtime };
            protocol.Reconcile(TargetState::Unsealed);
            protocol.Submit(Request{ .target = TargetState::Unsealed,
                .reason = RequestReason::Manual, .priority = Priority::High });
            CHECK(protocol.GetStatus().manualOverride == TargetState::Unsealed);
            protocol.Submit(exposure);
            CHECK(!protocol.GetStatus().manualOverride);
            protocol.Tick(Ctx(1.0, true));
            const auto status = protocol.GetStatus();
            CHECK(status.active.has_value());
            CHECK(status.active->style == AnimationStyle::Full);
        }
        {
            FakeRuntime runtime;
            Protocol protocol{ runtime, ProtocolConfig{ .deferralTimeoutSeconds = 2.0 } };
            protocol.Reconcile(TargetState::Unsealed);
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
    void TestAutomaticMotionWaitsOutEachDeferral()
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
                Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0 } };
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
                CHECK(status.active->style == AnimationStyle::Full);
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
            FakeRuntime runtime;
            runtime.visualSealed = true;
            Protocol protocol{ runtime };
            protocol.Reconcile(TargetState::Sealed);
            protocol.Submit(Request{ .target = TargetState::Unsealed,
                .reason = RequestReason::Manual, .priority = Priority::High,
                .style = AnimationStyle::Full });
            protocol.Tick(WithDeferral(Ctx(1.0), DeferralReason::Sprinting));
            CHECK(protocol.GetStatus().active.has_value());
        }
        // An Instant automatic style has nothing to wait for.
        {
            FakeRuntime runtime;
            runtime.visualSealed = true;
            Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0 } };
            protocol.Reconcile(TargetState::Sealed);
            protocol.Submit(Request{ .target = TargetState::Unsealed,
                .reason = RequestReason::ExternalPolicy, .priority = Priority::Medium,
                .style = AnimationStyle::Instant });
            protocol.Tick(WithDeferral(Ctx(1.0), DeferralReason::Combat));
            const auto status = protocol.GetStatus();
            CHECK(status.stable == TargetState::Unsealed && !runtime.visualSealed);
            CHECK(runtime.startedTransitions.empty());
            CHECK(status.automaticFallbacks == 0);
        }
    }

    void TestHelmetModelFitsRequireBothPaths()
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
        const auto& fit = fits.front();
        CHECK(FittedHelmetScene("suitprotocol.route.helmet.hold", &fit) ==
            "suitprotocol.route.helmet.hold.fit." + std::string{ fit.id });
        CHECK(FittedHelmetScene("custom.scene", &fit) == "custom.scene");
        CHECK(FittedHelmetScene("suitprotocol.route.helmet.hold", nullptr) == "suitprotocol.route.helmet.hold");
    }

    void TestHelmetAlignmentComposesInPropSpace()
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

    void TestGeneratedHelmetScenesPreserveTheCueContract()
    {
        const auto root = FindProjectRoot();
        std::ifstream baseStream{ root / "dist/OSF/SuitProtocol/suitprotocol.osf.json" };
        std::ifstream generatedStream{ root / "dist/OSF/SuitProtocol/helmet-model-fits.osf.json" };
        CHECK(baseStream.good() && generatedStream.good());
        const auto base = nlohmann::json::parse(baseStream);
        const auto generated = nlohmann::json::parse(generatedStream);
        CHECK(generated["scenes"].size() == base["scenes"].size() * HelmetModelFits().size());
        CHECK(generated["props"].size() == HelmetModelFits().size());
        for (const auto& [key, value] : base.items()) {
            if (key != "name" && key != "props" && key != "scenes") CHECK(generated.at(key) == value);
        }
        for (const auto& fit : HelmetModelFits()) {
            const auto templateID = "helmet_" + std::string{ fit.id };
            const auto& prop = generated.at("props").at(templateID);
            CHECK(prop["source"] == base["props"]["helmet"]["source"]);
            CHECK(prop["node"] == "R_AnimObject1");
            ProxyAttachment attachment;
            attachment.position = prop.at("position").get<std::array<float, 3>>();
            attachment.rotation = prop.at("rotation").get<std::array<float, 3>>();
            const auto propTransform = AlignHelmetPlacement(attachment, nullptr);
            for (std::size_t i = 0; i < 9; ++i) CHECK(std::abs(propTransform.rotation[i] - fit.rotation[i]) < 1e-6F);
            for (std::size_t i = 0; i < 3; ++i) CHECK(std::abs(propTransform.translation[i] - fit.translation[i]) < 1e-6F);
            for (const auto& scene : base.at("scenes")) {
                const auto id = FittedHelmetScene(scene.at("id").get<std::string>(), &fit);
                const auto found = std::find_if(generated["scenes"].begin(), generated["scenes"].end(),
                    [&](const auto& candidate) { return candidate.at("id") == id; });
                CHECK(found != generated["scenes"].end());
                if (found == generated["scenes"].end()) continue;
                auto restored = *found;
                restored["id"] = scene["id"];
                for (auto& stage : restored["stages"]) {
                    if (!stage.contains("action")) continue;
                    for (auto& action : stage["action"]) {
                        if (action.value("type", "") == "osf.prop.attach" && action.value("prop", "") == "helmet") {
                            CHECK(action.at("use") == templateID);
                            action.erase("use");
                        }
                    }
                }
                CHECK(restored == scene);
            }
        }
        std::string packager;
        CHECK(ReadFileText(root / "packaging/build-archive.ps1", packager));
        CHECK(packager.find("OSF\\SuitProtocol\\helmet-model-fits.osf.json") != std::string::npos);
    }

    // Waiting cannot fit a helmet, so an unfitted one swaps instantly at once.
    void TestAutomaticWithoutFittedProfileUsesInstantSwap()
    {
        CHECK(HasFittedProfile(kDefaultProfileFittedHelmet, nullptr));
        CHECK(!HasFittedProfile(0x00012345, nullptr));
        CHECK(HasFittedProfile(0x00012345, nullptr, true));
        HelmetProfile fitted;
        CHECK(HasFittedProfile(0x00012345, &fitted));
        HelmetProfile integrated;
        integrated.kind = HelmetProfileKind::Integrated;
        CHECK(!HasFittedProfile(kDefaultProfileFittedHelmet, &integrated));
        CHECK(!HasFittedProfile(0x00012345, &integrated, true));
        CHECK(IsPermanentDeferral(DeferralReason::NoFittedProfile));

        for (const bool removal : { true, false }) {
            FakeRuntime runtime;
            runtime.visualSealed = removal;
            Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0 } };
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
    void TestAutomaticDeferralTimeoutFallsBackToInstantSwap()
    {
        FakeRuntime runtime;
        runtime.visualSealed = true;
        Protocol protocol{ runtime, ProtocolConfig{
            .safeDwellSeconds = 0.0, .deferralTimeoutSeconds = 5.0 } };
        protocol.Reconcile(TargetState::Sealed);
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
            guarded.Submit(Request{ .target = TargetState::Unsealed,
                .reason = RequestReason::ExternalPolicy, .priority = Priority::Medium,
                .style = AnimationStyle::Adaptive });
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
    void TestAutomaticFailuresUseInstantSwap()
    {
        const Request removal{
            .target = TargetState::Unsealed,
            .reason = RequestReason::ExternalPolicy,
            .priority = Priority::Medium,
            .style = AnimationStyle::Adaptive
        };
        for (const int failure : { 0, 1, 2 }) {
            FakeRuntime runtime;
            runtime.visualSealed = true;
            runtime.failStart = failure == 0;
            Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0 } };
            protocol.Reconcile(TargetState::Sealed);
            protocol.Submit(removal);
            protocol.Tick(Ctx(1.0, false, true, failure != 1));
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
        FakeRuntime runtime;
        Protocol protocol{ runtime };
        protocol.Reconcile(TargetState::Unsealed);
        protocol.Submit(Request{ .target = TargetState::Sealed,
            .reason = RequestReason::ExternalPolicy, .priority = Priority::Medium,
            .style = AnimationStyle::Adaptive });
        protocol.Tick(Ctx(1.0));
        protocol.OnSceneEnd(protocol.GetStatus().sceneHandle, false);
        CHECK(protocol.GetStatus().stable == TargetState::Sealed && runtime.visualSealed);
        CHECK(protocol.GetStatus().automaticFallbacks == 1);
    }

    // The toggle remains an override while Automatic is active: it
    // countermands running motion, cancels deferred motion, and survives
    // vanilla reasserting the overridden decision until vanilla decides anew.
    void TestManualOverrideWhileAutomaticIsActive()
    {
        FakeRuntime runtime;
        runtime.visualSealed = true;
        Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0 } };
        protocol.Reconcile(TargetState::Sealed);
        VanillaPresentationObserver vanilla;
        CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::None);

        runtime.visualSealed = false;
        CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::Decision);
        protocol.Tick(Ctx(1.0));
        auto status = protocol.GetStatus();
        CHECK(status.active && status.active->target == TargetState::Unsealed);

        // Countermand before the commit restores the helmet and holds it.
        protocol.Submit(Request{ .target = TargetState::Sealed,
            .reason = RequestReason::Manual, .priority = Priority::High,
            .style = AnimationStyle::Full });
        status = protocol.GetStatus();
        CHECK(!status.active);
        CHECK(status.stable == TargetState::Sealed && runtime.visualSealed);
        CHECK(status.manualOverride == TargetState::Sealed);
        CHECK(vanilla.Observe(protocol, runtime, AnimationStyle::Adaptive,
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
        Protocol deferred{ deferredRuntime, ProtocolConfig{ .safeDwellSeconds = 0.0 } };
        deferred.Reconcile(TargetState::Sealed);
        VanillaPresentationObserver deferredVanilla;
        ObserveVanilla(deferredVanilla, deferred, deferredRuntime);
        deferredRuntime.visualSealed = false;
        CHECK(ObserveVanilla(deferredVanilla, deferred, deferredRuntime) ==
            VanillaEdge::Decision);
        deferred.Tick(WithDeferral(Ctx(1.0), DeferralReason::Sprinting));
        CHECK(deferred.GetStatus().pending.has_value());
        deferred.Submit(Request{ .target = TargetState::Sealed,
            .reason = RequestReason::Manual, .priority = Priority::High,
            .style = AnimationStyle::Full });
        status = deferred.GetStatus();
        CHECK(!status.pending && !status.active);
        CHECK(status.manualOverride == TargetState::Sealed);
        deferred.Tick(WithDeferral(Ctx(10.0), DeferralReason::Sprinting));
        CHECK(deferredRuntime.visualSealed);
        CHECK(deferred.GetStatus().automaticFallbacks == 0);
    }

    // Sprinting and airborne movement come from position deltas in meters.
    void TestMotionDeferralTrackerClassifiesMovement()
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
    Run("TestAirlockRequiresOutwardActivationAndOccupancy", TestAirlockRequiresOutwardActivationAndOccupancy);
    Run("TestAirlockPairedActivationRepliesAreIndependent", TestAirlockPairedActivationRepliesAreIndependent);
    Run("TestAirlockHoldsCycleUntilConfirmedReturn", TestAirlockHoldsCycleUntilConfirmedReturn);
    Run("TestAirlockRejectsStaleRepliesAndBoundsHolds", TestAirlockRejectsStaleRepliesAndBoundsHolds);
    Run("TestAirlockRejectedRequestAndExteriorHandoff", TestAirlockRejectedRequestAndExteriorHandoff);
    Run("TestAirlockInteriorOverridesExteriorButNotExplicitSafety", TestAirlockInteriorOverridesExteriorButNotExplicitSafety);
    Run("TestHelmetPreferenceSurvivesArrivalRoundTrip", TestHelmetPreferenceSurvivesArrivalRoundTrip);
    Run("TestCompanionSuitOwnershipAndInterruptedRestoration", TestCompanionSuitOwnershipAndInterruptedRestoration);
    Run("TestCompanionSaveBetweenShipExitAndCleanupWrites", TestCompanionSaveBetweenShipExitAndCleanupWrites);
    Run("TestHelmetPresentationSaveAndExternalOwnership", TestHelmetPresentationSaveAndExternalOwnership);
    Run("TestSaveBetweenCosmeticWritesKeepsPreference", TestSaveBetweenCosmeticWritesKeepsPreference);
    Run("TestArrivalPolicyIndependentOfPresentation", TestArrivalPolicyIndependentOfPresentation);
    Run("TestDoorReturnCancelsDeferredAutomaticDecision", TestDoorReturnCancelsDeferredAutomaticDecision);
    Run("TestDoorTransitCannotExpirePendingRemoval", TestDoorTransitCannotExpirePendingRemoval);
    Run("TestDoorTransitReleasesOnArrivalExpiryAndReset", TestDoorTransitReleasesOnArrivalExpiryAndReset);
    Run("TestDeferralTimeoutRestartsAfterTransit", TestDeferralTimeoutRestartsAfterTransit);
    Run("TestScalpHairGeometryNames", TestScalpHairGeometryNames);
    Run("TestHairSnapshotHotPathAndAttribution", TestHairSnapshotHotPathAndAttribution);
    Run("TestHairCueBinding", TestHairCueBinding);
    Run("TestNativeHairVisibilityFromShippedScenes", TestNativeHairVisibilityFromShippedScenes);
    Run("TestHairFadeRestoresOnInterruptionAndLoad", TestHairFadeRestoresOnInterruptionAndLoad);
    Run("TestHairCleanupPaths", TestHairCleanupPaths);
    Run("TestManualCycleFromShippedScenes", TestManualCycleFromShippedScenes);
    Run("TestWorldResetDiscardsOldSceneWithoutEngineMutation", TestWorldResetDiscardsOldSceneWithoutEngineMutation);
    Run("TestCriticalSealIsImmediateWhenUnstable", TestCriticalSealIsImmediateWhenUnstable);
    Run("TestLowerPrioritySealCannotDowngradePendingCriticalSeal",
        TestLowerPrioritySealCannotDowngradePendingCriticalSeal);
    Run("TestCriticalSealPreemptsActiveUnseal", TestCriticalSealPreemptsActiveUnseal);
    Run("TestCriticalSealAcceleratesActiveSeal", TestCriticalSealAcceleratesActiveSeal);
    Run("TestAutomaticUnsealWaitsForDwell", TestAutomaticUnsealWaitsForDwell);
    Run("TestAnticipatedExposureUsesNormalAnimation", TestAnticipatedExposureUsesNormalAnimation);
    Run("TestCockpitDepartureRequiresFreshExposure", TestCockpitDepartureRequiresFreshExposure);
    Run("TestCompanionCockpitArrivalRequiresSharedCabinAndExposure", TestCompanionCockpitArrivalRequiresSharedCabinAndExposure);
    Run("TestCompanionCockpitArrivalWaitsForFreshRoster", TestCompanionCockpitArrivalWaitsForFreshRoster);
    Run("TestDelayedCompanionArrivalRejectsChangedSelection", TestDelayedCompanionArrivalRejectsChangedSelection);
    Run("TestDelayedCompanionArrivalCannotExtendDeadlineOrCrossReset", TestDelayedCompanionArrivalCannotExtendDeadlineOrCrossReset);
    Run("TestDelayedCompanionArrivalStillRequiresExposedDestination", TestDelayedCompanionArrivalStillRequiresExposedDestination);
    Run("TestCockpitDepartureSealsWithoutSeatedMotion", TestCockpitDepartureSealsWithoutSeatedMotion);
    Run("TestCockpitDepartureRetiresInFlightMotion", TestCockpitDepartureRetiresInFlightMotion);
    Run("TestDepartureRequiresApproachAndConfirmedExposure", TestDepartureRequiresApproachAndConfirmedExposure);
    Run("TestDepartureRequiresSustainedApproachAndAllowsSmallStepBack", TestDepartureRequiresSustainedApproachAndAllowsSmallStepBack);
    Run("TestDepartureRetreatRequiresFreshApproachAndEvidence", TestDepartureRetreatRequiresFreshApproachAndEvidence);
    Run("TestDepartureNoCandidateRetainsCellAndCannotArm", TestDepartureNoCandidateRetainsCellAndCannotArm);
    Run("TestDepartureRejectsPassingBesideExit", TestDepartureRejectsPassingBesideExit);
    Run("TestDepartureAcceptsDiagonalApproachWithoutFacingInput", TestDepartureAcceptsDiagonalApproachWithoutFacingInput);
    Run("TestDepartureTurningAwayRejectsPendingClearance", TestDepartureTurningAwayRejectsPendingClearance);
    Run("TestDepartureStopAndSamplingGapCannotEarnApproach", TestDepartureStopAndSamplingGapCannotEarnApproach);
    Run("TestDepartureDeniedClearanceFailsClosed", TestDepartureDeniedClearanceFailsClosed);
    Run("TestDepartureRejectsStaleRepliesAndExpires", TestDepartureRejectsStaleRepliesAndExpires);
    Run("TestActivatedDepartureRejectsPendingClearance", TestActivatedDepartureRejectsPendingClearance);
    Run("TestUnconfirmedOrUnrelatedActivationKeepsClearanceLive", TestUnconfirmedOrUnrelatedActivationKeepsClearanceLive);
    Run("TestDepartureActivationIsBoundedAndCellScoped", TestDepartureActivationIsBoundedAndCellScoped);
    Run("TestCancelDepartureFinishesMotionBeforeIndoorRemoval", TestCancelDepartureFinishesMotionBeforeIndoorRemoval);
    Run("TestCommitmentHoldsAutomaticReversalThenReleases", TestCommitmentHoldsAutomaticReversalThenReleases);
    Run("TestCommitmentIgnoredByManualAndCriticalRequests", TestCommitmentIgnoredByManualAndCriticalRequests);
    Run("TestCommitmentClearedByNewInformation", TestCommitmentClearedByNewInformation);
    Run("TestFinishesWithoutCommitCueEarnNoCommitment", TestFinishesWithoutCommitCueEarnNoCommitment);
    Run("TestZeroCommitmentSecondsDisablesHold", TestZeroCommitmentSecondsDisablesHold);
    Run("TestRenewedIntentSupersedesHeldReversal", TestRenewedIntentSupersedesHeldReversal);
    Run("TestWithdrawnDepartureDoesNotRetryAfterInterruption", TestWithdrawnDepartureDoesNotRetryAfterInterruption);
    Run("TestFailedWithdrawnDepartureRestoresUnsealedPresentation", TestFailedWithdrawnDepartureRestoresUnsealedPresentation);
    Run("TestWithdrawnDepartureStillSealsWhenRequiredOrCompleted", TestWithdrawnDepartureStillSealsWhenRequiredOrCompleted);
    Run("TestRenewedDepartureRetainsSceneAndCanRetry", TestRenewedDepartureRetainsSceneAndCanRetry);
    Run("TestCancelDeparturePreservesForeignWork", TestCancelDeparturePreservesForeignWork);
    Run("TestExposurePreemptsWithdrawnDeparture", TestExposurePreemptsWithdrawnDeparture);
    Run("TestAdaptiveStyleUsesNormalPlayback", TestAdaptiveStyleUsesNormalPlayback);
    Run("TestLegacyQuickStyleUsesNormalPlayback", TestLegacyQuickStyleUsesNormalPlayback);
    Run("TestAdaptiveCombatSealUsesInstantFallback", TestAdaptiveCombatSealUsesInstantFallback);
    Run("TestTacticalHoldDelaysOnlyAutomaticUnseal", TestTacticalHoldDelaysOnlyAutomaticUnseal);
    Run("TestManualCountermandCancelsBeforeCommit", TestManualCountermandCancelsBeforeCommit);
    Run("TestManualCountermandReversesAfterCommitWithoutCooldown",
        TestManualCountermandReversesAfterCommitWithoutCooldown);
    Run("TestPreCommitInterruptRollsBack", TestPreCommitInterruptRollsBack);
    Run("TestPostCommitInterruptFinalizes", TestPostCommitInterruptFinalizes);
    Run("TestUnsafeManualUnsealIsRejected", TestUnsafeManualUnsealIsRejected);
    Run("TestManualUnsealIsRejectedBeforeInstallingOverrideWhenAlreadyExposed",
        TestManualUnsealIsRejectedBeforeInstallingOverrideWhenAlreadyExposed);
    Run("TestUnknownEnvironmentNeverStartsAutomaticUnseal", TestUnknownEnvironmentNeverStartsAutomaticUnseal);
    Run("TestUnknownManualUnsealIsAllowed", TestUnknownManualUnsealIsAllowed);
    Run("TestUnknownManualUnsealAllowedWhenGuardDisabled",
        TestUnknownManualUnsealAllowedWhenGuardDisabled);
    Run("TestExternalPolicyUnsealWaitsForDwell", TestExternalPolicyUnsealWaitsForDwell);
    Run("TestManualOverrideBlocksAmbientPolicy", TestManualOverrideBlocksAmbientPolicy);
    Run("TestSafetyClearsManualOverride", TestSafetyClearsManualOverride);
    Run("TestReconciliationClearsManualOverride", TestReconciliationClearsManualOverride);
    Run("TestTransientAvailabilityInterruptRetriesPreCommit", TestTransientAvailabilityInterruptRetriesPreCommit);
    Run("TestSceneFailureFallsBack", TestSceneFailureFallsBack);
    Run("TestFailedUnsealKeepsHelmetOnHead", TestFailedUnsealKeepsHelmetOnHead);
    Run("TestCountermandAfterHeldDwellUsesHipPickup", TestCountermandAfterHeldDwellUsesHipPickup);
    Run("TestSynchronousStartEventsReplayAfterHandleBinding",
        TestSynchronousStartEventsReplayAfterHandleBinding);
    Run("TestDialogueKeepsHeldRemovalAndResumesOriginalSpeed", TestDialogueKeepsHeldRemovalAndResumesOriginalSpeed);
    Run("TestDialogueDoesNotFreezeRemovalBeforeTheHeldPose", TestDialogueDoesNotFreezeRemovalBeforeTheHeldPose);
    Run("TestDialogueHoldIsIndependentPerActorAndSupportsTheGesture", TestDialogueHoldIsIndependentPerActorAndSupportsTheGesture);
    Run("TestHardInterruptionsAndLoadDiscardDialogueOwnership", TestHardInterruptionsAndLoadDiscardDialogueOwnership);
    Run("TestDialoguePauseAndResumeFailuresSettleSafely", TestDialoguePauseAndResumeFailuresSettleSafely);
    Run("TestDialogueHeldSealAndExposureTakePrecedence", TestDialogueHeldSealAndExposureTakePrecedence);
    Run("TestLateHeldExitAndSceneEndCannotLeaveDialoguePaused", TestLateHeldExitAndSceneEndCannotLeaveDialoguePaused);
    Run("TestHelmetHoldTogglesAndRestoresStow", TestHelmetHoldTogglesAndRestoresStow);
    Run("TestSealBeforeHeldUsesStowedRoute", TestSealBeforeHeldUsesStowedRoute);
    Run("TestHelmetHoldRejectsSealedStateAndFailedStart",
        TestHelmetHoldRejectsSealedStateAndFailedStart);
    Run("TestHelmetHoldSynchronousEndReplaysAfterBinding",
        TestHelmetHoldSynchronousEndReplaysAfterBinding);
    Run("TestHelmetHoldCompletesThroughNativeStowHandoff",
        TestHelmetHoldCompletesThroughNativeStowHandoff);
    Run("TestHeldInterruptDoesNotResumeOrRetry",
        TestHeldInterruptDoesNotResumeOrRetry);
    Run("TestTacticalCombatReplacesHoldAccordingToManualOverride",
        TestTacticalCombatReplacesHoldAccordingToManualOverride);
    Run("TestCriticalExposureReplacesHeldPresentationImmediately",
        TestCriticalExposureReplacesHeldPresentationImmediately);
    Run("TestSealRequestEndsHelmetHoldBeforeTransition",
        TestSealRequestEndsHelmetHoldBeforeTransition);
    Run("TestManualHoldCountermandSealsDirectlyFromHand",
        TestManualHoldCountermandSealsDirectlyFromHand);
    Run("TestSceneDocumentShape", TestSceneDocumentShape);
    Run("TestStaleCueIsIgnored", TestStaleCueIsIgnored);
    Run("TestPersistentStowFollowsReconciledState", TestPersistentStowFollowsReconciledState);
    Run("TestLoadingSuspendsStowUntilReconciliation", TestLoadingSuspendsStowUntilReconciliation);
    Run("TestLoadingDiscardsPendingGameplayRequest", TestLoadingDiscardsPendingGameplayRequest);
    Run("TestStowCueControlsOnlyPersistentStow", TestStowCueControlsOnlyPersistentStow);
    Run("TestCommittedUnsealRestoresPersistentStow", TestCommittedUnsealRestoresPersistentStow);
    Run("TestHelmetProfilesLoadLegacyStowPlacement", TestHelmetProfilesLoadLegacyStowPlacement);
    Run("TestDefaultHelmetProfileUsesNativeStowAxes", TestDefaultHelmetProfileUsesNativeStowAxes);
    Run("TestAuthoringSourcesMatchDefaultProfile", TestAuthoringSourcesMatchDefaultProfile);
    Run("TestSceneLaneOrdering", TestSceneLaneOrdering);
    Run("TestHelmetProfilesDefaultBlockRehomesFallback", TestHelmetProfilesDefaultBlockRehomesFallback);
    Run("TestRejectedHelmetProfileLoadKeepsPreviousValues", TestRejectedHelmetProfileLoadKeepsPreviousValues);
    Run("TestShippedProfilesFileCarriesADefaultBlock", TestShippedProfilesFileCarriesADefaultBlock);
    Run("TestHelmetProfilesRejectDuplicates", TestHelmetProfilesRejectDuplicates);
    Run("TestRetiredSettingKeysAreDetected", TestRetiredSettingKeysAreDetected);
    Run("TestShippedSettingsFileIsLoadTimeOnly", TestShippedSettingsFileIsLoadTimeOnly);
    Run("TestSettingsSchemaDefaultsMatchRuntimeDefaults", TestSettingsSchemaDefaultsMatchRuntimeDefaults);
    Run("TestSettingsDefaultsArePinned", TestSettingsDefaultsArePinned);
    Run("TestUISettingValueParsing", TestUISettingValueParsing);
    Run("TestEnvironmentClassifierIsConservative", TestEnvironmentClassifierIsConservative);
    Run("TestEvidenceTrackerRejectsStaleReportsAcrossIdentityChange",
        TestEvidenceTrackerRejectsStaleReportsAcrossIdentityChange);
    Run("TestEvidenceTrackerIdentityChangeInvalidatesEvidence",
        TestEvidenceTrackerIdentityChangeInvalidatesEvidence);
    Run("TestEvidenceTrackerResetClearsEverythingAndAdvancesGeneration",
        TestEvidenceTrackerResetClearsEverythingAndAdvancesGeneration);
    Run("TestActivityTrackerCombatEdgesAndHoldWindow",
        TestActivityTrackerCombatEdgesAndHoldWindow);
    Run("TestEnvironmentProbeUsesVerifiedLocationAccessor",
        TestEnvironmentProbeUsesVerifiedLocationAccessor);
    Run("TestProxyHitchGuardsStayOffHotPath", TestProxyHitchGuardsStayOffHotPath);
    Run("TestFrameProfilerAccumulatesZoneStats", TestFrameProfilerAccumulatesZoneStats);
    Run("TestSceneGraphReadsRejectInaccessibleMemory", TestSceneGraphReadsRejectInaccessibleMemory);
    Run("TestFrameProfilerSpikeAndWorstFrame", TestFrameProfilerSpikeAndWorstFrame);
    Run("TestFrameProfilerResetClears", TestFrameProfilerResetClears);
    Run("TestHideValueReadsAreGuarded", TestHideValueReadsAreGuarded);
    Run("TestFollowerReportsExpireAndCannotCrossLoads", TestFollowerReportsExpireAndCannotCrossLoads);
    Run("TestFollowerRecoverySurvivesAnUnobservedLoadingPause", TestFollowerRecoverySurvivesAnUnobservedLoadingPause);
    Run("TestSharedAutomaticMotionsStaggerByTargetAndCell", TestSharedAutomaticMotionsStaggerByTargetAndCell);
    Run("TestStaggerBypassesManualInstantAndExposure", TestStaggerBypassesManualInstantAndExposure);
    Run("TestDepartureCancellationDuringCompanionStagger", TestDepartureCancellationDuringCompanionStagger);
    Run("TestStaggerDoesNotConsumeDeferralTimeout", TestStaggerDoesNotConsumeDeferralTimeout);
    Run("TestFollowerWaitDismissAndAmbiguityWithdrawSelection", TestFollowerWaitDismissAndAmbiguityWithdrawSelection);
    Run("TestAutomaticCompanionOwnershipSurvivesLoadUntilCleanup", TestAutomaticCompanionOwnershipSurvivesLoadUntilCleanup);
    Run("TestCompanionCleanupKeepsSuppressionThroughMissingRoster", TestCompanionCleanupKeepsSuppressionThroughMissingRoster);
    Run("TestCompanionCleanupAllowsConfirmedSelectionRetry", TestCompanionCleanupAllowsConfirmedSelectionRetry);
    Run("TestCompanionCleanupFinishesBeforeRosterRecovery", TestCompanionCleanupFinishesBeforeRosterRecovery);
    Run("TestPresentationOwnershipIsIndependentAcrossActorsAndLoads", TestPresentationOwnershipIsIndependentAcrossActorsAndLoads);
    Run("TestTwoActorsKeepSceneCuesHairAndPropsIndependent", TestTwoActorsKeepSceneCuesHairAndPropsIndependent);
    Run("TestRuntimeShutdownGuardsPrecedeEngineMutation",
        TestRuntimeShutdownGuardsPrecedeEngineMutation);

    Run("TestAutomaticVanillaFlipTriggersRemovalAndEquip", TestAutomaticVanillaFlipTriggersRemovalAndEquip);
    Run("TestAutomaticExposureSealIsAnimatedAndDeferrable", TestAutomaticExposureSealIsAnimatedAndDeferrable);
    Run("TestAutomaticMotionWaitsOutEachDeferral", TestAutomaticMotionWaitsOutEachDeferral);
    Run("TestAutomaticWithoutFittedProfileUsesInstantSwap", TestAutomaticWithoutFittedProfileUsesInstantSwap);
    Run("TestHelmetModelFitsRequireBothPaths", TestHelmetModelFitsRequireBothPaths);
    Run("TestHelmetAlignmentComposesInPropSpace", TestHelmetAlignmentComposesInPropSpace);
    Run("TestGeneratedHelmetScenesPreserveTheCueContract", TestGeneratedHelmetScenesPreserveTheCueContract);
    Run("TestAutomaticDeferralTimeoutFallsBackToInstantSwap", TestAutomaticDeferralTimeoutFallsBackToInstantSwap);
    Run("TestAutomaticFailuresUseInstantSwap", TestAutomaticFailuresUseInstantSwap);
    Run("TestManualOverrideWhileAutomaticIsActive", TestManualOverrideWhileAutomaticIsActive);
    Run("TestMotionDeferralTrackerClassifiesMovement", TestMotionDeferralTrackerClassifiesMovement);

    if (g_failures != 0) {
        std::cerr << "Suit Protocol core tests: " << g_failures
                  << " FAILURE(S)\n";
        return 1;
    }
    std::cout << "Suit Protocol core tests: PASS\n";
    return 0;
}
