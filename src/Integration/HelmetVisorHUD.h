#pragma once

namespace SuitProtocol::HelmetVisorHUD
{
    // Pushes player helmet visibility state to Scaleform HUD menus ("HUDMenu",
    // "MonocleMenu") that expose OnSuitProtocolHelmetState(equipped:Boolean, sealed:Boolean).
    // No-op when a menu is closed or does not define the callback.
    void SyncPlayerHelmetState(bool equipped, bool sealed, bool force = false) noexcept;

    // Called from UI's MenuOpenCloseEvent sink when HUDMenu or MonocleMenu
    // opens or closes (lock-free).
    void NotifyMenuOpenClose(bool isHUDMenu, bool opening) noexcept;

    // Seeds initial open-state hints from RE::UI once the MenuOpenCloseEvent sink
    // is installed or resynced (lock-free).
    void SeedMenuOpenState(bool hudOpen, bool monocleOpen) noexcept;

    // Resets cached per-menu delivery state across world resets and loads.
    void ResetCachedState() noexcept;
} // namespace SuitProtocol::HelmetVisorHUD
