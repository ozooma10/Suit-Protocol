#pragma once

namespace SuitProtocol::HelmetAcoustics
{
    // Toggles vanilla Starfield's Wwise State_PlayerHelmet ("On" when visually sealed,
    // "Off" when visually unsealed/carried/stowed/unequipped) through
    // AK::SoundEngine::SetState (AddrLib 150424). Idempotent unless force=true.
    bool SetPlayerHelmetAcousticState(bool sealed, bool force = false) noexcept;

    // Clears the cached acoustic state so the next sync re-asserts cleanly after
    // world replacement, save load, or helmet equipment changes.
    void ResetCachedState() noexcept;
} // namespace SuitProtocol::HelmetAcoustics
