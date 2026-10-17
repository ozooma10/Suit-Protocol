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
			_preference.Observe(actual.hideInBreathable);
			_force.Observe(actual.forceHide);
		}

		[[nodiscard]] bool VanillaSealed(bool canHide) const
		{
			return !_force.baseline && !(_preference.baseline && canHide);
		}

		[[nodiscard]] Values Present(bool sealed, bool canHide)
		{
			// Restore the user's preference whenever vanilla can provide the
			// requested state. Force-hide is needed only when holding an open
			// helmet on the exposed side of a door, or for a manual unseal.
			const bool preference = sealed && canHide ? false : _preference.baseline;
			const bool force = _force.baseline || (!sealed && !(preference && canHide));
			_preference.Write(preference);
			_force.Write(force);
			return { preference, force };
		}

		[[nodiscard]] std::uint32_t Snapshot() const
		{
			return _preference.Encode() | (_force.Encode() << 3);
		}
		// Retain ownership of a value being restored until its engine write
		// completes. A save between the two writes can then recover either side.
		[[nodiscard]] static std::uint32_t WriteSnapshot(std::uint32_t before, std::uint32_t after)
		{
			return ((after & 7) ? (after & 7) : (before & 7)) |
				((after & 56) ? (after & 56) : (before & 56));
		}
		void Restore(std::uint32_t bits)
		{
			_preference = Value::Decode(bits);
			_force = Value::Decode(bits >> 3);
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
		Value _preference, _force;
	};
}
