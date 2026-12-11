#pragma once

#include "Core/Types.h"

namespace SuitProtocol
{
    // Player-side spacesuit visibility snapshot sampled once per frame and shared
    // with followers so companions respect vanilla settlement hiding as well as
    // mods that expand spacesuit auto-hide or link companions to the player.
    struct PlayerSuitContext
    {
        ActorPlace place{};
        bool valid{};
        bool canHideHelmet{};
        bool hideHelmetInBreathable{};    // Player baseline AV 0x000B120B
        bool showSuitCosmetic{ true };    // Player AV 0x000A73F8 >= 0.5
        bool hideSuitInSettlements{};     // Player AV 0x000B120C >= 0.5
        bool forceHideSuit{};             // Player AV 0x000B120E >= 0.5
        bool cosmeticSuitAllowed{ true }; // Player CNDF 0x000E55E4
        bool suitShown{ true };           // Player wears spacesuit body AND CNDF 0x00194ABF

        bool operator==(const PlayerSuitContext&) const = default;
    };

    struct CompanionSuitPolicyInput
    {
        bool hasWornSpacesuitBody{};      // Companion wears ArmorTypeSpacesuitBody
        bool companionForceHideSuit{};    // Companion AV 0x000B120E >= 0.5
        bool companionBaselineShowSuit{}; // Companion unowned/baseline AV 0x000A73F8
        bool companionBaselineHideHelmet{}; // Companion unowned/baseline AV 0x000B120B
        bool companionHideSettlement{};   // Companion AV 0x000B120C >= 0.5
        bool externalSuitOverride{};      // External write mutated Suit Protocol's owned A73F8
        bool companionCanHideHelmet{};    // Companion breathable + non-hazard (CNDF 0x000B1208)
        ActorPlace companionPlace{};
        PlayerSuitContext player{};
    };

    struct CompanionSuitEvalInputs
    {
        bool allowCosmeticPromotion{};    // Whether Suit Protocol may promote companion A73F8 -> 1
        bool effectiveShowSuit{};         // Virtual A73F8 for evaluating companion CNDF 0x00194ABF
        bool effectiveHideSettlement{};   // Virtual B120C for evaluating companion CNDF 0x00194ABF / 0x000E55E4
        bool effectiveHideHelmet{};       // Virtual B120B in case a mod links suit hiding to CNDF 0x000B1208
    };

    struct CompanionSuitDecision
    {
        bool allowed{};                   // Companion spacesuit is shown under native/mod policy
        bool holdShowSuit{};              // Suit Protocol should hold companion AV 0x000A73F8 = 1
        bool nativelyShown{};             // Companion spacesuit is shown without promoting A73F8
        bool externalConflict{};          // External A73F8 write contradicted an otherwise-allowed suit

        bool operator==(const CompanionSuitDecision&) const = default;
    };

    [[nodiscard]] constexpr CompanionSuitEvalInputs PlanCompanionSuitEvaluation(const CompanionSuitPolicyInput& in) noexcept
    {
        // Companions that natively opt into cosmetic spacesuits (baseline A73F8 == 1,
        // e.g. quest NPCs or explicit companion mods) keep their own AVs untouched.
        if (in.companionBaselineShowSuit) {
            return {
                .allowCosmeticPromotion = false,
                .effectiveShowSuit = true,
                .effectiveHideSettlement = in.companionHideSettlement,
                .effectiveHideHelmet = in.companionBaselineHideHelmet
            };
        }

        const bool sameEnvironment = in.player.valid &&
            SamePlace(in.player.place, in.companionPlace) &&
            in.player.canHideHelmet == in.companionCanHideHelmet;

        const bool playerAllowsCosmetic = !in.player.valid || (
            in.player.showSuitCosmetic &&
            (!sameEnvironment || (
                !in.player.forceHideSuit &&
                in.player.cosmeticSuitAllowed &&
                in.player.suitShown)));

        const bool allowPromotion = in.hasWornSpacesuitBody &&
            !in.companionForceHideSuit &&
            playerAllowsCosmetic;

        const bool effectiveHideSettlement = in.companionHideSettlement ||
            (in.player.valid && in.player.hideSuitInSettlements);
        const bool effectiveHideHelmet = in.companionBaselineHideHelmet ||
            (in.player.valid && in.player.hideHelmetInBreathable);

        return {
            .allowCosmeticPromotion = allowPromotion,
            .effectiveShowSuit = allowPromotion,
            .effectiveHideSettlement = effectiveHideSettlement,
            .effectiveHideHelmet = effectiveHideHelmet
        };
    }

    [[nodiscard]] constexpr CompanionSuitDecision DecideCompanionSuit(const CompanionSuitPolicyInput& in,
        const CompanionSuitEvalInputs& eval, bool suitShownWithPolicy, bool suitShownNatively,
        bool cosmeticAllowedOnCompanion) noexcept
    {
        if (!in.hasWornSpacesuitBody || in.companionForceHideSuit) {
            return {};
        }
        const bool promotedAllowed = eval.allowCosmeticPromotion && suitShownWithPolicy;
        const bool policyAllowed = suitShownNatively || promotedAllowed;
        if (in.externalSuitOverride) {
            return {
                .allowed = false,
                .holdShowSuit = false,
                .nativelyShown = false,
                .externalConflict = policyAllowed
            };
        }
        // In breathable air, a natively shown suit (e.g. Linked Companion Spacesuit,
        // no civilian apparel, or SpacesuitShowAlways) needs no A73F8 promotion.
        // In exposed/unbreathable air, hold A73F8 when cosmetic suits are allowed so
        // airlock pressurization never strips the suit before the next policy sample.
        const bool holdShowSuit = promotedAllowed && cosmeticAllowedOnCompanion &&
            !(in.companionCanHideHelmet && suitShownNatively);
        return {
            .allowed = policyAllowed,
            .holdShowSuit = holdShowSuit,
            .nativelyShown = suitShownNatively,
            .externalConflict = false
        };
    }
}
