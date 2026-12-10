#include "Util/SceneGraphRead.h"

#include <excpt.h>
#include <cstring>

namespace SuitProtocol::Util::GraphRead
{
    // POD only: never unwind C++ ownership through an SEH region.
    CacheEntryResult ActorValueCacheEntry(std::uintptr_t process, std::uintptr_t cacheOffset,
        std::uintptr_t entriesOffset, std::uintptr_t entryOffset, std::uintptr_t valueOffset,
        std::uintptr_t dirtyOffset, std::uint32_t& outValueBits, std::uint32_t& outDirty) noexcept
    {
        if (!process) return CacheEntryResult::Empty;
        std::uintptr_t cache{}, entries{};
        std::uint32_t bits{}, dirty{};
        __try {
            std::memcpy(&cache, reinterpret_cast<const void*>(process + cacheOffset), sizeof(cache));
            if (!cache) return CacheEntryResult::Empty;
            std::memcpy(&entries, reinterpret_cast<const void*>(cache + entriesOffset), sizeof(entries));
            if (!entries) return CacheEntryResult::Fault;
            const auto entry = entries + entryOffset;
            std::memcpy(&bits, reinterpret_cast<const void*>(entry + valueOffset), sizeof(bits));
            std::memcpy(&dirty, reinterpret_cast<const void*>(entry + dirtyOffset), sizeof(dirty));
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return CacheEntryResult::Fault;
        }
        outValueBits = bits;
        outDirty = dirty;
        return CacheEntryResult::Ok;
    }

    bool ReadSkyWind(std::uintptr_t skyAddress, std::uintptr_t speedOffset, std::uintptr_t directionOffset,
        std::uintptr_t turbulenceOffset, SkyWindSample& outSample) noexcept
    {
        if (!skyAddress) return false;
        SkyWindSample sample{};
        __try {
            std::memcpy(&sample.speed, reinterpret_cast<const void*>(skyAddress + speedOffset), sizeof(sample.speed));
            std::memcpy(&sample.directionRad, reinterpret_cast<const void*>(skyAddress + directionOffset), sizeof(sample.directionRad));
            std::memcpy(&sample.turbulence, reinterpret_cast<const void*>(skyAddress + turbulenceOffset), sizeof(sample.turbulence));
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
        outSample = sample;
        return true;
    }
}
