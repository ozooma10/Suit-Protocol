#pragma once

#include "Core/HairCompressionState.h"
#include "RE/N/NiAVObject.h"
#include "RE/N/NiRefObject.h"

namespace SuitProtocol
{
	// Frame drain owns lookup, lifetime and the envelope. The native locked morph
	// producer consumes a scalar snapshot; it never traverses a scene or runs cues.
	class HairCompression
	{
	public:
		static bool Install(); // Startup, before gameplay; exact runtime/call-site fences.
		void SetTarget(float target, float seconds);
		void ResetForLoad(); // Revoke publication now; release refs on the next Tick.
		void Tick(const RE::NiPointer<RE::NiAVObject>& root);
		[[nodiscard]] bool HasWork() const { return _state.Active() || _fad || _resetPending; }
	private:
		void Unbind();
		HairCompressionState _state;
		RE::NiPointer<RE::NiRefObject> _fad;
		bool _resetPending{};
	};
}
