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

    struct SkyWindSample
    {
        float speed{};
        float directionRad{};
        float turbulence{};
    };

    // Verified Starfield 1.16.244 RE::Sky exterior wind field offsets.
    // Note: RE/S/Sky.h declares windSpeed at 0xEC4 (-0x10 stale on 1.16.244).
    inline constexpr std::uintptr_t kSkyWindSpeedOffset116244 = 0xED4;
    inline constexpr std::uintptr_t kSkyWindDirectionOffset116244 = 0xED8;
    inline constexpr std::uintptr_t kSkyWindTurbulenceOffset116244 = 0xEDC;

    // SEH-guarded read of Sky exterior wind floats. Returns false and leaves outSample untouched on null/fault.
    bool ReadSkyWind(std::uintptr_t skyAddress, std::uintptr_t speedOffset, std::uintptr_t directionOffset,
        std::uintptr_t turbulenceOffset, SkyWindSample& outSample) noexcept;
}
