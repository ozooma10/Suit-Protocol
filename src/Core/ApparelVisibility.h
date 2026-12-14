#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace SuitProtocol
{
    // Verified 1.16.244 5-bit visibility mask returned by Actor::ComputeApparelVisibilityMask
    // (AddrLib 100538 / RVA 0x18E5650) and stored at MiddleHighProcessData+0x570:
    //   bit 0 (0x01): Spacesuit Body   (CNDF 00194ABF ActorShouldShowSpacesuit)
    //   bit 1 (0x02): Spacesuit Helmet (CNDF 000BEA53 ActorShouldShowSpacesuitHelmet, gated on bit 0)
    //   bit 2 (0x04): Spacesuit Pack   (CNDF 000BEA52 ActorShouldShowSpacesuitPack)
    //   bit 3 (0x08): Civilian Apparel (always !(mask & 0x01))
    //   bit 4 (0x10): Headwear         (always !(mask & 0x02))
    enum ApparelVisibilityBit : std::uint32_t
    {
        kSpacesuitBody = 0x01U,
        kSpacesuitHelmet = 0x02U,
        kSpacesuitPack = 0x04U,
        kCivilianApparel = 0x08U,
        kHeadwear = 0x10U,
        kHelmetAndHeadwear = kSpacesuitHelmet | kHeadwear
    };

    enum class HelmetMaskOverride : std::uint8_t
    {
        None,     // Pass Starfield and mod visibility decisions through untouched.
        Sealed,   // Show worn spacesuit helmet (bit 1 on, bit 4 off) while spacesuit body is shown.
        Unsealed  // Hide worn spacesuit helmet (bit 1 off, bit 4 on) while spacesuit body is shown.
    };

    [[nodiscard]] constexpr std::string_view HelmetMaskOverrideName(HelmetMaskOverride mode) noexcept
    {
        switch (mode) {
        case HelmetMaskOverride::None: return "NONE";
        case HelmetMaskOverride::Sealed: return "SEALED";
        case HelmetMaskOverride::Unsealed: return "UNSEALED";
        }
        return "UNKNOWN";
    }

    // Applies Suit Protocol's helmet presentation override to Starfield's computed
    // visibility mask without mutating any Actor Values.
    // Never overrides when Starfield or an installed mod is hiding the spacesuit body.
    [[nodiscard]] constexpr std::uint32_t ApplyHelmetMaskOverride(
        std::uint32_t vanillaMask, HelmetMaskOverride mode) noexcept
    {
        if (mode == HelmetMaskOverride::None) return vanillaMask;
        if ((vanillaMask & kSpacesuitBody) == 0U) return vanillaMask;
        if (mode == HelmetMaskOverride::Sealed) {
            return (vanillaMask | kSpacesuitHelmet) & ~kHeadwear;
        }
        return (vanillaMask & ~kSpacesuitHelmet) | kHeadwear;
    }

    // Only expedite ApplyApparelVisibility() when solely the helmet/headwear bits
    // (0x12) changed. Full-outfit transitions (suit <-> civilian clothes, or initial
    // 0 -> mask on load) remain on vanilla's normal update path.
    [[nodiscard]] constexpr bool ShouldExpediteApparelRefresh(
        std::uint32_t beforeMask, std::uint32_t afterMask) noexcept
    {
        return beforeMask != afterMask && ((beforeMask ^ afterMask) & ~kHelmetAndHeadwear) == 0U;
    }

    struct ApparelPresentationInput
    {
        std::uint32_t vanillaMask{};
        bool atmosphereSafe{}; // Pure environment check: !NotBreathable (000B1205) && !Hazardous (0011F365).
    };

    struct ApparelPresentationSample
    {
        std::uint32_t vanillaMask{};
        bool suitShown{};
        bool vanillaSealed{};
        bool atmosphereSafe{}; // Pure environment safety (!NotBreathable && !Hazardous).
        bool canHideHelmet{};  // Helmet hiding permitted by atmosphereSafe or vanilla/mod mask.
    };

    [[nodiscard]] constexpr ApparelPresentationSample EvaluateApparelPresentation(
        const ApparelPresentationInput& in) noexcept
    {
        const bool suitShown = (in.vanillaMask & kSpacesuitBody) != 0U;
        const bool vanillaHelmetShown = (in.vanillaMask & kSpacesuitHelmet) != 0U;
        // If Starfield or an installed mod already hides the helmet while showing the
        // spacesuit, hiding is explicitly permitted. Otherwise use pure atmosphere safety
        // so players with Starfield's vanilla "Hide Helmet in Breathable Areas" toggle off
        // (or mods that delegate helmet hiding to Suit Protocol) can still unseal in safe
        // air while vacuum and hazardous environments remain blocked.
        const bool canHide = (suitShown && !vanillaHelmetShown) || in.atmosphereSafe;
        return {
            .vanillaMask = in.vanillaMask,
            .suitShown = suitShown,
            .vanillaSealed = vanillaHelmetShown,
            .atmosphereSafe = in.atmosphereSafe,
            .canHideHelmet = canHide
        };
    }

    // One-shot decoder for legacy v1.0.x / v1.1.0 .osf persistence sidecar records
    // that recorded owned Actor Values (000B120B, 000B120D, 000A73F8).
    struct LegacyOwnedActorValue
    {
        bool owned{};
        bool baseline{};
        bool written{};

        [[nodiscard]] static constexpr LegacyOwnedActorValue Decode(std::uint32_t bits) noexcept
        {
            return { (bits & 1U) != 0U, (bits & 2U) != 0U, (bits & 4U) != 0U };
        }

        // Restores only when legacy Suit Protocol owned the AV and the live value still
        // equals what legacy Suit Protocol wrote (never overwrites a newer user/mod write).
        [[nodiscard]] constexpr std::optional<bool> RestoreTarget(bool liveValue) const noexcept
        {
            if (!owned || liveValue != written || baseline == written) return std::nullopt;
            return baseline;
        }
    };

    // The manual repair is for the specific combination left by an older helmet session.
    [[nodiscard]] constexpr bool HasStuckCompanionVisibility(float showSuit, float forceHideHelmet) noexcept
    {
        return showSuit == 1.0F && forceHideHelmet == 1.0F;
    }

    struct LegacyActorValueMigration
    {
        LegacyOwnedActorValue hideHelmet;
        LegacyOwnedActorValue forceHideHelmet;
        LegacyOwnedActorValue showSuit;

        [[nodiscard]] static constexpr LegacyActorValueMigration Decode(
            std::uint32_t bits, bool isCompanion) noexcept
        {
            return {
                .hideHelmet = LegacyOwnedActorValue::Decode(bits),
                .forceHideHelmet = LegacyOwnedActorValue::Decode(bits >> 3U),
                .showSuit = isCompanion ? LegacyOwnedActorValue::Decode(bits >> 6U) : LegacyOwnedActorValue{}
            };
        }

        [[nodiscard]] constexpr bool AnyOwned() const noexcept
        {
            return hideHelmet.owned || forceHideHelmet.owned || showSuit.owned;
        }
    };
}
