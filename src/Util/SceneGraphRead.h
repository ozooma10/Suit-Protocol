#pragma once

#include <cstddef>
#include <cstdint>

namespace SuitProtocol::Util::GraphRead
{
    // SEH-guarded reads for the one engine structure another thread is known
    // to rebuild under the frame drain: the actor-value cache. A failed read
    // leaves the output untouched.
    bool U32(std::uintptr_t address, std::uint32_t& out) noexcept;
    bool Pointer(std::uintptr_t address, std::uintptr_t& out) noexcept;
}
