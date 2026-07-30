#include "Core/Protocol.h"
#include "Core/HelmetProfiles.h"
#include "Core/ProceduralSpring.h"
#include "Core/RampDownAnticipation.h"
#include "Core/SettingsBridge.h"
#include "Core/SettingsSchema.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <sstream>
#include <vector>

namespace
{
	using namespace SuitProtocol;

	struct FakeRuntime final : IRuntime
	{
		bool visualSealed{ false };
		bool flashlight{ true };
		std::int32_t nextHandle{ 100 };
		bool failStart{ false };
		bool stowedHelmetVisible{ false };
		std::vector<std::string> events;

		bool VisualSealed() const override { return visualSealed; }
		void SetVisualSealed(bool value) override
		{
			visualSealed = value;
			events.push_back(value ? "visual:sealed" : "visual:unsealed");
		}
		std::uint32_t EquippedHelmetForm() const override { return 0x1234; }
		bool FlashlightEnabled() const override { return flashlight; }
		void RestoreFlashlight(bool value) override
		{
			flashlight = value;
			events.push_back("flashlight:restore");
		}
		std::int32_t StartTransition(
			TargetState target, AnimationStyle, std::uint64_t) override
		{
			events.push_back(target == TargetState::kSealed ? "start:seal" : "start:unseal");
			return failStart ? 0 : nextHandle++;
		}
		void StopTransition(std::int32_t) override { events.push_back("scene:stop"); }
		void SetStowedHelmetVisible(bool value) override
		{
			stowedHelmetVisible = value;
			events.push_back(value ? "stow:visible" : "stow:hidden");
		}
		void PlaySealFeedback() override { events.push_back("audio:seal"); }
		void PlayUnsealFeedback() override { events.push_back("audio:unseal"); }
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
			.environmentUnsafe = unsafe,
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
		CHECK(!protocol.GetStatus().transitioning);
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
		CHECK(protocol.GetStatus().transitioning);

		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kUnsafeEnvironment,
			.priority = Priority::kCritical,
			.style = AnimationStyle::kQuick
		});

		const auto status = protocol.GetStatus();
		CHECK(!status.transitioning);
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
		CHECK(protocol.GetStatus().transitioning);

		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kUnsafeEnvironment,
			.priority = Priority::kCritical,
			.style = AnimationStyle::kQuick
		});

		const auto status = protocol.GetStatus();
		CHECK(!status.transitioning);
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
		CHECK(!protocol.GetStatus().transitioning);
		protocol.Tick(Ctx(11.4));
		CHECK(!protocol.GetStatus().transitioning);
		protocol.Tick(Ctx(11.6));
		CHECK(protocol.GetStatus().transitioning);
		CHECK(protocol.GetStatus().phase == Phase::kUnsealing);
	}

	void TestAnticipatedExposureStartsQuickAnimatedSeal()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);

		protocol.Submit(Request{
			.target = TargetState::kSealed,
			.reason = RequestReason::kAnticipatedExposure,
			.priority = Priority::kVeryLow,
			.style = AnimationStyle::kQuick
		});

		const auto queued = protocol.GetStatus();
		CHECK(queued.pending.has_value());
		CHECK(queued.pending->priority == Priority::kMediumHigh);
		CHECK(queued.pending->style == AnimationStyle::kQuick);
		CHECK(queued.stable == TargetState::kUnsealed);

		protocol.Tick(Ctx(1.0));
		const auto active = protocol.GetStatus();
		CHECK(active.transitioning);
		CHECK(active.phase == Phase::kSealing);
		CHECK(active.stable == TargetState::kUnsealed);
		CHECK(!runtime.visualSealed);
	}

	void TestRampDownAnticipationRequiresObservedSpaceflight()
	{
		constexpr std::uint32_t shipA = 0x100;
		constexpr std::uint32_t shipB = 0x200;
		RampDownAnticipation anticipation;

		// Loading or boarding while already grounded must never arm it.
		anticipation.ObservePlayerShip(shipA, false);
		CHECK(!anticipation.OnRampDown(shipA, false));

		anticipation.Reset();
		anticipation.ObservePlayerShip(shipA, true);
		CHECK(!anticipation.OnRampDown(shipA, true));
		CHECK(anticipation.OnRampDown(shipA, false));
		CHECK(!anticipation.OnRampDown(shipA, false));

		// Observing the same ship in space starts a new landing cycle.
		anticipation.ObservePlayerShip(shipA, true);
		CHECK(anticipation.OnRampDown(shipA, false));

		// Switching to a different ship while grounded remains conservative.
		anticipation.ObservePlayerShip(shipB, false);
		CHECK(!anticipation.OnRampDown(shipB, false));
		anticipation.Reset();
		CHECK(!anticipation.OnRampDown(shipA, false));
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
		CHECK(protocol.GetStatus().transitioning);
		const auto handle = protocol.GetStatus().sceneHandle;
		protocol.OnCue(handle, "suitprotocol.stow.suspend");
		CHECK(!runtime.stowedHelmetVisible);
		protocol.Interrupt(InterruptReason::kMovement);
		CHECK(protocol.GetStatus().stable == TargetState::kUnsealed);
		CHECK(!runtime.visualSealed);
		CHECK(runtime.stowedHelmetVisible);
		CHECK(!protocol.GetStatus().transitioning);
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
		CHECK(runtime.events.back() == "EXTERNAL ENVIRONMENT UNSAFE");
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
		auto loading = Ctx(1.0);
		loading.loading = true;
		protocol.Tick(loading);
		CHECK(!runtime.stowedHelmetVisible);
		CHECK(protocol.GetStatus().phase == Phase::kReconciling);
		protocol.Reconcile(TargetState::kUnsealed);
		CHECK(runtime.stowedHelmetVisible);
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

	void TestHelmetProfilesLoadLegacyAndExplicitAttachments()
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
		      "scale": 1.25,
		      "handAttachment": {
		        "node": "R_AnimObject1",
		        "position": [1.0, 2.0, 3.0]
		      }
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
		CHECK(profile.hand.node == "R_AnimObject1");
		CHECK(profile.hand.position[2] == 3.0F);
		CHECK(profile.stow.node == "C_BackPack");
		CHECK(profile.stow.rotation[1] == 20.0F);
		CHECK(profile.stow.scale == 1.25F);
	}

	void TestDefaultHelmetProfileUsesNativeAttachmentAxes()
	{
		const auto& profile = HelmetProfileSet::Default();
		CHECK(profile.hand.node == "R_Wrist");
		CHECK(profile.hand.position[0] == 0.0F);
		CHECK(profile.hand.position[1] == 0.0F);
		CHECK(profile.hand.position[2] == 0.0F);
		CHECK(profile.hand.rotation[0] == 0.0F);
		CHECK(profile.hand.rotation[1] == -90.0F);
		CHECK(profile.hand.rotation[2] == -90.0F);
		CHECK(profile.hand.scale == 1.0F);
		CHECK(profile.stow.node == "C_Hips");
		CHECK(profile.stow.position[0] == 0.187279F);
		CHECK(profile.stow.position[1] == 0.100272F);
		CHECK(profile.stow.position[2] == -0.071982F);
		CHECK(profile.stow.rotation[0] == 16.745165F);
		CHECK(profile.stow.rotation[1] == -150.558502F);
		CHECK(profile.stow.rotation[2] == -58.589766F);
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

	// The default placement is duplicated in two sources the compiler never sees:
	// the shipped example profile and the Blender authoring script. Tuning the
	// header alone would leave the authored clip animating to a stale pose, so
	// pin all three together here.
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
		CHECK(shipped.hand.node == expected.hand.node);
		CHECK(shipped.hand.position == expected.hand.position);
		CHECK(shipped.hand.rotation == expected.hand.rotation);
		CHECK(shipped.hand.scale == expected.hand.scale);
		CHECK(shipped.stow.node == expected.stow.node);
		CHECK(shipped.stow.position == expected.stow.position);
		CHECK(shipped.stow.rotation == expected.stow.rotation);
		CHECK(shipped.stow.scale == expected.stow.scale);

		std::string script;
		CHECK(ReadFileText(root / "authoring" / "build_blender_scene.py", script));
		CHECK(Matches(PythonConstant(script, "HAND_TRANSLATION"), expected.hand.position));
		CHECK(Matches(PythonConstant(script, "HAND_ROTATION_DEG"), expected.hand.rotation));
		CHECK(Matches(PythonConstant(script, "HAND_SCALE"), expected.hand.scale));
		CHECK(Matches(PythonConstant(script, "STOW_TRANSLATION"), expected.stow.position));
		CHECK(Matches(PythonConstant(script, "STOW_ROTATION_DEG"), expected.stow.rotation));
		CHECK(Matches(PythonConstant(script, "STOW_SCALE"), expected.stow.scale));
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
		// The default block never touches what it does not name.
		CHECK(fallback.hand.node == HelmetProfileSet::Default().hand.node);
		CHECK(fallback.SupportsProxy());

		CHECK(profiles.Profiles().size() == 2);
		const auto& inherited = profiles.Profiles()[0];
		CHECK(inherited.stow.node == "C_BackPack");
		CHECK(inherited.stow.position == fallback.stow.position);
		CHECK(inherited.stow.scale == 0.75F);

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

	void TestProceduralSpringStartsAtRest()
	{
		ProceduralSpring spring;
		const ProceduralSpringSettings settings;
		const auto first = spring.Update(1.0F / 60.0F, {}, settings);
		const auto still = spring.Update(1.0F / 60.0F, {}, settings);
		CHECK(first.xRadians == 0.0F);
		CHECK(first.yRadians == 0.0F);
		CHECK(still.xRadians == 0.0F);
		CHECK(still.yRadians == 0.0F);
	}

	void TestProceduralSpringLagsAcceleration()
	{
		ProceduralSpring spring;
		ProceduralSpringSettings settings;
		settings.accelerationSmoothing = 1000.0F;
		(void) spring.Update(0.1F, {}, settings);
		// Primes the velocity filter at 1.0 u/s and must not swing by itself.
		const auto primed = spring.Update(
			0.1F, { 0.1F, 0.0F, 0.0F }, settings);
		CHECK(std::fabs(primed.xRadians) < 1.0e-6F);
		CHECK(std::fabs(primed.yRadians) < 1.0e-6F);
		// Now the anchor accelerates to 2.0 u/s, which is what tilts it.
		const auto moved = spring.Update(
			0.1F, { 0.3F, 0.0F, 0.0F }, settings);
		CHECK(moved.yRadians > 0.0F);
		CHECK(std::fabs(moved.xRadians) < 1.0e-6F);
	}

	// A pendulum whose support moves at CONSTANT velocity feels no inertial
	// force and must hang still. Seeding the velocity filter from zero used to
	// read the anchor's whole speed as a velocity change on the frame after
	// every reset (equipment change, 3D rebuild, load, hitch), slamming the
	// stowed helmet to the cone limit while the player merely ran in a straight
	// line.
	void TestProceduralSpringIgnoresConstantVelocity()
	{
		constexpr float deltaSeconds = 1.0F / 60.0F;
		for (const float speed : { 50.0F, 150.0F, 300.0F }) {
			ProceduralSpring spring;
			const ProceduralSpringSettings settings;
			SpringPoint position;
			// The reset path, exactly as a hitch or a reattach leaves it.
			(void) spring.Update(deltaSeconds, position, settings);

			float largestSwing{};
			for (int i = 0; i < 120; ++i) {
				position.x += speed * deltaSeconds;
				const auto angles =
					spring.Update(deltaSeconds, position, settings);
				largestSwing = std::max(largestSwing,
					std::hypot(angles.xRadians, angles.yRadians));
			}
			CHECK(largestSwing < 1.0e-4F);
		}
	}

	// Starting to walk IS a velocity change, and must still read clearly.
	void TestProceduralSpringProducesVisibleWalkingImpulse()
	{
		ProceduralSpring spring;
		const ProceduralSpringSettings settings;
		constexpr float deltaSeconds = 1.0F / 60.0F;
		constexpr float kDegrees = 0.01745329251994329577F;
		SpringPoint position;
		for (int i = 0; i < 10; ++i) {
			(void) spring.Update(deltaSeconds, position, settings);
		}

		float largestSwing{};
		for (int i = 0; i < 60; ++i) {
			position.x += 120.0F * deltaSeconds;
			const auto angles = spring.Update(deltaSeconds, position, settings);
			largestSwing = std::max(largestSwing,
				std::hypot(angles.xRadians, angles.yRadians));
		}
		CHECK(largestSwing > 4.0F * kDegrees);
		CHECK(largestSwing <= settings.maxAngleDegrees * kDegrees + 1.0e-5F);

		// ... and once the speed is steady again it settles back to rest.
		for (int i = 0; i < 240; ++i) {
			position.x += 120.0F * deltaSeconds;
			(void) spring.Update(deltaSeconds, position, settings);
		}
		const auto settled = spring.Angles();
		CHECK(std::hypot(settled.xRadians, settled.yRadians) < 1.0F * kDegrees);
	}

	void TestProceduralSpringRespectsConeLimit()
	{
		ProceduralSpring spring;
		ProceduralSpringSettings settings;
		settings.movementResponse = 100.0F;
		settings.stiffness = 200.0F;
		settings.damping = 0.0F;
		settings.accelerationSmoothing = 1000.0F;
		settings.maxAngleDegrees = 10.0F;
		(void) spring.Update(0.01F, {}, settings);
		for (int i = 1; i < 200; ++i) {
			const float position = (i % 2 == 0) ? 0.0F : 0.5F;
			const auto angles = spring.Update(
				0.01F, { position, position, 0.0F }, settings);
			CHECK(std::hypot(angles.xRadians, angles.yRadians) <=
				10.0F * 0.01745329251994329577F + 1.0e-5F);
		}
	}

	void TestProceduralSpringSettlesAndResetsOnDiscontinuity()
	{
		ProceduralSpring spring;
		ProceduralSpringSettings settings;
		settings.accelerationSmoothing = 1000.0F;
		(void) spring.Update(0.01F, {}, settings);
		(void) spring.Update(0.01F, { 0.01F, 0.0F, 0.0F }, settings);
		for (int i = 0; i < 600; ++i) {
			(void) spring.Update(
				0.01F, { 0.01F, 0.0F, 0.0F }, settings);
		}
		const auto settled = spring.Angles();
		CHECK(std::hypot(settled.xRadians, settled.yRadians) < 1.0e-3F);

		const auto teleported = spring.Update(
			0.01F, { 100.0F, 100.0F, 0.0F }, settings);
		CHECK(teleported.xRadians == 0.0F);
		CHECK(teleported.yRadians == 0.0F);

		(void) spring.Update(
			0.01F, { 100.01F, 100.0F, 0.0F }, settings);
		const auto hitch = spring.Update(
			1.0F, { 100.02F, 100.0F, 0.0F }, settings);
		CHECK(hitch.xRadians == 0.0F);
		CHECK(hitch.yRadians == 0.0F);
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
		    "sealScene": "suitprotocol.transition.seal",
		    "unsealScene": "suitprotocol.transition.unseal"
		  }
		})json",
			nullptr, true, true);

		const auto retired = FindRetiredSettingKeys(legacy);
		CHECK(retired.size() == 18);
		CHECK(retired.size() == RetiredSettingKeys().size());
		CHECK(Contains(retired, "mode"));
		CHECK(Contains(retired, "behavior.safeDwellSeconds"));
		CHECK(Contains(retired, "animation.quickSpeed"));
		CHECK(Contains(retired, "proxy.enabled"));
		CHECK(Contains(retired, "proxy.spring.movementResponse"));
		CHECK(!Contains(retired, "proxy.profilesFile"));
		CHECK(!Contains(retired, "integration.sealScene"));

		const auto reduced = nlohmann::json::parse(R"json({
		  "proxy": { "profilesFile": "Data/SFSE/Plugins/SuitProtocol/profiles.json" },
		  "integration": {
		    "hideHelmetActorValue": "ActorShouldHideSpacesuitHelmetCosmeticBreathable_AV",
		    "sealScene": "suitprotocol.transition.seal",
		    "unsealScene": "suitprotocol.transition.unseal"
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
		CHECK(document["integration"]["sealScene"] == "suitprotocol.transition.seal");
		CHECK(document["integration"]["unsealScene"] == "suitprotocol.transition.unseal");
	}

	// The schema defaults are now the ONLY source of truth for every tunable, so
	// drift between them and the C++ defaults silently changes behavior for a
	// user who never opened the menu. Pin them together.
	void TestUISchemaDefaultsMatchRuntimeDefaults()
	{
		const auto schema = nlohmann::json::parse(kUISettingsSchemaJson);
		CHECK(schema["id"] == "osf.suit-protocol");
		CHECK(schema["version"] == 2);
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
		applied.autoUnsealWhenSafe = true;
		applied.rampDownAnticipationEnabled = false;
		applied.fullAnimationSpeed = 2.5F;
		applied.quickAnimationSpeed = 7.0F;
		applied.helmetProxyEnabled = false;
		applied.helmetDangleEnabled = false;
		applied.helmetDangle = ProceduralSpringSettings{
			1.5F, 2.5F, 1.75F, 55.0F, 45.0F, 33.0F, 0.75F
		};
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
					CHECK(key == "hotkeys.toggle");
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

		// allowUnbound is the only thing that makes an empty key default legal,
		// and exactly one control may claim the toggle.
		CHECK(keyControls == 1);

		// Two-way completeness: the schema contains every migrated tunable,
		// plus the hotkey and the new ramp-down-only setting.
		CHECK(schemaKeys.size() == RetiredSettingKeys().size() + 2);
		for (const auto& key : schemaKeys) {
			CHECK(key == "hotkeys.toggle" ||
				key == "behavior.rampDownAnticipation" ||
				Contains(RetiredSettingKeys(), key));
		}
		for (const auto& key : RetiredSettingKeys()) {
			CHECK(std::count(schemaKeys.begin(), schemaKeys.end(), key) == 1);
		}

		// Every preset value must name a real setting and sit inside its range.
		for (const auto& preset : schema["presets"]) {
			for (const auto& [key, value] : preset["values"].items()) {
				CHECK(Contains(schemaKeys, key));
				LiveSettings scratch;
				CHECK(ApplyUISetting(key, value.dump(), scratch) ==
					UISettingApply::kApplied);
			}
		}
	}

	// TestUISchemaDefaultsMatchRuntimeDefaults only pins the schema to the C++
	// defaults, so both sides can drift together in one commit and silently
	// change behavior for an untouched install. This is the outside anchor: the
	// literal values dist/SFSE/Plugins/SuitProtocol/settings.json shipped
	// BEFORE the migration, which is what the migration promised to preserve.
	void TestUISchemaDefaultsMatchPreMigrationSettingsFile()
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
		expect("behavior.autoUnsealWhenSafe", false);
		// New after the migration; pin its deliberate default separately.
		expect("behavior.rampDownAnticipation", true);
		expect("behavior.safeDwellSeconds", 1.5);
		expect("behavior.transitionCooldownSeconds", 0.4);
		expect("behavior.rejectUnsafeUnseal", true);
		expect("animation.automaticStyle", "full");
		expect("animation.manualStyle", "full");
		expect("animation.fullSpeed", 1.0);
		expect("animation.quickSpeed", 3.5);
		expect("proxy.enabled", true);
		expect("proxy.spring.enabled", true);
		expect("proxy.spring.stiffness", 24.0);
		expect("proxy.spring.damping", 6.5);
		expect("proxy.spring.accelerationSmoothing", 12.0);
		expect("proxy.spring.maxAngleDegrees", 22.0);
		expect("proxy.spring.teleportDistance", 2.0);
		expect("proxy.spring.resetDeltaSeconds", 0.25);

		// THE ONE DELIBERATE EXCEPTION. The pre-migration file shipped 0.035,
		// but that number fed a different solver: movementResponse used to
		// scale an acceleration into a rest-target offset, and now scales a
		// velocity delta straight into angular velocity. 0.035 in the new units
		// is visually dead. Retuned to 0.55 in the same change, and called out
		// in README.md and docs/DEVELOPMENT.md. If you change this, change the
		// docs too.
		expect("proxy.spring.movementResponse", 0.55);
	}

	// The delivery format has two traps: a float default can arrive
	// integer-shaped, and string-shaped values arrive quoted.
	void TestUISettingValueParsing()
	{
		LiveSettings settings;

		CHECK(ApplyUISetting("behavior.rampDownAnticipation", "false", settings) ==
			UISettingApply::kApplied);
		CHECK(!settings.rampDownAnticipationEnabled);
		CHECK(ApplyUISetting("behavior.rampDownAnticipation", "true", settings) ==
			UISettingApply::kApplied);
		CHECK(settings.rampDownAnticipationEnabled);
		CHECK(ApplyUISetting("behavior.rampDownAnticipation", "1", settings) ==
			UISettingApply::kBadValue);
		CHECK(settings.rampDownAnticipationEnabled);

		CHECK(ApplyUISetting("animation.fullSpeed", "1", settings) ==
			UISettingApply::kApplied);
		CHECK(settings.fullAnimationSpeed == 1.0F);
		settings.fullAnimationSpeed = 0.0F;
		CHECK(ApplyUISetting("animation.fullSpeed", "1.0", settings) ==
			UISettingApply::kApplied);
		CHECK(settings.fullAnimationSpeed == 1.0F);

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
		// user back to Follow Game; it is a bad value like every other key's.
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
		CHECK(ApplyUISetting("animation.manualStyle", "\"garbage\"", settings) ==
			UISettingApply::kBadValue);
		CHECK(settings.manualStyle == AnimationStyle::kQuick);
		CHECK(ApplyUISetting("animation.automaticStyle", "\"garbage\"", settings) ==
			UISettingApply::kBadValue);
		CHECK(ApplyUISetting("mode", "\"follow_game\"", settings) ==
			UISettingApply::kApplied);
		CHECK(settings.mode == BehaviorMode::kFollowGame);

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

		const float stiffnessWas = settings.helmetDangle.stiffness;
		CHECK(ApplyUISetting("proxy.spring.stiffness", "true", settings) ==
			UISettingApply::kBadValue);
		CHECK(settings.helmetDangle.stiffness == stiffnessWas);

		CHECK(ApplyUISetting("nonsense.key", "1", settings) ==
			UISettingApply::kUnknownKey);
		CHECK(ApplyUISetting("proxy.enabled", "{oops", settings) ==
			UISettingApply::kBadValue);
		CHECK(settings.helmetProxyEnabled);
		CHECK(ApplyUISetting("behavior.rampDownAnticipation", "{oops", settings) ==
			UISettingApply::kBadValue);
		CHECK(settings.rampDownAnticipationEnabled);
	}
}

int main()
{
	Run("TestCriticalSealIsImmediateWhenUnstable", TestCriticalSealIsImmediateWhenUnstable);
	Run("TestCriticalSealPreemptsActiveUnseal", TestCriticalSealPreemptsActiveUnseal);
	Run("TestCriticalSealAcceleratesActiveSeal", TestCriticalSealAcceleratesActiveSeal);
	Run("TestAutomaticUnsealWaitsForDwell", TestAutomaticUnsealWaitsForDwell);
	Run("TestAnticipatedExposureStartsQuickAnimatedSeal", TestAnticipatedExposureStartsQuickAnimatedSeal);
	Run("TestRampDownAnticipationRequiresObservedSpaceflight", TestRampDownAnticipationRequiresObservedSpaceflight);
	Run("TestPreCommitInterruptRollsBack", TestPreCommitInterruptRollsBack);
	Run("TestPostCommitInterruptFinalizes", TestPostCommitInterruptFinalizes);
	Run("TestUnsafeManualUnsealIsRejected", TestUnsafeManualUnsealIsRejected);
	Run("TestSceneFailureFallsBack", TestSceneFailureFallsBack);
	Run("TestStaleCueIsIgnored", TestStaleCueIsIgnored);
	Run("TestPersistentStowFollowsReconciledState", TestPersistentStowFollowsReconciledState);
	Run("TestLoadingSuspendsStowUntilReconciliation", TestLoadingSuspendsStowUntilReconciliation);
	Run("TestStowCueControlsOnlyPersistentStow", TestStowCueControlsOnlyPersistentStow);
	Run("TestCommittedUnsealRestoresPersistentStow", TestCommittedUnsealRestoresPersistentStow);
	Run("TestHelmetProfilesLoadLegacyAndExplicitAttachments", TestHelmetProfilesLoadLegacyAndExplicitAttachments);
	Run("TestDefaultHelmetProfileUsesNativeAttachmentAxes", TestDefaultHelmetProfileUsesNativeAttachmentAxes);
	Run("TestAuthoringSourcesMatchDefaultProfile", TestAuthoringSourcesMatchDefaultProfile);
	Run("TestHelmetProfilesDefaultBlockRehomesFallback", TestHelmetProfilesDefaultBlockRehomesFallback);
	Run("TestRejectedHelmetProfileLoadKeepsPreviousValues", TestRejectedHelmetProfileLoadKeepsPreviousValues);
	Run("TestShippedProfilesFileCarriesADefaultBlock", TestShippedProfilesFileCarriesADefaultBlock);
	Run("TestHelmetProfilesRejectDuplicates", TestHelmetProfilesRejectDuplicates);
	Run("TestProceduralSpringStartsAtRest", TestProceduralSpringStartsAtRest);
	Run("TestProceduralSpringLagsAcceleration", TestProceduralSpringLagsAcceleration);
	Run("TestProceduralSpringIgnoresConstantVelocity", TestProceduralSpringIgnoresConstantVelocity);
	Run("TestProceduralSpringProducesVisibleWalkingImpulse", TestProceduralSpringProducesVisibleWalkingImpulse);
	Run("TestProceduralSpringRespectsConeLimit", TestProceduralSpringRespectsConeLimit);
	Run("TestProceduralSpringSettlesAndResetsOnDiscontinuity", TestProceduralSpringSettlesAndResetsOnDiscontinuity);
	Run("TestRetiredSettingKeysAreDetected", TestRetiredSettingKeysAreDetected);
	Run("TestShippedSettingsFileIsLoadTimeOnly", TestShippedSettingsFileIsLoadTimeOnly);
	Run("TestUISchemaDefaultsMatchRuntimeDefaults", TestUISchemaDefaultsMatchRuntimeDefaults);
	Run("TestUISchemaDefaultsMatchPreMigrationSettingsFile", TestUISchemaDefaultsMatchPreMigrationSettingsFile);
	Run("TestUISettingValueParsing", TestUISettingValueParsing);

	if (g_failures != 0) {
		std::cerr << "Suit Protocol core tests: " << g_failures
		          << " FAILURE(S)\n";
		return 1;
	}
	std::cout << "Suit Protocol core tests: PASS\n";
	return 0;
}
