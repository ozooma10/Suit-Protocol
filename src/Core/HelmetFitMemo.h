#pragma once
#include <cstdint>

namespace SuitProtocol
{
    struct HelmetFitMemo
    {
        struct Identity
        {
            std::uint32_t form{};
            bool female{};
            std::uint64_t revision{};
            bool operator==(const Identity&) const = default;
        };
        enum class Action { Reuse, CheckProfile, Resolve };
        Identity identity{};
        std::uint64_t completed{}, profileEpoch{};
        bool fitPending{}, profilePending{};

        bool Pending() const { return fitPending || profilePending; }

        Action Next(Identity current, std::uint64_t published, std::uint64_t epoch, bool pinned) const
        {
            if (current != identity) return Action::Resolve;
            if (pinned) return Action::Reuse;
            if (fitPending && completed != published) return Action::Resolve;
            if (profileEpoch != epoch || (profilePending && completed != published)) return Action::CheckProfile;
            return Action::Reuse;
        }
    };
}
