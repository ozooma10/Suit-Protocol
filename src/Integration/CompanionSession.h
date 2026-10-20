#pragma once

#include "Core/Protocol.h"
#include "Integration/StarfieldRuntime.h"

namespace SuitProtocol
{
    // First companion milestone: explicitly bound, independent manual motion.
    // All entry points run in the engine frame drain, including scene callbacks.
    class CompanionSession
    {
    public:
        CompanionSession(const Settings& settings, bool verified, RE::Actor* actor);
        bool Initialize(bool restoring);
        void Tick(double nowSeconds, bool loading, bool animationAvailable);
        void RequestState(bool sealed);
        void EquipmentChanged();
        void OnSceneEvent(const OSF::API::OSFSceneEvent& event);
        void ApplySettings(const LiveSettings& settings);
        void RequestRelease() { m_releasing = true; }
        bool ReleaseComplete() const { return m_released; }
        void DiscardRetiredWorld();
        std::uint32_t ActorFormID() const { return m_runtime.ActorFormID(); }
        void Dump() const;

    private:
        StarfieldRuntime m_runtime;
        Protocol m_protocol;
        AnimationStyle m_style;
        std::uint32_t m_cell{};
        bool m_needsReconcile{ true };
        bool m_unavailable{};
        bool m_releasing{};
        bool m_released{};
    };
}
