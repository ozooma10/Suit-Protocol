#include "Core/Protocol.h"
#include "Core/DoorTransit.h"
#include "Core/HairGeometryNames.h"
#include "Core/HairCompressionState.h"
#include "Core/HoodGeometryNames.h"
#include "Core/ExclusiveVisibilityParents.h"
#include "Core/TemporaryCullOverrides.h"
#include "Core/EnvironmentClassifier.h"
#include "Core/EnvironmentEvidenceTracker.h"
#include "Core/HelmetProfiles.h"
#include "Core/HelmetPresentation.h"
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
		bool visualSealed{ false };
		bool hairSuppressed{ false };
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
		void SetHairSuppressed(bool value) override
		{
			if (hairSuppressed == value) return;
			hairSuppressed = value;
			events.push_back(value ? "hair:hidden" : "hair:released");
		}
		float hairFade{ 1.0F };
		void SetHairFade(float target, float seconds) override
		{
			if (hairFade == target) return;
			hairFade = target;
			events.push_back(std::string("hair:fade:") + (target <= 0.0F ? "out" : "in") +
				(seconds > 0.0F ? "" : ":now"));
		}
		float hairCompression{ 0.0F };
		void SetHairCompression(float target, float seconds) override
		{
			if (hairCompression == target) return;
			hairCompression = target;
			char text[48];
			std::snprintf(text, sizeof(text), "hair:compress:%.2f%s", target, seconds > 0.0F ? "" : ":now");
			events.push_back(text);
		}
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

	int ClipFrameCount(const nlohmann::json& a_stage)
	{
		const auto file = a_stage.at("clips").at(0).at("file").get<std::string>();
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

	void TestFailedUnsealKeepsHelmetOnHead()
	{
		for (const bool available : { false, true }) {
			FakeRuntime runtime;
			runtime.failStart = true;
			Protocol protocol{ runtime };
			protocol.Reconcile(TargetState::kSealed);
			protocol.Submit(Request{ .target = TargetState::kUnsealed,
				.reason = RequestReason::kManual, .style = AnimationStyle::kFull });
			auto context = Ctx(1.0);
			context.animationAvailable = available;
			protocol.Tick(context);
			const auto status = protocol.GetStatus();
			CHECK(!status.active && !status.pending && !status.manualOverride);
			CHECK(status.stable == TargetState::kSealed && status.desired == TargetState::kSealed);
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
			protocol.Reconcile(standalone ? TargetState::kUnsealed : TargetState::kSealed);
			std::int32_t handle;
			if (standalone) {
				CHECK(protocol.ToggleHelmetHold());
				handle = protocol.GetStatus().helmetHoldSceneHandle;
			} else {
				protocol.Submit(Request{ .target = TargetState::kUnsealed, .reason = RequestReason::kManual });
				protocol.Tick(Ctx(1.0));
				handle = protocol.GetStatus().sceneHandle;
				protocol.OnCue(handle, "suitprotocol.helmet.hide_head");
				protocol.OnCue(handle, "suitprotocol.transition.commit");
			}
			protocol.OnCue(handle, "suitprotocol.hold.enter");
			CHECK(protocol.GetStatus().holdingHelmet);
			protocol.OnCue(handle, "suitprotocol.hold.exit");
			CHECK(!protocol.GetStatus().holdingHelmet);
			protocol.Submit(Request{ .target = TargetState::kSealed, .reason = RequestReason::kManual });
			CHECK(runtime.stowedHelmetVisible);
			protocol.Tick(Ctx(1.1));
			CHECK(protocol.GetStatus().phase == Phase::kSealing);
			CHECK(!runtime.startedTransitions.back().fromHelmetHold);
		}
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
		protocol.Reconcile(TargetState::kSealed);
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
		protocol.Submit(Request{ .target = TargetState::kUnsealed, .reason = RequestReason::kManual });
		protocol.Tick(Context{ .nowSeconds = 1, .environment = EnvironmentClass::kBreathable, .playerStable = true, .animationAvailable = true });
		play("suitprotocol.route.helmet.head_to_held");
		CHECK(protocol.GetStatus().stable == TargetState::kUnsealed);
		CHECK(!runtime.visualSealed && runtime.stowedHelmetVisible);
		protocol.Submit(Request{ .target = TargetState::kSealed, .reason = RequestReason::kManual });
		protocol.Tick(Context{ .nowSeconds = 10, .environment = EnvironmentClass::kBreathable, .playerStable = true, .animationAvailable = true });
		play("suitprotocol.route.helmet.stowed_to_head");
		CHECK(protocol.GetStatus().stable == TargetState::kSealed);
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

	void TestHelmetHoodGeometryNames()
	{
		for (const auto* path : { "Clothes\\spacesuit_flightcap_01\\SpaceSuit_FlightCap_01_F.nif",
			"Clothes/Custom/Custom_Hood_M.nif", "Clothes/Custom/Flight_Cap_M.nif",
			"Clothes/Custom/Balaclava.nif", "Clothes/Custom/Helmet_Liner_F.nif" }) {
			CHECK(IsHelmetHoodModel(path));
		}
		for (const auto* path : { "", "SpaceSuit_Constellation_Helmet_M.nif",
			"Spacesuit_Constellation_FaceLights.nif", "Human_Female_Head.nif",
			"Clothes/Hood/Outer_Helmet.nif" }) CHECK(!IsHelmetHoodModel(path));
		const auto stem = HairModelStem("SpaceSuit_FlightCap_01_F.nif");
		CHECK(IsHelmetHoodGeometry("SpaceSuit_FlightCap_01_F", stem));
		CHECK(IsHelmetHoodGeometry("SpaceSuit_FlightCap_01_F:0", stem));
		CHECK(IsHelmetHoodGeometry("SpaceSuit_FlightCap_01_F_faceBones:0", stem));
		CHECK(IsHelmetHoodGeometry("SpaceSuit_FlightCap_01_F_faceBones", stem));
		const auto maleStem = HairModelStem("SpaceSuit_FlightCap_01_M.nif");
		CHECK(IsHelmetHoodGeometry("SpaceSuit_FlightCap_01_M_faceBones:0", maleStem));
		CHECK(!IsHelmetHoodGeometry("SpaceSuit_FlightCap_01_M_faceBones:0", stem));
		CHECK(!IsHelmetHoodGeometry("SpaceSuit_FlightCap_01_F_faceBonesExtra:0", stem));
		CHECK(!IsHelmetHoodGeometry("SpaceSuit_FlightCap_01_F_faceBones_Helmet:0", stem));
		CHECK(!IsHelmetHoodGeometry("Other_Hood_F_faceBones:0", stem));
		CHECK(!IsHelmetHoodGeometry("SpaceSuit_FlightCap_01_M:0", stem));
		CHECK(!IsHelmetHoodGeometry("SpaceSuit_FlightCap_01_F_Extra", stem));
		CHECK(!IsHelmetHoodGeometry("Other_Hood_F", stem));
		CHECK(!IsHelmetHoodGeometry("", ""));
	}

	void TestExclusiveHoodVisibilityParents()
	{
		struct Node { Node* parent{}; std::vector<Node*> children; bool culled{}; };
		Node actor;
		Node container{ &actor, {}, true };
		Node hood{ &container };
		Node secondHood{ &container };
		Node shell{ &container };
		container.children = { &hood, nullptr }; // Native arrays can have gaps.
		actor.children = { &container };
		const auto select = [&](std::vector<Node*> selected) {
			AppendExclusiveVisibilityParents(selected, &actor,
				[](Node* node) { return node->parent; },
				[](Node* parent, const auto& targets) {
					return std::ranges::all_of(parent->children, [&](Node* child) {
						return !child || std::ranges::find(targets, child) != targets.end();
					});
				});
			return selected;
		};
		auto selected = select({ &hood });
		CHECK(selected == std::vector<Node*>({ &hood, &container }));
		CHECK(!hood.culled && container.culled); // Actual live failure: only parent hidden.
		TemporaryCullOverrides<Node*> overrides;
		const auto set = [](Node* node, bool culled) { node->culled = culled; return true; };
		for (auto* node : selected) overrides.Apply(node, node->culled, false, set);
		CHECK(overrides.Size() == 1 && !container.culled && !hood.culled);
		CHECK(overrides.Restore(set).restored == 1); // Cue release or interruption.
		CHECK(container.culled && !hood.culled); // Restore parent, not an invented leaf bit.

		container.children = { &hood, &secondHood };
		CHECK(select({ &hood }).size() == 1); // A sibling must be selected too.
		CHECK(select({ &hood, &secondHood }).size() == 3);
		for (auto* node : select({ &hood, &secondHood })) overrides.Apply(node, node->culled, false, set);
		container.children.push_back(&shell); // Native topology changed while active.
		selected = select({ &hood, &secondHood });
		CHECK(selected.size() == 2); // Never expose a shared shell/body container.
		CHECK(overrides.RestoreWhere([&](Node* node) {
			return std::ranges::find(selected, node) == selected.end();
		}, set).restored == 1);
		CHECK(container.culled && overrides.Size() == 0);

		Node outer{ &actor, { &container } };
		container.parent = &outer;
		container.children = { &hood };
		CHECK(select({ &hood }) == std::vector<Node*>({ &hood, &container, &outer }));
		outer.parent = &container; // Defensive cycle bound; never duplicate targets.
		CHECK(select({ &hood }).size() == 3);
	}

	void TestTemporaryHairAndHoodVisibility()
	{
		struct Object { bool culled; };
		using Ref = std::shared_ptr<Object>;
		for (bool desired : { false, true }) { // Hood reveal and hair hide.
			TemporaryCullOverrides<Ref> overrides;
			const auto object = std::make_shared<Object>(!desired);
			const auto alreadyMatching = std::make_shared<Object>(desired);
			int writes = 0;
			const auto set = [&](const Ref& target, bool value) { ++writes; target->culled = value; return true; };
			CHECK(!overrides.Apply(alreadyMatching, desired, desired, set));
			CHECK(writes == 0 && overrides.Size() == 0); // Do not own native state.
			CHECK(overrides.Apply(object, object->culled, desired, set));
			CHECK(object->culled == desired && overrides.Size() == 1);
			object->culled = !desired; // Native equipment visibility overwrites us.
			CHECK(!overrides.Apply(object, object->culled, desired, set));
			CHECK(object->culled == desired && overrides.Size() == 1);
			const auto result = overrides.Restore(set); // Timed release or interruption.
			CHECK(result.attempted == 1 && result.restored == 1);
			CHECK(object->culled == !desired && alreadyMatching->culled == desired);
			CHECK(overrides.Size() == 0);
			CHECK(overrides.Restore(set).attempted == 0); // Idempotent cleanup.
			CHECK(!overrides.Apply(object, object->culled, desired, [](const Ref&, bool) { return false; }));
			CHECK(overrides.Size() == 0); // Failed native call acquires no override.
			CHECK(overrides.Apply(object, object->culled, desired, set));
			const auto failed = overrides.Restore([](const Ref&, bool) { return false; });
			CHECK(failed.attempted == 1 && failed.restored == 0 && overrides.Size() == 1);
			CHECK(overrides.Restore(set).restored == 1 && object->culled == !desired);
		}
	}

	void TestTemporaryVisibilityReplacementAndLoad()
	{
		struct Object { bool culled{ true }; };
		using Ref = std::shared_ptr<Object>;
		TemporaryCullOverrides<Ref> overrides;
		auto oldObject = std::make_shared<Object>();
		const auto replacement = std::make_shared<Object>();
		std::weak_ptr<Object> oldLifetime = oldObject;
		int writes = 0;
		const auto set = [&](const Ref& target, bool value) { ++writes; target->culled = value; return true; };
		CHECK(overrides.Apply(oldObject, true, false, set));
		CHECK(overrides.Apply(replacement, true, false, set));
		const auto removed = overrides.RestoreWhere([&](const Ref& ref) { return ref != replacement; }, set);
		CHECK(removed.attempted == 1 && removed.restored == 1);
		CHECK(oldObject->culled && !replacement->culled && overrides.Size() == 1);
		oldObject.reset();
		CHECK(oldLifetime.expired()); // Replaced geometry isn't held past cleanup.
		// Failed load reuses the same world: normal restore writes the exact object.
		CHECK(overrides.Restore(set).restored == 1 && replacement->culled);
		CHECK(overrides.Apply(replacement, true, false, set));
		const auto beforeDiscard = writes;
		overrides.Discard(); // New world: only release old references.
		CHECK(writes == beforeDiscard && overrides.Size() == 0 && !replacement->culled);
	}

	void TestNativeHelmetVisibilityHandoff()
	{
		struct Object { bool culled{}; };
		using Ref = std::shared_ptr<Object>;
		TemporaryCullOverrides<Ref> hairOverrides, hoodOverrides;
		const auto hair = std::make_shared<Object>(false);
		const auto replacedHair = std::make_shared<Object>(false);
		const auto hood = std::make_shared<Object>(true);
		int writes = 0;
		const auto set = [&](const Ref& object, bool culled) {
			++writes;
			object->culled = culled;
			return true;
		};
		CHECK(hairOverrides.Apply(hair, false, true, set));
		CHECK(hairOverrides.Apply(replacedHair, false, true, set));
		CHECK(hoodOverrides.Apply(hood, true, false, set));
		const auto beforeHandoff = writes;
		CHECK(hairOverrides.RelinquishWhere([&](const Ref& object) { return object == hair; }) == 1);
		CHECK(hoodOverrides.RelinquishWhere([&](const Ref& object) { return object == hood; }) == 1);
		CHECK(writes == beforeHandoff && hair->culled && !hood->culled);
		// A delayed native appearance update must never see our old hair-visible
		// state restored. Subsequent release/finish is inert on current targets.
		CHECK(hairOverrides.Restore(set).restored == 1); // Only the replaced object.
		CHECK(!replacedHair->culled && hair->culled && !hood->culled);
		CHECK(hoodOverrides.Restore(set).attempted == 0);
		CHECK(hairOverrides.Restore(set).attempted == 0);
		CHECK(writes == beforeHandoff + 1);
		// The next native unseal can expose hair normally. A new temporary
		// window captures fresh originals and cancellation still restores them.
		hair->culled = false;
		hood->culled = true;
		CHECK(hairOverrides.Apply(hair, false, true, set));
		CHECK(hoodOverrides.Apply(hood, true, false, set));
		CHECK(hairOverrides.Restore(set).restored == 1 && !hair->culled);
		CHECK(hoodOverrides.Restore(set).restored == 1 && hood->culled);
	}

	void TestHairCueOwnership()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
		protocol.OnCue(123, "suitprotocol.hair.hide");
		CHECK(!runtime.hairSuppressed);
		runtime.onStart = [&](std::int32_t handle) {
			protocol.OnCue(handle, "suitprotocol.hair.hide");
			protocol.OnCue(handle + 1, "suitprotocol.hair.release");
		};
		protocol.Submit(Request{ .target = TargetState::kSealed, .reason = RequestReason::kManual });
		protocol.Tick(Ctx(1));
		const auto handle = protocol.GetStatus().sceneHandle;
		CHECK(runtime.hairSuppressed); // Synchronous StartScene cue replayed after binding.
		protocol.OnCue(handle + 1, "suitprotocol.hair.release");
		CHECK(runtime.hairSuppressed);
		protocol.OnCue(handle, "suitprotocol.hair.release");
		CHECK(!runtime.hairSuppressed);
		protocol.OnCue(handle, "suitprotocol.hair.hide");
		runtime.events.clear();
		protocol.OnCue(handle, "suitprotocol.helmet.show_head");
		CHECK(!runtime.hairSuppressed); // Native handoff also releases if the cue was omitted.
		CHECK(runtime.events == std::vector<std::string>({ "visual:sealed", "hair:released" }));
		protocol.OnSceneEnd(handle, false);
		protocol.OnCue(handle, "suitprotocol.hair.hide");
		CHECK(!runtime.hairSuppressed);
		CHECK(protocol.ToggleHelmetHold());
		protocol.OnCue(protocol.GetStatus().helmetHoldSceneHandle, "suitprotocol.hair.hide");
		CHECK(!runtime.hairSuppressed); // Holding at the chest never owns scalp visibility.
	}

	void TestRemovalPreviewRequestIsolation()
	{
		const int interruptCount = static_cast<int>(InterruptReason::kCount);
		for (const bool committed : { false, true }) {
			for (int exit = 0; exit < interruptCount + 4; ++exit) {
				FakeRuntime runtime;
				Protocol protocol{ runtime };
				protocol.Reconcile(TargetState::kSealed);
				protocol.Submit(Request{ .target = TargetState::kUnsealed,
					.reason = RequestReason::kManual, .priority = Priority::kHigh,
					.sceneOverride = "suitprotocol.preview.lin_removal" });
				auto blocked = Ctx(1);
				blocked.playerStable = false; // Console is still open.
				protocol.Tick(blocked);
				CHECK(protocol.GetStatus().pending->sceneOverride == "suitprotocol.preview.lin_removal");
				CHECK(runtime.startedTransitions.empty());
				protocol.Tick(Ctx(2));
				CHECK(runtime.startedTransitions.back().sceneOverride == "suitprotocol.preview.lin_removal");
				const auto handle = protocol.GetStatus().sceneHandle;
				protocol.OnCue(handle, "suitprotocol.hair.hide");
				if (committed) {
					protocol.OnCue(handle, "suitprotocol.helmet.hide_head");
					protocol.OnCue(handle, "suitprotocol.transition.commit");
				}
				CHECK(runtime.hairSuppressed);
				if (exit < interruptCount) {
					protocol.Interrupt(static_cast<InterruptReason>(exit));
					CHECK(runtime.visualSealed == !committed);
				} else {
					switch (exit - interruptCount) {
					case 0: protocol.OnSceneEnd(handle, false); break;
					case 1: protocol.OnSceneEnd(handle, true); break;
					case 2: protocol.ResetForLoad(); protocol.Reconcile(); break;
					case 3:
						protocol.Submit(Request{ .target = TargetState::kSealed,
							.reason = RequestReason::kManual, .priority = Priority::kHigh });
						break;
					}
				}
				CHECK(!runtime.hairSuppressed);
				CHECK(!protocol.GetStatus().active);
				protocol.OnCue(handle, "suitprotocol.hair.hide");
				CHECK(!runtime.hairSuppressed);
				protocol.Reconcile(TargetState::kSealed);
				protocol.Submit(Request{ .target = TargetState::kUnsealed,
					.reason = RequestReason::kManual });
				protocol.Tick(Ctx(3));
				CHECK(runtime.startedTransitions.size() == 2);
				CHECK(runtime.startedTransitions.back().sceneOverride.empty());
			}
		}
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
			protocol.Reconcile(removing ? TargetState::kSealed : TargetState::kUnsealed);
			protocol.Submit(Request{ .target = removing ? TargetState::kUnsealed : TargetState::kSealed,
				.reason = RequestReason::kManual });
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
							CHECK(runtime.hairCompression == 1.0F);
						}
						if (id == "suitprotocol.hair.compress_approach") CHECK(frame < 33);
						if (id == "suitprotocol.hair.compress") CHECK(frame <= 33);
						if (id == "suitprotocol.hair.relax_partial") CHECK(frame >= 96);
						if (id == "suitprotocol.hair.relax") CHECK(frame >= 105);
						protocol.OnCue(handle, id);
						// Hair fades by opacity only: no temporary scalp culling and
						// no fitted hood reveal is armed.
						CHECK(!runtime.hairSuppressed);
					}
					CHECK(!runtime.hairSuppressed);
				}
			}
			CHECK(headSwaps == 1);
			protocol.OnSceneEnd(handle, true);
			CHECK(!runtime.hairSuppressed);
			CHECK(runtime.hairFade == 1.0F);
			CHECK(runtime.hairCompression == 0.0F);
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
		protocol.Reconcile(TargetState::kUnsealed);
		protocol.Submit(Request{ .target = TargetState::kSealed, .reason = RequestReason::kManual });
		protocol.Tick(Ctx(1));
		auto handle = protocol.GetStatus().sceneHandle;
		CHECK(handle != 0);
		protocol.OnCue(handle + 1, "suitprotocol.hair.fade_out"); // Foreign scene: ignored.
		CHECK(runtime.hairFade == 1.0F);
		protocol.OnCue(handle, "suitprotocol.hair.fade_out");
		CHECK(runtime.hairFade == 0.0F);
		protocol.Interrupt(InterruptReason::kMovement, false);
		CHECK(runtime.hairFade == 1.0F);

		protocol.Reconcile(TargetState::kUnsealed);
		protocol.Submit(Request{ .target = TargetState::kSealed, .reason = RequestReason::kManual });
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

	void TestHairCompressionCuesAndCleanup()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
		protocol.Submit(Request{ .target = TargetState::kSealed, .reason = RequestReason::kManual });
		protocol.Tick(Ctx(1));
		auto handle = protocol.GetStatus().sceneHandle;
		CHECK(handle != 0);
		protocol.OnCue(handle + 1, "suitprotocol.hair.compress"); // Foreign scene: ignored.
		CHECK(runtime.hairCompression == 0.0F);
		runtime.events.clear();
		protocol.OnCue(handle, "suitprotocol.hair.compress");
		CHECK(runtime.hairCompression == 1.0F);
		CHECK(runtime.events == std::vector<std::string>{ "hair:compress:1.00" });
		protocol.Interrupt(InterruptReason::kMovement, false);
		CHECK(runtime.hairCompression == 0.0F);

		// Equip completion relaxes the hair under the seated helmet.
		protocol.Reconcile(TargetState::kUnsealed);
		protocol.Submit(Request{ .target = TargetState::kSealed, .reason = RequestReason::kManual });
		protocol.Tick(Ctx(5));
		handle = protocol.GetStatus().sceneHandle;
		runtime.events.clear();
		protocol.OnCue(handle, "suitprotocol.hair.compress_approach");
		protocol.OnCue(handle, "suitprotocol.hair.compress");
		CHECK(runtime.events == (std::vector<std::string>{ "hair:compress:0.25", "hair:compress:1.00" }));
		protocol.OnCue(handle, "suitprotocol.helmet.show_head");
		protocol.OnCue(handle, "suitprotocol.transition.commit");
		protocol.OnSceneEnd(handle, true);
		CHECK(runtime.hairCompression == 0.0F);

		// Removal compresses instantly under the worn helmet, then relaxes on cue.
		protocol.Reconcile(TargetState::kSealed);
		protocol.Submit(Request{ .target = TargetState::kUnsealed, .reason = RequestReason::kManual });
		protocol.Tick(Ctx(9));
		handle = protocol.GetStatus().sceneHandle;
		CHECK(handle != 0);
		runtime.events.clear();
		protocol.OnCue(handle, "suitprotocol.hair.compress_hidden");
		protocol.OnCue(handle, "suitprotocol.hair.relax_partial");
		protocol.OnCue(handle, "suitprotocol.hair.relax");
		CHECK(runtime.events == (std::vector<std::string>{
			"hair:compress:1.00:now", "hair:compress:0.25", "hair:compress:0.00" }));

		// Loading resets immediately.
		protocol.OnCue(handle, "suitprotocol.hair.compress_hidden");
		runtime.events.clear();
		auto loading = Ctx(10);
		loading.loading = true;
		protocol.Tick(loading);
		CHECK(runtime.hairCompression == 0.0F);
		CHECK(std::ranges::find(runtime.events, "hair:compress:0.00:now") != runtime.events.end());
	}

	void TestHairCompressionEnvelopeAndNativeFloor()
	{
		HairCompressionState state;
		state.Set(1.0F, 2.0F, 10.0);
		CHECK(state.Value(10.0) == 0.0F);
		CHECK(state.Value(11.0) == 0.5F);
		// A countermand starts from the visible amount, with no jump.
		state.Set(0.0F, 1.0F, 11.0);
		CHECK(state.Value(11.0) == 0.5F);
		CHECK(state.Value(11.5) == 0.25F);
		state.Set(0.0F, 1.0F, 11.5); // Repeated cleanup must finish on schedule.
		CHECK(state.Value(12.0) == 0.0F);
		state.Set(1.0F, 0.0F, 13.0);
		CHECK(state.Value(13.0) == 1.0F);
		state.Set(0.0F, 1.0F, 13.0);
		state.Set(0.0F, 0.0F, 13.1); // Immediate reset overrides an existing ramp.
		CHECK(state.Value(13.1) == 0.0F);
		state.Reset();
		CHECK(!state.Active());
		CHECK(CompressedHairWeight(0.0F, 0.25F) == 0.25F);
		CHECK(CompressedHairWeight(1.0F, 0.25F) == 1.0F); // Native Hat/HideEar wins.
		CHECK(CompressedHairWeight(1.0F, 0.0F) == 1.0F);  // Release preserves headgear.
		CHECK(CompressedHairWeight(0.0F, 0.0F) == 0.0F);
	}

	void TestHairCleanupPaths()
	{
		const int interruptCount = static_cast<int>(InterruptReason::kCount);
		for (const bool removing : { false, true }) {
			for (const bool committed : { false, true }) {
				// Every interruption reason, failure, completion without a release
				// cue, reconcile, safety seal, countermand, loading, and world reset.
				for (int exit = 0; exit < interruptCount + 7; ++exit) {
					FakeRuntime runtime;
					Protocol protocol{ runtime };
					const auto initial = removing ? TargetState::kSealed : TargetState::kUnsealed;
					const auto target = removing ? TargetState::kUnsealed : TargetState::kSealed;
					protocol.Reconcile(initial);
					protocol.Submit(Request{ .target = target, .reason = RequestReason::kManual });
					protocol.Tick(Ctx(1));
					const auto handle = protocol.GetStatus().sceneHandle;
					CHECK(handle != 0);
					protocol.OnCue(handle, "suitprotocol.hair.hide");
					protocol.OnCue(handle, "suitprotocol.hair.compress_hidden");
					if (committed) protocol.OnCue(handle, "suitprotocol.transition.commit");
					CHECK(runtime.hairSuppressed);
					CHECK(runtime.hairCompression == 1.0F);
					runtime.events.clear();
					runtime.onStop = [&](std::int32_t stopped) {
						protocol.OnCue(stopped, "suitprotocol.hair.hide");
						protocol.OnCue(stopped, "suitprotocol.hair.compress_hidden");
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
							protocol.Submit(Request{ .target = TargetState::kSealed,
								.reason = RequestReason::kUnsafeEnvironment, .priority = Priority::kCritical });
							CHECK(runtime.visualSealed);
							break;
						case 4:
							protocol.Submit(Request{ .target = initial, .reason = RequestReason::kManual });
							break;
						case 5: {
							auto context = Ctx(2);
							context.loading = true;
							protocol.Tick(context);
							break;
						}
						case 6:
							protocol.ResetForLoad();
							protocol.OnCue(handle, "suitprotocol.hair.release");
							protocol.OnSceneEnd(handle, true);
							CHECK(runtime.events.empty()); // No old-world mutation.
							// Runtime separately defers restoring/discarding retained nodes
							// until the first permitted frame; core reconciles there too.
							protocol.Reconcile();
							break;
						}
					}
					CHECK(!runtime.hairSuppressed);
					CHECK(!protocol.GetStatus().active);
					const auto release = std::ranges::find(runtime.events, "hair:released");
					const auto visual = std::ranges::find_if(runtime.events, [](const auto& e) { return e.starts_with("visual:"); });
					CHECK(release != runtime.events.end());
					CHECK(visual == runtime.events.end() || release < visual);
					protocol.OnCue(handle, "suitprotocol.hair.hide");
					protocol.OnSceneEnd(handle, true);
					CHECK(!runtime.hairSuppressed);
					CHECK(runtime.hairCompression == 0.0F);
				}
			}
		}
	}

	void TestWorldResetDiscardsOldSceneWithoutEngineMutation()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kSealed);
		protocol.Submit(Request{ .target = TargetState::kUnsealed, .reason = RequestReason::kManual });
		protocol.Tick(Context{ .nowSeconds = 1, .environment = EnvironmentClass::kBreathable, .playerStable = true, .animationAvailable = true });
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
		CHECK(protocol.GetStatus().stable == TargetState::kSealed);
		CHECK(!runtime.stowedHelmetVisible);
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
		applied.mode = BehaviorMode::kManual;
		applied.protocol.safeDwellSeconds = 9.0;
		applied.protocol.transitionCooldownSeconds = 3.0;
		applied.protocol.rejectUnsafeUnseal = false;
		applied.protocol.deferralTimeoutSeconds = 20.0;
		applied.automaticStyle = AnimationStyle::kInstant;
		applied.manualStyle = AnimationStyle::kQuick;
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
					ApplySetting(key, item.at("default").dump(), applied);
				CHECK(result == SettingApply::kApplied ||
					result == SettingApply::kIgnored);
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
			"animation.manualStyle",
			"behavior.deferralTimeoutSeconds",
			"behavior.combatUnsealHoldSeconds",
			"behavior.safeDwellSeconds",
			"animation.automaticStyle",
			"behavior.rejectUnsafeUnseal",
			"behavior.transitionCooldownSeconds",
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

		const auto expect = [&defaults](const char* a_key,
			const nlohmann::json& a_value) {
			const auto it = defaults.find(a_key);
			CHECK(it != defaults.end());
			CHECK(it->second == a_value);
		};

		// Automatic keeps the former Smart option id so saved selections carry
		// over; a saved "manual" stays Manual.
		expect("mode", "follow_game");
		expect("behavior.deferralTimeoutSeconds", 5.0);
		expect("behavior.combatUnsealHoldSeconds", 4.0);
		expect("behavior.safeDwellSeconds", 0.6);
		expect("behavior.transitionCooldownSeconds", 0.25);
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
				CHECK(ParseBehaviorMode("follow_game") == BehaviorMode::kAutomatic);
				CHECK(ParseBehaviorMode("manual") == BehaviorMode::kManual);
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

		CHECK(ApplySetting("behavior.deferralTimeoutSeconds", "8", settings) ==
			SettingApply::kApplied);
		CHECK(settings.protocol.deferralTimeoutSeconds == 8.0);
		CHECK(ApplySetting("behavior.deferralTimeoutSeconds", "0.5", settings) ==
			SettingApply::kBadValue);
		CHECK(ApplySetting("behavior.deferralTimeoutSeconds", "31", settings) ==
			SettingApply::kBadValue);
		CHECK(settings.protocol.deferralTimeoutSeconds == 8.0);

		// Smart mode's own rules were retired. A replayed saved value is not
		// an error, and it changes nothing.
		const LiveSettings beforeRetired = settings;
		for (const auto* retired : { "behavior.autoUnsealWhenSafe",
				 "behavior.tacticalSealInCombat",
				 "behavior.shipExitAnticipation" }) {
			CHECK(ApplySetting(retired, "false", settings) ==
				SettingApply::kIgnored);
		}
		CHECK(settings == beforeRetired);

		CHECK(ApplySetting("animation.fullSpeed", "8.0", settings) ==
			SettingApply::kIgnored);
		CHECK(ApplySetting("animation.quickSpeed", "8.0", settings) ==
			SettingApply::kIgnored);
		CHECK(ApplySetting("hotkeys.holdHelmet", "\"\"", settings) ==
			SettingApply::kIgnored);

		CHECK(ApplySetting("animation.manualStyle", "\"quick\"", settings) ==
			SettingApply::kApplied);
		CHECK(settings.manualStyle == AnimationStyle::kQuick);
		CHECK(ApplySetting("animation.manualStyle", "quick", settings) ==
			SettingApply::kBadValue);
		CHECK(settings.manualStyle == AnimationStyle::kQuick);

		CHECK(ApplySetting("mode", "\"manual\"", settings) ==
			SettingApply::kApplied);
		CHECK(settings.mode == BehaviorMode::kManual);
		// An unrecognized option string must NOT silently hand a Manual-mode
		// user back to Smart; it is a bad value like every other key's.
		CHECK(ApplySetting("mode", "\"garbage\"", settings) ==
			SettingApply::kBadValue);
		CHECK(settings.mode == BehaviorMode::kManual);
		CHECK(!ParseBehaviorMode("garbage").has_value());
		CHECK(ParseBehaviorMode("follow_game") == BehaviorMode::kAutomatic);
		CHECK(!ParseBehaviorMode("automatic").has_value());
		// The style keys report an unrecognized option the same way "mode"
		// does; they used to keep the current value and return kApplied, so
		// a renamed schema option produced a silent no-op with no log line.
		CHECK(!ParseAnimationStyle("Quick").has_value());
		CHECK(ParseAnimationStyle("quick") == AnimationStyle::kQuick);
		CHECK(ParseAnimationStyle("adaptive") == AnimationStyle::kAdaptive);
		CHECK(ApplySetting("animation.manualStyle", "\"garbage\"", settings) ==
			SettingApply::kBadValue);
		CHECK(settings.manualStyle == AnimationStyle::kQuick);
		CHECK(ApplySetting("animation.automaticStyle", "\"garbage\"", settings) ==
			SettingApply::kBadValue);
		CHECK(ApplySetting("mode", "\"follow_game\"", settings) ==
			SettingApply::kApplied);
		CHECK(settings.mode == BehaviorMode::kAutomatic);
		CHECK(ApplySetting("behavior.combatUnsealHoldSeconds", "2.5", settings) ==
			SettingApply::kApplied);
		CHECK(settings.combatUnsealHoldSeconds == 2.5F);
		CHECK(ApplySetting("behavior.combatUnsealHoldSeconds", "16.0", settings) ==
			SettingApply::kBadValue);
		CHECK(settings.combatUnsealHoldSeconds == 2.5F);
		CHECK(ApplySetting("behavior.safeDwellSeconds", "-0.1", settings) ==
			SettingApply::kBadValue);
		CHECK(ApplySetting("behavior.transitionCooldownSeconds", "6.0", settings) ==
			SettingApply::kBadValue);

		CHECK(ApplySetting("proxy.enabled", "false", settings) ==
			SettingApply::kApplied);
		CHECK(!settings.helmetProxyEnabled);
		CHECK(ApplySetting("proxy.enabled", "true", settings) ==
			SettingApply::kApplied);
		CHECK(settings.helmetProxyEnabled);

		// The hotkey is delivered as a setting too; treating it as unknown
		// would log a spurious warning on every boot.
		CHECK(ApplySetting("hotkeys.toggle", "\"F10\"", settings) ==
			SettingApply::kIgnored);
		CHECK(ApplySetting("hotkeys.toggle", "\"\"", settings) ==
			SettingApply::kIgnored);

		// A stored value for the removed spring is just an unknown key now.
		CHECK(ApplySetting("proxy.spring.stiffness", "24.0", settings) ==
			SettingApply::kUnknownKey);

		CHECK(ApplySetting("nonsense.key", "1", settings) ==
			SettingApply::kUnknownKey);
		CHECK(ApplySetting("proxy.enabled", "{oops", settings) ==
			SettingApply::kBadValue);
		CHECK(settings.helmetProxyEnabled);
		CHECK(ApplySetting("behavior.deferralTimeoutSeconds", "{oops", settings) ==
			SettingApply::kBadValue);
		CHECK(settings.protocol.deferralTimeoutSeconds == 8.0);
		CHECK(ApplySetting("behavior.rampDownAnticipation", "true", settings) ==
			SettingApply::kUnknownKey);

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
		profiler.Record(PerfZone::kProxyCloneNative, 0.5);
		profiler.Record(PerfZone::kProxyAttachNative, 0.25);
		profiler.Record(PerfZone::kProxyDetachNative, 0.125);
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

		// A combat the caller never armed must not hold automatic motion.
		CHECK(tracker.Update(true, false) == Edge::kExited);
		CHECK(!tracker.StartPostCombatHold(10.0, 4.0));
		CHECK(!tracker.AutomaticUnsealHeld(10.0));

		// An armed hold starts its window on exit.
		CHECK(tracker.Update(true, true) == Edge::kEntered);
		tracker.ArmPostCombatHold();
		CHECK(tracker.Update(true, false) == Edge::kExited);
		CHECK(tracker.StartPostCombatHold(10.0, 4.0));
		CHECK(tracker.AutomaticUnsealHeld(13.9));
		CHECK(!tracker.AutomaticUnsealHeld(14.0));

		// Re-entering combat clears a leftover hold; negative hold clamps to 0.
		CHECK(tracker.Update(true, true) == Edge::kEntered);
		tracker.ArmPostCombatHold();
		CHECK(tracker.HoldUntil() == -1.0);
		CHECK(tracker.Update(true, false) == Edge::kExited);
		CHECK(tracker.StartPostCombatHold(20.0, -1.0));
		CHECK(!tracker.AutomaticUnsealHeld(20.0));

		// Leaving Automatic mode drops both the armed hold and the window.
		CHECK(tracker.Update(true, true) == Edge::kEntered);
		tracker.ArmPostCombatHold();
		CHECK(tracker.Update(true, false) == Edge::kExited);
		CHECK(tracker.StartPostCombatHold(30.0, 8.0));
		CHECK(tracker.AutomaticUnsealHeld(31.0));
		tracker.CancelPostCombatHold();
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
			"void RuntimeService::HandleEquipmentChange", nextEvent);
		CHECK(equipEnd != std::string::npos);
		const auto equipEventBody = serviceSource.substr(nextEvent, equipEnd - nextEvent);
		CHECK(equipEventBody.find("a_event.equipped") != std::string::npos);
		CHECK(equipEventBody.find("a_event.actor.get() != player") != std::string::npos);
		CHECK(equipEventBody.find("Enqueue(EquipmentCommand{") != std::string::npos);
		CHECK(equipEventBody.find("LookupByID") == std::string::npos);
		CHECK(equipEventBody.find("EquippedHelmetForm") == std::string::npos);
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

	void TestHairSnapshotHotPathAndAttribution()
	{
		// Regression: diagnostic VirtualQuery calls per object/RTTI field
		// turned the facegen scan into 160-804 ms of game-thread work.
		std::string source;
		CHECK(ReadFileText(FindProjectRoot() / "src/Util/SceneGraph.cpp", source));
		const auto begin = source.find("bool ReadSnapshotObject(");
		const auto end = source.find("static std::uint16_t GetChildIndex", begin);
		CHECK(begin != std::string::npos && end != std::string::npos);
		const auto snapshot = source.substr(begin, end - begin);
		for (const auto* expensive : { "VirtualQuery(", "IsReadableRange(",
			"SafeReadQword(", "ReadVtbl(", "RttiChainContains(", "ReadChildArray(" }) {
			CHECK(snapshot.find(expensive) == std::string::npos);
		}
		CHECK(snapshot.find("__except (EXCEPTION_EXECUTE_HANDLER)") != std::string::npos);
		CHECK(snapshot.find("InImage(a_r, getRtti)") != std::string::npos);

		FrameProfiler profiler;
		profiler.BeginFrameAt(0);
		profiler.Record(PerfZone::kHairMaintenance, 2.0);
		profiler.Record(PerfZone::kHairUpdate, 2.0);
		profiler.Record(PerfZone::kHairSnapshot, 1.5);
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
		std::string source;
		CHECK(ReadFileText(FindProjectRoot() / "src" / "Integration" /
			"StarfieldRuntime.cpp", source));
		CHECK(source.find("player->GetActorValue(") == std::string::npos);
		const auto visual = source.find("bool StarfieldRuntime::VisualSealed()");
		CHECK(visual != std::string::npos);
		CHECK(source.find("ReadHideActorValue(*player)", visual) <
			source.find("bool StarfieldRuntime::HasEquippedHelmet()", visual));
		const auto probe = source.find("EnvironmentProbe StarfieldRuntime::ProbeEnvironment()");
		CHECK(source.find("ReadHideActorValue(*player)", probe) <
			source.find("void StarfieldRuntime::LogEnvironmentDiagnostics", probe));
		// The fast path is trusted only where vslot 1 is the verified function.
		CHECK(source.find("kGetActorValueRVA = 0x19776F0") != std::string::npos);
		CHECK(source.find("function == REL::Offset(kGetActorValueRVA).address()") !=
			std::string::npos);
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

	Context WithDeferral(Context a_context, DeferralReason a_reason)
	{
		a_context.deferral = a_reason;
		return a_context;
	}

	// Notifications are the only uppercase FakeRuntime events. Automatic
	// fallbacks must stay silent.
	bool Notified(const FakeRuntime& a_runtime)
	{
		return std::any_of(a_runtime.events.begin(), a_runtime.events.end(),
			[](const std::string& a_event) {
				return !a_event.empty() &&
				       std::isupper(static_cast<unsigned char>(a_event[0])) != 0;
			});
	}

	VanillaEdge ObserveVanilla(VanillaPresentationObserver& a_vanilla,
		Protocol& a_protocol, FakeRuntime& a_runtime)
	{
		return a_vanilla.Observe(a_protocol, a_runtime, AnimationStyle::kAdaptive,
			a_runtime.VisualSealed() ? TargetState::kSealed : TargetState::kUnsealed);
	}

	void FinishActiveScene(Protocol& a_protocol)
	{
		const auto handle = a_protocol.GetStatus().sceneHandle;
		CHECK(handle != 0);
		a_protocol.OnCue(handle, "suitprotocol.transition.commit");
		a_protocol.OnSceneEnd(handle, true);
	}

	// Vanilla's actor-value decision is the only trigger. The committed state
	// is held until the motion commits; the final state is always vanilla's.
	void TestAutomaticVanillaFlipTriggersRemovalAndEquip()
	{
		FakeRuntime runtime;
		runtime.visualSealed = true;
		Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0 } };
		protocol.Reconcile(TargetState::kSealed);
		VanillaPresentationObserver vanilla;

		CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::kNone);
		CHECK(vanilla.Intent() == TargetState::kSealed);
		protocol.Tick(Ctx(1.0));
		CHECK(!protocol.GetStatus().active && !protocol.GetStatus().pending);

		// Breathable air: vanilla hides the helmet.
		runtime.visualSealed = false;
		CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::kDecision);
		CHECK(runtime.visualSealed);
		CHECK(vanilla.Intent() == TargetState::kUnsealed);
		protocol.Tick(Ctx(1.1));
		auto status = protocol.GetStatus();
		CHECK(status.active.has_value());
		CHECK(status.active->target == TargetState::kUnsealed);
		CHECK(status.active->reason == RequestReason::kExternalPolicy);
		CHECK(status.active->style == AnimationStyle::kFull);
		CHECK(runtime.visualSealed);
		// The running scene's cues own the actor value.
		CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::kNone);
		FinishActiveScene(protocol);
		status = protocol.GetStatus();
		CHECK(!status.active && status.stable == TargetState::kUnsealed);
		CHECK(!runtime.visualSealed && runtime.stowedHelmetVisible);
		CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::kNone);

		// Far side of a load door: vanilla shows the helmet on exposure.
		runtime.visualSealed = true;
		CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::kDecision);
		CHECK(!runtime.visualSealed);
		protocol.Tick(Ctx(3.0, true));
		status = protocol.GetStatus();
		CHECK(status.active.has_value());
		CHECK(status.active->target == TargetState::kSealed);
		CHECK(status.active->style == AnimationStyle::kFull);
		FinishActiveScene(protocol);
		status = protocol.GetStatus();
		CHECK(status.stable == TargetState::kSealed && runtime.visualSealed);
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
		(void) presentation.Present(false, false);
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
		protocol.Reconcile(TargetState::kSealed);
		VanillaPresentationObserver observer;
		HelmetPresentation presentation;
		presentation.Observe({ true, false });
		double now = 0.0;
		for (const bool indoors : { true, false, true }) {
			const auto desired = presentation.VanillaSealed(indoors) ? TargetState::kSealed : TargetState::kUnsealed;
			observer.Forget();
			CHECK(observer.Observe(protocol, runtime, AnimationStyle::kFull, desired) == VanillaEdge::kDecision);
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
			const auto initial = initiallySealed ? TargetState::kSealed : TargetState::kUnsealed;
			const auto other = initiallySealed ? TargetState::kUnsealed : TargetState::kSealed;
			protocol.Reconcile(initial);
			VanillaPresentationObserver observer;
			(void) observer.Observe(protocol, runtime, AnimationStyle::kFull, initial);
			(void) observer.Observe(protocol, runtime, AnimationStyle::kFull, other);
			protocol.Tick(WithDeferral(Ctx(1.0), DeferralReason::kSprinting));
			CHECK(protocol.GetStatus().pending.has_value());
			observer.Forget();
			CHECK(observer.Observe(protocol, runtime, AnimationStyle::kFull, initial) == VanillaEdge::kDecision);
			CHECK(!protocol.GetStatus().pending);
			protocol.Tick(Ctx(10.0));
			CHECK(!protocol.GetStatus().active && runtime.startedTransitions.empty());
			CHECK(protocol.GetStatus().automaticFallbacks == 0);
		}
	}

	void TestDoorTransitCannotExpirePendingRemoval()
	{
		for (const auto style : { AnimationStyle::kAdaptive, AnimationStyle::kInstant }) {
			FakeRuntime runtime;
			Protocol protocol{ runtime };
			protocol.Reconcile(TargetState::kSealed);
			VanillaPresentationObserver observer;
			(void) observer.Observe(protocol, runtime, style, TargetState::kSealed);
			(void) observer.Observe(protocol, runtime, style, TargetState::kUnsealed);
			// The old indoor policy can persist throughout a ten-second fade.
			// Even an already-expired timeout cannot swap during transit.
			protocol.Tick(WithDeferral(Ctx(1.0), DeferralReason::kWeaponDrawn));
			DoorTransit transit;
			transit.Begin(0x123, 1.1);
			for (const double time : { 1.1, 6.1, 11.0 }) {
				CHECK(transit.Waiting(0x123, time));
				protocol.Tick(WithDeferral(Ctx(time), DeferralReason::kLoading));
				CHECK(runtime.visualSealed);
				CHECK(protocol.GetStatus().pending.has_value());
				CHECK(protocol.GetStatus().automaticFallbacks == 0);
			}
			CHECK(!transit.Waiting(0x456, 11.1));
			observer.Forget();
			(void) observer.Observe(protocol, runtime, style, TargetState::kSealed);
			protocol.Tick(WithDeferral(Ctx(11.1, true), DeferralReason::kWeaponDrawn));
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
		protocol.Reconcile(TargetState::kSealed);
		protocol.Submit(Request{ .target = TargetState::kUnsealed });
		protocol.Tick(WithDeferral(Ctx(1.0), DeferralReason::kWeaponDrawn));
		protocol.Tick(WithDeferral(Ctx(2.0), DeferralReason::kLoading));
		protocol.Tick(WithDeferral(Ctx(12.0), DeferralReason::kLoading));
		CHECK(runtime.visualSealed && protocol.GetStatus().automaticFallbacks == 0);
		// A cancelled fade / same breathable destination must still time out,
		// but only after five seconds of usable destination observations.
		protocol.Tick(WithDeferral(Ctx(13.0), DeferralReason::kWeaponDrawn));
		protocol.Tick(WithDeferral(Ctx(17.99), DeferralReason::kWeaponDrawn));
		CHECK(runtime.visualSealed && protocol.GetStatus().pending);
		protocol.Tick(WithDeferral(Ctx(18.0), DeferralReason::kWeaponDrawn));
		CHECK(!runtime.visualSealed && !protocol.GetStatus().pending);
		CHECK(protocol.GetStatus().automaticFallbacks == 1);
		CHECK(runtime.startedTransitions.empty());
	}

	// Automatic mode mirrors vanilla's exposure rule as ordinary automatic
	// motion: it animates, defers, and only then swaps instantly.
	void TestAutomaticExposureSealIsAnimatedAndDeferrable()
	{
		const Request exposure{
			.target = TargetState::kSealed,
			.reason = RequestReason::kUnsafeEnvironment,
			.priority = Priority::kHigh,
			.style = AnimationStyle::kAdaptive
		};
		{
			FakeRuntime runtime;
			Protocol protocol{ runtime };
			protocol.Reconcile(TargetState::kUnsealed);
			protocol.Submit(Request{ .target = TargetState::kUnsealed,
				.reason = RequestReason::kManual, .priority = Priority::kHigh });
			CHECK(protocol.GetStatus().manualOverride == TargetState::kUnsealed);
			protocol.Submit(exposure);
			CHECK(!protocol.GetStatus().manualOverride);
			protocol.Tick(Ctx(1.0, true));
			const auto status = protocol.GetStatus();
			CHECK(status.active.has_value());
			CHECK(status.active->style == AnimationStyle::kFull);
		}
		{
			FakeRuntime runtime;
			Protocol protocol{ runtime, ProtocolConfig{ .deferralTimeoutSeconds = 2.0 } };
			protocol.Reconcile(TargetState::kUnsealed);
			protocol.Submit(exposure);
			protocol.Tick(WithDeferral(Ctx(1.0, true), DeferralReason::kSprinting));
			protocol.Tick(WithDeferral(Ctx(2.9, true), DeferralReason::kSprinting));
			CHECK(!runtime.visualSealed && protocol.GetStatus().pending);
			protocol.Tick(WithDeferral(Ctx(3.0, true), DeferralReason::kSprinting));
			const auto status = protocol.GetStatus();
			CHECK(status.stable == TargetState::kSealed && runtime.visualSealed);
			CHECK(status.automaticFallbacks == 1);
			CHECK(runtime.startedTransitions.empty());
		}
	}

	// Every DESIGN.md deferral holds automatic motion in both directions and
	// releases it, still animated, once the window is clean.
	void TestAutomaticMotionWaitsOutEachDeferral()
	{
		constexpr std::array reasons{
			DeferralReason::kCombat, DeferralReason::kWeaponDrawn,
			DeferralReason::kSprinting, DeferralReason::kAirborne,
			DeferralReason::kSwimming, DeferralReason::kMenu,
			DeferralReason::kLoading, DeferralReason::kDialogue,
			DeferralReason::kFurniture, DeferralReason::kScriptedScene,
			DeferralReason::kExternalScene
		};
		// kNone and the permanent kNoFittedProfile are covered separately.
		static_assert(reasons.size() + 2 ==
			static_cast<std::size_t>(DeferralReason::kCount));

		for (const auto reason : reasons) {
			CHECK(!IsPermanentDeferral(reason));
			for (const bool removal : { true, false }) {
				FakeRuntime runtime;
				runtime.visualSealed = removal;
				Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0 } };
				protocol.Reconcile(removal ? TargetState::kSealed : TargetState::kUnsealed);
				VanillaPresentationObserver vanilla;
				CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::kNone);

				runtime.visualSealed = !removal;
				CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::kDecision);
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
					(removal ? TargetState::kUnsealed : TargetState::kSealed));
				CHECK(status.active->style == AnimationStyle::kFull);
				CHECK(status.automaticFallbacks == 0);
			}
		}

		// Availability blockers shared with interruption map onto the list.
		CHECK(DeferralFromInterrupt(InterruptReason::kCombat) == DeferralReason::kCombat);
		CHECK(DeferralFromInterrupt(InterruptReason::kWeaponDrawn) == DeferralReason::kWeaponDrawn);
		CHECK(DeferralFromInterrupt(InterruptReason::kMenu) == DeferralReason::kMenu);
		CHECK(DeferralFromInterrupt(InterruptReason::kDialogue) == DeferralReason::kDialogue);
		CHECK(DeferralFromInterrupt(InterruptReason::kFurniture) == DeferralReason::kFurniture);
		CHECK(DeferralFromInterrupt(InterruptReason::kExternalScene) == DeferralReason::kExternalScene);
		CHECK(DeferralFromInterrupt(InterruptReason::kLoading) == DeferralReason::kLoading);

		// The player's own toggle is never deferred.
		{
			FakeRuntime runtime;
			runtime.visualSealed = true;
			Protocol protocol{ runtime };
			protocol.Reconcile(TargetState::kSealed);
			protocol.Submit(Request{ .target = TargetState::kUnsealed,
				.reason = RequestReason::kManual, .priority = Priority::kHigh,
				.style = AnimationStyle::kFull });
			protocol.Tick(WithDeferral(Ctx(1.0), DeferralReason::kSprinting));
			CHECK(protocol.GetStatus().active.has_value());
		}
		// An Instant automatic style has nothing to wait for.
		{
			FakeRuntime runtime;
			runtime.visualSealed = true;
			Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0 } };
			protocol.Reconcile(TargetState::kSealed);
			protocol.Submit(Request{ .target = TargetState::kUnsealed,
				.reason = RequestReason::kExternalPolicy, .priority = Priority::kMedium,
				.style = AnimationStyle::kInstant });
			protocol.Tick(WithDeferral(Ctx(1.0), DeferralReason::kCombat));
			const auto status = protocol.GetStatus();
			CHECK(status.stable == TargetState::kUnsealed && !runtime.visualSealed);
			CHECK(runtime.startedTransitions.empty());
			CHECK(status.automaticFallbacks == 0);
		}
	}

	// Waiting cannot fit a helmet, so an unfitted one swaps instantly at once.
	void TestAutomaticWithoutFittedProfileUsesInstantSwap()
	{
		CHECK(HasFittedProfile(kDefaultProfileFittedHelmet, nullptr));
		CHECK(!HasFittedProfile(0x00012345, nullptr));
		HelmetProfile fitted;
		CHECK(HasFittedProfile(0x00012345, &fitted));
		HelmetProfile integrated;
		integrated.kind = HelmetProfileKind::kIntegrated;
		CHECK(!HasFittedProfile(kDefaultProfileFittedHelmet, &integrated));
		CHECK(IsPermanentDeferral(DeferralReason::kNoFittedProfile));

		for (const bool removal : { true, false }) {
			FakeRuntime runtime;
			runtime.visualSealed = removal;
			Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0 } };
			protocol.Reconcile(removal ? TargetState::kSealed : TargetState::kUnsealed);
			VanillaPresentationObserver vanilla;
			(void) ObserveVanilla(vanilla, protocol, runtime);
			runtime.visualSealed = !removal;
			CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::kDecision);
			protocol.Tick(WithDeferral(Ctx(1.0), DeferralReason::kNoFittedProfile));

			const auto status = protocol.GetStatus();
			const auto target = removal ? TargetState::kUnsealed : TargetState::kSealed;
			CHECK(!status.active && !status.pending);
			CHECK(status.stable == target);
			CHECK(runtime.visualSealed == !removal);
			CHECK(runtime.stowedHelmetVisible == removal);
			CHECK(status.automaticFallbacks == 1);
			CHECK(runtime.startedTransitions.empty());
			CHECK(!Notified(runtime));
			CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::kNone);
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
		protocol.Reconcile(TargetState::kSealed);
		VanillaPresentationObserver vanilla;
		(void) ObserveVanilla(vanilla, protocol, runtime);

		runtime.visualSealed = false;
		CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::kDecision);
		protocol.Tick(WithDeferral(Ctx(10.0), DeferralReason::kSprinting));
		runtime.visualSealed = false;
		CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::kReasserted);
		CHECK(runtime.visualSealed);
		protocol.Tick(WithDeferral(Ctx(12.0), DeferralReason::kAirborne));
		protocol.Tick(WithDeferral(Ctx(14.9), DeferralReason::kCombat));
		CHECK(protocol.GetStatus().pending.has_value());
		CHECK(runtime.visualSealed);

		protocol.Tick(WithDeferral(Ctx(15.0), DeferralReason::kCombat));
		auto status = protocol.GetStatus();
		CHECK(!status.active && !status.pending);
		CHECK(status.stable == TargetState::kUnsealed);
		CHECK(!runtime.visualSealed && runtime.stowedHelmetVisible);
		CHECK(status.automaticFallbacks == 1);
		CHECK(runtime.startedTransitions.empty());
		CHECK(!Notified(runtime));
		CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::kNone);

		// The equip direction times out the same way.
		runtime.visualSealed = true;
		CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::kDecision);
		protocol.Tick(WithDeferral(Ctx(20.0), DeferralReason::kDialogue));
		protocol.Tick(WithDeferral(Ctx(25.0), DeferralReason::kDialogue));
		status = protocol.GetStatus();
		CHECK(status.stable == TargetState::kSealed && runtime.visualSealed);
		CHECK(status.automaticFallbacks == 2);
		CHECK(runtime.startedTransitions.empty());

		// The fallback never unseals without a confirmed breathable reading.
		{
			FakeRuntime unknown;
			unknown.visualSealed = true;
			Protocol guarded{ unknown, ProtocolConfig{
				.safeDwellSeconds = 0.0, .deferralTimeoutSeconds = 1.0 } };
			guarded.Reconcile(TargetState::kSealed);
			guarded.Submit(Request{ .target = TargetState::kUnsealed,
				.reason = RequestReason::kExternalPolicy, .priority = Priority::kMedium,
				.style = AnimationStyle::kAdaptive });
			guarded.Tick(WithDeferral(UnknownCtx(1.0), DeferralReason::kSprinting));
			guarded.Tick(WithDeferral(UnknownCtx(10.0), DeferralReason::kSprinting));
			CHECK(unknown.visualSealed);
			CHECK(guarded.GetStatus().stable == TargetState::kSealed);
			CHECK(guarded.GetStatus().automaticFallbacks == 0);
		}
	}

	// Failed or unavailable automatic motion never leaves a half state and
	// never disagrees with vanilla: it performs vanilla's instant swap, silently.
	// Manual unseal failures keep their refusal (TestFailedUnsealKeepsHelmetOnHead).
	void TestAutomaticFailuresUseInstantSwap()
	{
		const Request removal{
			.target = TargetState::kUnsealed,
			.reason = RequestReason::kExternalPolicy,
			.priority = Priority::kMedium,
			.style = AnimationStyle::kAdaptive
		};
		for (const int failure : { 0, 1, 2 }) {
			FakeRuntime runtime;
			runtime.visualSealed = true;
			runtime.failStart = failure == 0;
			Protocol protocol{ runtime, ProtocolConfig{ .safeDwellSeconds = 0.0 } };
			protocol.Reconcile(TargetState::kSealed);
			protocol.Submit(removal);
			protocol.Tick(Ctx(1.0, false, true, failure != 1));
			if (failure == 2) {
				const auto handle = protocol.GetStatus().sceneHandle;
				CHECK(handle != 0);
				protocol.OnSceneEnd(handle, false);
			}
			const auto status = protocol.GetStatus();
			CHECK(!status.active && !status.pending);
			CHECK(status.stable == TargetState::kUnsealed && !runtime.visualSealed);
			CHECK(runtime.stowedHelmetVisible);
			CHECK(status.automaticFallbacks == 1);
			CHECK(!Notified(runtime));
		}

		// A failed automatic equip lands sealed as well.
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
		protocol.Submit(Request{ .target = TargetState::kSealed,
			.reason = RequestReason::kExternalPolicy, .priority = Priority::kMedium,
			.style = AnimationStyle::kAdaptive });
		protocol.Tick(Ctx(1.0));
		protocol.OnSceneEnd(protocol.GetStatus().sceneHandle, false);
		CHECK(protocol.GetStatus().stable == TargetState::kSealed && runtime.visualSealed);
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
		protocol.Reconcile(TargetState::kSealed);
		VanillaPresentationObserver vanilla;
		CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::kNone);

		runtime.visualSealed = false;
		CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::kDecision);
		protocol.Tick(Ctx(1.0));
		auto status = protocol.GetStatus();
		CHECK(status.active && status.active->target == TargetState::kUnsealed);

		// Countermand before the commit restores the helmet and holds it.
		protocol.Submit(Request{ .target = TargetState::kSealed,
			.reason = RequestReason::kManual, .priority = Priority::kHigh,
			.style = AnimationStyle::kFull });
		status = protocol.GetStatus();
		CHECK(!status.active);
		CHECK(status.stable == TargetState::kSealed && runtime.visualSealed);
		CHECK(status.manualOverride == TargetState::kSealed);
		CHECK(vanilla.Observe(protocol, runtime, AnimationStyle::kAdaptive,
			TargetState::kUnsealed) == VanillaEdge::kReasserted);

		// Vanilla reasserting the overridden decision is held off.
		runtime.visualSealed = false;
		CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::kReasserted);
		CHECK(runtime.visualSealed);
		protocol.Tick(Ctx(2.0));
		status = protocol.GetStatus();
		CHECK(!status.active && !status.pending);
		CHECK(status.manualOverride == TargetState::kSealed);

		// After an area change vanilla's next decision supersedes the override.
		vanilla.Forget();
		runtime.visualSealed = false;
		CHECK(ObserveVanilla(vanilla, protocol, runtime) == VanillaEdge::kDecision);
		CHECK(!protocol.GetStatus().manualOverride);
		protocol.Tick(Ctx(3.0));
		status = protocol.GetStatus();
		CHECK(status.active && status.active->target == TargetState::kUnsealed);
		FinishActiveScene(protocol);
		CHECK(protocol.GetStatus().stable == TargetState::kUnsealed);

		// A press while automatic motion is still deferred wins at once and
		// cancels it; no timeout fallback follows.
		FakeRuntime deferredRuntime;
		deferredRuntime.visualSealed = true;
		Protocol deferred{ deferredRuntime, ProtocolConfig{ .safeDwellSeconds = 0.0 } };
		deferred.Reconcile(TargetState::kSealed);
		VanillaPresentationObserver deferredVanilla;
		(void) ObserveVanilla(deferredVanilla, deferred, deferredRuntime);
		deferredRuntime.visualSealed = false;
		CHECK(ObserveVanilla(deferredVanilla, deferred, deferredRuntime) ==
			VanillaEdge::kDecision);
		deferred.Tick(WithDeferral(Ctx(1.0), DeferralReason::kSprinting));
		CHECK(deferred.GetStatus().pending.has_value());
		deferred.Submit(Request{ .target = TargetState::kSealed,
			.reason = RequestReason::kManual, .priority = Priority::kHigh,
			.style = AnimationStyle::kFull });
		status = deferred.GetStatus();
		CHECK(!status.pending && !status.active);
		CHECK(status.manualOverride == TargetState::kSealed);
		deferred.Tick(WithDeferral(Ctx(10.0), DeferralReason::kSprinting));
		CHECK(deferredRuntime.visualSealed);
		CHECK(deferred.GetStatus().automaticFallbacks == 0);
	}

	// Sprinting and airborne movement come from position deltas in meters.
	void TestMotionDeferralTrackerClassifiesMovement()
	{
		MotionDeferralTracker tracker;
		std::array<float, 3> position{ 0.0F, 0.0F, 0.0F };
		double now = 0.0;
		const auto move = [&](double a_seconds, float a_horizontal,
			float a_vertical, std::uint32_t a_cell = 1) {
			const int frames = static_cast<int>(a_seconds * 60.0);
			for (int i = 0; i < frames; ++i) {
				now += 1.0 / 60.0;
				position[0] += a_horizontal / 60.0F;
				position[2] += a_vertical / 60.0F;
				tracker.Observe(now, position, a_cell);
			}
		};

		move(1.0, 2.0F, 0.0F);
		CHECK(tracker.Deferral(now) == DeferralReason::kNone);
		CHECK(std::fabs(tracker.HorizontalSpeed() - 2.0) < 0.15);

		// Running down a ship ramp is not a deferral.
		move(1.0, 4.5F, -1.5F);
		CHECK(tracker.Deferral(now) == DeferralReason::kNone);

		move(1.0, 8.0F, 0.0F);
		CHECK(tracker.Deferral(now) == DeferralReason::kSprinting);
		move(0.3, 0.0F, 0.0F);
		CHECK(tracker.Deferral(now) == DeferralReason::kSprinting);
		move(0.5, 0.0F, 0.0F);
		CHECK(tracker.Deferral(now) == DeferralReason::kNone);

		// Jump or jetpack boost, then landing.
		move(0.4, 1.0F, 4.0F);
		CHECK(tracker.Deferral(now) == DeferralReason::kAirborne);
		move(0.4, 1.0F, -4.0F);
		CHECK(tracker.Deferral(now) == DeferralReason::kAirborne);
		move(1.0, 0.0F, 0.0F);
		CHECK(tracker.Deferral(now) == DeferralReason::kNone);

		// Warps, cell changes, and stalled frames are not movement.
		position[0] += 500.0F;
		move(0.3, 0.0F, 0.0F);
		CHECK(tracker.Deferral(now) == DeferralReason::kNone);
		position[0] += 3.0F;
		move(0.3, 0.0F, 0.0F, 2);
		CHECK(tracker.Deferral(now) == DeferralReason::kNone);
		now += 2.0;
		position[0] += 30.0F;
		tracker.Observe(now, position, 2);
		move(0.3, 0.0F, 0.0F, 2);
		CHECK(tracker.Deferral(now) == DeferralReason::kNone);

		move(1.0, 8.0F, 0.0F, 2);
		CHECK(tracker.Deferral(now) == DeferralReason::kSprinting);
		tracker.Reset();
		CHECK(tracker.Deferral(now) == DeferralReason::kNone);
		CHECK(tracker.HorizontalSpeed() == 0.0);
	}
}

int main()
{
	Run("TestHelmetPreferenceSurvivesArrivalRoundTrip", TestHelmetPreferenceSurvivesArrivalRoundTrip);
	Run("TestHelmetPresentationSaveAndExternalOwnership", TestHelmetPresentationSaveAndExternalOwnership);
	Run("TestSaveBetweenCosmeticWritesKeepsPreference", TestSaveBetweenCosmeticWritesKeepsPreference);
	Run("TestArrivalPolicyIndependentOfPresentation", TestArrivalPolicyIndependentOfPresentation);
	Run("TestDoorReturnCancelsDeferredAutomaticDecision", TestDoorReturnCancelsDeferredAutomaticDecision);
	Run("TestDoorTransitCannotExpirePendingRemoval", TestDoorTransitCannotExpirePendingRemoval);
	Run("TestDoorTransitReleasesOnArrivalExpiryAndReset", TestDoorTransitReleasesOnArrivalExpiryAndReset);
	Run("TestDeferralTimeoutRestartsAfterTransit", TestDeferralTimeoutRestartsAfterTransit);
	Run("TestHelmetHoodGeometryNames", TestHelmetHoodGeometryNames);
	Run("TestExclusiveHoodVisibilityParents", TestExclusiveHoodVisibilityParents);
	Run("TestTemporaryHairAndHoodVisibility", TestTemporaryHairAndHoodVisibility);
	Run("TestTemporaryVisibilityReplacementAndLoad", TestTemporaryVisibilityReplacementAndLoad);
	Run("TestNativeHelmetVisibilityHandoff", TestNativeHelmetVisibilityHandoff);
	Run("TestScalpHairGeometryNames", TestScalpHairGeometryNames);
	Run("TestHairSnapshotHotPathAndAttribution", TestHairSnapshotHotPathAndAttribution);
	Run("TestHairCueOwnership", TestHairCueOwnership);
	Run("TestRemovalPreviewRequestIsolation", TestRemovalPreviewRequestIsolation);
	Run("TestNativeHairVisibilityFromShippedScenes", TestNativeHairVisibilityFromShippedScenes);
	Run("TestHairFadeRestoresOnInterruptionAndLoad", TestHairFadeRestoresOnInterruptionAndLoad);
	Run("TestHairCompressionCuesAndCleanup", TestHairCompressionCuesAndCleanup);
	Run("TestHairCompressionEnvelopeAndNativeFloor", TestHairCompressionEnvelopeAndNativeFloor);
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
	Run("TestRuntimeShutdownGuardsPrecedeEngineMutation",
		TestRuntimeShutdownGuardsPrecedeEngineMutation);

	Run("TestAutomaticVanillaFlipTriggersRemovalAndEquip", TestAutomaticVanillaFlipTriggersRemovalAndEquip);
	Run("TestAutomaticExposureSealIsAnimatedAndDeferrable", TestAutomaticExposureSealIsAnimatedAndDeferrable);
	Run("TestAutomaticMotionWaitsOutEachDeferral", TestAutomaticMotionWaitsOutEachDeferral);
	Run("TestAutomaticWithoutFittedProfileUsesInstantSwap", TestAutomaticWithoutFittedProfileUsesInstantSwap);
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
