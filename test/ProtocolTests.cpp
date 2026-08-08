#include "Core/Protocol.h"
#include "Core/EnvironmentClassifier.h"
#include "Core/EnvironmentEvidenceTracker.h"
#include "Core/HelmetProfiles.h"
#include "Core/OverlayRouteFlow.h"
#include "Core/PlayerActivityTracker.h"
#include "Core/ShipBoundaryTracker.h"
#include "Core/SettingsBridge.h"
#include "Core/SettingsSchema.h"
#include "Core/StudioPreviewValidation.h"
#include "Util/FrameProfiler.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <limits>
#include <string>
#include <sstream>
#include <vector>

namespace
{
	using namespace SuitProtocol;

	struct FakeRuntime final : IRuntime
	{
		bool visualSealed{ false };
		std::int32_t nextHandle{ 100 };
		bool failStart{ false };
		bool failHoldStart{ false };
		bool stowedHelmetVisible{ false };
		std::vector<Request> startedTransitions;
		std::function<void(std::int32_t)> onStart;
		std::vector<std::string> events;
		std::function<void(std::int32_t)> onHoldStart;
		std::function<void(std::int32_t)> onStop;

		bool VisualSealed() const override { return visualSealed; }
		void SetVisualSealed(bool value) override
		{
			visualSealed = value;
			events.push_back(value ? "visual:sealed" : "visual:unsealed");
		}
		std::int32_t StartTransition(const Request& request) override
		{
			startedTransitions.push_back(request);
			events.push_back(request.target == TargetState::kSealed ? "start:seal" : "start:unseal");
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
	int g_failures{ 0 };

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
	void Run(const char* name, Fn a_test)
	{
		try {
			a_test();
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

	bool ReadFileText(const std::filesystem::path& a_path, std::string& a_text)
	{
		std::ifstream stream{ a_path };
		if (!stream) {
			return false;
		}
		std::ostringstream buffer;
		buffer << stream.rdbuf();
		a_text = buffer.str();
		return true;
	}

	// Returns every number assigned to a top-level Python constant, so that both
	// scalars and tuples are handled by one reader.
	std::vector<double> PythonConstant(const std::string& a_source, std::string_view a_name)
	{
		std::vector<double> values;

		std::size_t at = 0;
		while (true) {
			at = a_source.find(a_name, at);
			if (at == std::string::npos) {
				return values;
			}
			const auto after = at + a_name.size();
			const bool ownsLine = at == 0 || a_source[at - 1] == '\n';
			if (ownsLine && after < a_source.size() && a_source[after] == ' ') {
				break;
			}
			at = after;
		}

		auto end = a_source.find('\n', at);
		if (end == std::string::npos) {
			end = a_source.size();
		}
		const auto assignment = a_source.find('=', at);
		if (assignment == std::string::npos || assignment > end) {
			return values;
		}

		for (auto i = assignment + 1; i < end;) {
			const auto character = static_cast<unsigned char>(a_source[i]);
			const bool signedNumber =
				(character == '-' || character == '+' || character == '.') && i + 1 < end &&
				std::isdigit(static_cast<unsigned char>(a_source[i + 1])) != 0;
			if (std::isdigit(character) != 0 || signedNumber) {
				const char* begin = a_source.c_str() + i;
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
	bool Matches(const std::vector<double>& a_values, const std::array<float, 3>& a_expected)
	{
		if (a_values.size() != a_expected.size()) {
			return false;
		}
		for (std::size_t i = 0; i < a_expected.size(); ++i) {
			if (std::fabs(a_values[i] - static_cast<double>(a_expected[i])) > 1e-4) {
				return false;
			}
		}
		return true;
	}

	bool Matches(const std::vector<double>& a_values, float a_expected)
	{
		return a_values.size() == 1 &&
		       std::fabs(a_values[0] - static_cast<double>(a_expected)) <= 1e-4;
	}

	Context Ctx(double time, bool unsafe = false, bool stable = true, bool animation = true)
	{
		return Context{
			.nowSeconds = time,
			.environment = unsafe ? EnvironmentClass::kExposed : EnvironmentClass::kBreathable,
			.playerStable = stable,
			.animationAvailable = animation,
			.loading = false
		};
	}

	void TestOverlayRouteFlowMapsTransactionsAndHeldDwell()
	{
		OverlayRouteFlow flow;
		flow.Begin(42, OverlayRouteIntent::kSeal);
		auto effect = flow.OnEvent({ 42, OverlayRouteEventType::kReached, {}, "held" }, 1.0);
		CHECK(effect.type == OverlayRouteEffectType::kNone);
		effect = flow.OnEvent({ 42, OverlayRouteEventType::kCommit,
			"suitprotocol.helmet.show_head", "head" }, 2.0);
		CHECK(effect.type == OverlayRouteEffectType::kCommit);
		CHECK(effect.value == "suitprotocol.helmet.show_head");
		effect = flow.OnEvent({ 42, OverlayRouteEventType::kReached, {}, "head" }, 3.0);
		CHECK(effect.type == OverlayRouteEffectType::kComplete);
		CHECK(flow.Handle() == 42);
		CHECK(flow.Intent() == OverlayRouteIntent::kNone);

		flow.Begin(42, OverlayRouteIntent::kUnseal);
		effect = flow.OnEvent({ 42, OverlayRouteEventType::kCommit,
			"suitprotocol.helmet.hide_head", "held" }, 10.0);
		CHECK(effect.type == OverlayRouteEffectType::kCommit);
		CHECK(effect.value == "suitprotocol.helmet.hide_head");
		effect = flow.OnEvent({ 42, OverlayRouteEventType::kReached, {}, "held" }, 11.0);
		CHECK(effect.type == OverlayRouteEffectType::kCue);
		CHECK(effect.value == "suitprotocol.hold.enter");
		CHECK(flow.Tick(13.99).type == OverlayRouteEffectType::kNone);
		effect = flow.Tick(14.0);
		CHECK(effect.type == OverlayRouteEffectType::kRequestStation);
		CHECK(effect.value == "stowed");
		effect = flow.OnEvent({ 42, OverlayRouteEventType::kMarker,
			"suitprotocol.stow.handoff", "stowed" }, 14.5);
		CHECK(effect.type == OverlayRouteEffectType::kCue);
		effect = flow.OnEvent({ 42, OverlayRouteEventType::kReached, {}, "stowed" }, 15.0);
		CHECK(effect.type == OverlayRouteEffectType::kComplete);

		CHECK(flow.OnEvent({ 99, OverlayRouteEventType::kMarker,
			"stale", {} }, 16.0).type == OverlayRouteEffectType::kNone);
		flow.Begin(42, OverlayRouteIntent::kHelmetHold);
		effect = flow.OnEvent({ 42, OverlayRouteEventType::kFailed, {}, {} }, 17.0);
		CHECK(effect.type == OverlayRouteEffectType::kFailed);
		CHECK(effect.handle == 42);
		CHECK(flow.Handle() == 0);
		CHECK(flow.PendingRetirement() == 42);
		flow.CompleteRetirement(99);
		CHECK(flow.PendingRetirement() == 42);
		flow.CompleteRetirement(42);
		CHECK(flow.PendingRetirement() == 0);
	}

	Context UnknownCtx(double time, bool stable = true, bool animation = true)
	{
		return Context{
			.nowSeconds = time,
			.environment = EnvironmentClass::kUnknown,
			.playerStable = stable,
			.animationAvailable = animation,
			.loading = false
		};
	}

	void TestCriticalSealIsImmediateWhenUnstable()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kUnsafeEnvironment,
			.priority = Priority::kCritical,
			.style = AnimationStyle::kFull
		});
		protocol.Tick(Ctx(1.0, true, false));
		CHECK(protocol.GetStatus().stable == TargetState::kSealed);
		CHECK(runtime.visualSealed);
		CHECK(!runtime.stowedHelmetVisible);
		CHECK(!protocol.GetStatus().active);
	}

	void TestLowerPrioritySealCannotDowngradePendingCriticalSeal()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kUnsafeEnvironment,
			.priority = Priority::kCritical,
			.style = AnimationStyle::kQuick
		});
		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kCombat,
			.priority = Priority::kMediumHigh,
			.style = AnimationStyle::kFull
		});

		const auto pending = protocol.GetStatus().pending;
		CHECK(pending.has_value());
		CHECK(pending->priority == Priority::kCritical);
		CHECK(pending->reason == RequestReason::kUnsafeEnvironment);

		protocol.Tick(Ctx(1.0, true));
		CHECK(protocol.GetStatus().stable == TargetState::kSealed);
		CHECK(std::find(runtime.events.begin(), runtime.events.end(), "start:seal") ==
			runtime.events.end());
	}

	void TestCriticalSealPreemptsActiveUnseal()
	{
		FakeRuntime runtime;
		runtime.visualSealed = true;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kSealed);
		protocol.Submit(Request{
			.target = TargetState::kUnsealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kFull
		});
		protocol.Tick(Ctx(1.0));
		CHECK(protocol.GetStatus().active);

		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kUnsafeEnvironment,
			.priority = Priority::kCritical,
			.style = AnimationStyle::kQuick
		});

		const auto status = protocol.GetStatus();
		CHECK(!status.active);
		CHECK(!status.pending);
		CHECK(status.stable == TargetState::kSealed);
		CHECK(runtime.visualSealed);
	}

	void TestCriticalSealAcceleratesActiveSeal()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kFull
		});
		protocol.Tick(Ctx(1.0));
		CHECK(protocol.GetStatus().active);

		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kUnsafeEnvironment,
			.priority = Priority::kCritical,
			.style = AnimationStyle::kQuick
		});

		const auto status = protocol.GetStatus();
		CHECK(!status.active);
		CHECK(status.stable == TargetState::kSealed);
		CHECK(runtime.visualSealed);
	}

	void TestAutomaticUnsealWaitsForDwell()
	{
		FakeRuntime runtime;
		runtime.visualSealed = true;
		Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 1.5 } };
		protocol.Reconcile(TargetState::kSealed);
		protocol.Submit(Request{
			.target = TargetState::kUnsealed,
			.reason = RequestReason::kAutomaticSafeArea,
			.priority = Priority::kLow,
			.style = AnimationStyle::kFull
		});
		protocol.Tick(Ctx(10.0));
		CHECK(!protocol.GetStatus().active);
		protocol.Tick(Ctx(11.4));
		CHECK(!protocol.GetStatus().active);
		protocol.Tick(Ctx(11.6));
		CHECK(protocol.GetStatus().active);
		CHECK(protocol.GetStatus().phase == Phase::kUnsealing);
	}

	void TestAnticipatedExposureUsesNormalAnimation()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);

		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kAnticipatedExposure,
			.priority = Priority::kVeryLow,
			.style = AnimationStyle::kFull
		});

		const auto queued = protocol.GetStatus();
		CHECK(queued.pending.has_value());
		CHECK(queued.pending->priority == Priority::kMediumHigh);
		CHECK(queued.pending->style == AnimationStyle::kFull);
		CHECK(queued.stable == TargetState::kUnsealed);

		protocol.Tick(Ctx(1.0));
		const auto sealing = protocol.GetStatus();
		CHECK(sealing.active);
		CHECK(!sealing.pending.has_value());
		CHECK(sealing.phase == Phase::kSealing);
		CHECK(sealing.stable == TargetState::kUnsealed);
		CHECK(!runtime.visualSealed);
		CHECK(runtime.startedTransitions.size() == 1);
		CHECK(runtime.startedTransitions[0].style == AnimationStyle::kFull);
		CHECK(runtime.startedTransitions[0].reason == RequestReason::kAnticipatedExposure);
	}

	void TestAdaptiveStyleUsesNormalPlayback()
	{
		{
			FakeRuntime runtime;
			Protocol protocol{ runtime };
			protocol.Reconcile(TargetState::kUnsealed);
			protocol.Submit(Request{
				.target = TargetState::kSealed,
				.reason = RequestReason::kManual,
				.priority = Priority::kHigh,
				.style = AnimationStyle::kAdaptive
			});
			protocol.Tick(Ctx(1.0));
			CHECK(protocol.GetStatus().active->style == AnimationStyle::kFull);
		}

		{
			FakeRuntime runtime;
			runtime.visualSealed = true;
			Protocol protocol{ runtime,
				ProtocolConfig{ .safeDwellSeconds = 0.0 } };
			protocol.Reconcile(TargetState::kSealed);
			protocol.Submit(Request{
				.target = TargetState::kUnsealed,
				.reason = RequestReason::kAutomaticSafeArea,
				.priority = Priority::kLow,
				.style = AnimationStyle::kAdaptive
			});
			protocol.Tick(Ctx(1.0));
			CHECK(protocol.GetStatus().active->style == AnimationStyle::kFull);
		}
	}

	void TestLegacyQuickStyleUsesNormalPlayback()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kQuick
		});
		protocol.Tick(Ctx(1.0));

		CHECK(protocol.GetStatus().active);
		CHECK(protocol.GetStatus().active->style == AnimationStyle::kFull);
	}

	void TestAdaptiveCombatSealUsesInstantFallback()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kCombat,
			.priority = Priority::kMediumHigh,
			.style = AnimationStyle::kAdaptive
		});
		auto combat = Ctx(1.0, false, false);
		combat.inCombat = true;
		protocol.Tick(combat);

		CHECK(protocol.GetStatus().stable == TargetState::kSealed);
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
		protocol.Reconcile(TargetState::kSealed);
		protocol.Submit(Request{
			.target = TargetState::kUnsealed,
			.reason = RequestReason::kAutomaticSafeArea,
			.priority = Priority::kLow,
			.style = AnimationStyle::kAdaptive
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
		CHECK(protocol.GetStatus().active->style == AnimationStyle::kFull);
	}

	void TestManualCountermandCancelsBeforeCommit()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kFull
		});
		protocol.Tick(Ctx(1.0));
		CHECK(protocol.GetStatus().active);

		protocol.Submit(Request{
			.target = TargetState::kUnsealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kAdaptive
		});
		const auto status = protocol.GetStatus();
		CHECK(!status.active);
		CHECK(!status.pending.has_value());
		CHECK(status.stable == TargetState::kUnsealed);
		CHECK(status.desired == TargetState::kUnsealed);
		CHECK(runtime.events.back() == "stow:visible");
		CHECK(std::find(runtime.events.begin(), runtime.events.end(), "scene:stop") !=
			runtime.events.end());
	}

	void TestManualCountermandReversesAfterCommitWithoutCooldown()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kFull
		});
		protocol.Tick(Ctx(1.0));
		const auto handle = protocol.GetStatus().sceneHandle;
		protocol.OnCue(handle, "suitprotocol.transition.commit");

		protocol.Submit(Request{
			.target = TargetState::kUnsealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kAdaptive
		});
		CHECK(protocol.GetStatus().stable == TargetState::kSealed);
		CHECK(protocol.GetStatus().pending.has_value());

		protocol.Tick(Ctx(1.05));
		CHECK(protocol.GetStatus().active);
		CHECK(protocol.GetStatus().phase == Phase::kUnsealing);
		CHECK(protocol.GetStatus().active->style == AnimationStyle::kFull);
	}

	void TestShipBoundaryTrackerRecognizesEntryExitAndAdoption()
	{
		constexpr std::uint32_t shipA = 0x100;
		constexpr std::uint32_t shipB = 0x200;

		// The first sample adopts a loaded save without inventing a transition.
		ShipBoundaryTracker adoptionTracker;
		CHECK(adoptionTracker.Observe(shipA).edge == ShipBoundaryEdge::kNone);

		ShipBoundaryTracker tracker;
		CHECK(tracker.Observe(0).edge == ShipBoundaryEdge::kNone);
		const auto entered = tracker.Observe(shipA);
		CHECK(entered.edge == ShipBoundaryEdge::kEntered);
		CHECK(entered.previousShipForm == 0);
		CHECK(entered.currentShipForm == shipA);
		CHECK(tracker.Observe(shipA).edge == ShipBoundaryEdge::kNone);

		const auto changed = tracker.Observe(shipB);
		CHECK(changed.edge == ShipBoundaryEdge::kChanged);
		CHECK(changed.previousShipForm == shipA);
		CHECK(changed.currentShipForm == shipB);

		const auto exited = tracker.Observe(0);
		CHECK(exited.edge == ShipBoundaryEdge::kExited);
		CHECK(exited.previousShipForm == shipB);
		CHECK(exited.currentShipForm == 0);

		tracker.Adopt(shipA);
		CHECK(tracker.Observe(0).edge == ShipBoundaryEdge::kExited);
	}

	void TestPreCommitInterruptRollsBack()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kFull
		});
		protocol.Tick(Ctx(1.0));
		CHECK(protocol.GetStatus().active);
		const auto handle = protocol.GetStatus().sceneHandle;
		protocol.OnCue(handle, "suitprotocol.stow.suspend");
		CHECK(!runtime.stowedHelmetVisible);
		protocol.Interrupt(InterruptReason::kMovement);
		CHECK(protocol.GetStatus().stable == TargetState::kUnsealed);
		CHECK(!runtime.visualSealed);
		CHECK(runtime.stowedHelmetVisible);
		CHECK(!protocol.GetStatus().active);
	}

	void TestPostCommitInterruptFinalizes()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kFull
		});
		protocol.Tick(Ctx(1.0));
		const auto handle = protocol.GetStatus().sceneHandle;
		protocol.OnCue(handle, "suitprotocol.transition.commit");
		protocol.OnCue(handle, "suitprotocol.transition.commit");
		protocol.Interrupt(InterruptReason::kHit);
		CHECK(protocol.GetStatus().stable == TargetState::kSealed);
		CHECK(runtime.visualSealed);
		CHECK(!runtime.stowedHelmetVisible);
	}

	void TestUnsafeManualUnsealIsRejected()
	{
		FakeRuntime runtime;
		runtime.visualSealed = true;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kSealed);
		protocol.Submit(Request{
			.target = TargetState::kUnsealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kFull
		});
		protocol.Tick(Ctx(1.0, true));
		CHECK(protocol.GetStatus().stable == TargetState::kSealed);
		CHECK(!protocol.GetStatus().pending);
		CHECK(!protocol.GetStatus().manualOverride);
		CHECK(runtime.events.back() == "EXTERNAL ENVIRONMENT UNSAFE");
	}

	void TestManualUnsealIsRejectedBeforeInstallingOverrideWhenAlreadyExposed()
	{
		FakeRuntime runtime;
		runtime.visualSealed = true;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kSealed);
		protocol.Tick(Ctx(0.0, true));

		protocol.Submit(Request{
			.target = TargetState::kUnsealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kFull
		});

		const auto status = protocol.GetStatus();
		CHECK(status.stable == TargetState::kSealed);
		CHECK(!status.pending);
		CHECK(!status.manualOverride);
		CHECK(runtime.events.back() == "EXTERNAL ENVIRONMENT UNSAFE");
	}

	void TestUnknownEnvironmentNeverStartsAutomaticUnseal()
	{
		FakeRuntime runtime;
		runtime.visualSealed = true;
		Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0 } };
		protocol.Reconcile(TargetState::kSealed);
		protocol.Submit(Request{
			.target = TargetState::kUnsealed,
			.reason = RequestReason::kAutomaticSafeArea,
			.priority = Priority::kLow,
			.style = AnimationStyle::kInstant
		});
		protocol.Tick(UnknownCtx(10.0));

		const auto status = protocol.GetStatus();
		CHECK(status.stable == TargetState::kSealed);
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
		protocol.Reconcile(TargetState::kSealed);
		protocol.Submit(Request{
			.target = TargetState::kUnsealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kInstant
		});
		protocol.Tick(UnknownCtx(1.0));

		const auto status = protocol.GetStatus();
		CHECK(status.stable == TargetState::kUnsealed);
		CHECK(!status.pending.has_value());
		CHECK(status.manualOverride.has_value());
		CHECK(*status.manualOverride == TargetState::kUnsealed);
	}

	void TestUnknownManualUnsealAllowedWhenGuardDisabled()
	{
		FakeRuntime runtime;
		runtime.visualSealed = true;
		Protocol protocol{ runtime,
			ProtocolConfig{ .rejectUnsafeUnseal = false } };
		protocol.Reconcile(TargetState::kSealed);
		protocol.Submit(Request{
			.target = TargetState::kUnsealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kInstant
		});
		protocol.Tick(UnknownCtx(1.0));

		const auto status = protocol.GetStatus();
		CHECK(status.stable == TargetState::kUnsealed);
		CHECK(!status.pending.has_value());
		CHECK(status.manualOverride.has_value());
		CHECK(*status.manualOverride == TargetState::kUnsealed);
	}

	void TestExternalPolicyUnsealWaitsForDwell()
	{
		FakeRuntime runtime;
		runtime.visualSealed = true;
		Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 1.5 } };
		protocol.Reconcile(TargetState::kSealed);
		protocol.Submit(Request{
			.target = TargetState::kUnsealed,
			.reason = RequestReason::kExternalPolicy,
			.priority = Priority::kMedium,
			.style = AnimationStyle::kFull
		});
		protocol.Tick(Ctx(10.0));
		CHECK(!protocol.GetStatus().active);
		protocol.Tick(Ctx(11.4));
		CHECK(!protocol.GetStatus().active);
		protocol.Tick(Ctx(11.6));
		CHECK(protocol.GetStatus().active);
		CHECK(protocol.GetStatus().phase == Phase::kUnsealing);
	}

	void TestManualOverrideBlocksAmbientPolicy()
	{
		FakeRuntime runtime;
		runtime.visualSealed = true;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kSealed);
		protocol.Submit(Request{
			.target = TargetState::kUnsealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kInstant
		});
		protocol.Tick(Ctx(1.0));
		const auto afterManual = protocol.GetStatus();
		CHECK(afterManual.stable == TargetState::kUnsealed);
		CHECK(afterManual.manualOverride == TargetState::kUnsealed);

		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kExternalPolicy,
			.priority = Priority::kMedium,
			.style = AnimationStyle::kInstant
		});
		const auto status = protocol.GetStatus();
		CHECK(status.stable == TargetState::kUnsealed);
		CHECK(status.desired == TargetState::kUnsealed);
		CHECK(!status.pending.has_value());
	}

	void TestSafetyClearsManualOverride()
	{
		FakeRuntime runtime;
		runtime.visualSealed = true;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kSealed);
		protocol.Submit(Request{
			.target = TargetState::kUnsealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kInstant
		});
		protocol.Tick(Ctx(1.0));
		CHECK(protocol.GetStatus().manualOverride == TargetState::kUnsealed);
		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kUnsafeEnvironment,
			.priority = Priority::kCritical,
			.style = AnimationStyle::kQuick
		});
		protocol.Tick(Ctx(2.0, true, false));
		const auto status = protocol.GetStatus();
		CHECK(status.stable == TargetState::kSealed);
		CHECK(!status.manualOverride.has_value());
		CHECK(runtime.visualSealed);
	}

	void TestReconciliationClearsManualOverride()
	{
		FakeRuntime runtime;
		runtime.visualSealed = true;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kSealed);
		protocol.Submit(Request{
			.target = TargetState::kUnsealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kInstant
		});
		protocol.Tick(Ctx(1.0));
		CHECK(protocol.GetStatus().manualOverride == TargetState::kUnsealed);
		protocol.Reconcile(TargetState::kSealed);
		const auto status = protocol.GetStatus();
		CHECK(status.stable == TargetState::kSealed);
		CHECK(status.desired == TargetState::kSealed);
		CHECK(!status.pending.has_value());
		CHECK(!status.manualOverride.has_value());
	}

	void TestTransientAvailabilityInterruptRetriesPreCommit()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kFull
		});
		protocol.Tick(Ctx(1.0));
		CHECK(protocol.GetStatus().active);
		protocol.Interrupt(InterruptReason::kMenu, false);
		const auto interrupted = protocol.GetStatus();
		CHECK(!interrupted.active);
		CHECK(interrupted.stable == TargetState::kUnsealed);
		CHECK(interrupted.pending.has_value());
		protocol.Tick(Ctx(1.2, false, false));
		CHECK(!protocol.GetStatus().active);
		protocol.Tick(Ctx(1.5));
		CHECK(protocol.GetStatus().active);
		CHECK(protocol.GetStatus().phase == Phase::kSealing);
	}

	void TestSceneFailureFallsBack()
	{
		FakeRuntime runtime;
		runtime.failStart = true;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kFull
		});
		protocol.Tick(Ctx(1.0));
		CHECK(protocol.GetStatus().stable == TargetState::kSealed);
		CHECK(runtime.visualSealed);
		CHECK(!runtime.stowedHelmetVisible);
	}

	void TestSynchronousStartEventsReplayAfterHandleBinding()
	{
		FakeRuntime runtime;
		runtime.visualSealed = true;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kSealed);
		runtime.onStart = [&protocol](std::int32_t a_handle) {
			protocol.OnCue(a_handle, "suitprotocol.helmet.hide_head");
			protocol.OnCue(a_handle, "suitprotocol.transition.commit");
			protocol.OnSceneEnd(a_handle, true);
		};

		protocol.Submit(Request{
			.target = TargetState::kUnsealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kFull
		});
		protocol.Tick(Ctx(1.0));

		const auto status = protocol.GetStatus();
		CHECK(status.stable == TargetState::kUnsealed);
		CHECK(!status.active);
		CHECK(!runtime.visualSealed);
		CHECK(runtime.stowedHelmetVisible);
	}


	void TestHelmetHoldTogglesAndRestoresStow()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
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
		protocol.Reconcile(TargetState::kSealed);
		runtime.events.clear();
		CHECK(!protocol.ToggleHelmetHold());
		CHECK(runtime.events.back() == "UNSEAL HELMET FIRST");

		protocol.Reconcile(TargetState::kUnsealed);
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
		protocol.Reconcile(TargetState::kUnsealed);
		runtime.onHoldStart = [&protocol](std::int32_t a_handle) {
			protocol.OnCue(a_handle, "suitprotocol.hold.enter");
			protocol.OnCue(a_handle, "suitprotocol.stow.handoff");
			protocol.OnSceneEnd(a_handle, true);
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
		protocol.Reconcile(TargetState::kUnsealed);
		CHECK(protocol.ToggleHelmetHold());
		CHECK(!protocol.GetStatus().holdingHelmet);

		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kFull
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
		protocol.Reconcile(TargetState::kUnsealed);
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
			InterruptReason::kEquipmentChanged,
			InterruptReason::kWeaponDrawn,
			InterruptReason::kMovement,
			InterruptReason::kExternalScene
		};
		for (const auto reason : reasons) {
			FakeRuntime runtime;
			runtime.visualSealed = true;
			Protocol protocol{ runtime };
			protocol.Reconcile(TargetState::kSealed);
			protocol.Submit(Request{
				.target = TargetState::kUnsealed,
				.reason = RequestReason::kManual,
				.priority = Priority::kHigh,
				.style = AnimationStyle::kFull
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
			CHECK(status.stable == TargetState::kUnsealed);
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
			protocol.Reconcile(TargetState::kUnsealed);
			CHECK(protocol.ToggleHelmetHold());
			protocol.OnCue(100, "suitprotocol.hold.enter");
			protocol.Submit(Request{
				.target = TargetState::kSealed,
				.reason = RequestReason::kCombat,
				.priority = Priority::kMediumHigh,
				.style = AnimationStyle::kAdaptive
			});
			auto combat = Ctx(1.0, false, false);
			combat.inCombat = true;
			protocol.Tick(combat);
			CHECK(protocol.GetStatus().stable == TargetState::kSealed);
			CHECK(!protocol.GetStatus().active);
			CHECK(runtime.visualSealed);
			CHECK(!runtime.stowedHelmetVisible);
		}

		{
			FakeRuntime runtime;
			runtime.visualSealed = true;
			Protocol protocol{ runtime };
			protocol.Reconcile(TargetState::kSealed);
			protocol.Submit(Request{
				.target = TargetState::kUnsealed,
				.reason = RequestReason::kManual,
				.priority = Priority::kHigh,
				.style = AnimationStyle::kInstant
			});
			protocol.Tick(Ctx(1.0));
			CHECK(protocol.ToggleHelmetHold());
			protocol.OnCue(100, "suitprotocol.hold.enter");
			protocol.Submit(Request{
				.target = TargetState::kSealed,
				.reason = RequestReason::kCombat,
				.priority = Priority::kMediumHigh,
				.style = AnimationStyle::kAdaptive
			});
			CHECK(protocol.GetStatus().helmetHoldSceneHandle == 100);
			protocol.Interrupt(InterruptReason::kCombat, false);
			CHECK(protocol.GetStatus().stable == TargetState::kUnsealed);
			CHECK(protocol.GetStatus().manualOverride == TargetState::kUnsealed);
			CHECK(runtime.stowedHelmetVisible);
		}
	}

	void TestCriticalExposureReplacesHeldPresentationImmediately()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
		CHECK(protocol.ToggleHelmetHold());
		protocol.OnCue(100, "suitprotocol.hold.enter");
		protocol.SetEnvironment(EnvironmentClass::kExposed);
		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kUnsafeEnvironment,
			.priority = Priority::kCritical,
			.style = AnimationStyle::kFull
		});
		protocol.Tick(Ctx(1.0, true, false));

		CHECK(protocol.GetStatus().stable == TargetState::kSealed);
		CHECK(!protocol.GetStatus().holdingHelmet);
		CHECK(!protocol.GetStatus().manualOverride);
		CHECK(runtime.visualSealed);
		CHECK(!runtime.stowedHelmetVisible);
	}

	void TestSealRequestEndsHelmetHoldBeforeTransition()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
		CHECK(protocol.ToggleHelmetHold());
		protocol.OnCue(100, "suitprotocol.hold.enter");
		CHECK(protocol.GetStatus().holdingHelmet);
		runtime.events.clear();

		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kFull
		});

		CHECK(protocol.GetStatus().helmetHoldSceneHandle == 0);
		CHECK(!runtime.stowedHelmetVisible);
		CHECK(runtime.events.size() == 1);
		CHECK(runtime.events[0] == "scene:stop");

		protocol.Tick(Ctx(1.0));
		CHECK(protocol.GetStatus().active);
		CHECK(runtime.startedTransitions.size() == 1);
		CHECK(runtime.startedTransitions[0].target == TargetState::kSealed);
		CHECK(runtime.startedTransitions[0].fromHelmetHold);
	}

	void TestManualHoldCountermandSealsDirectlyFromHand()
	{
		FakeRuntime runtime;
		runtime.visualSealed = true;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kSealed);
		protocol.Submit(Request{
			.target = TargetState::kUnsealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kFull
		});
		protocol.Tick(Ctx(1.0));

		const auto unsealHandle = protocol.GetStatus().sceneHandle;
		CHECK(runtime.startedTransitions.size() == 1);
		CHECK(runtime.startedTransitions[0].reason == RequestReason::kManual);
		protocol.OnCue(unsealHandle, "suitprotocol.helmet.hide_head");
		protocol.OnCue(unsealHandle, "suitprotocol.transition.commit");
		protocol.OnCue(unsealHandle, "suitprotocol.hold.enter");
		CHECK(!runtime.stowedHelmetVisible);

		runtime.events.clear();
		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kFull
		});

		const auto handoff = protocol.GetStatus();
		CHECK(handoff.stable == TargetState::kUnsealed);
		CHECK(handoff.pending.has_value());
		CHECK(handoff.pending->fromHelmetHold);
		CHECK(!runtime.stowedHelmetVisible);
		CHECK(std::find(runtime.events.begin(), runtime.events.end(), "stow:visible") ==
			runtime.events.end());

		protocol.Tick(Ctx(1.05));
		CHECK(protocol.GetStatus().phase == Phase::kSealing);
		CHECK(runtime.startedTransitions.size() == 2);
		CHECK(runtime.startedTransitions[1].fromHelmetHold);
	}

	void TestGeneratedRouteDocumentShape()
	{
		const auto root = FindProjectRoot();
		CHECK(!root.empty());

		std::string text;
		CHECK(ReadFileText(
			root / "dist" / "OSF" / "SuitProtocol" /
				"suitprotocol.routes.osf.json",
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
		CHECK(document["routes"].size() == 1);
		const auto& overlay = document["routes"][0];
		CHECK(overlay["id"] == "suitprotocol.helmet");
		CHECK(overlay["stations"].size() == 3);
		CHECK(overlay["transitions"].size() == 4);
		CHECK(overlay["stations"][1]["id"] == "held");
		CHECK(overlay["stations"][1]["layer"]["mask"] == "rightArm");
		CHECK(overlay["stations"][1]["layer"]["holdAt"] == 1.0);
		const nlohmann::json* headToHeld = nullptr;
		const nlohmann::json* overlayHeldToHead = nullptr;
		for (const auto& transition : overlay["transitions"]) {
			const auto& transitionID = transition["id"].get_ref<const std::string&>();
			if (transitionID == "head-to-held") {
				headToHeld = &transition;
			} else if (transitionID == "held-to-head") {
				overlayHeldToHead = &transition;
			}
			const bool headHandEdge = transitionID == "head-to-held" ||
				transitionID == "held-to-head";
			const auto expectedMask = headHandEdge ? "arms" : "rightArm";
			CHECK(transition["layer"]["mask"] == expectedMask);
			for (const auto& marker : transition.value("markers", nlohmann::json::array())) {
				CHECK(!marker.contains("lifetime"));
			}
			for (const auto& sound : transition.value("sound", nlohmann::json::array())) {
				CHECK(!sound.contains("lifetime"));
			}
			for (const auto& prop : transition.value("props", nlohmann::json::array())) {
				CHECK(prop.contains("lifetime"));
			}
		}
		CHECK(headToHeld != nullptr);
		if (headToHeld) {
			CHECK(!headToHeld->contains("markers"));
			CHECK((*headToHeld)["commit"]["marker"] == "suitprotocol.helmet.hide_head");
			CHECK((*headToHeld)["commit"]["atFrame"] == 25);
			CHECK((*headToHeld)["props"][0]["attachAtFrame"] == 25);
		}
		CHECK(overlayHeldToHead != nullptr);
		if (overlayHeldToHead) {
			CHECK((*overlayHeldToHead)["commit"]["marker"] ==
				"suitprotocol.helmet.show_head");
			CHECK((*overlayHeldToHead)["commit"]["atFrame"] == 56);
			CHECK((*overlayHeldToHead)["props"][1]["destroyAtFrame"] == 58);
		}
		CHECK(text.find("\"gender\"") == std::string::npos);

		std::string overlaySourceText;
		CHECK(ReadFileText(root / "authoring" / "helmet-route.overlay.osf.json",
			overlaySourceText));
		const auto overlaySource = nlohmann::json::parse(overlaySourceText);
		CHECK(overlaySource["routes"] == document["routes"]);

		std::string sceneIDsText;
		CHECK(ReadFileText(
			root / "authoring" / "generated" / "scene-ids.json", sceneIDsText));
		const auto sceneIDs = nlohmann::json::parse(sceneIDsText);
		CHECK(sceneIDs.is_array());
		CHECK(sceneIDs.size() == document["scenes"].size());

		std::string settingsText;
		CHECK(ReadFileText(
			root / "dist" / "SFSE" / "Plugins" / "SuitProtocol" /
				"settings.json",
			settingsText));
		const auto settings = nlohmann::json::parse(settingsText, nullptr, true, true);
		CHECK(settings["integration"]["helmetRoute"] == "suitprotocol.helmet");
		const std::array<const char*, 5> settingKeys{
			"sealScene", "sealFromHoldScene", "unsealScene",
			"unsealHoldScene", "helmetHoldScene"
		};
		std::size_t maskedHoldCount = 0;
		for (std::size_t index = 0; index < sceneIDs.size(); ++index) {
			CHECK(document["scenes"][index]["id"] == sceneIDs[index]);
			CHECK(settings["integration"][settingKeys[index]] == sceneIDs[index]);
			for (const auto& stage : document["scenes"][index]["stages"]) {
				const auto& clip = stage["clips"][0];
				CHECK(clip.is_string() || clip.is_object());
				const auto file = clip.is_string() ? clip.get<std::string>() : clip.at("file").get<std::string>();
				if (clip.is_object()) {
					CHECK(clip.size() == 2);
					CHECK(file == "OSF/SuitProtocol/Animations/helmet_hold.af");
					CHECK(clip.at("mask") == "rightArm");
					++maskedHoldCount;
				}
				CHECK(file.find('/') != std::string::npos);
				if (file.starts_with("OSF/")) {
					CHECK(std::filesystem::exists(root / "dist" / file));
				}
			}
		}
		CHECK(maskedHoldCount == 3);

		const auto findScene = [&](std::string_view a_id) -> const nlohmann::json& {
			for (const auto& scene : document["scenes"]) {
				if (scene["id"].get_ref<const std::string&>() == a_id) {
					return scene;
				}
			}
			CHECK(false);
			return document;
		};
		const auto countAction = [](const nlohmann::json& a_stage, std::string_view a_type) {
			const auto actions = a_stage.value("action", nlohmann::json::array());
			return std::count_if(
				actions.begin(), actions.end(),
				[&](const auto& action) {
					return action["type"].template get_ref<const std::string&>() == a_type;
				});
		};
		const auto hasCue = [](const nlohmann::json& a_stage, std::string_view a_id,
			std::int32_t a_frame) {
			for (const auto& cue : a_stage.value("cue", nlohmann::json::array())) {
				if (cue["id"].get_ref<const std::string&>() == a_id &&
					cue["atFrame"] == a_frame) {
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
		CHECK(seal["stages"][0]["clips"][0] == kStowToHeldClip);
		CHECK(seal["stages"][1]["clips"][0] == kHeldToHeadClip);
		CHECK(countAction(seal["stages"][0], "osf.prop.destroy") == 0);
		CHECK(seal["stages"][1]["action"][0]["atFrame"] == 0);
		CHECK(!hasCue(seal["stages"][0], "suitprotocol.hold.enter", 0));

		const auto& heldToHead = findScene(
			"suitprotocol.route.helmet.held_to_head");
		CHECK(heldToHead["stages"].size() == 1);
		CHECK(heldToHead["stages"][0]["clips"][0] == kHeldToHeadClip);
		CHECK(hasCue(heldToHead["stages"][0], "suitprotocol.helmet.show_head", 56));
		CHECK(heldToHead["stages"][0]["action"][1]["type"] == "osf.prop.destroy");
		CHECK(heldToHead["stages"][0]["action"][1]["atFrame"] == 59);

		const auto& unseal = findScene(
			"suitprotocol.route.helmet.head_to_stowed");
		CHECK(unseal["stages"].size() == 3);
		CHECK(unseal["stages"][0]["clips"][0] == kHeadToHeldClip);
		CHECK(unseal["stages"][1]["clips"][0]["file"] == kHeldLoopClip);
		CHECK(unseal["stages"][1]["clips"][0]["mask"] == "rightArm");
		CHECK(unseal["stages"][1]["loops"] == 1);
		CHECK(unseal["stages"][2]["clips"][0] == kHeldToStowClip);
		CHECK(countAction(unseal["stages"][0], "osf.prop.destroy") == 0);
		CHECK(hasCue(unseal["stages"][0], "suitprotocol.transition.commit", 25));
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
		CHECK(carriedFrom["clips"][0] == kHeadToHeldClip);
		CHECK(countAction(carriedFrom, "osf.prop.attach") == 1);
		CHECK(countAction(carriedFrom, "osf.prop.destroy") == 0);
		CHECK(carriedLoop["loops"] == 1);
		CHECK(carriedLoop["clips"][0]["file"] == kHeldLoopClip);
		CHECK(carriedLoop["clips"][0]["mask"] == "rightArm");
		CHECK(countAction(carriedLoop, "osf.prop.destroy") == 0);
		CHECK(carriedTo["clips"][0] == kHeldToStowClip);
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
		CHECK(hold["stages"][0]["clips"][0] == kStowToHeldClip);
		CHECK(hold["stages"][1]["loops"] == 1);
		CHECK(hold["stages"][1]["clips"][0]["file"] == kHeldLoopClip);
		CHECK(hold["stages"][1]["clips"][0]["mask"] == "rightArm");
		CHECK(hold["stages"][2]["clips"][0] == kHeldToStowClip);
		CHECK(hasCue(hold["stages"][1], "suitprotocol.hold.enter", 0));
		CHECK(hasCue(hold["stages"][2], "suitprotocol.stow.handoff", 16));

		std::string routeText;
		CHECK(ReadFileText(root / "authoring" / "helmet-route.export.json", routeText));
		const auto route = nlohmann::json::parse(routeText);
		CHECK(route["definition"]["version"] == 10);
		CHECK(route["route"]["definitionVersion"] == 10);
		for (const auto& station : route["definition"]["stations"]) {
			if (station["id"] == "held") {
				CHECK(station["loop"]["defaultDurationFrames"] == 90);
			}
		}
		bool foundHoldClip = false;
		for (const auto& clip : route["clips"]) {
			if (clip["gamePath"] == kHeldLoopClip) {
				foundHoldClip = true;
				CHECK(std::fabs(clip["durationSeconds"].get<double>() - 3.0) <= 1e-6);
				CHECK(std::filesystem::is_regular_file(
					root / "dist" / clip["gamePath"].get<std::string>()));
			}
		}
		CHECK(foundHoldClip);

		CHECK(text.find("helmet_equip.af") == std::string::npos);
		CHECK(text.find("helmet_unequip.af") == std::string::npos);
	}
	void TestStaleCueIsIgnored()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
		protocol.OnCue(999, "suitprotocol.helmet.show_head");
		CHECK(!runtime.visualSealed);
	}

	void TestPersistentStowFollowsReconciledState()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
		CHECK(runtime.stowedHelmetVisible);
		protocol.Reconcile(TargetState::kSealed);
		CHECK(!runtime.stowedHelmetVisible);
	}

	void TestLoadingSuspendsStowUntilReconciliation()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
		CHECK(runtime.stowedHelmetVisible);
		protocol.Submit(Request{
			.target = TargetState::kUnsealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kInstant
		});
		CHECK(protocol.GetStatus().manualOverride == TargetState::kUnsealed);
		CHECK(protocol.ToggleHelmetHold());
		protocol.OnCue(100, "suitprotocol.hold.enter");
		CHECK(protocol.GetStatus().holdingHelmet);
		auto loading = Ctx(1.0);
		loading.loading = true;
		protocol.Tick(loading);
		CHECK(!runtime.stowedHelmetVisible);
		CHECK(protocol.GetStatus().phase == Phase::kReconciling);
		CHECK(!protocol.GetStatus().holdingHelmet);
		CHECK(!protocol.GetStatus().manualOverride.has_value());
		protocol.Reconcile(TargetState::kUnsealed);
		CHECK(runtime.stowedHelmetVisible);
	}

	void TestLoadingDiscardsPendingGameplayRequest()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kFull
		});
		CHECK(protocol.GetStatus().pending.has_value());

		auto loading = Ctx(1.0);
		loading.loading = true;
		protocol.Tick(loading);
		CHECK(!protocol.GetStatus().pending.has_value());
		CHECK(protocol.GetStatus().phase == Phase::kReconciling);
	}

	void TestStowCueControlsOnlyPersistentStow()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
		CHECK(runtime.stowedHelmetVisible);
		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kFull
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
		protocol.Reconcile(TargetState::kSealed);
		CHECK(!runtime.stowedHelmetVisible);
		protocol.Submit(Request{
			.target = TargetState::kUnsealed,
			.reason = RequestReason::kManual,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kFull
		});
		protocol.Tick(Ctx(1.0));
		const auto handle = protocol.GetStatus().sceneHandle;
		protocol.OnCue(handle, "suitprotocol.transition.commit");
		protocol.OnSceneEnd(handle, true);
		CHECK(protocol.GetStatus().stable == TargetState::kUnsealed);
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
		CHECK(profile.kind == HelmetProfileKind::kOversized);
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
		std::string      error;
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

	void TestGeneratedRouteLaneOrdering()
	{
		const auto root = FindProjectRoot();
		CHECK(!root.empty());

		std::ifstream stream{
			root / "dist" / "OSF" / "SuitProtocol" /
				"suitprotocol.routes.osf.json"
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
				CHECK(clip.is_string() ||
				      (clip.is_object() && clip.at("file") == "OSF/SuitProtocol/Animations/helmet_hold.af" &&
				       clip.at("mask") == "rightArm"));

				const auto actions = stage.value("action", nlohmann::json::array());
				const auto cues = stage.value("cue", nlohmann::json::array());
				const auto sounds = stage.value("sound", nlohmann::json::array());
				std::int32_t previousActionAt = -1;
				for (const auto& action : actions) {
					const auto actionAt = action.at("atFrame").get<std::int32_t>();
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
					CHECK(cueAt >= previousCueAt);
					previousCueAt = cueAt;
				}

				for (const auto& sound : sounds) {
					CHECK(sound.at("atFrame").is_number_integer());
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

	void TestProfilesDefaultMatchesRouteDerivedValues()
	{
		const auto root = FindProjectRoot();
		CHECK(!root.empty());

		HelmetProfileSet profiles;
		std::string error;
		CHECK(profiles.Load(
			root / "dist" / "SFSE" / "Plugins" / "SuitProtocol" /
				"profiles.json",
			error));
		CHECK(error.empty());

		std::ifstream stream{
			root / "authoring" / "generated" / "profiles-default.json"
		};
		CHECK(stream.good());
		nlohmann::json generated;
		stream >> generated;
		const auto& expected = generated.at("default");
		CHECK(!expected.contains("stowAttachment"));

		const auto& attachment = expected.at("handoffAttachment");
		const auto& fallback = profiles.Fallback();
		CHECK(attachment.at("node") == fallback.handoff.node);
		for (std::size_t index = 0; index < 3; ++index) {
			CHECK(std::fabs(
				attachment.at("position").at(index).get<double>() -
				static_cast<double>(fallback.handoff.position[index])) <= 1e-5);
			CHECK(std::fabs(
				attachment.at("rotation").at(index).get<double>() -
				static_cast<double>(fallback.handoff.rotation[index])) <= 1e-5);
		}
		CHECK(std::fabs(
			attachment.at("scale").get<double>() -
			static_cast<double>(fallback.handoff.scale)) <= 1e-5);
		CHECK(expected.at("handoffHoldMs") == fallback.handoffHoldMs);
		CHECK(expected.at("handoffSettleMs") == fallback.handoffSettleMs);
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
		std::string      error;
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
		std::string      error;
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
		std::string      error;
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

	void TestStudioPreviewSetupValidationIsFailClosed()
	{
		Studio::Setup setup;
		std::copy(std::begin("C_Hips"), std::end("C_Hips"),
			std::begin(setup.stowed.node));
		std::copy(std::begin("R_AnimObject1"), std::end("R_AnimObject1"),
			std::begin(setup.handoff.node));
		setup.handoffHoldMs = 133;
		setup.handoffSettleMs = 167;
		ValidatedStudioPreviewSetup validated;
		std::string error;
		CHECK(ValidateStudioPreviewSetup(setup, validated, error));
		CHECK(validated.stowed.node == "C_Hips");
		CHECK(validated.handoffHoldMs == 133);

		setup.stowed.scale = std::numeric_limits<float>::quiet_NaN();
		CHECK(!ValidateStudioPreviewSetup(setup, validated, error));
		setup.stowed.scale = 1.0F;
		setup.handoffSettleMs = 5001;
		CHECK(!ValidateStudioPreviewSetup(setup, validated, error));
		setup.handoffSettleMs = 167;
		setup.leaseMs = 999;
		CHECK(!ValidateStudioPreviewSetup(setup, validated, error));

		setup.leaseMs = 30000;
		std::fill(std::begin(setup.handoff.node), std::end(setup.handoff.node), 'x');
		CHECK(!ValidateStudioPreviewSetup(setup, validated, error));
	}

	bool Contains(const std::vector<std::string>& a_keys, std::string_view a_key)
	{
		return std::find(a_keys.begin(), a_keys.end(), a_key) != a_keys.end();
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
		CHECK(document["proxy"]["profilesHotReload"] == true);
		CHECK(document["integration"]["hideHelmetActorValue"] ==
			"ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV");
		CHECK(document["integration"]["helmetRoute"] == "suitprotocol.helmet");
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

	// The schema defaults are now the ONLY source of truth for every tunable, so
	// drift between them and the C++ defaults silently changes behavior for a
	// user who never opened the menu. Pin them together.
	void TestUISchemaDefaultsMatchRuntimeDefaults()
	{
		const auto schema = nlohmann::json::parse(kUISettingsSchemaJson);
		CHECK(schema["id"] == "osf.suit-protocol");
		CHECK(schema["version"] == 9);
		CHECK(schema["targetVersion"] == "1.5.0");

		// Start from a deliberately wrong state: only a complete set of applied
		// defaults can bring it back to a default-constructed LiveSettings.
		LiveSettings applied;
		applied.mode = BehaviorMode::kManual;
		applied.protocol.safeDwellSeconds = 9.0;
		applied.protocol.transitionCooldownSeconds = 3.0;
		applied.protocol.rejectUnsafeUnseal = false;
		applied.automaticStyle = AnimationStyle::kInstant;
		applied.manualStyle = AnimationStyle::kQuick;
		applied.autoUnsealWhenSafe = false;
		applied.tacticalSealInCombat = false;
		applied.combatUnsealHoldSeconds = 9.0F;
		applied.shipExitAnticipationEnabled = false;
		applied.helmetProxyEnabled = false;
		CHECK(!(applied == LiveSettings{}));

		std::vector<std::string> schemaKeys;
		std::size_t keyControls{};
		for (const auto& group : schema["groups"]) {
			for (const auto& item : group["settings"]) {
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
					ApplyUISetting(key, item.at("default").dump(), applied);
				CHECK(result == UISettingApply::kApplied ||
					result == UISettingApply::kIgnored);
			}
		}

		CHECK(applied == LiveSettings{});

		// allowUnbound is the only thing that makes an empty key default legal.
		// Both action hotkeys intentionally start unbound.
		CHECK(keyControls == 2);

		// Every live tunable plus both hotkeys and the three native Smart-mode
		// settings appears exactly once. The two retired speed keys remain in
		// settings.json diagnostics but deliberately have no UI control.
		CHECK(schemaKeys.size() == RetiredSettingKeys().size() + 3);
		for (const auto& key : schemaKeys) {
			CHECK(key == "hotkeys.toggle" ||
				key == "hotkeys.holdHelmet" ||
				key == "behavior.shipExitAnticipation" ||
				key == "behavior.tacticalSealInCombat" ||
				key == "behavior.combatUnsealHoldSeconds" ||
				Contains(RetiredSettingKeys(), key));
		}
		for (const auto& key : RetiredSettingKeys()) {
			const auto expected =
				key == "animation.fullSpeed" || key == "animation.quickSpeed" ? 0 : 1;
			CHECK(std::count(schemaKeys.begin(), schemaKeys.end(), key) == expected);
		}

		// The stowed helmet's procedural spring was removed, and with it the
		// only presets the schema had. An empty preset list would still render
		// a dead control, so the key itself must be gone.
		CHECK(!schema.contains("presets"));
	}

	// Pin the deliberate Smart defaults independently so changing both sources
	// together cannot silently weaken fresh-install behavior.
	void TestUISchemaSmartDefaultsArePinned()
	{
		const auto schema = nlohmann::json::parse(kUISettingsSchemaJson);

		std::map<std::string, nlohmann::json> defaults;
		for (const auto& group : schema["groups"]) {
			for (const auto& item : group["settings"]) {
				const std::string type = item.value("type", "");
				if (type == "note" || type == "image" || type == "action") {
					continue;
				}
				defaults.emplace(
					item.at("key").get<std::string>(), item.at("default"));
			}
		}

		const auto expect = [&defaults](const char* a_key,
			const nlohmann::json& a_value) {
			const auto it = defaults.find(a_key);
			CHECK(it != defaults.end());
			CHECK(it->second == a_value);
		};

		expect("mode", "follow_game");
		expect("hotkeys.toggle", "");
		expect("hotkeys.holdHelmet", "");
		expect("behavior.autoUnsealWhenSafe", true);
		expect("behavior.shipExitAnticipation", true);
		expect("behavior.tacticalSealInCombat", true);
		expect("behavior.combatUnsealHoldSeconds", 4.0);
		expect("behavior.safeDwellSeconds", 0.6);
		expect("behavior.transitionCooldownSeconds", 0.25);
		expect("behavior.rejectUnsafeUnseal", true);
		expect("animation.automaticStyle", "adaptive");
		expect("animation.manualStyle", "adaptive");
		expect("proxy.enabled", true);
		CHECK(defaults.find("animation.fullSpeed") == defaults.end());
		CHECK(defaults.find("animation.quickSpeed") == defaults.end());

		// The pre-migration file also shipped a proxy.spring block. That
		// feature was removed outright, so there is nothing left to anchor.
		CHECK(defaults.find("proxy.spring.enabled") == defaults.end());
	}

	// The delivery format has two traps: a float default can arrive
	// integer-shaped, and string-shaped values arrive quoted.
	void TestUISettingValueParsing()
	{
		LiveSettings settings;

		CHECK(ApplyUISetting("behavior.shipExitAnticipation", "false", settings) ==
			UISettingApply::kApplied);
		CHECK(!settings.shipExitAnticipationEnabled);
		CHECK(ApplyUISetting("behavior.shipExitAnticipation", "true", settings) ==
			UISettingApply::kApplied);
		CHECK(settings.shipExitAnticipationEnabled);
		CHECK(ApplyUISetting("behavior.shipExitAnticipation", "1", settings) ==
			UISettingApply::kBadValue);
		CHECK(settings.shipExitAnticipationEnabled);

		CHECK(ApplyUISetting("animation.fullSpeed", "8.0", settings) ==
			UISettingApply::kIgnored);
		CHECK(ApplyUISetting("animation.quickSpeed", "8.0", settings) ==
			UISettingApply::kIgnored);
		CHECK(ApplyUISetting("hotkeys.holdHelmet", "\"\"", settings) ==
			UISettingApply::kIgnored);

		CHECK(ApplyUISetting("animation.manualStyle", "\"quick\"", settings) ==
			UISettingApply::kApplied);
		CHECK(settings.manualStyle == AnimationStyle::kQuick);
		CHECK(ApplyUISetting("animation.manualStyle", "quick", settings) ==
			UISettingApply::kBadValue);
		CHECK(settings.manualStyle == AnimationStyle::kQuick);

		CHECK(ApplyUISetting("mode", "\"manual\"", settings) ==
			UISettingApply::kApplied);
		CHECK(settings.mode == BehaviorMode::kManual);
		// An unrecognized option string must NOT silently hand a Manual-mode
		// user back to Smart; it is a bad value like every other key's.
		CHECK(ApplyUISetting("mode", "\"garbage\"", settings) ==
			UISettingApply::kBadValue);
		CHECK(settings.mode == BehaviorMode::kManual);
		CHECK(!ParseBehaviorMode("garbage").has_value());
		CHECK(ParseBehaviorMode("follow_game") == BehaviorMode::kFollowGame);
		// The style keys report an unrecognized option the same way "mode"
		// does; they used to keep the current value and return kApplied, so
		// a renamed schema option produced a silent no-op with no log line.
		CHECK(!ParseAnimationStyle("Quick").has_value());
		CHECK(ParseAnimationStyle("quick") == AnimationStyle::kQuick);
		CHECK(ParseAnimationStyle("adaptive") == AnimationStyle::kAdaptive);
		CHECK(ApplyUISetting("animation.manualStyle", "\"garbage\"", settings) ==
			UISettingApply::kBadValue);
		CHECK(settings.manualStyle == AnimationStyle::kQuick);
		CHECK(ApplyUISetting("animation.automaticStyle", "\"garbage\"", settings) ==
			UISettingApply::kBadValue);
		CHECK(ApplyUISetting("mode", "\"follow_game\"", settings) ==
			UISettingApply::kApplied);
		CHECK(settings.mode == BehaviorMode::kFollowGame);

		CHECK(ApplyUISetting("behavior.tacticalSealInCombat", "false", settings) ==
			UISettingApply::kApplied);
		CHECK(!settings.tacticalSealInCombat);
		CHECK(ApplyUISetting("behavior.combatUnsealHoldSeconds", "2.5", settings) ==
			UISettingApply::kApplied);
		CHECK(settings.combatUnsealHoldSeconds == 2.5F);
		CHECK(ApplyUISetting("behavior.combatUnsealHoldSeconds", "16.0", settings) ==
			UISettingApply::kBadValue);
		CHECK(settings.combatUnsealHoldSeconds == 2.5F);
		CHECK(ApplyUISetting("behavior.safeDwellSeconds", "-0.1", settings) ==
			UISettingApply::kBadValue);
		CHECK(ApplyUISetting("behavior.transitionCooldownSeconds", "6.0", settings) ==
			UISettingApply::kBadValue);

		CHECK(ApplyUISetting("proxy.enabled", "false", settings) ==
			UISettingApply::kApplied);
		CHECK(!settings.helmetProxyEnabled);
		CHECK(ApplyUISetting("proxy.enabled", "true", settings) ==
			UISettingApply::kApplied);
		CHECK(settings.helmetProxyEnabled);

		// The hotkey is delivered as a setting too; treating it as unknown
		// would log a spurious warning on every boot.
		CHECK(ApplyUISetting("hotkeys.toggle", "\"F10\"", settings) ==
			UISettingApply::kIgnored);
		CHECK(ApplyUISetting("hotkeys.toggle", "\"\"", settings) ==
			UISettingApply::kIgnored);

		// A stored value for the removed spring is just an unknown key now.
		CHECK(ApplyUISetting("proxy.spring.stiffness", "24.0", settings) ==
			UISettingApply::kUnknownKey);

		CHECK(ApplyUISetting("nonsense.key", "1", settings) ==
			UISettingApply::kUnknownKey);
		CHECK(ApplyUISetting("proxy.enabled", "{oops", settings) ==
			UISettingApply::kBadValue);
		CHECK(settings.helmetProxyEnabled);
		CHECK(ApplyUISetting("behavior.shipExitAnticipation", "{oops", settings) ==
			UISettingApply::kBadValue);
		CHECK(settings.shipExitAnticipationEnabled);
		CHECK(ApplyUISetting("behavior.rampDownAnticipation", "true", settings) ==
			UISettingApply::kUnknownKey);

	}

	void TestFrameProfilerAccumulatesZoneStats()
	{
		FrameProfiler profiler{ 1.0 };

		profiler.BeginFrameAt(0.0);
		profiler.Record(PerfZone::kProxyClone, 2.0);
		profiler.Record(PerfZone::kProxyClone, 3.0);
		profiler.Record(PerfZone::kDrainCommands, 0.5);
		CHECK(profiler.EndFrameAt(6.0) == 6.0);

		const auto& clone = profiler.Zone(PerfZone::kProxyClone);
		CHECK(clone.calls == 2);
		CHECK(clone.totalMs == 5.0);
		CHECK(clone.maxMs == 3.0);
		CHECK(profiler.Frames() == 1);

		// Zone stats keep accumulating for work recorded outside a frame,
		// but must not corrupt the last-frame breakdown.
		profiler.Record(PerfZone::kProxyClone, 7.0);
		CHECK(profiler.Zone(PerfZone::kProxyClone).calls == 3);
		CHECK(profiler.Zone(PerfZone::kProxyClone).maxMs == 7.0);
		CHECK(profiler.Frames() == 1);
	}

	void TestFrameProfilerSpikeAndWorstFrame()
	{
		FrameProfiler profiler{ 1.0 };

		profiler.BeginFrameAt(0.0);
		profiler.Record(PerfZone::kProtocolTick, 0.2);
		CHECK(profiler.EndFrameAt(0.25) == 0.25);
		CHECK(profiler.Spikes() == 0);

		profiler.BeginFrameAt(10.0);
		profiler.Record(PerfZone::kDrainCommands, 4.5);
		profiler.Record(PerfZone::kProxyClone, 4.0);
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

	void TestEnvironmentClassifierIsConservative()
	{
		auto classified = ClassifyEnvironment({});
		CHECK(classified.environment == EnvironmentClass::kUnknown);
		CHECK(classified.source == EnvironmentSource::kUnknown);

		classified = ClassifyEnvironment(EnvironmentEvidence{
			.exterior = false,
			.breathablePlanetAtmosphere = false
		});
		CHECK(classified.environment == EnvironmentClass::kUnknown);

		classified = ClassifyEnvironment(EnvironmentEvidence{
			.exterior = true,
			.breathablePlanetAtmosphere = false
		});
		CHECK(classified.environment == EnvironmentClass::kExposed);
		CHECK(classified.source == EnvironmentSource::kPlanetAtmosphere);

		classified = ClassifyEnvironment(EnvironmentEvidence{
			.exterior = true,
			.breathablePlanetAtmosphere = true
		});
		CHECK(classified.environment == EnvironmentClass::kBreathable);
		CHECK(classified.source == EnvironmentSource::kPlanetAtmosphere);

		classified = ClassifyEnvironment(EnvironmentEvidence{
			.vanillaBreathablePolicy = true
		});
		CHECK(classified.environment == EnvironmentClass::kBreathable);
		CHECK(classified.source == EnvironmentSource::kVanillaPolicy);

		classified = ClassifyEnvironment(EnvironmentEvidence{
			.notSealedEnvironment = true,
			.vanillaBreathablePolicy = true
		});
		CHECK(classified.environment == EnvironmentClass::kExposed);
		CHECK(classified.source == EnvironmentSource::kNotSealedKeyword);

		classified = ClassifyEnvironment(EnvironmentEvidence{
			.explicitReport = EnvironmentClass::kBreathable,
			.notSealedEnvironment = true
		});
		CHECK(classified.environment == EnvironmentClass::kBreathable);
		CHECK(classified.source == EnvironmentSource::kExplicit);

		classified = ClassifyEnvironment(EnvironmentEvidence{
			.explicitReport = EnvironmentClass::kUnknown,
			.notSealedEnvironment = true
		});
		CHECK(classified.environment == EnvironmentClass::kExposed);
		CHECK(classified.source == EnvironmentSource::kNotSealedKeyword);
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
			EnvironmentClass::kBreathable, generation));
		CHECK(tracker.Classify().environment == EnvironmentClass::kUnknown);

		CHECK(tracker.ApplyExplicitReport(
			EnvironmentClass::kBreathable, tracker.Generation()));
		CHECK(tracker.Classify().environment == EnvironmentClass::kBreathable);
		CHECK(tracker.Classify().source == EnvironmentSource::kExplicit);
	}

	void TestEvidenceTrackerIdentityChangeInvalidatesEvidence()
	{
		EnvironmentEvidenceTracker tracker;
		EnvironmentProbe probe;
		probe.playerPresent = true;
		probe.identity = { .cellFormID = 0x1000 };
		tracker.UpdateProbe(probe, false);

		CHECK(tracker.ApplyExplicitReport(
			EnvironmentClass::kExposed, tracker.Generation()));
		tracker.SetVanillaBreathableEvidence(true);
		CHECK(tracker.Classify().environment == EnvironmentClass::kExposed);
		CHECK(tracker.Classify().source == EnvironmentSource::kExplicit);

		// Crossing a cell boundary drops both the explicit report and the
		// vanilla-policy evidence; the new cell starts from the probe alone.
		probe.identity = { .cellFormID = 0x2000 };
		tracker.UpdateProbe(probe, true);
		CHECK(tracker.Classify().environment == EnvironmentClass::kUnknown);

		// kUnknown releases an explicit report without invalidating the rest.
		tracker.SetVanillaBreathableEvidence(true);
		CHECK(tracker.ApplyExplicitReport(
			EnvironmentClass::kExposed, tracker.Generation()));
		CHECK(tracker.Classify().environment == EnvironmentClass::kExposed);
		CHECK(tracker.ApplyExplicitReport(
			EnvironmentClass::kUnknown, tracker.Generation()));
		CHECK(tracker.Classify().environment == EnvironmentClass::kBreathable);
		CHECK(tracker.Classify().source == EnvironmentSource::kVanillaPolicy);
	}

	void TestEvidenceTrackerResetClearsEverythingAndAdvancesGeneration()
	{
		EnvironmentEvidenceTracker tracker;
		EnvironmentProbe probe;
		probe.playerPresent = true;
		probe.locationNotSealed = true;
		tracker.UpdateProbe(probe, false);
		CHECK(tracker.HaveProbe());
		CHECK(tracker.Classify().environment == EnvironmentClass::kExposed);

		const auto generation = tracker.Generation();
		tracker.Reset();
		CHECK(tracker.Generation() == generation + 1);
		CHECK(!tracker.HaveProbe());
		CHECK(tracker.Identity() == EnvironmentIdentity{});
		CHECK(tracker.Classify().environment == EnvironmentClass::kUnknown);

		// A probe without the player carries no usable evidence.
		EnvironmentProbe empty;
		empty.locationNotSealed = true;
		tracker.UpdateProbe(empty, false);
		CHECK(!tracker.HaveProbe());
		CHECK(tracker.Classify().environment == EnvironmentClass::kUnknown);
	}

	void TestActivityTrackerCombatEdgesAndHoldWindow()
	{
		PlayerActivityTracker tracker;
		using Edge = PlayerActivityTracker::CombatEdge;

		CHECK(tracker.Update(true, false) == Edge::kNone);
		CHECK(tracker.Update(true, true) == Edge::kEntered);
		CHECK(tracker.InCombat());
		CHECK(tracker.AutomaticUnsealHeld(0.0));
		// Staying in combat is not another edge.
		CHECK(tracker.Update(true, true) == Edge::kNone);

		// A combat the caller never sealed for must not hold the unseal.
		CHECK(tracker.Update(true, false) == Edge::kExited);
		CHECK(!tracker.EndTacticalSeal(10.0, 4.0));
		CHECK(!tracker.AutomaticUnsealHeld(10.0));

		// An armed tactical seal starts the hold window on exit.
		CHECK(tracker.Update(true, true) == Edge::kEntered);
		tracker.ArmTacticalSeal();
		CHECK(tracker.Update(true, false) == Edge::kExited);
		CHECK(tracker.EndTacticalSeal(10.0, 4.0));
		CHECK(tracker.AutomaticUnsealHeld(13.9));
		CHECK(!tracker.AutomaticUnsealHeld(14.0));

		// Re-entering combat clears a leftover hold; negative hold clamps to 0.
		CHECK(tracker.Update(true, true) == Edge::kEntered);
		tracker.ArmTacticalSeal();
		CHECK(tracker.HoldUntil() == -1.0);
		CHECK(tracker.Update(true, false) == Edge::kExited);
		CHECK(tracker.EndTacticalSeal(20.0, -1.0));
		CHECK(!tracker.AutomaticUnsealHeld(20.0));

		// Turning the setting off drops both the armed seal and the hold.
		CHECK(tracker.Update(true, true) == Edge::kEntered);
		tracker.ArmTacticalSeal();
		CHECK(tracker.Update(true, false) == Edge::kExited);
		CHECK(tracker.EndTacticalSeal(30.0, 8.0));
		CHECK(tracker.AutomaticUnsealHeld(31.0));
		tracker.CancelTacticalHold();
		CHECK(!tracker.AutomaticUnsealHeld(31.0));
	}

	void TestEnvironmentProbeUsesVerifiedLocationAccessor()
	{
		const auto root = FindProjectRoot();
		CHECK(!root.empty());
		std::string source;
		CHECK(ReadFileText(
			root / "src" / "Integration" / "StarfieldRuntime.cpp", source));

		// Direct access compiled to PlayerCharacter+0xF20 and caused the
		// 1.16.244 crash. Keep both environment reads on the verified engine
		// accessor instead.
		CHECK(source.find("player->currentLocation") == std::string::npos);
		CHECK(source.find("kGetCurrentLocationID{ 63412 }") != std::string::npos);

		const std::string accessorCall = "ResolveCurrentLocation(player)";
		std::size_t uses{};
		for (auto at = source.find(accessorCall); at != std::string::npos;
			 at = source.find(accessorCall, at + accessorCall.size())) {
			++uses;
		}
		CHECK(uses == 2);
	}

	void TestShipDoorLockCheckAvoidsUnmappedRelocation()
	{
		const auto root = FindProjectRoot();
		CHECK(!root.empty());
		std::string source;
		CHECK(ReadFileText(root / "src" / "RuntimeService.cpp", source));

		// CommonLibSF leaves TESObjectREFR::GetLock at Address Library ID 0 on
		// 1.16.244. IsLocked() delegates to it and fatally terminates the game.
		CHECK(source.find("target->IsLocked()") == std::string::npos);
		CHECK(source.find("IsReferenceLocked(target)") != std::string::npos);
		CHECK(source.find("GetByType<RE::ExtraLock>()") != std::string::npos);
		CHECK(source.find("extraLock->lock->IsLocked()") != std::string::npos);
	}

	void TestProxyHitchGuardsStayOffHotPath()
	{
		const auto root = FindProjectRoot();
		CHECK(!root.empty());
		std::string source;
		CHECK(ReadFileText(
			root / "src" / "Integration" / "StarfieldRuntime.cpp", source));

		CHECK(source.find("_proxyTransformLogDelay") == std::string::npos);

		const auto maintenance =
			source.find("void StarfieldRuntime::TickProxyMaintenance(bool a_loading)");
		const auto settings =
			source.find("void StarfieldRuntime::ApplySettings", maintenance);
		CHECK(maintenance != std::string::npos);
		CHECK(settings != std::string::npos);
		const auto maintenanceBody = source.substr(maintenance, settings - maintenance);
		CHECK(maintenanceBody.find("LogTransform(") == std::string::npos);
		CHECK(maintenanceBody.find("EnsureProxy(a_loading)") != std::string::npos);
		CHECK(maintenanceBody.find("DetachProxyForRebind()") != std::string::npos);
		CHECK(maintenanceBody.find("AttachStowedProxy(a_loading)") != std::string::npos);
		const auto equipmentInvalidation = maintenanceBody.find(
			"if (helmetForm != _proxyHelmetForm)");
		const auto rootInvalidation = maintenanceBody.find(
			"if (_proxyActorRoot &&", equipmentInvalidation);
		const auto rootUnavailable = maintenanceBody.find(
			"if (!root)", rootInvalidation);
		CHECK(equipmentInvalidation != std::string::npos);
		CHECK(rootInvalidation != std::string::npos);
		CHECK(rootUnavailable != std::string::npos);
		const auto equipmentBody = maintenanceBody.substr(
			equipmentInvalidation, rootInvalidation - equipmentInvalidation);
		const auto rootBody = maintenanceBody.substr(
			rootInvalidation, rootUnavailable - rootInvalidation);
		CHECK(equipmentBody.find("DestroyProxy()") != std::string::npos);
		CHECK(rootBody.find("DetachProxyForRebind()") != std::string::npos);
		CHECK(rootBody.find("DestroyProxy()") == std::string::npos);

		const auto ensure = source.find("bool StarfieldRuntime::EnsureProxy");
		const auto detach = source.find(
			"bool StarfieldRuntime::DetachProxy()", ensure);
		CHECK(ensure != std::string::npos);
		CHECK(detach != std::string::npos);
		const auto ensureBody = source.substr(ensure, detach - ensure);
		CHECK(ensureBody.find("ResolvePlayerRoot") == std::string::npos);
		CHECK(ensureBody.find("ClearProxyBinding()") != std::string::npos);
		CHECK(ensureBody.find("a_loading ? \"loading\" : \"gameplay\"") !=
			std::string::npos);

		const auto visibility =
			source.find("void StarfieldRuntime::SetStowedHelmetVisible");
		const auto stow = source.find(
			"void StarfieldRuntime::AttachStowedProxy", visibility);
		CHECK(visibility != std::string::npos);
		CHECK(stow != std::string::npos);
		const auto visibilityBody = source.substr(visibility, stow - visibility);
		CHECK(visibilityBody.find("alreadyResolved") != std::string::npos);
		CHECK(visibilityBody.find("EquippedHelmetForm") == std::string::npos);
		CHECK(source.find("ShowHandProxy") == std::string::npos);

		const auto diagnostics =
			source.find("void StarfieldRuntime::LogHelmetDiagnostics");
		CHECK(diagnostics != std::string::npos);
		CHECK(source.find("LogTransform(\"actor root world\"", diagnostics) !=
			std::string::npos);
		CHECK(source.find("PerfZone::kProxyTargetLookup") != std::string::npos);

		std::string serviceSource;
		CHECK(ReadFileText(root / "src" / "RuntimeService.cpp", serviceSource));
		CHECK(serviceSource.find("\"LoadReconciliation\"") != std::string::npos);
		CHECK(serviceSource.find("\"ForceReconciliation\"") != std::string::npos);
		const auto loadEvent = serviceSource.find(
			"const RE::TESLoadGameEvent&");
		const auto nextEvent = serviceSource.find(
			"const RE::TESEquipEvent&", loadEvent);
		CHECK(loadEvent != std::string::npos);
		CHECK(nextEvent != std::string::npos);
		const auto loadEventBody = serviceSource.substr(loadEvent, nextEvent - loadEvent);
		CHECK(loadEventBody.find("QueueLoadReconcile()") != std::string::npos);
		CHECK(loadEventBody.find("QueueReconcile()") == std::string::npos);

		const auto equipEnd = serviceSource.find(
			"const RE::TakeoffMenu_ExitShip&", nextEvent);
		CHECK(equipEnd != std::string::npos);
		const auto equipEventBody = serviceSource.substr(nextEvent, equipEnd - nextEvent);
		CHECK(equipEventBody.find("a_event.equipped") != std::string::npos);
		CHECK(equipEventBody.find("a_event.actor.get() != player") != std::string::npos);
		CHECK(equipEventBody.find("LookupByID<RE::TESObjectWEAP>") != std::string::npos);
		CHECK(equipEventBody.find(
			"QueueInterrupt(InterruptReason::kEquipmentChanged, false)") !=
			std::string::npos);
		CHECK(equipEventBody.find("LookupByID<RE::TESObjectARMO>") != std::string::npos);
		CHECK(equipEventBody.find("QueueReconcile()") != std::string::npos);
		CHECK(serviceSource.find("RE::TESEquipEvent::GetEventSource()") !=
			std::string::npos);
		CHECK(serviceSource.find("HANDS BUSY") != std::string::npos);
	}

	void TestFrameProfilerResetClears()
	{
		FrameProfiler profiler{ 1.0 };
		profiler.BeginFrameAt(0.0);
		profiler.Record(PerfZone::kSceneStart, 3.0);
		profiler.EndFrameAt(4.0);
		CHECK(profiler.Frames() == 1);
		CHECK(profiler.Spikes() == 1);

		profiler.Reset();
		CHECK(profiler.Frames() == 0);
		CHECK(profiler.Spikes() == 0);
		CHECK(profiler.WorstFrameMs() == 0.0);
		CHECK(profiler.Zone(PerfZone::kSceneStart).calls == 0);
		CHECK(profiler.SummaryLines().size() == 1);
		CHECK(profiler.SummaryLines()[0] == "no frames recorded");

		// An EndFrame with no matching BeginFrame is dropped rather than
		// recorded as a garbage frame.
		CHECK(profiler.EndFrameAt(100.0) == 0.0);
		CHECK(profiler.Frames() == 0);
	}

	void TestRuntimeShutdownGuardsPrecedeEngineMutation()
	{
		const auto root = FindProjectRoot();
		std::string runtimeSource;
		CHECK(ReadFileText(root / "src" / "Integration" /
			"StarfieldRuntime.cpp", runtimeSource));
		CHECK(runtimeSource.find(
			"return !main || main->quitGame || main->resetGame;") !=
			std::string::npos);
		const auto setter = runtimeSource.find(
			"void StarfieldRuntime::SetVisualSealed");
		CHECK(runtimeSource.find("EngineMutationBlocked()", setter) <
			runtimeSource.find("player->SetActorValue", setter));

		std::string serviceSource;
		CHECK(ReadFileText(root / "src" / "RuntimeService.cpp", serviceSource));
		const auto tick = serviceSource.find("void RuntimeService::Tick()");
		CHECK(serviceSource.find("_runtime->EngineMutationBlocked()", tick) <
			serviceSource.find("_runtime->SetVisualSealed", tick));
	}
}

int main()
{
	Run("TestOverlayRouteFlowMapsTransactionsAndHeldDwell",
		TestOverlayRouteFlowMapsTransactionsAndHeldDwell);
	Run("TestCriticalSealIsImmediateWhenUnstable", TestCriticalSealIsImmediateWhenUnstable);
	Run("TestLowerPrioritySealCannotDowngradePendingCriticalSeal",
		TestLowerPrioritySealCannotDowngradePendingCriticalSeal);
	Run("TestCriticalSealPreemptsActiveUnseal", TestCriticalSealPreemptsActiveUnseal);
	Run("TestCriticalSealAcceleratesActiveSeal", TestCriticalSealAcceleratesActiveSeal);
	Run("TestAutomaticUnsealWaitsForDwell", TestAutomaticUnsealWaitsForDwell);
	Run("TestAnticipatedExposureUsesNormalAnimation", TestAnticipatedExposureUsesNormalAnimation);
	Run("TestAdaptiveStyleUsesNormalPlayback", TestAdaptiveStyleUsesNormalPlayback);
	Run("TestLegacyQuickStyleUsesNormalPlayback", TestLegacyQuickStyleUsesNormalPlayback);
	Run("TestAdaptiveCombatSealUsesInstantFallback", TestAdaptiveCombatSealUsesInstantFallback);
	Run("TestTacticalHoldDelaysOnlyAutomaticUnseal", TestTacticalHoldDelaysOnlyAutomaticUnseal);
	Run("TestManualCountermandCancelsBeforeCommit", TestManualCountermandCancelsBeforeCommit);
	Run("TestManualCountermandReversesAfterCommitWithoutCooldown",
		TestManualCountermandReversesAfterCommitWithoutCooldown);
	Run("TestShipBoundaryTrackerRecognizesEntryExitAndAdoption",
		TestShipBoundaryTrackerRecognizesEntryExitAndAdoption);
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
	Run("TestSynchronousStartEventsReplayAfterHandleBinding",
		TestSynchronousStartEventsReplayAfterHandleBinding);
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
	Run("TestGeneratedRouteDocumentShape", TestGeneratedRouteDocumentShape);
	Run("TestStaleCueIsIgnored", TestStaleCueIsIgnored);
	Run("TestPersistentStowFollowsReconciledState", TestPersistentStowFollowsReconciledState);
	Run("TestLoadingSuspendsStowUntilReconciliation", TestLoadingSuspendsStowUntilReconciliation);
	Run("TestLoadingDiscardsPendingGameplayRequest", TestLoadingDiscardsPendingGameplayRequest);
	Run("TestStowCueControlsOnlyPersistentStow", TestStowCueControlsOnlyPersistentStow);
	Run("TestCommittedUnsealRestoresPersistentStow", TestCommittedUnsealRestoresPersistentStow);
	Run("TestHelmetProfilesLoadLegacyStowPlacement", TestHelmetProfilesLoadLegacyStowPlacement);
	Run("TestDefaultHelmetProfileUsesNativeStowAxes", TestDefaultHelmetProfileUsesNativeStowAxes);
	Run("TestAuthoringSourcesMatchDefaultProfile", TestAuthoringSourcesMatchDefaultProfile);
	Run("TestGeneratedRouteLaneOrdering", TestGeneratedRouteLaneOrdering);
	Run("TestProfilesDefaultMatchesRouteDerivedValues",
		TestProfilesDefaultMatchesRouteDerivedValues);
	Run("TestHelmetProfilesDefaultBlockRehomesFallback", TestHelmetProfilesDefaultBlockRehomesFallback);
	Run("TestRejectedHelmetProfileLoadKeepsPreviousValues", TestRejectedHelmetProfileLoadKeepsPreviousValues);
	Run("TestShippedProfilesFileCarriesADefaultBlock", TestShippedProfilesFileCarriesADefaultBlock);
	Run("TestHelmetProfilesRejectDuplicates", TestHelmetProfilesRejectDuplicates);
	Run("TestStudioPreviewSetupValidationIsFailClosed",
		TestStudioPreviewSetupValidationIsFailClosed);
	Run("TestRetiredSettingKeysAreDetected", TestRetiredSettingKeysAreDetected);
	Run("TestShippedSettingsFileIsLoadTimeOnly", TestShippedSettingsFileIsLoadTimeOnly);
	Run("TestUISchemaDefaultsMatchRuntimeDefaults", TestUISchemaDefaultsMatchRuntimeDefaults);
	Run("TestUISchemaSmartDefaultsArePinned", TestUISchemaSmartDefaultsArePinned);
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
	Run("TestShipDoorLockCheckAvoidsUnmappedRelocation",
		TestShipDoorLockCheckAvoidsUnmappedRelocation);
	Run("TestProxyHitchGuardsStayOffHotPath", TestProxyHitchGuardsStayOffHotPath);
	Run("TestFrameProfilerAccumulatesZoneStats", TestFrameProfilerAccumulatesZoneStats);
	Run("TestFrameProfilerSpikeAndWorstFrame", TestFrameProfilerSpikeAndWorstFrame);
	Run("TestFrameProfilerResetClears", TestFrameProfilerResetClears);
	Run("TestRuntimeShutdownGuardsPrecedeEngineMutation",
		TestRuntimeShutdownGuardsPrecedeEngineMutation);

	if (g_failures != 0) {
		std::cerr << "Suit Protocol core tests: " << g_failures
		          << " FAILURE(S)\n";
		return 1;
	}
	std::cout << "Suit Protocol core tests: PASS\n";
	return 0;
}
