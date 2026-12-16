#include "Core/ManualWeaponHolster.h"

namespace SuitProtocol
{
    void ManualWeaponHolster::ShiftClock(double deltaSeconds) noexcept
    {
        if (m_state != State::Idle && deltaSeconds > 0.0) {
            m_stateStartedAt += deltaSeconds;
        }
    }

    std::optional<TargetState> ManualWeaponHolster::PendingTarget() const noexcept
    {
        if (m_state == State::Holstering) return m_target;
        return std::nullopt;
    }

    Request ManualWeaponHolster::PendingRequest() const noexcept
    {
        return Request{
            .target = m_target,
            .kind = RequestKind::Manual,
            .instant = false,
            .fromHelmetHold = false,
            .allowInDialogue = m_allowInDialogue
        };
    }

    bool ManualWeaponHolster::IsHardAbortBlocker(std::optional<InterruptReason> blocker) noexcept
    {
        if (!blocker) return false;
        switch (*blocker) {
        case InterruptReason::Loading:
        case InterruptReason::Menu:
        case InterruptReason::Furniture:
        case InterruptReason::ExternalScene:
        case InterruptReason::CellChanged:
        case InterruptReason::EquipmentChanged:
            return true;
        default:
            return false;
        }
    }

    WeaponHolsterAction ManualWeaponHolster::EnterRearm(WeaponDrawState weapon, double now) noexcept
    {
        if (IsWeaponDrawnOrDrawing(weapon)) {
            Reset();
            return WeaponHolsterAction::None;
        }
        if (weapon == WeaponDrawState::Sheathed || weapon == WeaponDrawState::WantToSheathe) {
            Reset();
            return WeaponHolsterAction::DrawWeapon;
        }
        // WeaponDrawState::Sheathing — wait briefly for the holster animation to settle.
        m_state = State::Rearming;
        m_stateStartedAt = now;
        m_sawSheathing = true;
        m_sawProtocolActive = false;
        m_rearmOnFinish = true;
        return WeaponHolsterAction::None;
    }

    WeaponHolsterAction ManualWeaponHolster::OnManualToggle(TargetState target, TargetState currentStable,
        bool allowInDialogue, WeaponDrawState weapon, bool canHolsterNow,
        double now, bool& outHandled) noexcept
    {
        outHandled = false;
        if (m_state == State::Holstering) {
            outHandled = true;
            if (target == currentStable) {
                return EnterRearm(weapon, now);
            }
            m_target = target;
            m_allowInDialogue = m_allowInDialogue || allowInDialogue;
            return WeaponHolsterAction::None;
        }
        if (m_state == State::Rearming) {
            if (IsWeaponSheathing(weapon) && canHolsterNow && target != currentStable) {
                m_state = State::Holstering;
                m_target = target;
                m_allowInDialogue = allowInDialogue;
                m_stateStartedAt = now;
                m_sawSheathing = true;
                m_sawProtocolActive = false;
                m_rearmOnFinish = true;
                outHandled = true;
                return WeaponHolsterAction::None;
            }
            Reset();
        }
        if (m_state == State::WaitingForToggle) {
            // Allow manual countermand to pass straight to Protocol while retaining rearm on completion.
            m_target = target;
            m_allowInDialogue = m_allowInDialogue || allowInDialogue;
            return WeaponHolsterAction::None;
        }
        if (canHolsterNow && IsWeaponDrawnOrDrawing(weapon) && target != currentStable) {
            m_state = State::Holstering;
            m_target = target;
            m_allowInDialogue = allowInDialogue;
            m_stateStartedAt = now;
            m_sawSheathing = false;
            m_sawProtocolActive = false;
            m_rearmOnFinish = true;
            outHandled = true;
            return WeaponHolsterAction::SheatheWeapon;
        }
        return WeaponHolsterAction::None;
    }

    WeaponHolsterAction ManualWeaponHolster::UpdateBeforeProtocol(const WeaponHolsterFrame& frame) noexcept
    {
        if (m_state == State::Idle) return WeaponHolsterAction::None;
        if (frame.pauseFrozen || frame.blocker == InterruptReason::PhotoMode) return WeaponHolsterAction::None;
        if (IsHardAbortBlocker(frame.blocker)) {
            Reset();
            return WeaponHolsterAction::None;
        }

        if (m_state == State::Rearming) {
            if (IsWeaponDrawnOrDrawing(frame.weapon)) {
                Reset();
                return WeaponHolsterAction::None;
            }
            if (frame.weapon == WeaponDrawState::Sheathed || frame.weapon == WeaponDrawState::WantToSheathe) {
                Reset();
                return WeaponHolsterAction::DrawWeapon;
            }
            if (frame.now - m_stateStartedAt + 1e-9 >= kRearmWaitTimeoutSeconds) {
                Reset();
            }
            return WeaponHolsterAction::None;
        }

        if (!frame.hasHelmet || frame.helmetExcluded || !frame.helmetCarriable) {
            if (m_rearmOnFinish) return EnterRearm(frame.weapon, frame.now);
            Reset();
            return WeaponHolsterAction::None;
        }

        if (frame.blocker == InterruptReason::Combat || frame.blocker == InterruptReason::Hit) {
            if (m_rearmOnFinish) return EnterRearm(frame.weapon, frame.now);
            Reset();
            return WeaponHolsterAction::None;
        }

        if (frame.blocker == InterruptReason::Dialogue && !m_allowInDialogue) {
            Reset();
            return WeaponHolsterAction::None;
        }

        if (m_state == State::Holstering) {
            if (IsWeaponSheathing(frame.weapon)) m_sawSheathing = true;
            if (frame.weapon == WeaponDrawState::Sheathed && !frame.aiming) {
                if (frame.currentSceneBusy) {
                    if (frame.now - m_stateStartedAt + 1e-9 >= kHolsterTimeoutSeconds) Reset();
                    return WeaponHolsterAction::None;
                }
                m_state = State::WaitingForToggle;
                m_stateStartedAt = frame.now;
                m_sawProtocolActive = false;
                return WeaponHolsterAction::SubmitToggle;
            }
            if (m_sawSheathing && (IsWeaponDrawnOrDrawing(frame.weapon) || frame.aiming)) {
                // Player cancelled the holster by aiming or re-drawing manually.
                Reset();
                return WeaponHolsterAction::None;
            }
            if (!m_sawSheathing && (frame.now - m_stateStartedAt + 1e-9 >= kStartSheatheTimeoutSeconds)) {
                // Engine did not begin sheathing (e.g. player mid-reload/fire).
                Reset();
                return WeaponHolsterAction::None;
            }
            if (frame.now - m_stateStartedAt + 1e-9 >= kHolsterTimeoutSeconds) {
                Reset();
                return WeaponHolsterAction::None;
            }
            return WeaponHolsterAction::None;
        }

        // State::WaitingForToggle
        if (frame.weapon != WeaponDrawState::Sheathed || frame.aiming ||
            frame.protocol.helmetHoldSceneHandle != 0) {
            Reset();
        }
        return WeaponHolsterAction::None;
    }

    WeaponHolsterAction ManualWeaponHolster::OnToggleRejected(WeaponDrawState weapon, double now) noexcept
    {
        if (m_state == State::Idle) return WeaponHolsterAction::None;
        if (m_rearmOnFinish) return EnterRearm(weapon, now);
        Reset();
        return WeaponHolsterAction::None;
    }

    WeaponHolsterAction ManualWeaponHolster::UpdateAfterProtocol(const WeaponHolsterFrame& frame) noexcept
    {
        if (m_state != State::WaitingForToggle) return WeaponHolsterAction::None;
        if (frame.pauseFrozen || frame.blocker == InterruptReason::PhotoMode) return WeaponHolsterAction::None;
        if (IsHardAbortBlocker(frame.blocker)) {
            Reset();
            return WeaponHolsterAction::None;
        }
        if (frame.blocker == InterruptReason::Combat || frame.blocker == InterruptReason::Hit) {
            if (m_rearmOnFinish) return EnterRearm(frame.weapon, frame.now);
            Reset();
            return WeaponHolsterAction::None;
        }
        if (frame.blocker == InterruptReason::Dialogue && !m_allowInDialogue) {
            Reset();
            return WeaponHolsterAction::None;
        }
        if (frame.weapon != WeaponDrawState::Sheathed || frame.aiming ||
            frame.protocol.helmetHoldSceneHandle != 0) {
            Reset();
            return WeaponHolsterAction::None;
        }

        const bool protocolBusy = frame.protocol.active.has_value() ||
            frame.protocol.pending.has_value() ||
            frame.protocol.redirecting;
        if (frame.protocol.active.has_value()) {
            m_sawProtocolActive = true;
        }
        if (protocolBusy) {
            if (m_sawProtocolActive) {
                // Keep the post-scene-clear grace timer anchored to the end of active motion.
                m_stateStartedAt = frame.now;
            } else if (frame.now - m_stateStartedAt + 1e-9 >= kToggleStartTimeoutSeconds) {
                if (m_rearmOnFinish) return EnterRearm(frame.weapon, frame.now);
                Reset();
            }
            return WeaponHolsterAction::None;
        }

        if (frame.currentSceneBusy) {
            if (frame.now - m_stateStartedAt + 1e-9 >= kToggleStartTimeoutSeconds) Reset();
            return WeaponHolsterAction::None;
        }

        if (m_rearmOnFinish) return EnterRearm(frame.weapon, frame.now);
        Reset();
        return WeaponHolsterAction::None;
    }
}
