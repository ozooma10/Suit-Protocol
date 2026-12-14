#pragma once

#include "Core/Types.h"

#include <cstdint>
#include <optional>

namespace SuitProtocol
{
    inline constexpr std::uint8_t kMaxFavoriteQuickkeySlot = 11U;
    inline constexpr double kPendingFavoriteEquipSeconds = 2.0;

    // Frame-published player helmet state read lock-free from the Favorites hook.
    struct FavoriteHelmetSnapshot
    {
        bool ready{};
        bool excluded{};
        std::uint32_t equippedHelmet{};

        bool operator==(const FavoriteHelmetSnapshot&) const = default;
    };

    constexpr std::uint64_t PackFavoriteHelmetSnapshot(const FavoriteHelmetSnapshot& snapshot) noexcept
    {
        return static_cast<std::uint64_t>(snapshot.equippedHelmet) |
            (snapshot.ready ? (1ULL << 32U) : 0ULL) |
            (snapshot.excluded ? (1ULL << 33U) : 0ULL);
    }

    constexpr FavoriteHelmetSnapshot UnpackFavoriteHelmetSnapshot(std::uint64_t bits) noexcept
    {
        return {
            .ready = (bits & (1ULL << 32U)) != 0ULL,
            .excluded = (bits & (1ULL << 33U)) != 0ULL,
            .equippedHelmet = static_cast<std::uint32_t>(bits & 0xFFFFFFFFULL)
        };
    }

    enum class FavoriteQuickkeyAction : std::uint8_t
    {
        PassThrough,
        ToggleEquipped,
        EquipUnequipped
    };

    struct FavoriteQuickkeyInput
    {
        bool itemFound{};
        bool isStandaloneHelmet{};
        bool itemEquipped{};
        std::uint32_t formID{};
        FavoriteHelmetSnapshot state{};
    };

    // Both input paths must refer to the same eligible player helmet.
    constexpr bool HandlesEquippedFavorite(FavoriteHelmetSnapshot state, std::uint32_t formID) noexcept
    {
        return state.ready && !state.excluded && formID != 0 && state.equippedHelmet == formID;
    }

    struct GridUnequip
    {
        bool gridCaller{};
        bool player{};
        bool standaloneHelmet{};
        bool explicitSlot{};
        bool queued{};
        bool forced{};
        bool playSounds{};
        bool applyNow{};
        bool replacing{};
    };

    // Grid 1.1.1 handles the second click itself and suppresses UseQuickkey.
    // Never consume an inventory unequip, a slot replacement or a failed enqueue.
    constexpr bool RouteGridUnequip(const GridUnequip& call, FavoriteHelmetSnapshot state,
        std::uint32_t formID, auto&& enqueue)
    {
        return call.gridCaller && call.player && call.standaloneHelmet && !call.explicitSlot &&
            !call.queued && !call.forced && call.playSounds && call.applyNow && !call.replacing &&
            HandlesEquippedFavorite(state, formID) && enqueue(formID);
    }

    // Pure routing rule for FavoritesManager::UseQuickkey.
    // - Non-helmets, integrated suits, empty slots, and excluded states pass through silently to vanilla.
    // - The player's currently equipped standalone helmet toggles head <-> stowed via Suit Protocol.
    // - An unequipped standalone helmet lets vanilla equip it, armed to snap into stow and animate on.
    constexpr FavoriteQuickkeyAction DecideFavoriteQuickkey(const FavoriteQuickkeyInput& in) noexcept
    {
        if (!in.state.ready || !in.itemFound || !in.isStandaloneHelmet || !in.formID) {
            return FavoriteQuickkeyAction::PassThrough;
        }
        if (in.itemEquipped) {
            if (!HandlesEquippedFavorite(in.state, in.formID)) {
                return FavoriteQuickkeyAction::PassThrough;
            }
            return FavoriteQuickkeyAction::ToggleEquipped;
        }
        return FavoriteQuickkeyAction::EquipUnequipped;
    }

    // Tracks a short-lived unequipped favorite helmet equip until its TESEquipEvent arrives.
    class PendingFavoriteEquip
    {
    public:
        std::uint64_t Arm(std::uint32_t formID, double nowSeconds) noexcept
        {
            if (!formID) {
                Reset();
                return 0;
            }
            m_token = ++m_nextToken;
            m_formID = formID;
            m_armedAt = nowSeconds;
            return m_token;
        }

        void Cancel(std::uint64_t token) noexcept
        {
            if (token != 0 && m_token == token) Reset();
        }

        bool Matches(std::uint32_t formID, double nowSeconds) noexcept
        {
            if (!m_token || !formID) return false;
            if (nowSeconds - m_armedAt > kPendingFavoriteEquipSeconds) {
                Reset();
                return false;
            }
            return m_formID == formID;
        }

        bool Consume(std::uint32_t formID, double nowSeconds) noexcept
        {
            if (!Matches(formID, nowSeconds)) return false;
            Reset();
            return true;
        }

        void Reset() noexcept
        {
            m_token = 0;
            m_formID = 0;
            m_armedAt = 0.0;
        }

        bool Active() const noexcept { return m_token != 0; }
        std::uint32_t FormID() const noexcept { return m_formID; }

    private:
        std::uint64_t m_nextToken{};
        std::uint64_t m_token{};
        std::uint32_t m_formID{};
        double m_armedAt{};
    };

    struct FavoriteEquipPlanInput
    {
        bool excluded{};
        bool carriable{};
        bool animationAvailable{};
        bool fading{};
        bool breathable{};
        std::optional<InterruptReason> blocker;
        BusyReason bodyBusy{ BusyReason::None };
    };

    // Decide whether a newly equipped favorited helmet should snap to stow and
    // animate onto the head, or snap straight onto the head. Only stage to hip
    // when the player can actually start the seal animation without getting
    // stuck bareheaded (allowing a 1-frame closing FavoritesMenu pause in safe air).
    constexpr bool ShouldStageFavoriteEquip(const FavoriteEquipPlanInput& in) noexcept
    {
        if (in.excluded || !in.carriable || !in.animationAvailable || in.fading) return false;
        if (in.bodyBusy != BusyReason::None) return false;
        if (!in.blocker) return true;
        return in.breathable && *in.blocker == InterruptReason::Menu;
    }
}
