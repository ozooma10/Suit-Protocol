#pragma once

#include <cstdint>

namespace SuitProtocol::Util::GraphRead
{
    // SEH-guarded read for the one engine structure another thread is known
    // to rebuild under the frame drain: the actor-value cache. A failed read
    // leaves the outputs untouched.
    enum class CacheEntryResult : std::uint8_t { Ok, Empty, Fault };

    CacheEntryResult ActorValueCacheEntry(std::uintptr_t process, std::uintptr_t cacheOffset,
        std::uintptr_t entriesOffset, std::uintptr_t entryOffset, std::uintptr_t valueOffset,
        std::uintptr_t dirtyOffset, std::uint32_t& outValueBits, std::uint32_t& outDirty) noexcept;
}
