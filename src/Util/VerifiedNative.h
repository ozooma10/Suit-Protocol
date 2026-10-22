#pragma once

#include "Util/ModuleImage.h"
#include <cstring>
#include <initializer_list>

namespace Util
{
    // Cache the result at each call site. Fingerprints are startup checks,
    // never scene-graph hot-path reads. An empty prefix verifies only mapping
    // and readability (e.g. a vtable with a separately checked consumer).
    inline bool VerifiedNative(const char* label, std::uintptr_t address,
        std::uintptr_t rva, std::initializer_list<std::uint8_t> bytes = {})
    {
        const auto base = GetStarfieldBase();
        const bool ready = base && address == base + rva &&
            IsReadableRange(address, bytes.size() ? bytes.size() : 1) &&
            (bytes.size() == 0 || std::memcmp(reinterpret_cast<const void*>(address), bytes.begin(), bytes.size()) == 0);
        REX::INFO("[Native] {} {}", label, ready ? "verified" : "REJECTED");
        return ready;
    }
}
