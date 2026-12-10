#include "Integration/HelmetAcoustics.h"
#include "Profiling/Profile.h"

#include <cstdint>
#include <optional>

namespace SuitProtocol::HelmetAcoustics
{
    namespace
    {
        // Verified Starfield 1.16.244 Wwise IDs wired directly into Init.bnk:
        constexpr std::uint32_t kStatePlayerHelmetGroup = 2035344207u; // 0x795163CF ("State_PlayerHelmet")
        constexpr std::uint32_t kStatePlayerHelmetOn = 1651971902u;    // 0x62761D7E ("On")
        constexpr std::uint32_t kStatePlayerHelmetOff = 930712164u;    // 0x37799A64 ("Off")
        constexpr std::uint32_t kAkSuccess = 1u;

        // AK::SoundEngine::SetState(AkStateGroupID, AkStateID)
        std::uint32_t AkSetState(std::uint32_t stateGroupID, std::uint32_t stateID)
        {
            using SetState = std::uint32_t (*)(std::uint32_t, std::uint32_t);
            static const REL::Relocation<SetState> setState{ REL::ID(150424) };
            return setState(stateGroupID, stateID);
        }

        std::optional<bool> g_lastAppliedSealed;
    } // namespace

    void ResetCachedState() noexcept
    {
        g_lastAppliedSealed.reset();
    }

    bool SetPlayerHelmetAcousticState(bool sealed, bool force) noexcept
    {
        if (!force && g_lastAppliedSealed.has_value() && *g_lastAppliedSealed == sealed) {
            return true;
        }

        SP_PROFILE_SCOPE("Audio.AcousticsSetState");

        const std::uint32_t stateID = sealed ? kStatePlayerHelmetOn : kStatePlayerHelmetOff;
        const std::uint32_t result = AkSetState(kStatePlayerHelmetGroup, stateID);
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
