#include "Core/HelmetAudio.h"

namespace SuitProtocol
{
    void HelmetAudio::StopAir()
    {
        if (m_airActive) m_output.StopAir();
        m_airActive = false;
    }

    void HelmetAudio::Present(bool sealed, PresentationChange change)
    {
        if (change == PresentationChange::Maintain) return;
        const auto previous = m_sealed;
        m_sealed = sealed;
        if (change == PresentationChange::Adopt || !previous) {
            m_output.StopAll();
            m_airActive = false;
            return;
        }
        if (*previous == sealed) return;
        // Retire the old voice even if a replacement file fails to decode.
        m_output.StopAll();
        m_airActive = false;
        if (!m_available || (!m_player && change != PresentationChange::Animated)) return;
        m_output.Play(sealed ? HelmetSound::Seal :
            (m_player && m_firstPerson ? HelmetSound::ReleaseTail : HelmetSound::Release));
    }

    void HelmetAudio::Tick(double now, bool available, bool firstPerson)
    {
        if ((m_available && !available) || (m_player && m_firstPerson != firstPerson)) {
            m_output.StopAll();
            m_airActive = false;
        }
        m_now = now;
        m_available = available;
        m_firstPerson = firstPerson;
        if (!m_player || !available || !firstPerson || !m_sealed.value_or(false)) {
            StopAir();
            return;
        }
        if (!m_airActive) {
            m_airActive = true;
            m_nextAir = m_now + 1.25; // Let the seal contact breathe first.
        }
        if (m_now < m_nextAir) return;
        m_output.Play(m_alternate ? HelmetSound::AirB : HelmetSound::AirA);
        m_alternate = !m_alternate;
        // Finite, tapered clips with quiet gaps. No catch-up burst after a stall.
        m_nextAir = m_now + (m_alternate ? 8.0 : 10.0);
    }

    void HelmetAudio::Reset()
    {
        m_output.StopAll();
        m_sealed.reset();
        m_available = m_firstPerson = m_airActive = m_alternate = false;
        m_nextAir = m_now = 0.0;
    }
}
