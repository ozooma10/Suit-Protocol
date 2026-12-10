#include "Integration/ControllerHaptics.h"
#include "Profiling/Profile.h"

#include "RE/B/BSInputDeviceManager.h"

#include <excpt.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace SuitProtocol::ControllerHaptics
{
    namespace
    {
        // Verified 1.16.244 AddControllerRumble(bool isLeftMotor, float strength, float durationSeconds)
        // AddrLib 124243, RVA 0x22F9AF0.
        constexpr REL::ID kAddControllerRumbleID{ 124243 };
        constexpr std::array<std::uint8_t, 14> kAddControllerRumblePrologue{
            0x48, 0x89, 0x5C, 0x24, 0x10, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x60
        };

        using AddControllerRumbleFn = void (*)(bool isLeftMotor, float strength, float durationSeconds);

        static_assert(offsetof(RE::BSInputDeviceManager, unk60) == 0x60);

        struct RumbleApi
        {
            AddControllerRumbleFn fn{};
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

        bool ReadActiveDeviceByteSEH(const RE::BSInputDeviceManager* manager, std::uint8_t& outByte) noexcept
        {
            outByte = 0xFFu;
            if (!manager) return false;
            __try {
                const auto* base = reinterpret_cast<const std::uint8_t*>(manager);
                outByte = base[0x60];
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }

        bool InvokeRumbleSEH(AddControllerRumbleFn fn, bool isLeftMotor, float strength, float durationSeconds) noexcept
        {
            if (!fn) return false;
            __try {
                fn(isLeftMotor, strength, durationSeconds);
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }

        RumbleApi& ResolveApi() noexcept
        {
            static RumbleApi api{};
            if (api.checked) return api;
            api.checked = true;

            std::uintptr_t addr = 0;
            try {
                addr = REL::Relocation<std::uintptr_t>{ kAddControllerRumbleID }.address();
            } catch (...) {
                REX::WARN("[Haptics] AddControllerRumble (ID {}) unavailable; controller haptics disabled", kAddControllerRumbleID.id());
                return api;
            }

            if (!VerifyPrologueSEH(addr, kAddControllerRumblePrologue.data(), kAddControllerRumblePrologue.size())) {
                REX::WARN("[Haptics] AddControllerRumble prologue mismatch at {:#x}; controller haptics disabled", addr);
                return api;
            }

            api.fn = reinterpret_cast<AddControllerRumbleFn>(addr);
            api.available = true;
            REX::INFO("[Haptics] native AddControllerRumble verified at {:#x}", addr);
            return api;
        }
    } // namespace

    bool IsAvailable() noexcept
    {
        return ResolveApi().available;
    }

    bool IsGamepadActive() noexcept
    {
        auto* manager = RE::BSInputDeviceManager::GetSingleton();
        std::uint8_t activeDevice = 0xFFu;
        if (!ReadActiveDeviceByteSEH(manager, activeDevice)) return false;
        // Verified 1.16.244: byte at BSInputDeviceManager+0x60 <= 1 means gamepad active; > 1 means M&K.
        return activeDevice <= 1u;
    }

    bool TriggerPlayerPulse(HapticPulse pulse) noexcept
    {
        SP_PROFILE_SCOPE("Audio.HapticsPulse");
        const auto safe = SanitizeHapticPulse(pulse);
        if (safe.durationSeconds <= 0.0F || (safe.leftStrength <= 0.0F && safe.rightStrength <= 0.0F)) {
            return false;
        }
        if (!IsGamepadActive()) return false;

        auto& api = ResolveApi();
        if (!api.available || !api.fn) return false;

        bool ok = true;
        if (safe.leftStrength > 0.0F) {
            ok = InvokeRumbleSEH(api.fn, true, safe.leftStrength, safe.durationSeconds) && ok;
        }
        if (ok && safe.rightStrength > 0.0F) {
            ok = InvokeRumbleSEH(api.fn, false, safe.rightStrength, safe.durationSeconds) && ok;
        }
        if (!ok) {
            api.available = false;
            api.fn = nullptr;
            REX::WARN("[Haptics] AddControllerRumble faulted; controller haptics disabled");
            return false;
        }
        return true;
    }

    bool TriggerPlayerCue(HapticCue cue) noexcept
    {
        const auto pulse = HapticPatternFor(cue);
        if (!TriggerPlayerPulse(pulse)) return false;
        REX::DEBUG("[Haptics] {} (L={:.2f} R={:.2f} dur={:.3f}s)",
            HapticCueName(cue), pulse.leftStrength, pulse.rightStrength, pulse.durationSeconds);
        return true;
    }
} // namespace SuitProtocol::ControllerHaptics
