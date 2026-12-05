#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace SuitProtocol::Util
{
    // Allocation-free identities for one bounded graph snapshot. No retained
    // pointers or assumptions about object lifetime survive the snapshot.
    template <std::size_t Capacity>
    class BoundedPointerSet
    {
        static_assert(Capacity && (Capacity & (Capacity - 1)) == 0);
    public:
        bool Insert(std::uintptr_t pointer)
        {
            if (!pointer) return false;
            auto slot = ((pointer >> 4) ^ (pointer >> 14)) & (Capacity - 1);
            for (std::size_t probe = 0; probe < Capacity; ++probe) {
                auto& entry = m_entries[slot];
                if (entry == pointer) return false;
                if (!entry) { entry = pointer; return true; }
                slot = (slot + 1) & (Capacity - 1);
            }
            return false;
        }
    private:
        std::array<std::uintptr_t, Capacity> m_entries{};
    };
}
