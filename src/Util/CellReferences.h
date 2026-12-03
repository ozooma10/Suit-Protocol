#pragma once

#include <cstdint>

namespace Util
{
    namespace detail
    {
        struct CellReferenceVisitor
        {
            using Visit = std::uint32_t (*)(CellReferenceVisitor*, const RE::NiPointer<RE::TESObjectREFR>*);
            const Visit* table;
            const void* callback;
        };
        bool WalkLoadedCellReferences(RE::TESObjectCELL* cell, CellReferenceVisitor& visitor);
    }

    // Callback runs synchronously under the engine's cell read lock. Do not
    // retain references or mutate the cell from it. False means unavailable.
    template <class Callback>
    bool ForEachLoadedCellReference(RE::TESObjectCELL* cell, const Callback& callback)
    {
        using Visitor = detail::CellReferenceVisitor;
        // Give the walker the concrete callback in slot 2 so a large cell
        // pays only the engine's single indirect call per reference.
        static constexpr Visitor::Visit table[]{ nullptr, nullptr,
            +[](Visitor* self, const RE::NiPointer<RE::TESObjectREFR>* ref) -> std::uint32_t {
                if (!ref || !*ref) return 1;
                const auto& visit = *static_cast<const Callback*>(self->callback);
                return static_cast<std::uint32_t>(visit(*ref));
            } };
        Visitor visitor{ table, &callback };
        return detail::WalkLoadedCellReferences(cell, visitor);
    }
}
