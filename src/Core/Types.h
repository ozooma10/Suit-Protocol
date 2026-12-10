#pragma once

#include <cstdint>
#include <optional>

namespace SuitProtocol
{
    // The player's reference FormID (PlayerRef).
    inline constexpr std::uint32_t kPlayerFormID = 0x14;

    enum class TargetState : std::uint8_t
    {
        Unsealed,
        Sealed
    };

    enum class BehaviorMode : std::uint8_t
    {
        Automatic,
        Manual
    };

    enum class StowDisplayMode : std::uint8_t
    {
        Clipped,
        Tucked,
        Hidden
    };

    enum class Phase : std::uint8_t
    {
        Unsealed,
        Sealing,
        Sealed,
        Unsealing,
        Reconciling
    };

    // Physical location of the helmet along Head <-> Hand <-> Hip.
    enum class HelmetCarrier : std::uint8_t
    {
        Head,
        Hand,
        Hip
    };

    enum class RedirectKind : std::uint8_t
    {
        LowerToStow,        // Helmet in hand during equip/pickup -> lower & tuck to hip (no 3s dwell)
        FastRemoveFromHead, // Helmet just seated on head -> re-grab & remove without dropping arms
        RaiseFromHand,      // Helmet in hand during removal/hold/stow -> lift straight onto head
        QuickPickupFromHip  // Helmet just docked on hip -> grab right back off hip
    };

    enum class RequestKind : std::uint8_t
    {
        Automatic,
        Manual,
        Count
    };

    enum class TransitionUrgency : std::uint8_t
    {
        Manual,
        CalmArrival,
        PostCombatCalm,
        ExposureUrgent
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
        PhotoMode,
        Dialogue,
        Furniture,
        CameraChanged,
        Count
    };

    // Why Automatic mode is waiting for a clean window before starting motion.
    enum class BusyReason : std::uint8_t
    {
        None,
        Combat,
        WeaponDrawn,
        Swimming,
        Menu,
        Loading,
        Dialogue,
        Furniture,
        ScriptedScene,
        ExternalScene,
        Count
    };

    // Minimal location identity used to distinguish real area transitions
    // (doors, ship exits, fast travel) from walking across an exterior cell grid.
    struct ActorPlace
    {
        std::uint32_t cell{};
        std::uint32_t worldspace{};
        std::uint32_t ship{};
        bool exterior{};
        bool valid{};

        bool operator==(const ActorPlace&) const = default;
    };

    constexpr bool SameExteriorWalk(const ActorPlace& from, const ActorPlace& to)
    {
        return from.valid && to.valid && from.exterior && to.exterior &&
            from.worldspace != 0 && from.worldspace == to.worldspace && from.ship == to.ship;
    }

    constexpr bool SamePlace(const ActorPlace& a, const ActorPlace& b)
    {
        return a.valid && b.valid && (a.cell == b.cell || SameExteriorWalk(a, b));
    }

    // Tracks cell/area transitions and screen-fade continuity for one actor.
    class PlaceTracker
    {
    public:
        struct Step
        {
            ActorPlace place{};
            bool cellChanged{};
            bool areaChanged{};
        };

        Step Observe(const ActorPlace& place, bool fading, bool reconciling = false)
        {
            if (fading) m_faded = true;
            const bool cellChanged = m_place.valid && place.valid && place.cell != m_place.cell;
            const bool areaChanged = !reconciling && cellChanged && (m_faded || !SameExteriorWalk(m_place, place));
            if (place.valid && (areaChanged || !fading)) m_faded = false;
            return { place, cellChanged, areaChanged };
        }

        void Commit(const ActorPlace& place) { if (place.valid) m_place = place; }
        void Set(const ActorPlace& place) { m_place = place; m_faded = false; }
        void MarkFaded() { m_faded = true; }
        void Reset() { m_place = {}; m_faded = false; }
        const ActorPlace& Current() const { return m_place; }

    private:
        ActorPlace m_place;
        bool m_faded{};
    };

    struct Request
    {
        TargetState target{ TargetState::Sealed };
        RequestKind kind{ RequestKind::Automatic };
        // Swap without playing a scene.
        bool instant{};
        bool fromHelmetHold{};
        TransitionUrgency urgency{ TransitionUrgency::Manual };
        bool socialGlance{};
    };

    struct CarryDwellContext
    {
        bool active{};
        bool breathable{ true };
        bool scannerOpen{};
        float moveSpeedMps{};
        bool approachingNpc{};
        float nearestNpcDistanceM{ -1.0F };
    };

    struct RedirectPlan
    {
        RedirectKind kind{ RedirectKind::RaiseFromHand };
        Request request;
        bool urgent{}; // e.g. automatic vacuum exposure reversal
    };

    struct Context
    {
        bool loading{};
        bool playerStable{ true };
        bool animationAvailable{ true };
        bool dialogue{};
        bool photoMode{};
        double dtSeconds{};
        CarryDwellContext carryDwell{};
    };

    // Automatic mode waits this long after combat ends before taking off the helmet.
    inline constexpr double kPostCombatCalmSeconds = 4.0;
    // Window after combat exit during which automatic unseal uses the deliberate post-combat tempo.
    inline constexpr double kPostCombatTempoWindowSeconds = 16.0;

    struct Status
    {
        Phase phase{ Phase::Reconciling };
        TargetState stable{ TargetState::Sealed };
        TargetState desired{ TargetState::Sealed };
        std::int32_t sceneHandle{};
        std::int32_t helmetHoldSceneHandle{};
        bool committed{};
        bool holdingHelmet{};
        bool helmetHoldReleasing{};
        std::optional<Request> pending;
        std::optional<Request> active;
        bool dialogueHeld{};
        bool photoModeHeld{};
        HelmetCarrier carrier{ HelmetCarrier::Head };
        bool commitLocked{};
        bool redirecting{};

        std::int32_t OwnedSceneHandle() const { return sceneHandle ? sceneHandle : helmetHoldSceneHandle; }
    };

    template <class Enum>
    constexpr bool IsValidEnumValue(std::int32_t value)
    {
        return value >= 0 && value < static_cast<std::int32_t>(Enum::Count);
    }

    constexpr BusyReason BusyFromInterrupt(InterruptReason reason)
    {
        switch (reason) {
        case InterruptReason::Combat:
        case InterruptReason::Hit: return BusyReason::Combat;
        case InterruptReason::WeaponDrawn: return BusyReason::WeaponDrawn;
        case InterruptReason::Menu:
        case InterruptReason::PhotoMode: return BusyReason::Menu;
        case InterruptReason::Dialogue: return BusyReason::Dialogue;
        case InterruptReason::Furniture: return BusyReason::Furniture;
        case InterruptReason::Loading:
        case InterruptReason::CellChanged:
        case InterruptReason::EquipmentChanged: return BusyReason::Loading;
        case InterruptReason::CameraChanged: return BusyReason::None;
        default: return BusyReason::ExternalScene;
        }
    }

    // Scene-cued scalp-hair fade durations (render-only opacity).
    inline constexpr float kHairFadeOutSeconds = 0.30F;
    inline constexpr float kHairFadeInSeconds = 0.45F;

    constexpr bool IsSealed(TargetState state) { return state == TargetState::Sealed; }
    constexpr TargetState TargetFor(bool sealed) { return sealed ? TargetState::Sealed : TargetState::Unsealed; }
    constexpr Phase StablePhase(TargetState state) { return IsSealed(state) ? Phase::Sealed : Phase::Unsealed; }
}
