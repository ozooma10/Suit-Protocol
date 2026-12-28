#pragma once

#include "Core/Types.h"

#include <optional>

namespace SuitProtocol
{
    struct AutoPolicyConfig
    {
        // Short settle windows to avoid doorway threshold jitter.
        double unsealSettleSeconds{ 0.6 };
        double sealSettleSeconds{ 0.15 };
        // If busy while exposed to unsafe air, snap sealed after this long.
        // Removal never snaps: it always waits for a clean moment.
        double sealBusyTimeoutSeconds{ 5.0 };
    };

    enum class AutoAction : std::uint8_t
    {
        None,
        AnimateSeal,
        AnimateUnseal,
        SnapSeal,
        SnapUnseal
    };

    struct AutoPolicyInput
    {
        double now{};
        bool breathable{};       // Starfield native B1208 (breathable & no helmet hazard)
        bool airlockSealing{};   // Outward vanilla airlock cycle active for this actor
        bool busy{};             // Combat/post-combat, weapon drawn, menu/fade, furniture, dialogue, swimming, scripted/external scene
        bool areaChanged{};      // Cell/load/fade transition (false when walking across exterior cell grid)
        bool behindFade{};       // areaChanged behind a fade or load (false at a seamless door)
        bool carriable{ true };  // Standalone carriable helmet (false -> instant swap)
        bool animationAvailable{ true };
        TargetState current{ TargetState::Sealed };
        bool animating{};
        double startNotBefore{}; // Companion stagger deadline in breathable air (0 = none)
        // Player's active Auto-mode manual toggle override, mirrored to followers
        // in the same area whenever the follower is in safe air.
        std::optional<TargetState> mirroredOverride;
        BehaviorMode mode{ BehaviorMode::Automatic };
    };

    // Pure Automatic-mode policy shared identically by the player and companions.
    // Reconciles the actor's current helmet state against Starfield's native
    // breathability (and optional airlock anticipation / player manual override).
    class AutoPolicy
    {
    public:
        explicit AutoPolicy(AutoPolicyConfig config = {}) : m_config(config) {}

        void SetManualOverride(TargetState target)
        {
            m_manualOverride = target;
            ResetTimers();
        }
        void ClearManualOverride() { m_manualOverride.reset(); }
        std::optional<TargetState> ManualOverride() const { return m_manualOverride; }

        void Reset()
        {
            m_manualOverride.reset();
            ResetTimers();
        }

        AutoAction Update(const AutoPolicyInput& in);

        static constexpr TargetState NaturalTarget(bool breathable, bool airlockSealing)
        {
            return (!breathable || airlockSealing) ? TargetState::Sealed : TargetState::Unsealed;
        }

    private:
        void ResetTimers()
        {
            m_readySince = -1.0;
            m_busySealSince = -1.0;
        }

        AutoPolicyConfig m_config;
        std::optional<TargetState> m_manualOverride;
        double m_readySince{ -1.0 };
        double m_busySealSince{ -1.0 };
    };
}
