#include "Integration/HeadlampControl.h"
#include "Integration/StarfieldRuntime.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <span>

namespace SuitProtocol::HeadlampControl
{
    namespace
    {
        bool VerifyPrologue(std::uintptr_t address, std::span<const std::uint8_t> expected) noexcept
        {
            if (!address) return false;
            const auto* bytes = reinterpret_cast<const std::uint8_t*>(address);
            return std::memcmp(bytes, expected.data(), expected.size()) == 0;
        }

        template <class T>
        T LoadUnaligned(std::uintptr_t address) noexcept
        {
            T value{};
            std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(T));
            return value;
        }

        struct NativeHeadlampApi
        {
            using PlayerToggleFn = void (*)(RE::PlayerCharacter*);
            using ActorSetLightFn = void (*)(RE::Actor*, bool);

            std::uint8_t* playerFlashlightOn{};
            PlayerToggleFn playerToggle{};
            bool playerChecked{};
            bool playerAvailable{};

            std::uintptr_t actorSetLightAddr{};
            ActorSetLightFn actorSetLight{};
            bool companionChecked{};
            bool companionAvailable{};
        };

        NativeHeadlampApi& Api() noexcept
        {
            static NativeHeadlampApi api{};
            return api;
        }

        bool EnsurePlayerApi() noexcept
        {
            auto& api = Api();
            if (api.playerChecked) return api.playerAvailable;
            api.playerChecked = true;

            // Runtime-proven on Starfield 1.16.244:
            //   g_PlayerFlashlightOn            = AddrLib 897022 (RVA 0x5ED40C7)
            //   PlayerCharacter::ToggleFlashlight = AddrLib 102919 (RVA 0x1A65C50)
            const std::uintptr_t stateAddr = REL::Relocation<std::uintptr_t>{ REL::ID(897022) }.address();
            const std::uintptr_t toggleAddr = REL::Relocation<std::uintptr_t>{ REL::ID(102919) }.address();
            constexpr std::array<std::uint8_t, 12> kTogglePrologue{
                0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xD9, 0x0F, 0xB6, 0x05
            };
            if (!stateAddr || !VerifyPrologue(toggleAddr, kTogglePrologue)) {
                REX::WARN("[Headlamp] player flashlight prologue mismatch (state={:#x}, toggle={:#x}); player headlamp continuity disabled",
                    stateAddr, toggleAddr);
                return false;
            }
            // Cross-verify the RIP-relative `movzx eax, byte ptr [rip+disp32]` operand at +12 resolves to 897022.
            const auto disp = LoadUnaligned<std::int32_t>(toggleAddr + 12);
            const auto referencedState = static_cast<std::uintptr_t>(
                static_cast<std::intptr_t>(toggleAddr + 16) + static_cast<std::intptr_t>(disp));
            if (referencedState != stateAddr) {
                REX::WARN("[Headlamp] player flashlight global target mismatch (expected={:#x}, got={:#x}); player headlamp continuity disabled",
                    stateAddr, referencedState);
                return false;
            }

            api.playerFlashlightOn = reinterpret_cast<std::uint8_t*>(stateAddr);
            api.playerToggle = reinterpret_cast<NativeHeadlampApi::PlayerToggleFn>(toggleAddr);
            api.playerAvailable = true;
            REX::INFO("[Headlamp] verified player headlamp API (state={:#x}, toggle={:#x})", stateAddr, toggleAddr);
            return true;
        }

        bool EnsureCompanionApi() noexcept
        {
            auto& api = Api();
            if (api.companionChecked) return api.companionAvailable;
            api.companionChecked = true;

            // Static-verified on Starfield 1.16.244:
            //   Actor::SetHelmetLight (vtable slot 0x76) = AddrLib 101156 (RVA 0x194A010)
            const std::uintptr_t setLightAddr = REL::Relocation<std::uintptr_t>{ REL::ID(101156) }.address();
            constexpr std::array<std::uint8_t, 13> kSetLightPrologue{
                0x48, 0x89, 0x5C, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x0F, 0xB6, 0xFA
            };
            if (!VerifyPrologue(setLightAddr, kSetLightPrologue)) {
                REX::WARN("[Headlamp] companion SetHelmetLight prologue mismatch (addr={:#x}); companion headlamp continuity disabled",
                    setLightAddr);
                return false;
            }

            api.actorSetLightAddr = setLightAddr;
            api.actorSetLight = reinterpret_cast<NativeHeadlampApi::ActorSetLightFn>(setLightAddr);
            api.companionAvailable = true;
            REX::INFO("[Headlamp] verified companion headlamp API (slot 0x76={:#x})", setLightAddr);
            return true;
        }

        bool VerifyCompanionVtableSlot(RE::Actor* actor) noexcept
        {
            const auto& api = Api();
            if (!actor || !api.companionAvailable) return false;
            const auto* vtbl = *reinterpret_cast<const std::uintptr_t* const*>(actor);
            if (!vtbl || vtbl[0x76] != api.actorSetLightAddr) {
                static bool warned{};
                if (!std::exchange(warned, true)) {
                    REX::WARN("[Headlamp] companion {:08X} vtable[0x76] ({:#x}) != SetHelmetLight ({:#x}); skipping",
                        actor->formID, vtbl ? vtbl[0x76] : 0ULL, api.actorSetLightAddr);
                }
                return false;
            }
            return true;
        }
    } // namespace

    std::optional<bool> ReadHeadlampOn(RE::Actor* actor, bool isPlayer) noexcept
    {
        if (!actor || EngineMutationBlocked()) return std::nullopt;
        if (isPlayer) {
            if (!EnsurePlayerApi()) return std::nullopt;
            return *Api().playerFlashlightOn != 0;
        }
        static const RE::BSFixedString kHelmetLightVar{ "bHelmetLightIsOn" };
        bool isOn = false;
        if (!actor->GetGraphVariableImplBool(kHelmetLightVar, isOn)) return std::nullopt;
        return isOn;
    }

    bool SetHeadlampOn(RE::Actor* actor, bool isPlayer, bool on) noexcept
    {
        if (!actor || EngineMutationBlocked()) return false;
        if (isPlayer) {
            if (!EnsurePlayerApi()) return false;
            auto* player = RE::PlayerCharacter::GetSingleton();
            if (!player || player != actor) return false;
            const bool currentlyOn = (*Api().playerFlashlightOn != 0);
            if (currentlyOn != on) {
                Api().playerToggle(player);
                REX::DEBUG("[Headlamp] player headlamp -> {}", on ? "ON" : "OFF");
            }
            return (*Api().playerFlashlightOn != 0) == on;
        }

        if (!EnsureCompanionApi() || !VerifyCompanionVtableSlot(actor)) return false;
        const auto current = ReadHeadlampOn(actor, false);
        if (current && *current == on) return true;
        Api().actorSetLight(actor, on);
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
