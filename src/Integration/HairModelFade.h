#pragma once

#include "RE/N/NiAVObject.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace SuitProtocol
{
    // Per-geometry opacity through the renderer's own Model fade.
    //
    // Starfield 1.16.244 fades an actor by writing its BSFadeNode Model's
    // fade column. Each Geometry row names the Model it fades with in its
    // ForeignKeys, but the renderer copies that link into its registration
    // only when the geometry's scene binding is (re)set. This override
    // allocates one private Model, re-keys only the selected scalp-hair
    // geometry to it, re-registers that geometry with its unchanged scene
    // binding, and writes the private Model's fade. The actor Model, other
    // geometry, materials, meshes, and other actors are untouched.
    //
    // All methods require the verified engine frame drain. The engine may
    // re-key geometry to the actor Model when its fade node rebuilds, so the
    // caller re-applies every tick while a fade is active.
    class HairModelFade
    {
    public:
        static constexpr std::uint32_t kInvalidHandle = 0x00FFFFFF;

        // Idempotent exact-version contract check. False disables the feature.
        static bool Supported();

        // Binds the geometry object to the private Model (allocated on first
        // use) and sets its fade to opacity (0 = invisible, 1 = opaque).
        bool Apply(const RE::NiPointer<RE::NiAVObject>& object, float opacity);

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
        std::vector<Entry> m_entries;
        std::uint32_t m_model{ kInvalidHandle };
        float m_alpha{ 1.0F };
        bool m_reportedBind{};
    };
}
