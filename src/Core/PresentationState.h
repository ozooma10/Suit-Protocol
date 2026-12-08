#pragma once

#include <cstdint>
#include <map>
#include <utility>
#include "Core/Types.h"

namespace SuitProtocol
{
    // Scalar save ownership for the player and each enrolled actor.
    // The persistence adapter serializes access; no engine references live here.
    class PresentationState
    {
    public:
        static constexpr std::uint32_t kPlayer = kPlayerFormID;
        static constexpr std::uint32_t kPlayerMask = 0x3F;
        static constexpr std::uint32_t kCompanionMask = 0x1FF;
        struct Companion
        {
            std::uint32_t bits{};
            bool automatic{};
        };
        using Companions = std::map<std::uint32_t, Companion>;
        struct Snapshot
        {
            std::uint32_t player{};
            Companions companions;
            bool playerRecorded{};
        };

        const Snapshot& Save() const { return m_saved; }
        void Load(Snapshot saved) { m_saved = std::move(saved); ++m_epoch; }
        bool BindCompanion(std::uint32_t form, bool automatic = false)
        {
            if (!form || form == kPlayer) return false;
            const auto [it, inserted] = m_saved.companions.try_emplace(form, Companion{ 0, automatic });
            return inserted || it->second.automatic == automatic;
        }
        bool ClearCompanion(std::uint32_t form, std::uint64_t epoch)
        {
            const auto it = m_saved.companions.find(form);
            if (epoch != m_epoch || it == m_saved.companions.end() || it->second.bits) return false;
            m_saved.companions.erase(it);
            return true;
        }
        bool TakeLoaded(std::uint32_t form, std::uint32_t& bits, std::uint64_t& epoch, bool* recorded = nullptr) const
        {
            if (!Owns(form)) { epoch = 0; return false; }
            if (epoch == m_epoch) return false;
            bits = form == kPlayer ? m_saved.player : m_saved.companions.at(form).bits;
            if (recorded) *recorded = form == kPlayer ? m_saved.playerRecorded : true;
            epoch = m_epoch;
            return true;
        }
        bool Publish(std::uint32_t form, std::uint32_t bits, std::uint64_t epoch)
        {
            if (!Owns(form) || epoch != m_epoch || (bits & ~(form == kPlayer ? kPlayerMask : kCompanionMask))) return false;
            (form == kPlayer ? m_saved.player : m_saved.companions.at(form).bits) = bits;
            return true;
        }

    private:
        bool Owns(std::uint32_t form) const { return form == kPlayer || m_saved.companions.contains(form); }
        Snapshot m_saved;
        std::uint64_t m_epoch{ 1 };
    };
}
