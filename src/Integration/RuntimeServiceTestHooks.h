#pragma once

#include "Core/FollowerDiscovery.h"

namespace SuitProtocol
{
    // Private-fixture state and injection points, absent from production builds.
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
        bool SceneSucceeded(std::int32_t handle, int result);
    };

    void RegisterTestHooks(RE::BSScript::IVirtualMachine* vm);
}
