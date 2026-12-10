#include "Integration/HeadlampControl.h"
#include "Integration/StarfieldRuntime.h"

#include <cstdint>

namespace SuitProtocol::HeadlampControl
{
    namespace
    {
        bool PlayerFlashlightOn()
        {
            static const REL::Relocation<std::uint8_t*> flashlightOn{ REL::ID(897022) };
            return *flashlightOn != 0;
        }

        void TogglePlayerFlashlight(RE::PlayerCharacter* player)
        {
            using Toggle = void (*)(RE::PlayerCharacter*);
            static const REL::Relocation<Toggle> toggle{ REL::ID(102919) };
            toggle(player);
        }

        // Actor::SetHelmetLight (vtable slot 0x76)
        void SetHelmetLight(RE::Actor* actor, bool on)
        {
            using SetLight = void (*)(RE::Actor*, bool);
            static const REL::Relocation<SetLight> setLight{ REL::ID(101156) };
            setLight(actor, on);
        }
    } // namespace

    std::optional<bool> ReadHeadlampOn(RE::Actor* actor, bool isPlayer) noexcept
    {
        if (!actor || EngineMutationBlocked()) return std::nullopt;
        if (isPlayer) return PlayerFlashlightOn();
        static const RE::BSFixedString kHelmetLightVar{ "bHelmetLightIsOn" };
        bool isOn = false;
        if (!actor->GetGraphVariableImplBool(kHelmetLightVar, isOn)) return std::nullopt;
        return isOn;
    }

    bool SetHeadlampOn(RE::Actor* actor, bool isPlayer, bool on) noexcept
    {
        if (!actor || EngineMutationBlocked()) return false;
        if (isPlayer) {
            auto* player = RE::PlayerCharacter::GetSingleton();
            if (!player || player != actor) return false;
            if (PlayerFlashlightOn() != on) {
                TogglePlayerFlashlight(player);
                REX::DEBUG("[Headlamp] player headlamp -> {}", on ? "ON" : "OFF");
            }
            return PlayerFlashlightOn() == on;
        }

        const auto current = ReadHeadlampOn(actor, false);
        if (current && *current == on) return true;
        SetHelmetLight(actor, on);
        REX::DEBUG("[Headlamp] companion {:08X} headlamp -> {}", actor->formID, on ? "ON" : "OFF");
        return true;
    }

    bool SetFaceLightOn(RE::Actor* actor, bool on) noexcept
    {
        if (!actor || EngineMutationBlocked()) return false;
        static const RE::BSFixedString kFaceLightOn{ "FaceLightOn" };
        static const RE::BSFixedString kFaceLightOff{ "FaceLightOff" };
        const bool ok = actor->NotifyAnimationGraphImpl(on ? kFaceLightOn : kFaceLightOff, true);
        REX::DEBUG("[Headlamp] actor {:08X} visor {}", actor->formID, on ? "FaceLightOn" : "FaceLightOff");
        return ok;
    }

    ApplyResult ApplyCommand(RE::Actor* actor, bool isPlayer, const HeadlampCommand& command) noexcept
    {
        ApplyResult result{};
        if (!actor || !command.Any() || EngineMutationBlocked()) return result;

        if (command.setHeadlampOn) {
            const bool targetOn = *command.setHeadlampOn;
            result.headlampApplied = SetHeadlampOn(actor, isPlayer, targetOn);
            if (!targetOn && result.headlampApplied && isPlayer) {
                const auto after = ReadHeadlampOn(actor, true);
                result.confirmedOff = after.has_value() && !*after;
            }
        }
        if (command.setFaceLightOn) {
            (void)SetFaceLightOn(actor, *command.setFaceLightOn);
        }
        return result;
    }
}
