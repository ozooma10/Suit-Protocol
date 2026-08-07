#include "Core/OverlayRouteFlow.h"

namespace SuitProtocol
{
	void OverlayRouteFlow::Begin(std::int32_t a_handle, OverlayRouteIntent a_intent)
	{
		_handle = a_handle;
		_intent = a_intent;
		_heldUntil = 0.0;
		_heldDwellPending = false;
	}

	void OverlayRouteFlow::Reset(std::int32_t a_handle)
	{
		if (a_handle != 0 && a_handle != _handle) return;
		_handle = 0;
		_intent = OverlayRouteIntent::kNone;
		_heldUntil = 0.0;
		_heldDwellPending = false;
	}

	OverlayRouteEffect OverlayRouteFlow::OnEvent(
		const OverlayRouteEvent& a_event, double a_nowSeconds)
	{
		if (_handle == 0 || a_event.handle != _handle) return {};
		if (a_event.type == OverlayRouteEventType::kMarker) {
			return { OverlayRouteEffectType::kCue, _handle, std::string(a_event.marker) };
		}
		if (a_event.type == OverlayRouteEventType::kCommit) {
			return { OverlayRouteEffectType::kCommit, _handle, std::string(a_event.marker) };
		}
		if (a_event.type == OverlayRouteEventType::kFailed) {
			const auto handle = _handle;
			_pendingRetirement = handle;
			Reset();
			return { OverlayRouteEffectType::kFailed, handle, {} };
		}

		if (a_event.toStation == "held" &&
			(_intent == OverlayRouteIntent::kUnseal ||
			 _intent == OverlayRouteIntent::kHelmetHold)) {
			_heldUntil = a_nowSeconds + kHeldDwellSeconds;
			_heldDwellPending = true;
			return { OverlayRouteEffectType::kCue, _handle, "suitprotocol.hold.enter" };
		}
		if (a_event.toStation == "head" && _intent == OverlayRouteIntent::kSeal) {
			_intent = OverlayRouteIntent::kNone;
			return { OverlayRouteEffectType::kComplete, _handle, {} };
		}
		if (a_event.toStation == "stowed" &&
			(_intent == OverlayRouteIntent::kUnseal ||
			 _intent == OverlayRouteIntent::kHelmetHold)) {
			_intent = OverlayRouteIntent::kNone;
			return { OverlayRouteEffectType::kComplete, _handle, {} };
		}
		return {};
	}

	OverlayRouteEffect OverlayRouteFlow::Tick(double a_nowSeconds)
	{
		if (_handle == 0 || !_heldDwellPending || a_nowSeconds < _heldUntil) return {};
		_heldDwellPending = false;
		return { OverlayRouteEffectType::kRequestStation, _handle, "stowed" };
	}

	void OverlayRouteFlow::CompleteRetirement(std::int32_t a_handle) noexcept
	{
		if (a_handle == _pendingRetirement) {
			_pendingRetirement = 0;
		}
	}
}
