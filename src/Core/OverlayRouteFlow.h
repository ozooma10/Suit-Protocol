#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace SuitProtocol
{
	enum class OverlayRouteIntent : std::uint8_t
	{
		kNone,
		kSeal,
		kUnseal,
		kHelmetHold
	};

	enum class OverlayRouteEventType : std::uint8_t
	{
		kCommit,
		kMarker,
		kReached,
		kFailed
	};

	struct OverlayRouteEvent
	{
		std::int32_t handle{};
		OverlayRouteEventType type{ OverlayRouteEventType::kMarker };
		std::string_view marker;
		std::string_view toStation;
	};

	enum class OverlayRouteEffectType : std::uint8_t
	{
		kNone,
		kCue,
		kCommit,
		kComplete,
		kFailed,
		kRequestStation
	};

	struct OverlayRouteEffect
	{
		OverlayRouteEffectType type{ OverlayRouteEffectType::kNone };
		std::int32_t handle{};
		std::string value;
	};

	// Pure state around OSF's generic route controller. Suit Protocol owns the
	// three-second Held dwell and translates typed route events back into the
	// existing transaction core's cue/end vocabulary.
	class OverlayRouteFlow
	{
	public:
		static constexpr double kHeldDwellSeconds = 3.0;

		void Begin(std::int32_t a_handle, OverlayRouteIntent a_intent);
		void Reset(std::int32_t a_handle = 0);
		[[nodiscard]] OverlayRouteEffect OnEvent(
			const OverlayRouteEvent& a_event, double a_nowSeconds);
		[[nodiscard]] OverlayRouteEffect Tick(double a_nowSeconds);
		[[nodiscard]] std::int32_t PendingRetirement() const noexcept
		{
			return _pendingRetirement;
		}
		void CompleteRetirement(std::int32_t a_handle) noexcept;

		[[nodiscard]] std::int32_t Handle() const noexcept { return _handle; }
		[[nodiscard]] OverlayRouteIntent Intent() const noexcept { return _intent; }

	private:
		std::int32_t _handle{};
		OverlayRouteIntent _intent{ OverlayRouteIntent::kNone };
		double _heldUntil{};
		bool _heldDwellPending{};
		std::int32_t _pendingRetirement{};
	};
}
