#pragma once

#include <cstdint>

namespace SuitProtocol
{
    // B120B is a player preference, not the result of vanilla's environment
    // conditions. Keep it separate from our temporary presentation writes.
    class HelmetPresentation
    {
    public:
        struct Values { bool hideInBreathable{}; bool forceHide{}; };

        void Observe(Values actual)
        {
            m_preference.Observe(actual.hideInBreathable);
            m_force.Observe(actual.forceHide);
        }

        // Whether these values show the worn helmet where vanilla can (or cannot) hide it.
        static bool Sealed(Values values, bool canHide) { return !values.forceHide && !(values.hideInBreathable && canHide); }
        bool VanillaSealed(bool canHide) const { return Sealed({ m_preference.baseline, m_force.baseline }, canHide); }

        Values Present(bool sealed, bool canHide)
        {
            // Restore the user's preference whenever vanilla can provide the
            // requested state. Force-hide is needed only when holding an open
            // helmet on the exposed side of a door, or for a manual unseal.
            const bool preference = sealed && canHide ? false : m_preference.baseline;
            const bool force = m_force.baseline || (!sealed && !(preference && canHide));
            m_preference.Write(preference);
            m_force.Write(force);
            return { preference, force };
        }

        std::uint32_t Snapshot() const { return m_preference.Encode() | (m_force.Encode() << 3); }
        // Retain ownership of a value being restored until its engine write
        // completes. A save between the two writes can then recover either side.
        static std::uint32_t WriteSnapshot(std::uint32_t before, std::uint32_t after)
        {
            return ((after & 7) ? (after & 7) : (before & 7)) |
                ((after & 56) ? (after & 56) : (before & 56));
        }
        void Restore(std::uint32_t bits)
        {
            m_preference = Value::Decode(bits);
            m_force = Value::Decode(bits >> 3);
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
        Value m_preference, m_force;
    };
}
