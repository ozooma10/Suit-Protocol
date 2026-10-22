#pragma once

#include <optional>

namespace SuitProtocol
{
    // Maintenance writes and baseline adoption are not performed transitions.
    enum class PresentationChange { Maintain, Adopt, Animated, Instant };
    enum class HelmetSound { Seal, Release, ReleaseTail, AirA, AirB };

    class IHelmetAudio
    {
    public:
        virtual ~IHelmetAudio() = default;
        virtual void Play(HelmetSound sound) = 0;
        virtual void StopAir() = 0;
        virtual void StopAll() = 0;
    };

    class HelmetAudio
    {
    public:
        HelmetAudio(IHelmetAudio& output, bool player) : m_output(output), m_player(player) {}
        void Present(bool sealed, PresentationChange change);
        // Pauses, loading, missing equipment and unavailable actors suppress all
        // output. Returning adopts the current state without a delayed contact.
        void Tick(double now, bool available, bool firstPerson);
        void Reset();

    private:
        void StopAir();

        IHelmetAudio& m_output;
        const bool m_player;
        std::optional<bool> m_sealed;
        bool m_available{};
        bool m_firstPerson{};
        bool m_airActive{};
        bool m_alternate{};
        double m_now{};
        double m_nextAir{};
    };
}
