#pragma once

#include <Windows.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace Util
{
    inline std::uintptr_t GetStarfieldBase() noexcept
    {
        return reinterpret_cast<std::uintptr_t>(::GetModuleHandleA("Starfield.exe"));
    }

    // Image-relative address for logs; 0 outside the image.
    inline std::uintptr_t ToRva(std::uintptr_t address) noexcept
    {
        const auto base = GetStarfieldBase();
        return base && address >= base ? address - base : 0;
    }

    // Committed, accessible memory. Startup fingerprints only: VirtualQuery is
    // too slow for per-frame scene-graph reads, which use GraphRead instead.
    inline bool IsReadableRange(std::uintptr_t address, std::size_t size)
    {
        if (!address || !size) return false;
        for (auto cursor = address, end = address + size; cursor < end;) {
            MEMORY_BASIC_INFORMATION info{};
            if (!::VirtualQuery(reinterpret_cast<LPCVOID>(cursor), &info, sizeof(info)) || info.State != MEM_COMMIT) return false;
            if ((info.Protect & PAGE_GUARD) || (info.Protect & 0xFF) == PAGE_NOACCESS) return false;
            const auto regionEnd = reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
            if (regionEnd <= cursor) return false;
            cursor = (std::min)(end, regionEnd);
        }
        return true;
    }
}
