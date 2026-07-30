#include "Core/Protocol.h"
#include "Core/HelmetProfiles.h"

#include <cstdlib>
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
		void ShowHandProxy() override { events.push_back("proxy:hand"); }
		void AttachStowedProxy() override { events.push_back("proxy:stow"); }
		void CleanupTransientProxy() override { events.push_back("proxy:cleanup"); }
		void DestroyAllProxies() override { events.push_back("proxy:destroy"); }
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
		protocol.Interrupt(InterruptReason::kMovement);
		CHECK(protocol.GetStatus().stable == TargetState::kUnsealed);
		CHECK(!runtime.visualSealed);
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
	}

	void TestStaleCueIsIgnored()
	{
		FakeRuntime runtime;
		Protocol protocol{ runtime };
		protocol.Reconcile(TargetState::kUnsealed);
		protocol.OnCue(999, "suitprotocol.helmet.show_head");
		CHECK(!runtime.visualSealed);
	}

	void TestTransientProxyCueCleansHandProxy()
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
		protocol.OnCue(handle, "suitprotocol.proxy.clear_transient");
		CHECK(runtime.events.back() == "proxy:cleanup");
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

	void TestDefaultHelmetProfileUsesReadTheRoomHip()
	{
		const auto& profile = HelmetProfileSet::Default();
		CHECK(profile.hand.node == "R_Wrist");
		CHECK(profile.hand.position[0] == 0.0F);
		CHECK(profile.hand.position[1] == 0.0F);
		CHECK(profile.hand.position[2] == 0.0F);
		CHECK(profile.hand.rotation[0] == 0.0F);
		CHECK(profile.hand.rotation[1] == -90.0F);
		CHECK(profile.hand.rotation[2] == 0.0F);
		CHECK(profile.hand.scale == 1.0F);
		CHECK(profile.stow.node == "C_Hips");
		CHECK(profile.stow.position[0] == 0.128F);
		CHECK(profile.stow.position[1] == 0.1025F);
		CHECK(profile.stow.position[2] == -0.0065F);
		CHECK(profile.stow.rotation[0] == -52.9F);
		CHECK(profile.stow.rotation[1] == 15.0F);
		CHECK(profile.stow.rotation[2] == 94.45F);
		CHECK(profile.stow.scale == 0.915F);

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
		CHECK(profiles.Profiles().front().stow.scale == 0.915F);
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
	TestTransientProxyCueCleansHandProxy();
	TestHelmetProfilesLoadLegacyAndExplicitAttachments();
	TestDefaultHelmetProfileUsesReadTheRoomHip();
	TestHelmetProfilesRejectDuplicates();
	std::cout << "Suit Protocol core tests: PASS\n";
	return 0;
}

