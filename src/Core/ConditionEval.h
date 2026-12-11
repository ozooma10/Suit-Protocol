#pragma once

#include <cmath>
#include <cstdint>

namespace SuitProtocol
{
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
        bool result = true;
        bool inOr = false;
        bool orAcc = false;
        for (auto* item = head; item != nullptr; item = next(item)) {
            const bool itemOr = isOr(item);
            if (!inOr) {
                orAcc = eval(item);
                if (itemOr) {
                    inOr = true;
                } else {
                    result = result && orAcc;
                }
            } else {
                if (!orAcc) {
                    orAcc = eval(item);
                }
                if (!itemOr) {
                    inOr = false;
                    result = result && orAcc;
                }
            }
            if (!inOr && !result) {
                break;
            }
        }
        return inOr ? (result && orAcc) : result;
    }
}
