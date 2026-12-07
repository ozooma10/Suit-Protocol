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

        bool SafeAdd(std::uintptr_t base, std::uintptr_t offset, std::uintptr_t& out) noexcept
        {
            if (offset > (std::numeric_limits<std::uintptr_t>::max)() - base) return false;
            out = base + offset;
            return true;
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

    bool U32(std::uintptr_t address, std::uint32_t& out) noexcept
    {
        return Read(address, out);
    }

    bool Pointer(std::uintptr_t address, std::uintptr_t& out) noexcept
    {
        return Read(address, out);
    }

    CacheEntryResult ActorValueCacheEntry(std::uintptr_t process, std::uintptr_t cacheOffset,
        std::uintptr_t entriesOffset, std::uintptr_t entryOffset, std::uintptr_t valueOffset,
        std::uintptr_t dirtyOffset, std::uint32_t& outValueBits, std::uint32_t& outDirty) noexcept
    {
        if (!process) return CacheEntryResult::Empty;
        std::uintptr_t cacheAddr{};
        if (!SafeAdd(process, cacheOffset, cacheAddr) || !ValidRange(cacheAddr, sizeof(std::uintptr_t))) {
            return CacheEntryResult::Fault;
        }
        std::uintptr_t cache{}, entries{}, entriesAddr{}, entryAddr{}, valueAddr{}, dirtyAddr{};
        std::uint32_t bits{}, dirty{};
        __try {
            std::memcpy(&cache, reinterpret_cast<const void*>(cacheAddr), sizeof(cache));
            if (!cache) return CacheEntryResult::Empty;
            if (!SafeAdd(cache, entriesOffset, entriesAddr) || !ValidRange(entriesAddr, sizeof(entries))) {
                return CacheEntryResult::Fault;
            }
            std::memcpy(&entries, reinterpret_cast<const void*>(entriesAddr), sizeof(entries));
            if (!entries) return CacheEntryResult::Fault;
            if (!SafeAdd(entries, entryOffset, entryAddr) ||
                !SafeAdd(entryAddr, valueOffset, valueAddr) || !ValidRange(valueAddr, sizeof(bits)) ||
                !SafeAdd(entryAddr, dirtyOffset, dirtyAddr) || !ValidRange(dirtyAddr, sizeof(dirty))) {
                return CacheEntryResult::Fault;
            }
            std::memcpy(&bits, reinterpret_cast<const void*>(valueAddr), sizeof(bits));
            std::memcpy(&dirty, reinterpret_cast<const void*>(dirtyAddr), sizeof(dirty));
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return CacheEntryResult::Fault;
        }
        outValueBits = bits;
        outDirty = dirty;
        return CacheEntryResult::Ok;
    }
}
