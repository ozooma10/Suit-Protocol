#pragma once

#include <cstdint>
#include <optional>

namespace SuitProtocol
{
    enum class TargetState : std::uint8_t
    {
        Unsealed,
        Sealed
    };

    enum class EnvironmentClass : std::uint8_t
    {
        Unknown,
        Breathable,
        Exposed,
        Count
    };

    // Automatic is stored by OSF Settings as the option id "follow_game": the
    // id of the former Smart mode, kept so saved selections carry over.
    enum class BehaviorMode : std::uint8_t
    {
        Automatic,
        Manual
    };

    enum class Phase : std::uint8_t
    {
        Unsealed,
        Sealing,
        Sealed,
        Unsealing,
        Reconciling
    };

    enum class RequestReason : std::uint8_t
    {
        UnsafeEnvironment,
        Manual,
        Combat,
        ExternalPolicy,
        AutomaticSafeArea,
        Cosmetic,
        AnticipatedExposure,
        Count
    };

    enum class Priority : std::uint8_t
    {
        VeryLow = 10,
        Low = 20,
        Medium = 30,
        MediumHigh = 40,
        High = 50,
        Critical = 60
    };

    enum class AnimationStyle : std::uint8_t
    {
        Full,
        // Retained as a public/API compatibility value. Protocol normalizes it
        // to Full so every animated transition uses the authored 1.0x timing.
        Quick,
        Instant,
        // Resolves at transition start: ordinary transitions use the full scene,
        // while critical and activity-blocked combat sealing may use the instant
        // presentation fallback.
        Adaptive,
        Count
    };

    enum class InterruptReason : std::uint8_t
    {
        Movement,
        Hit,
        Combat,
        WeaponDrawn,
        CellChanged,
        EquipmentChanged,
        Loading,
        ExternalScene,
        Menu,
        Dialogue,
        Furniture,
        Count
    };

    // Why automatic motion is waiting for a clean window instead of starting.
    // Manual requests never consult it; critical seals and instant styles do
    // not need a clean window.
    enum class DeferralReason : std::uint8_t
    {
        None,
        Combat,
        WeaponDrawn,
        Sprinting,
        // Jumping, falling, or jetpack use; one kinematic signal covers all three.
        Airborne,
        Swimming,
        Menu,
        Loading,
        Dialogue,
        // Seated or otherwise using furniture.
        Furniture,
        ScriptedScene,
        ExternalScene,
        // The equipped helmet has no fitted profile. Waiting cannot fix that, so
        // the request falls back to the vanilla instant swap immediately.
        NoFittedProfile,
        Count
    };

    struct Request
    {
        TargetState target{ TargetState::Sealed };
        RequestReason reason{ RequestReason::ExternalPolicy };
        Priority priority{ Priority::Medium };
        AnimationStyle style{ AnimationStyle::Full };
        bool fromHelmetHold{};
    };

    struct Context
    {
        double nowSeconds{};
        EnvironmentClass environment{ EnvironmentClass::Unknown };
        bool playerStable{ true };
        bool inCombat{};
        bool automaticUnsealHeld{};
        bool animationAvailable{ true };
        bool loading{};
        DeferralReason deferral{ DeferralReason::None };
        // Matching automatic companion motion in breathable air only.
        // Manual/instant motion and seals in exposed or unknown air bypass it.
        double automaticTransitionAfter{};
        bool dialogue{};
    };

    struct ProtocolConfig
    {
        double safeDwellSeconds{ 0.6 };
        double transitionCooldownSeconds{ 0.25 };
        bool rejectUnsafeUnseal{ true };
        // How long automatic motion waits for a clean window before it yields
        // to the vanilla instant swap.
        double deferralTimeoutSeconds{ 5.0 };
        // How long a state reached by animated motion resists an automatic
        // reversal. Reversing an instant swap is free, but undoing a beat that
        // just played reads as indecision, so the beat earns a settle. Manual
        // and critical requests ignore it; zero disables it outright.
        double commitmentSeconds{ 2.0 };

        bool operator==(const ProtocolConfig&) const = default;
    };

    struct Status
    {
        Phase phase{ Phase::Reconciling };
        TargetState stable{ TargetState::Sealed };
        TargetState desired{ TargetState::Sealed };
        std::int32_t sceneHandle{};
        std::int32_t helmetHoldSceneHandle{};
        bool committed{};
        bool holdingHelmet{};
        std::optional<Request> pending;
        std::optional<Request> active;
        std::optional<TargetState> manualOverride;
        // Automatic requests that yielded to the vanilla instant swap.
        std::uint32_t automaticFallbacks{};
        bool dialogueHeld{};

        std::int32_t OwnedSceneHandle() const { return sceneHandle ? sceneHandle : helmetHoldSceneHandle; }
    };

    constexpr Priority DefaultPriority(RequestReason reason)
    {
        switch (reason) {
        case RequestReason::UnsafeEnvironment: return Priority::Critical;
        case RequestReason::Manual: return Priority::High;
        case RequestReason::Combat:
        case RequestReason::AnticipatedExposure: return Priority::MediumHigh;
        case RequestReason::ExternalPolicy: return Priority::Medium;
        case RequestReason::AutomaticSafeArea: return Priority::Low;
        default: return Priority::VeryLow;
        }
    }

    // Bounds for raw integers crossing the Papyrus boundary. Contiguous enums
    // carry a Count sentinel; Priority is sparse, so any value between its
    // outermost rungs is accepted.
    template <class Enum>
    constexpr bool IsValidEnumValue(std::int32_t value)
    {
        return value >= 0 && value < static_cast<std::int32_t>(Enum::Count);
    }

    constexpr bool IsValidPriority(std::int32_t value)
    {
        return value >= static_cast<std::int32_t>(Priority::VeryLow) && value <= static_cast<std::int32_t>(Priority::Critical);
    }

    // Requests that perform a vanilla or policy decision rather than an explicit
    // player choice. Only these are deferred or fall back to an instant swap;
    // critical safety seals already resolve instantly.
    constexpr bool IsAutomaticRequest(const Request& request)
    {
        return request.reason != RequestReason::Manual && request.priority != Priority::Critical;
    }

    constexpr bool IsPermanentDeferral(DeferralReason reason) { return reason == DeferralReason::NoFittedProfile; }

    // Availability blockers shared with interruption map onto deferral reasons.
    constexpr DeferralReason DeferralFromInterrupt(InterruptReason reason)
    {
        switch (reason) {
        case InterruptReason::Combat:
        case InterruptReason::Hit: return DeferralReason::Combat;
        case InterruptReason::WeaponDrawn: return DeferralReason::WeaponDrawn;
        case InterruptReason::Menu: return DeferralReason::Menu;
        case InterruptReason::Dialogue: return DeferralReason::Dialogue;
        case InterruptReason::Furniture: return DeferralReason::Furniture;
        case InterruptReason::Movement: return DeferralReason::Sprinting;
        case InterruptReason::Loading:
        case InterruptReason::CellChanged:
        case InterruptReason::EquipmentChanged: return DeferralReason::Loading;
        default: return DeferralReason::ExternalScene;
        }
    }

    // Scene-cued scalp-hair fade durations (render-only opacity).
    inline constexpr float kHairFadeOutSeconds = 0.30F;
    inline constexpr float kHairFadeInSeconds = 0.45F;

    constexpr bool IsSealed(TargetState state) { return state == TargetState::Sealed; }
    constexpr TargetState TargetFor(bool sealed) { return sealed ? TargetState::Sealed : TargetState::Unsealed; }
    constexpr Phase StablePhase(TargetState state) { return IsSealed(state) ? Phase::Sealed : Phase::Unsealed; }
    constexpr bool IsBreathable(EnvironmentClass environment) { return environment == EnvironmentClass::Breathable; }
    constexpr bool IsExposed(EnvironmentClass environment) { return environment == EnvironmentClass::Exposed; }
}
