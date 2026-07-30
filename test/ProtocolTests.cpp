#include "Core/Protocol.h"
#include "Core/HelmetProfiles.h"
#include "Core/ProceduralSpring.h"

#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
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

	[[noreturn]] void Fail(const char* expression, int line)
	{
		std::cerr << "FAIL line " << line << ": " << expression << '\n';
		std::exit(1);
	}

#define CHECK(expr) do { if (!(expr)) Fail(#expr, __LINE__); } while (false)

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
		const auto moved = spring.Update(
			0.1F, { 0.1F, 0.0F, 0.0F }, settings);
		CHECK(moved.yRadians > 0.0F);
		CHECK(std::fabs(moved.xRadians) < 1.0e-6F);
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
}

int main()
{
	TestCriticalSealIsImmediateWhenUnstable();
	TestCriticalSealPreemptsActiveUnseal();
	TestCriticalSealAcceleratesActiveSeal();
	TestAutomaticUnsealWaitsForDwell();
	TestPreCommitInterruptRollsBack();
	TestPostCommitInterruptFinalizes();
	TestUnsafeManualUnsealIsRejected();
	TestSceneFailureFallsBack();
	TestStaleCueIsIgnored();
	TestPersistentStowFollowsReconciledState();
	TestLoadingSuspendsStowUntilReconciliation();
	TestStowCueControlsOnlyPersistentStow();
	TestCommittedUnsealRestoresPersistentStow();
	TestHelmetProfilesLoadLegacyAndExplicitAttachments();
	TestDefaultHelmetProfileUsesNativeAttachmentAxes();
	TestAuthoringSourcesMatchDefaultProfile();
	TestHelmetProfilesRejectDuplicates();
	TestProceduralSpringStartsAtRest();
	TestProceduralSpringLagsAcceleration();
	TestProceduralSpringRespectsConeLimit();
	TestProceduralSpringSettlesAndResetsOnDiscontinuity();
	std::cout << "Suit Protocol core tests: PASS\n";
	return 0;
}

