#include "Integration/DepartureAccess.h"
#include "Integration/ReferenceState.h"

namespace SuitProtocol::DepartureAccess
{
    std::optional<bool> Accessible(std::uint32_t cell, std::uint32_t door)
    {
        if (!ReferenceState::Verified()) {
            static bool logged{};
            if (!std::exchange(logged, true)) REX::WARN("[DepartureAccess] native door check unavailable; Papyrus remains in use");
            return std::nullopt;
        }
        auto* exit = RE::TESForm::LookupByID<RE::TESObjectREFR>(door);
        if (!exit || exit->IsDeleted() || exit->IsDisabled() || ReferenceState::IsLocked(*exit) ||
            ReferenceState::IsDoorInaccessible(*exit)) return false;

        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* source = exit->parentCell;
        if (!player || !source || source->formID != cell || player->parentCell != source) return false;
        // Door origins can sit inside the threshold or floor. The authored
        // interaction node keeps the ray on the door face, as in the script.
        static const RE::BSFixedString head{ "C_Head" }, lookAt{ "LookAtNode" };
        return ReferenceState::HasDirectLOS(*player, head, *exit, lookAt);
    }
}
