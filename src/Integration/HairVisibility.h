#pragma once

#include "Integration/GeometryModelFade.h"

#include <chrono>
#include <string>
#include <vector>

namespace RE { class TESNPC; }

namespace SuitProtocol
{
    // Render-only scalp-hair opacity, owned by the frame drain. Strong refs bind
    // the fade to exact objects, not names that might resolve to a replacement after loading.
    class HairVisibility
    {
    public:
        // Eases from the current opacity to target over seconds (0 = immediate).
        // holdWhileCovered: a restore under a just-sealed helmet waits for the
        // native helmet to hide the hair, then restores invisibly.
        void SetFade(float target, float seconds, bool holdWhileCovered = false);
        void ResetForLoad(); // Intent only; no scene-graph reads/writes or releases.
        // Frame drain only: retire a session, restoring live geometry or merely
        // discarding renderer ownership when its entire world was replaced.
        void Release(bool retiredWorld);
        void Tick(const RE::NiPointer<RE::NiAVObject>& root, RE::TESNPC* npc);
        bool HasWork() const { return Fading() || m_resetPending || m_root; }
        float Alpha() const { return m_alpha; }
        std::size_t TargetCount() const { return m_targets.size(); }

    private:
        bool Fading() const { return m_target < 1.0F || m_alpha < 1.0F || m_fade.Active(); }
        void Advance();
        bool NativelyHidden(const RE::NiPointer<RE::NiAVObject>& object) const;
        void Restore();
        void Forget();
        void ReadHairModels(RE::TESNPC* npc);
        void MatchTargets(RE::NiAVObject* face);

        GeometryModelFade m_fade;
        float m_from{ 1.0F };
        float m_target{ 1.0F };
        float m_alpha{ 1.0F };
        double m_seconds{};
        std::chrono::steady_clock::time_point m_start{};
        bool m_holdForNative{};
        bool m_reportedTarget{};
        bool m_resetPending{};
        bool m_readModels{};
        bool m_reportedMatch{};
        RE::NiPointer<RE::NiAVObject> m_root;
        RE::NiPointer<RE::NiAVObject> m_face;
        std::vector<RE::NiPointer<RE::NiAVObject>> m_snapshot;
        std::vector<RE::NiPointer<RE::NiAVObject>> m_objects; // Facegen snapshot the targets came from.
        std::vector<RE::NiPointer<RE::NiAVObject>> m_targets;
        std::vector<std::string> m_modelStems;
    };
}
