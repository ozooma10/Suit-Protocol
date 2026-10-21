#include "Integration/CompanionApparel.h"

#include "Integration/StarfieldRuntime.h"
#include "Util/ModuleImage.h"
#include "Util/SceneGraphRead.h"

namespace SuitProtocol
{
    bool RefreshCompanionApparel(RE::Actor& actor)
    {
        namespace Read = OSF::RE::GraphRead;
        // 1.16.244's native callers compute the five apparel visibility bits,
        // store them in MiddleHighProcessData +0x570, then apply them to the
        // actor's worn objects. See docs/COMPANION_HELMET_HANDOFF.md.
        static const auto compute = REL::Relocation<std::uintptr_t>{ REL::ID(100538) }.address();
        static const auto apply = REL::Relocation<std::uintptr_t>{ REL::ID(100540) }.address();
        static const bool supported = [] {
            const auto base = Util::GetStarfieldBase();
            constexpr std::array<std::uint8_t, 16> computePrefix{
                0x48,0x89,0x4C,0x24,0x08,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41 };
            constexpr std::array<std::uint8_t, 16> applyPrefix{
                0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x56,0x41,0x57,0x48,0x8B,0xEC,0x48,0x83 };
            const bool ready = base && compute == base + 0x18E5650 && apply == base + 0x18E6770 &&
                Util::IsReadableRange(compute, computePrefix.size()) && Util::IsReadableRange(apply, applyPrefix.size()) &&
                std::memcmp(reinterpret_cast<const void*>(compute), computePrefix.data(), computePrefix.size()) == 0 &&
                std::memcmp(reinterpret_cast<const void*>(apply), applyPrefix.data(), applyPrefix.size()) == 0;
            REX::INFO("[Apparel] native visibility refresh contract {}", ready ? "verified" : "REJECTED; using vanilla refresh");
            return ready;
        }();
        if (!supported) return true;
        if (EngineMutationBlocked()) return false;

        std::uintptr_t vtable{}, getter{}, process{}, middleHigh{};
        const auto address = reinterpret_cast<std::uintptr_t>(&actor);
        if (!Read::Pointer(address, vtable) || !Read::Pointer(vtable + 0x9A0, getter) || getter != compute) return true;
        if (!Read::Pointer(address + 0x228, process) || !process ||
            !Read::Pointer(process + 8, middleHigh) || !middleHigh) return false;
        const auto maskAddress = middleHigh + 0x570;
        std::uint32_t before{};
        if (!Read::U32(maskAddress, before)) return false;

        const auto mask = reinterpret_cast<std::uint32_t (*)(RE::Actor*)>(compute)(&actor);
        if (EngineMutationBlocked()) return false;
        // Only expedite the helmet/headwear handoff (bits 1 and 4). Leave full
        // outfit changes to vanilla: eagerly publishing their mask produced
        // missing suit geometry after load/rebind in the Sarah regression.
        constexpr std::uint32_t kHelmetAndHeadwear = 0x12;
        if (((before ^ mask) & ~kHelmetAndHeadwear) != 0) {
            REX::INFO("[Apparel {:08X}] outfit mask {:#x} -> {:#x} left to vanilla", actor.formID, before, mask);
            return true;
        }
        // The retained actor and its process belong to this frame drain. Recheck
        // process identity after native condition evaluation before the write.
        std::uintptr_t currentProcess{}, currentMiddleHigh{};
        if (!Read::Pointer(address + 0x228, currentProcess) || currentProcess != process ||
            !Read::Pointer(process + 8, currentMiddleHigh) || currentMiddleHigh != middleHigh) return false;
        *reinterpret_cast<std::uint32_t*>(maskAddress) = mask;
        if (EngineMutationBlocked()) return false;
        reinterpret_cast<void (*)(RE::Actor*)>(apply)(&actor);
        REX::INFO("[Apparel {:08X}] refreshed native visibility mask {:#x} -> {:#x}", actor.formID, before, mask);
        return true;
    }
}
