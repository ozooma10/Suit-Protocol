#pragma once

#include "Core/HelmetAudio.h"

namespace SuitProtocol
{
    class IHelmetPulse
    {
    public:
        virtual ~IHelmetPulse() = default;
        virtual bool Start(float strength) = 0;
        virtual void SetStrength(float strength) = 0;
        virtual void Stop() = 0;
    };

    // Transient action feedback. Adopting a state never creates an action.
    class HelmetPulse
    {
    public:
        static constexpr float kMaximumStrength = 0.20F;
        explicit HelmetPulse(IHelmetPulse& output) : m_output(output) {}
        void Present(bool sealed, PresentationChange change);
        void Tick(double now, bool available);
        void Reset();

    private:
        void Stop();
        IHelmetPulse& m_output;
        std::optional<bool> m_sealed;
        bool m_available{};
        bool m_active{};
        double m_now{}, m_start{}, m_duration{};
        float m_peak{};
    };
}
