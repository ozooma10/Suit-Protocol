#pragma once

#include "Core/Types.h"

#include <cstdint>
#include <optional>

namespace SuitProtocol
{
    // Starfield 1.16.244 Actor::actorState2 low 3 bits (actor+0xFC & 7),
    // verified against Actor::DrawWeaponMagicHands (ID 100824) and
    // Papyrus Actor::IsWeaponDrawn (ID 116861).
    enum class WeaponDrawState : std::uint8_t
    {
        Sheathed = 0,
        WantToDraw = 1,
        Drawing = 2,
        Drawn = 3,
        WantToSheathe = 4,
        Sheathing = 5
    };

    [[nodiscard]] constexpr bool IsWeaponDrawnOrDrawing(WeaponDrawState state) noexcept
    {
        return state == WeaponDrawState::WantToDraw ||
               state == WeaponDrawState::Drawing ||
               state == WeaponDrawState::Drawn;
    }

    [[nodiscard]] constexpr bool IsWeaponSheathing(WeaponDrawState state) noexcept
    {
        return state == WeaponDrawState::WantToSheathe ||
               state == WeaponDrawState::Sheathing;
    }

    enum class WeaponHolsterAction : std::uint8_t
    {
        None,
        SheatheWeapon, // Caller should invoke DrawWeapon(false).
        SubmitToggle,  // Caller should submit PendingRequest() to Protocol.
        DrawWeapon     // Caller should invoke DrawWeapon(true).
    };

    struct WeaponHolsterFrame
    {
        double now{};
        WeaponDrawState weapon{ WeaponDrawState::Sheathed };
        bool aiming{};
        std::optional<InterruptReason> blocker;
        bool pauseFrozen{};
        bool helmetExcluded{};
        bool helmetCarriable{ true };
        bool hasHelmet{ true };
        bool currentSceneBusy{};
        Status protocol{};
    };

    // Orchestrates player manual helmet toggles requested while holding a weapon:
    // holster weapon -> run manual helmet toggle -> re-draw weapon once motion settles.
    // Engine-free so all transitions, cancellations, combat recovery, and timeouts are offline-testable.
    class ManualWeaponHolster
    {
    public:
        static constexpr double kStartSheatheTimeoutSeconds = 0.75;
        static constexpr double kHolsterTimeoutSeconds = 3.5;
        static constexpr double kToggleStartTimeoutSeconds = 2.0;
        static constexpr double kRearmWaitTimeoutSeconds = 2.5;

        enum class State : std::uint8_t
        {
            Idle,
            Holstering,
            WaitingForToggle,
            Rearming
        };

        void Reset() noexcept { *this = {}; }
        void ShiftClock(double deltaSeconds) noexcept;

        [[nodiscard]] State CurrentState() const noexcept { return m_state; }
        [[nodiscard]] bool Active() const noexcept { return m_state != State::Idle; }
        [[nodiscard]] std::optional<TargetState> PendingTarget() const noexcept;
        [[nodiscard]] Request PendingRequest() const noexcept;

        // Handles a player manual toggle press. Sets outHandled=true when this coordinator
        // owns the press and the caller must not immediately submit to Protocol.
        [[nodiscard]] WeaponHolsterAction OnManualToggle(TargetState target, TargetState currentStable,
            bool allowInDialogue, WeaponDrawState weapon, bool canHolsterNow,
            double now, bool& outHandled) noexcept;

        // Evaluated each unpaused frame before Protocol::Tick.
        [[nodiscard]] WeaponHolsterAction UpdateBeforeProtocol(const WeaponHolsterFrame& frame) noexcept;

        // Called if SubmitToggle could not be submitted (e.g. air turned unsafe during holstering).
        [[nodiscard]] WeaponHolsterAction OnToggleRejected(WeaponDrawState weapon, double now) noexcept;

        // Evaluated each unpaused frame after Protocol::Tick.
        [[nodiscard]] WeaponHolsterAction UpdateAfterProtocol(const WeaponHolsterFrame& frame) noexcept;

    private:
        [[nodiscard]] WeaponHolsterAction EnterRearm(WeaponDrawState weapon, double now) noexcept;
        [[nodiscard]] static bool IsHardAbortBlocker(std::optional<InterruptReason> blocker) noexcept;

        State m_state{ State::Idle };
        TargetState m_target{ TargetState::Sealed };
        bool m_allowInDialogue{};
        double m_stateStartedAt{};
        bool m_sawSheathing{};
        bool m_sawProtocolActive{};
        bool m_rearmOnFinish{};
    };
}
