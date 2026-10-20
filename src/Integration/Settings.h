#pragma once

namespace SuitProtocol::API
{
    // Process-lifetime subscription and native hotkeys, installed once at kPostLoad.
    // Callbacks only copy values or enqueue commands; engine work runs in Animation's frame queue.
    void InstallSettings();
}
