#include "Integration/ControllerHaptics.h"
#include "Profiling/Profile.h"

#include "RE/B/BSInputDeviceManager.h"

#include <cstdint>

namespace SuitProtocol::ControllerHaptics
{
    namespace
    {
        void AddControllerRumble(bool isLeftMotor, float strength, float durationSeconds)
        {
            using Rumble = void (*)(bool, float, float);
            static const REL::Relocation<Rumble> rumble{ REL::ID(124243) };
            rumble(isLeftMotor, strength, durationSeconds);
        }
    } // namespace

    bool IsGamepadActive() noexcept
    {
        const auto* manager = RE::BSInputDeviceManager::GetSingleton();
        // Low byte of +0x60: <= 1 means gamepad active; > 1 means M&K.
        return manager && static_cast<std::uint8_t>(manager->unk60) <= 1u;
    }

    bool TriggerPlayerPulse(HapticPulse pulse) noexcept
    {
        SP_PROFILE_SCOPE("Audio.HapticsPulse");
        const auto safe = SanitizeHapticPulse(pulse);
        if (safe.durationSeconds <= 0.0F || (safe.leftStrength <= 0.0F && safe.rightStrength <= 0.0F)) {
            return false;
        }
        if (!IsGamepadActive()) return false;

        if (safe.leftStrength > 0.0F) AddControllerRumble(true, safe.leftStrength, safe.durationSeconds);
        if (safe.rightStrength > 0.0F) AddControllerRumble(false, safe.rightStrength, safe.durationSeconds);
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
