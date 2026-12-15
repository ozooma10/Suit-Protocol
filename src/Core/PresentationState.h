#pragma once

#include <cstdint>
#include <map>
#include <utility>
#include "Core/Types.h"

namespace SuitProtocol
{
    // MANU v1 stores only the settled player presentation. Scene handles, held
    // poses and pending requests belong to the outgoing world.
    enum class ManualHelmet : std::uint32_t { Unset = 0, Sealed = 1, Stowed = 2 };

    [[nodiscard]] constexpr ManualHelmet SavedManualHelmet(const Status& player) noexcept
    {
        // Match Protocol::SettleInterrupted on either side of the commit cue.
        const auto target = player.committed && player.active ? player.active->target : player.stable;
        return IsSealed(target) ? ManualHelmet::Sealed : ManualHelmet::Stowed;
    }

    [[nodiscard]] constexpr std::optional<TargetState> PlayerLoadTarget(
        BehaviorMode mode, ManualHelmet saved, bool canHideHelmet) noexcept
    {
        if (!canHideHelmet) return TargetState::Sealed;
        if (mode == BehaviorMode::Automatic) return std::nullopt;
        // Older saves have no manual choice. Vanilla auto-hide isn't a request to remove it.
        return saved == ManualHelmet::Stowed ? TargetState::Unsealed : TargetState::Sealed;
    }

    // Legacy v1.0.x / v1.1.0 save migration state for owned Actor Values stored in
    // older .osf sidecars. New saves never acquire AV ownership and clear migrated entries.
    class PresentationState
    {
    public:
        static constexpr std::uint32_t kPlayer = kPlayerFormID;
        static constexpr std::uint32_t kPlayerMask = 0x3FU;
        static constexpr std::uint32_t kCompanionMask = 0x1FFU;

        struct Companion
        {
            std::uint32_t bits{};
            bool automatic{};
        };
        using Companions = std::map<std::uint32_t, Companion>;

        struct Snapshot
        {
            std::uint32_t player{};
            Companions companions;
        };

        const Snapshot& Save() const noexcept { return m_saved; }
        void Load(Snapshot saved)
        {
            saved.player &= kPlayerMask;
            std::erase_if(saved.companions, [](const auto& entry) {
                return entry.first == 0U || entry.first == kPlayer || (entry.second.bits & kCompanionMask) == 0U;
            });
            m_saved = std::move(saved);
            ++m_epoch;
        }

        [[nodiscard]] bool HasPendingPlayer() const noexcept { return m_saved.player != 0U; }
        [[nodiscard]] bool HasPendingCompanions() const noexcept { return !m_saved.companions.empty(); }

        [[nodiscard]] bool TakePendingPlayer(std::uint32_t& bits, std::uint64_t& epoch) const noexcept
        {
            if (m_saved.player == 0U || epoch == m_epoch) return false;
            bits = m_saved.player;
            epoch = m_epoch;
            return true;
        }

        bool ClearPendingPlayer(std::uint64_t epoch) noexcept
        {
            if (epoch != m_epoch) return false;
            m_saved.player = 0U;
            return true;
        }

        bool TakePendingCompanions(Companions& out, std::uint64_t& epoch) const
        {
            if (m_saved.companions.empty()) return false;
            out = m_saved.companions;
            epoch = m_epoch;
            return true;
        }

        bool ClearPendingCompanion(std::uint32_t form, std::uint64_t epoch)
        {
            if (epoch != m_epoch) return false;
            return m_saved.companions.erase(form) > 0U;
        }

    private:
        Snapshot m_saved;
        std::uint64_t m_epoch{ 1 };
    };
}
