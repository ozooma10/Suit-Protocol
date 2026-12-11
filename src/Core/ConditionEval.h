#pragma once

#include <cmath>
#include <cstdint>

namespace SuitProtocol
{
    // Mirrors Starfield's TESConditionItem::flags (1.16.244 RVA 0xE46783, 0xE4732B..0xE47364,
    // 0xE47979..0xE479A3): bit 0 = OR, bit 1 = useAliases, bit 2 = useGlobal,
    // bit 4 = swapTarget, bits 5..7 = comparison op.
    struct ConditionItemFlags
    {
        bool isOr{};
        bool useAliases{};
        bool useGlobal{};
        bool swapTarget{};
        std::uint8_t op{};

        [[nodiscard]] constexpr bool CanInterceptParams() const noexcept
        {
            return !useAliases && !swapTarget;
        }
    };

    [[nodiscard]] constexpr ConditionItemFlags DecodeConditionFlags(std::uint8_t flags) noexcept
    {
        return {
            .isOr = (flags & 0x01U) != 0U,
            .useAliases = (flags & 0x02U) != 0U,
            .useGlobal = (flags & 0x04U) != 0U,
            .swapTarget = (flags & 0x10U) != 0U,
            .op = static_cast<std::uint8_t>((flags >> 5) & 0x07U)
        };
    }

    enum class ConditionOverrideTarget : std::uint8_t
    {
        None,
        Subject,
        Player
    };

    // Selects which actor's virtual AV overrides apply to a condition item.
    // runOn == 0 targets Subject; runOn == 2 targets a fixed reference (intercepted
    // when that reference resolves to Subject or PlayerRef).
    [[nodiscard]] constexpr ConditionOverrideTarget SelectConditionOverrideTarget(
        std::uint8_t runOn, ConditionItemFlags flags,
        bool referenceIsSubject, bool referenceIsPlayer) noexcept
    {
        if (!flags.CanInterceptParams()) return ConditionOverrideTarget::None;
        if (runOn == 0U) return ConditionOverrideTarget::Subject;
        if (runOn == 2U) {
            if (referenceIsSubject) return ConditionOverrideTarget::Subject;
            if (referenceIsPlayer) return ConditionOverrideTarget::Player;
        }
        return ConditionOverrideTarget::None;
    }

    // Mirrors Starfield's TESConditionItem comparison operators (1.16.244 RVA 0xE479B9..0xE47A32):
    // 0: ==, 1: !=, 2: >, 3: >=, 4: <, 5: <=. NaN returns false for every operator.
    [[nodiscard]] inline bool CompareConditionValue(std::uint8_t op, float lhs, float rhs) noexcept
    {
        if (std::isnan(lhs) || std::isnan(rhs)) return false;
        switch (op) {
        case 0: return lhs == rhs;
        case 1: return lhs != rhs;
        case 2: return lhs > rhs;
        case 3: return lhs >= rhs;
        case 4: return lhs < rhs;
        case 5: return lhs <= rhs;
        default: return false;
        }
    }

    // Mirrors Starfield's TESCondition::IsTrue (1.16.244 RVA 0xE466F0):
    // OR chains bind tighter than AND (e.g. A AND B OR C AND D == A AND (B OR C) AND D).
    // Empty lists return true. Short-circuits false AND terms and satisfied OR chains.
    template <class Item, class NextFn, class IsOrFn, class EvalFn>
    [[nodiscard]] bool EvaluateConditionChain(Item* head, NextFn&& next, IsOrFn&& isOr, EvalFn&& eval)
    {
        bool inOr = false;
        bool orAcc = false;
        for (auto* item = head; item != nullptr; item = next(item)) {
            const bool itemOr = isOr(item);
            if (!inOr || !orAcc) {
                orAcc = eval(item);
            }
            if (itemOr) {
                inOr = true;
            } else {
                inOr = false;
                if (!orAcc) return false;
            }
        }
        return !inOr || orAcc;
    }
}
