#pragma once

#include <optional>

namespace SuitProtocol
{
    struct HeadlampPolicyConfig
    {
        // Delay after collar lock (`suitprotocol.seat.settled`) before the headlamp boots back ON.
        double postSealBootDelaySeconds{ 0.15 };
    };

    struct HeadlampCommand
    {
        std::optional<bool> setHeadlampOn;  // true = ON, false = OFF
        std::optional<bool> setFaceLightOn; // true = "FaceLightOn", false = "FaceLightOff"

        constexpr bool Any() const noexcept { return setHeadlampOn.has_value() || setFaceLightOn.has_value(); }
        bool operator==(const HeadlampCommand&) const = default;
    };

    // Pure state machine for helmet headlamp & interior visor face-light continuity.
    // Remembers whether the headlamp was ON before unsealing, cleanly suppresses it
    // before lift-off, yields immediately to manual flashlight toggles, restores
    // immediately if an unseal aborts with the helmet still on head, and smoothly
    // boots the headlamp back ON ~150 ms after collar lock (`seat.settled`).
    class HeadlampPolicy
    {
    public:
        explicit HeadlampPolicy(HeadlampPolicyConfig config = {}) : m_config(config) {}

        // Called when an unseal begins (hands reach collar) or snaps unsealed.
        HeadlampCommand OnUnsealStart(bool currentLightOn) noexcept;

        // Marks that the suppressed-OFF write has been observed as actually OFF
        // (synchronous for the player via ToggleFlashlight; companions may confirm on a later tick).
        void ConfirmSuppressedOff() noexcept;

        // Called when an unseal fails or is interrupted while the helmet stays on head.
        // Restores immediately so the headlamp is never left stranded.
        HeadlampCommand OnUnsealAbortedStayedSealed(bool currentLightOn) noexcept;

        // Called on `suitprotocol.seat.settled` (collar locked after animated seal).
        HeadlampCommand OnSealSettled(double nowSeconds) noexcept;

        // Called when a seal finishes without an earlier `seat.settled` (instant snap or
        // post-commit interruption). Idempotent if `seat.settled` already armed or restored.
        HeadlampCommand OnSealFinished(double nowSeconds) noexcept;

        // Called once per gameplay tick (outside loading and photo mode).
        // Detects manual flashlight overrides and fires the delayed boot-up restore when due.
        HeadlampCommand Tick(double nowSeconds, bool helmetOnHead, bool currentLightOn) noexcept;

        // Observes live headlamp state to detect user/external manual toggles.
        void ObserveLightState(bool currentLightOn) noexcept;

        // Called on helmet unequip/swap, presentation exclusion, world reset, or save load.
        void Reset() noexcept;

        bool RememberedLightOn() const noexcept { return m_rememberedLightOn; }
        bool SuppressedByProtocol() const noexcept { return m_suppressedByProtocol; }
        bool FaceLightSuppressed() const noexcept { return m_faceLightSuppressed; }
        bool RestorePending() const noexcept { return m_restoreAt.has_value(); }
        std::optional<double> RestoreAt() const noexcept { return m_restoreAt; }
        const HeadlampPolicyConfig& Config() const noexcept { return m_config; }

    private:
        HeadlampCommand ArmSealRestore(double nowSeconds) noexcept;

        HeadlampPolicyConfig m_config;
        bool m_rememberedLightOn{};
        bool m_suppressedByProtocol{};
        bool m_observedOffSinceSuppress{};
        bool m_faceLightSuppressed{};
        std::optional<double> m_restoreAt;
    };
}
