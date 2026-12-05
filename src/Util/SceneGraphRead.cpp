#include "Util/SceneGraphRead.h"

#include <excpt.h>

#include <cstring>
#include <limits>

namespace SuitProtocol::Util::GraphRead
{
    namespace
    {
        bool ValidRange(std::uintptr_t address, std::size_t size) noexcept
        {
            return address != 0 &&
                address <= (std::numeric_limits<std::uintptr_t>::max)() - (size - 1);
        }

        // POD only: never unwind C++ ownership through an SEH region.
        template <class T>
        bool Read(std::uintptr_t address, T& out) noexcept
        {
            if (!ValidRange(address, sizeof(T))) return false;
            T value{};
            __try {
                std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(T));
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
            out = value;
            return true;
        }
    }

    bool U16(std::uintptr_t address, std::uint16_t& out) noexcept
    {
        return Read(address, out);
    }

    bool U32(std::uintptr_t address, std::uint32_t& out) noexcept
    {
        return Read(address, out);
    }

    bool Pointer(std::uintptr_t address, std::uintptr_t& out) noexcept
    {
        return Read(address, out);
    }
}
