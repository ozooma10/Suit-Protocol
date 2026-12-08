#pragma once

#include <cstdint>

namespace SuitProtocol
{
    // Renderer foreign keys and the scene registration that consumes them can
    // become ready on different frames. Track registration per geometry handle.
    struct FadeGeometryBinding
    {
        std::uint32_t geometry{ 0x00FFFFFF };
        std::uint64_t originalKeys{};
        bool registered{};

        bool Apply(std::uint32_t handle, std::uint64_t keys, std::uint32_t model, auto&& setKeys, auto&& reregister)
        {
            if (handle != geometry) {
                geometry = handle;
                registered = false;
            }
            if (static_cast<std::uint32_t>(keys) != model) {
                originalKeys = keys;
                registered = false;
                if (!setKeys((keys & 0xFFFFFFFF00000000ULL) | model)) return false;
            }
            if (!registered) registered = reregister();
            return registered;
        }
    };

    enum class FadeCleanup { Wait, Restore, Discard };

    inline FadeCleanup ChooseFadeCleanup(bool retiredWorld, bool loading, const void* retainedRoot, const void* currentRoot)
    {
        if (retiredWorld || !retainedRoot) return FadeCleanup::Discard;
        if (loading || !currentRoot) return FadeCleanup::Wait;
        return retainedRoot == currentRoot ? FadeCleanup::Restore : FadeCleanup::Discard;
    }
}
