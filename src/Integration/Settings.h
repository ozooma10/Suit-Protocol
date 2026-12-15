#pragma once
#include "Core/LiveSettings.h"

namespace SuitProtocol::API
{
    // Process-lifetime subscription and native hotkeys, installed once at kPostLoad.
    // Settings and hotkeys queue gameplay work. Preview attachments belong to the menu tick.
    void InstallSettings();
    void OnSettingsMenu(bool opening) noexcept;
    bool TakeThumbnailRebuild() noexcept;
    LiveSettings CurrentSettings();
    bool UseJapaneseLabels();
    void NotifyFitSaved();
}
