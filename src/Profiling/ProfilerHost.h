#pragma once

// Engine host side of the development-only deep profiler (docs/PROFILING.md):
// manages the profiles directory, command.json / status.json IPC, automatic dumps, and
// [Profile] log summaries. Every macro compiles to nothing unless SUIT_PROTOCOL_PROFILING=1.

#if defined(SUIT_PROTOCOL_PROFILING) && SUIT_PROTOCOL_PROFILING

#include <string_view>

namespace SuitProtocol::Profiling::Host
{
    // Call during SFSE_PLUGIN_LOAD: starts stats capture so boot & grip compile are included.
    void Initialize(std::string_view a_gameVersion);

    // Call once per frame from RuntimeService::Tick: polls command.json roughly once per second.
    void Poll() noexcept;

    // Optional auto-dump triggers (coalesced; serialized off the game thread).
    void OnSceneEnd(std::string_view a_label) noexcept;
    void OnWorldReset(std::string_view a_reason) noexcept;
}

#define SP_PROFILE_HOST_INIT(a_gameVersion) ::SuitProtocol::Profiling::Host::Initialize(a_gameVersion)
#define SP_PROFILE_HOST_POLL() ::SuitProtocol::Profiling::Host::Poll()
#define SP_PROFILE_HOST_SCENE_END(a_label) ::SuitProtocol::Profiling::Host::OnSceneEnd(a_label)
#define SP_PROFILE_HOST_WORLD_RESET(a_reason) ::SuitProtocol::Profiling::Host::OnWorldReset(a_reason)

#else

#define SP_PROFILE_HOST_INIT(a_gameVersion) ((void)0)
#define SP_PROFILE_HOST_POLL() ((void)0)
#define SP_PROFILE_HOST_SCENE_END(a_label) ((void)0)
#define SP_PROFILE_HOST_WORLD_RESET(a_reason) ((void)0)

#endif
