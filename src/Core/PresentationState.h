#pragma once

#include <cstdint>

namespace SuitProtocol
{
    // Scalar save ownership for the player and one enrolled actor.
    // The persistence adapter serializes access; no engine references live here.
    class PresentationState
    {
    public:
        static constexpr std::uint32_t kPlayer = 0x14;
        static constexpr std::uint32_t kPlayerMask = 0x3F;
        static constexpr std::uint32_t kCompanionMask = 0x1FF;
        struct Snapshot
        {
            std::uint32_t player{};
            std::uint32_t companionForm{};
            std::uint32_t companion{};
            bool companionAutomatic{};
        };

        Snapshot Save() const { return m_saved; }
        void Load(Snapshot saved) { m_saved = saved; ++m_epoch; }
        bool BindCompanion(std::uint32_t form, bool automatic = false)
        {
            if (!form || form == kPlayer || (m_saved.companionForm && m_saved.companionForm != form)) return false;
            m_saved.companionForm = form;
            m_saved.companionAutomatic = automatic;
            return true;
        }
        bool ClearCompanion(std::uint32_t form, std::uint64_t epoch)
        {
            if (epoch != m_epoch || form != m_saved.companionForm || m_saved.companion) return false;
            m_saved.companionForm = 0;
            m_saved.companionAutomatic = false;
            return true;
        }
        bool TakeLoaded(std::uint32_t form, std::uint32_t& bits, std::uint64_t& epoch) const
        {
            if (!Owns(form)) { epoch = 0; return false; }
            if (epoch == m_epoch) return false;
            bits = form == kPlayer ? m_saved.player : m_saved.companion;
            epoch = m_epoch;
            return true;
        }
        bool Publish(std::uint32_t form, std::uint32_t bits, std::uint64_t epoch)
        {
            if (!Owns(form) || epoch != m_epoch || (bits & ~(form == kPlayer ? kPlayerMask : kCompanionMask))) return false;
            (form == kPlayer ? m_saved.player : m_saved.companion) = bits;
            return true;
        }

    private:
        bool Owns(std::uint32_t form) const { return form == kPlayer || (form && form == m_saved.companionForm); }
        Snapshot m_saved;
        std::uint64_t m_epoch{ 1 };
    };
}
