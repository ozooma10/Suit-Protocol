#pragma once

#include <cstddef>
#include <cstdint>

namespace OSF::RE::GraphRead
{
    // For retained scene objects/forms in the permitted engine frame drain.
    // SEH guards the actual read; no per-field VirtualQuery and no cached page
    // permissions that could outlive a graph. This does not establish lifetime,
    // type, topology, or thread safety: the scene-graph wrappers still own those
    // checks. A failed scalar read leaves the output untouched.
    [[nodiscard]] bool U16(std::uintptr_t a_address, std::uint16_t& a_out) noexcept;
    [[nodiscard]] bool U32(std::uintptr_t a_address, std::uint32_t& a_out) noexcept;
    [[nodiscard]] bool Pointer(std::uintptr_t a_address, std::uintptr_t& a_out) noexcept;

    // Probe every byte, including any inaccessible interior page. The bound
    // covers the entire verified u16-sized child array without unbounded work.
    inline constexpr std::size_t kMaxRange = 0xFFFF * sizeof(std::uintptr_t);
    [[nodiscard]] bool ReadableRange(std::uintptr_t a_address, std::size_t a_size) noexcept;
}
