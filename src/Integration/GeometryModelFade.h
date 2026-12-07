#pragma once

#include "RE/N/NiAVObject.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace SuitProtocol
{
    // Per-geometry opacity through the renderer's own Model fade.
    //
    // Starfield 1.16.244 fades an actor either through its Model ForceFade
    // column (+0x100, read by GPU-driven third-person passes) or through its
    // Model fade-effect handle (+0x108, RGBA alpha read directly by both
    // CPU-sorted first-person depth dither and translucent glass shaders).
    // Each Geometry row names the Model it fades with in its ForeignKeys,
    // copied into renderer registration when the scene binding is (re)set.
    // This override allocates one private Model per fade, re-keys selected
    // geometry to it, and re-registers it with the same scene binding.
    //
    // All methods require the verified engine frame drain. The engine may
    // re-key geometry to the actor Model when its fade node rebuilds, so the
    // caller re-applies every tick while a fade is active.
    class GeometryModelFade
    {
    public:
        enum class Channel
        {
            ForceFade,     // Model +0x100 float (3P GPU-driven passes, e.g. scalp hair)
            MaterialAlpha, // Model +0x108 RGBA alpha (1P CPU-sorted dither + translucent visor)
        };

        static constexpr std::uint32_t kInvalidHandle = 0x00FFFFFF;

        explicit GeometryModelFade(Channel channel = Channel::ForceFade) : m_channel(channel) {}

        // Binds the geometry object(s) to the private Model (allocated on first
        // use) and sets its fade to opacity (0 = invisible, 1 = opaque).
        bool Apply(const RE::NiPointer<RE::NiAVObject>& object, float opacity);
        std::size_t Apply(std::span<const RE::NiPointer<RE::NiAVObject>> objects, float opacity);

        // Re-keys retained geometry still bound to the private Model to its
        // nearest fade-node ancestor's Model (or the saved original),
        // re-registers it, and releases the private Model.
        void Restore();

        // Retired world: release references and the private Model only.
        void Discard();

        bool Active() const { return m_model != kInvalidHandle; }
        std::size_t Size() const { return m_entries.size(); }

    private:
        struct Entry
        {
            RE::NiPointer<RE::NiAVObject> object;
            std::uint32_t geometry{ kInvalidHandle };
            std::uint64_t originalKeys{};
        };

        bool EnsureModel();
        void MirrorOwner(std::uint32_t owner);
        void SyncModelState();
        Channel m_channel{ Channel::ForceFade };
        std::vector<Entry> m_entries;
        std::uint32_t m_model{ kInvalidHandle };
        std::uint32_t m_effect{ kInvalidHandle };
        float m_alpha{ 1.0F };
        std::uint32_t m_rgba{ 0xFFFFFFFFU };
        std::optional<std::uint16_t> m_flags;
        std::optional<std::array<float, 6>> m_bounds;
        std::optional<std::uint32_t> m_sceneBinding;
        std::optional<float> m_invRadius;
        bool m_modelDirty{};
        bool m_reportedBind{};
        bool m_reportedMirror{};
    };
}
