#pragma once

#include "Core/FollowerDiscovery.h"

namespace SuitProtocol
{
    // Test-hook builds (SUIT_PROTOCOL_TEST_HOOKS) define every hook point in
    // RuntimeServiceTestHooks.cpp; production builds link its no-op stubs, so
    // production files call hooks unconditionally and contain no #ifdefs.
#ifdef SUIT_PROTOCOL_TEST_HOOKS
    inline constexpr bool kTestHooks = true;
#else
    inline constexpr bool kTestHooks = false;
#endif

    // Private-fixture state and injection points; inert in production builds.
    struct RuntimeServiceTestHooks
    {
        struct CockpitTestCommand { int action; };
        struct FollowerDelayTestCommand { float seconds; };
        struct CleanupDelayTestCommand { float seconds; };
        struct DepartureRaceTestCommand { int action; };
        struct ApproachTestCommand { RE::NiPoint3 start, end; float seconds; };
        struct ApproachTestPath { ApproachTestCommand path; std::uint32_t cell; double startAt; };
        double followerUnavailableUntil{};
        std::optional<ApproachTestPath> approach;
        int departureRace{};
        double departureRaceUntil{};
        std::uint32_t departureRaceCell{};
        std::int32_t failedScene{};

        void ResetLifecycle() { departureRace = 0; failedScene = 0; }
        void FilterFollower(std::uint32_t& actor, FollowerState& state, double now);
        // A scene end's success; test builds may inject a failure.
        bool SceneSucceeded(std::int32_t handle, int result);
    };

    // Binds the private fixture natives; a no-op in production builds.
    void RegisterTestHooks(RE::BSScript::IVirtualMachine* vm);
}
