#include "Core/HelmetAudio.h"

namespace SuitProtocol
{
    void HelmetAudio::Present(bool sealed, PresentationChange change)
    {
        if (change == PresentationChange::Maintain) return;
        const auto previous = m_sealed;
        m_sealed = sealed;
        if (change == PresentationChange::Adopt || !previous) {
            m_output.StopAll();
            return;
        }
        if (*previous == sealed) return;
        // Retire the old voice even if a replacement file fails to decode.
        m_output.StopAll();
        if (!m_available || (!m_player && change != PresentationChange::Animated)) return;
        m_output.Play(sealed ? HelmetSound::Seal :
            (m_player && m_firstPerson ? HelmetSound::ReleaseTail : HelmetSound::Release));
    }

    void HelmetAudio::Tick(double, bool available, bool firstPerson)
    {
        if ((m_available && !available) || (m_player && m_firstPerson != firstPerson)) {
            m_output.StopAll();
        }
        m_available = available;
        m_firstPerson = firstPerson;
    }

    void HelmetAudio::Reset()
    {
        m_output.StopAll();
        m_sealed.reset();
        m_available = m_firstPerson = false;
    }
}
