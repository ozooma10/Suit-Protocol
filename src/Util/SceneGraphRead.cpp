#include "Util/SceneGraphRead.h"

#include <Windows.h>

#include <cstring>
#include <limits>

namespace OSF::RE::GraphRead
{
    namespace
    {
        bool ValidRange(std::uintptr_t a_address, std::size_t a_size) noexcept
        {
            return a_address != 0 && a_size != 0 && a_size <= kMaxRange &&
                a_address <= (std::numeric_limits<std::uintptr_t>::max)() - (a_size - 1);
        }

        // POD only: never unwind C++ ownership through an SEH region.
        template <class T>
        bool Read(std::uintptr_t a_address, T& a_out) noexcept
        {
            if (!ValidRange(a_address, sizeof(T))) return false;
            T value{};
            __try {
                std::memcpy(&value, reinterpret_cast<const void*>(a_address), sizeof(T));
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
            a_out = value;
            return true;
        }
    }

    bool U16(std::uintptr_t a_address, std::uint16_t& a_out) noexcept
    {
        return Read(a_address, a_out);
    }

    bool U32(std::uintptr_t a_address, std::uint32_t& a_out) noexcept
    {
        return Read(a_address, a_out);
    }

    bool Pointer(std::uintptr_t a_address, std::uintptr_t& a_out) noexcept
    {
        return Read(a_address, a_out);
    }

    bool ReadableRange(std::uintptr_t a_address, std::size_t a_size) noexcept
    {
        if (!ValidRange(a_address, a_size)) return false;
        __try {
            const auto* bytes = reinterpret_cast<const volatile unsigned char*>(a_address);
            for (std::size_t i = 0; i < a_size; ++i) {
                // Volatile keeps the probe, even though the value is discarded.
                (void)bytes[i];
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
        return true;
    }
}
