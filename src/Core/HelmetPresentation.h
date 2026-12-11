#pragma once

#include <cstdint>

namespace SuitProtocol
{
    // B120B is a player preference, not the result of vanilla's environment
    // conditions. Keep it separate from our temporary presentation writes.
    class HelmetPresentation
    {
    public:
        struct Values
        {
            bool hideInBreathable{}, forceHide{}, showSuit{ true };
            bool operator==(const Values&) const = default;
        };

        void Observe(Values actual)
        {
            m_preference.Observe(actual.hideInBreathable);
            m_force.Observe(actual.forceHide);
            m_suit.Observe(actual.showSuit);
        }

        // Adopt an unowned force-hide after a load with no saved player record
        // so a subsequent seal/equip clears an orphaned hide from a missing sidecar.
        bool AdoptForceHide()
        {
            if (m_force.owned || !m_force.baseline) return false;
            m_force = { true, false, true };
            return true;
        }

        // Whether these values show the worn helmet where vanilla can (or cannot) hide it.
        static bool Sealed(Values values, bool canHide) { return !values.forceHide && !(values.hideInBreathable && canHide); }
        bool VanillaSealed(bool canHide) const { return Sealed({ m_preference.baseline, m_force.baseline }, canHide); }

        bool SuitOverrideChanged(bool actual) const { return m_suit.owned && actual != m_suit.written; }
        bool BaselineHideInBreathable() const noexcept { return m_preference.baseline; }
        bool BaselineForceHide() const noexcept { return m_force.baseline; }
        bool BaselineShowSuit() const noexcept { return m_suit.baseline; }

        Values Present(bool sealed, bool canHide, bool showSuit = false)
        {
            // Hold B120B off whenever we present a helmet as sealed, even in
            // unsafe air, so stepping into a breathable airlock or interior
            // never lets vanilla hide the helmet before our removal cue fires.
            // Force-hide is needed only when holding an open helmet on the
            // exposed side of a door, or for a manual unseal.
            const bool preference = sealed ? false : m_preference.baseline;
            const bool force = m_force.baseline || (!sealed && !(preference && canHide));
            m_preference.Write(preference);
            m_force.Write(force);
            // NPC helmets also require the equipped spacesuit to be shown.
            // Hold that prerequisite for the entire explicit session, including
            // its held/stowed phase; release restores the original outfit.
            const bool suit = showSuit || m_suit.baseline;
            m_suit.Write(suit);
            return { preference, force, suit };
        }

        std::uint32_t Snapshot() const { return m_preference.Encode() | (m_force.Encode() << 3) | (m_suit.Encode() << 6); }
        Values Release()
        {
            const Values baseline{ m_preference.baseline, m_force.baseline, m_suit.baseline };
            m_preference.Write(baseline.hideInBreathable);
            m_force.Write(baseline.forceHide);
            m_suit.Write(baseline.showSuit);
            return baseline;
        }
        // Retain ownership of a value being restored until its engine write
        // completes. A save between the two writes can then recover either side.
        static std::uint32_t WriteSnapshot(std::uint32_t before, std::uint32_t after)
        {
            return ((after & 7) ? (after & 7) : (before & 7)) |
                ((after & 56) ? (after & 56) : (before & 56)) |
                ((after & 448) ? (after & 448) : (before & 448));
        }
        void Restore(std::uint32_t bits)
        {
            m_preference = Value::Decode(bits);
            m_force = Value::Decode(bits >> 3);
            m_suit = Value::Decode(bits >> 6);
        }

    private:
        struct Value
        {
            bool owned{}, baseline{}, written{};
            void Observe(bool actual)
            {
                // A differing external write wins; never restore over it.
                if (!owned || actual != written) {
                    baseline = actual;
                    owned = false;
                }
            }
            void Write(bool value) { written = value; owned = value != baseline; }
            std::uint32_t Encode() const { return owned ? 1u | (baseline << 1) | (written << 2) : 0u; }
            static Value Decode(std::uint32_t bits) { return { (bits & 1) != 0, (bits & 2) != 0, (bits & 4) != 0 }; }
        };
        Value m_preference, m_force, m_suit;
    };
}
