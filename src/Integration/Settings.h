#pragma once

namespace SuitProtocol::API
{
    // Process-lifetime subscription and native hotkeys, installed once at kPostLoad.
    // Settings and hotkeys queue gameplay work. Preview attachments belong to the menu tick.
    void InstallSettings();
}
