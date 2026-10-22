#pragma once

#include <functional>

namespace Util
{
    // Callback runs synchronously under the engine's cell read lock. Do not
    // retain references or mutate the cell from it. False means unavailable.
    bool ForEachLoadedCellReference(RE::TESObjectCELL* cell,
        const std::function<RE::BSContainer::ForEachResult(const RE::NiPointer<RE::TESObjectREFR>&)>& callback);
}
