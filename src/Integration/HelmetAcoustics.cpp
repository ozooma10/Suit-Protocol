#include "Integration/HelmetAcoustics.h"
#include "Profiling/Profile.h"

#include <excpt.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

namespace SuitProtocol::HelmetAcoustics
{
    namespace
    {
        // Verified Starfield 1.16.244 Wwise IDs wired directly into Init.bnk:
        constexpr std::uint32_t kStatePlayerHelmetGroup = 2035344207u; // 0x795163CF ("State_PlayerHelmet")
        constexpr std::uint32_t kStatePlayerHelmetOn = 1651971902u;    // 0x62761D7E ("On")
        constexpr std::uint32_t kStatePlayerHelmetOff = 930712164u;    // 0x37799A64 ("Off")
        constexpr std::uint32_t kAkSuccess = 1u;

        // Verified 1.16.244 AK::SoundEngine::SetState(AkStateGroupID, AkStateID)
        // AddrLib 150424, RVA 0x2CD6E50.
        constexpr REL::ID kAkSetStateID{ 150424 };
        constexpr std::array<std::uint8_t, 14> kAkSetStatePrologue{
            0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x8B, 0xFA, 0x8B, 0xD9
        };

        using AkSetStateFn = std::uint32_t (*)(std::uint32_t stateGroupID, std::uint32_t stateID);

        struct SetStateApi
        {
            AkSetStateFn fn{};
            bool checked{};
            bool available{};
        };

        // POD-only SEH helpers: never unwind C++ objects across __try/__except.
        bool VerifyPrologueSEH(std::uintptr_t address, const std::uint8_t* expected, std::size_t length) noexcept
        {
            if (!address || !expected || !length) return false;
            __try {
                return std::memcmp(reinterpret_cast<const void*>(address), expected, length) == 0;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }

        bool InvokeSetStateSEH(AkSetStateFn fn, std::uint32_t groupID, std::uint32_t stateID, std::uint32_t& outResult) noexcept
        {
            outResult = 0;
            if (!fn) return false;
            __try {
                outResult = fn(groupID, stateID);
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }

        SetStateApi& ResolveApi() noexcept
        {
            static SetStateApi api{};
            if (api.checked) return api;
            api.checked = true;

            std::uintptr_t addr = 0;
            try {
                addr = REL::Relocation<std::uintptr_t>{ kAkSetStateID }.address();
            } catch (...) {
                REX::WARN("[Acoustics] AK::SoundEngine::SetState (ID {}) unavailable; helmet acoustic shift disabled", kAkSetStateID.id());
                return api;
            }

            if (!VerifyPrologueSEH(addr, kAkSetStatePrologue.data(), kAkSetStatePrologue.size())) {
                REX::WARN("[Acoustics] AK::SoundEngine::SetState prologue mismatch at {:#x}; helmet acoustic shift disabled", addr);
                return api;
            }

            api.fn = reinterpret_cast<AkSetStateFn>(addr);
            api.available = true;
            REX::INFO("[Acoustics] Wwise State_PlayerHelmet hook verified at {:#x}", addr);
            return api;
        }

        std::optional<bool> g_lastAppliedSealed;
    } // namespace

    bool IsAvailable() noexcept
    {
        return ResolveApi().available;
    }

    void ResetCachedState() noexcept
    {
        g_lastAppliedSealed.reset();
    }

    bool SetPlayerHelmetAcousticState(bool sealed, bool force) noexcept
    {
        if (!force && g_lastAppliedSealed.has_value() && *g_lastAppliedSealed == sealed) {
            return true;
        }

        auto& api = ResolveApi();
        if (!api.available || !api.fn) return false;
        SP_PROFILE_SCOPE("Audio.AcousticsSetState");

        const std::uint32_t stateID = sealed ? kStatePlayerHelmetOn : kStatePlayerHelmetOff;
        std::uint32_t result = 0;
        if (!InvokeSetStateSEH(api.fn, kStatePlayerHelmetGroup, stateID, result)) {
            api.available = false;
            api.fn = nullptr;
            g_lastAppliedSealed.reset();
            REX::WARN("[Acoustics] AK::SoundEngine::SetState faulted; helmet acoustic shift disabled");
            return false;
        }

        if (result != kAkSuccess) {
            REX::DEBUG("[Acoustics] State_PlayerHelmet -> {} returned AkResult={}", sealed ? "On" : "Off", result);
            return false;
        }

        const bool changed = !g_lastAppliedSealed.has_value() || *g_lastAppliedSealed != sealed;
        g_lastAppliedSealed = sealed;
        if (changed) {
            REX::DEBUG("[Acoustics] State_PlayerHelmet -> {}", sealed ? "On" : "Off");
        }
        return true;
    }
} // namespace SuitProtocol::HelmetAcoustics
