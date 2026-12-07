#pragma once

#include <cstddef>
#include <cstdint>

namespace SuitProtocol::Util::GraphRead
{
    // SEH-guarded reads for the one engine structure another thread is known
    // to rebuild under the frame drain: the actor-value cache. A failed read
    // leaves the output untouched.
    enum class CacheEntryResult : std::uint8_t { Ok, Empty, Fault };

    bool U32(std::uintptr_t address, std::uint32_t& out) noexcept;
    bool Pointer(std::uintptr_t address, std::uintptr_t& out) noexcept;
    CacheEntryResult ActorValueCacheEntry(std::uintptr_t process, std::uintptr_t cacheOffset,
        std::uintptr_t entriesOffset, std::uintptr_t entryOffset, std::uintptr_t valueOffset,
        std::uintptr_t dirtyOffset, std::uint32_t& outValueBits, std::uint32_t& outDirty) noexcept;
}
