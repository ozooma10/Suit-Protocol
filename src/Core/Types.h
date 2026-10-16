#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace SuitProtocol
{
	enum class TargetState : std::uint8_t
	{
		kUnsealed,
		kSealed
	};

	enum class EnvironmentClass : std::uint8_t
	{
		kUnknown,
		kBreathable,
		kExposed,
		kCount
	};

	enum class BehaviorMode : std::uint8_t
	{
		kFollowGame,
		kManual
	};

	enum class Phase : std::uint8_t
	{
		kUnsealed,
		kSealing,
		kSealed,
		kUnsealing,
		kReconciling
	};

	enum class RequestReason : std::uint8_t
	{
		kUnsafeEnvironment,
		kManual,
		kCombat,
		kExternalPolicy,
		kAutomaticSafeArea,
		kCosmetic,
		kAnticipatedExposure,
		kCount
	};

	enum class Priority : std::uint8_t
	{
		kVeryLow = 10,
		kLow = 20,
		kMedium = 30,
		kMediumHigh = 40,
		kHigh = 50,
		kCritical = 60
	};

	enum class AnimationStyle : std::uint8_t
	{
		kFull,
		// Retained as a public/API compatibility value. Protocol normalizes it
		// to kFull so every animated transition uses the authored 1.0x timing.
		kQuick,
		kInstant,
		// Resolves at transition start: ordinary transitions use the full scene,
		// while critical and activity-blocked combat sealing may use the instant
		// presentation fallback.
		kAdaptive,
		kCount
	};

	enum class InterruptReason : std::uint8_t
	{
		kMovement,
		kHit,
		kCombat,
		kWeaponDrawn,
		kCellChanged,
		kEquipmentChanged,
		kLoading,
		kExternalScene,
		kMenu,
		kDialogue,
		kFurniture,
		kCount
	};

	struct Request
	{
		TargetState    target{ TargetState::kSealed };
		RequestReason  reason{ RequestReason::kExternalPolicy };
		Priority       priority{ Priority::kMedium };
		AnimationStyle style{ AnimationStyle::kFull };
		bool           fromHelmetHold{ false };
		// Private authoring previews travel with this request, never a global
		// armed override that could leak into a later gameplay transition.
		std::string    sceneOverride{};
	};

	struct Context
	{
		double           nowSeconds{ 0.0 };
		EnvironmentClass environment{ EnvironmentClass::kUnknown };
		bool             playerStable{ true };
		bool             inCombat{ false };
		bool             automaticUnsealHeld{ false };
		bool             animationAvailable{ true };
		bool             loading{ false };
	};

	struct ProtocolConfig
	{
		double safeDwellSeconds{ 0.6 };
		double transitionCooldownSeconds{ 0.25 };
		bool   rejectUnsafeUnseal{ true };

		bool operator==(const ProtocolConfig&) const = default;
	};

	struct Status
	{
		Phase                 phase{ Phase::kReconciling };
		TargetState           stable{ TargetState::kSealed };
		TargetState           desired{ TargetState::kSealed };
		std::int32_t          sceneHandle{ 0 };
		std::int32_t          helmetHoldSceneHandle{ 0 };
		bool                  committed{ false };
		bool                  holdingHelmet{ false };
		std::optional<Request> pending;
		std::optional<Request> active;
		std::optional<TargetState> manualOverride;
	};

	[[nodiscard]] constexpr Priority DefaultPriority(RequestReason a_reason)
	{
		switch (a_reason) {
		case RequestReason::kUnsafeEnvironment:
			return Priority::kCritical;
		case RequestReason::kManual:
			return Priority::kHigh;
		case RequestReason::kCombat:
		case RequestReason::kAnticipatedExposure:
			return Priority::kMediumHigh;
		case RequestReason::kExternalPolicy:
			return Priority::kMedium;
		case RequestReason::kAutomaticSafeArea:
			return Priority::kLow;
		case RequestReason::kCosmetic:
		default:
			return Priority::kVeryLow;
		}
	}

	// Bounds for values that arrive as raw integers across the Papyrus
	// boundary. Contiguous enums carry a kCount sentinel so adding an
	// enumerator widens the accepted range automatically; Priority is
	// deliberately sparse, so its range is derived from the outermost rungs
	// and any value between them stays acceptable, as before.
	template <class Enum>
	[[nodiscard]] constexpr bool IsValidEnumValue(std::int32_t a_value)
	{
		return a_value >= 0 &&
		       a_value < static_cast<std::int32_t>(Enum::kCount);
	}

	[[nodiscard]] constexpr bool IsValidPriority(std::int32_t a_value)
	{
		return a_value >= static_cast<std::int32_t>(Priority::kVeryLow) &&
		       a_value <= static_cast<std::int32_t>(Priority::kCritical);
	}

	[[nodiscard]] constexpr bool IsSealed(TargetState a_state)
	{
		return a_state == TargetState::kSealed;
	}

	[[nodiscard]] constexpr bool IsBreathable(EnvironmentClass a_environment)
	{
		return a_environment == EnvironmentClass::kBreathable;
	}

	[[nodiscard]] constexpr bool IsExposed(EnvironmentClass a_environment)
	{
		return a_environment == EnvironmentClass::kExposed;
	}
}

