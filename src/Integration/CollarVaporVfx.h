#pragma once

#include "Core/CollarVaporEffect.h"
#include "Integration/GeometryModelFade.h"

#include "RE/N/NiAVObject.h"
#include "RE/N/NiSmartPointer.h"

#include <cstdint>
#include <vector>

namespace SuitProtocol
{
    // Transient pluginless collar condensation vapor micro-VFX attached to "C_Neck".
    // All methods run on OSF Animation's verified game-thread frame drain.
    class CollarVaporVfx
    {
    public:
        void ObserveEnvironment(double nowSeconds, bool exposed, bool airlockActive) noexcept
        {
            m_effect.ObserveEnvironment(nowSeconds, exposed, airlockActive);
        }

        // Attempts to spawn the condensation puff at helmet collar detach.
        // Returns true if triggered and attached.
        bool Trigger(const RE::NiPointer<RE::NiAVObject>& actorRoot, double nowSeconds, bool firstPerson, std::uint32_t actorFormID);

        // Advances transform expansion, upward drift, and MaterialAlpha fade opacity.
        void Tick(const RE::NiPointer<RE::NiAVObject>& actorRoot, double nowSeconds, bool loading);

        // Cleanly stops and detaches/discards any active puff without erasing exposure history.
        void Stop(const RE::NiPointer<RE::NiAVObject>& currentActorRoot, bool retiredWorld = false);

        // World reset / save load cleanup: stops visual, resets exposure memory, and clears load-failure latch.
        void ResetForLoad(const RE::NiPointer<RE::NiAVObject>& currentActorRoot, bool retiredWorld = false);

        bool Active() const noexcept { return m_visual != nullptr || m_fade.Active() || m_effect.Active(); }

    private:
        void ApplySampleTransform(const CollarVaporSample& sample, bool scaleGuarded) noexcept;
        void ReleaseVisual(const RE::NiPointer<RE::NiAVObject>& currentActorRoot, bool retiredWorld);

        CollarVaporEffect m_effect;
        GeometryModelFade m_fade{ GeometryModelFade::Channel::MaterialAlpha };
        RE::NiPointer<RE::NiAVObject> m_visual;
        RE::NiPointer<RE::NiAVObject> m_actorRoot;
        std::vector<RE::NiPointer<RE::NiAVObject>> m_geometries;
        bool m_loadFailed{};
    };
}
