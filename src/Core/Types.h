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
		kExposed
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
		kAnticipatedExposure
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
		kQuick,
		kInstant,
		// Resolves at transition start: deliberate idle manual actions use the
		// full scene, movement/ambient policy uses quick, and activity-blocked
		// combat sealing uses the instant presentation fallback.
		kAdaptive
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
		kFurniture
	};

	struct Request
	{
		TargetState    target{ TargetState::kSealed };
		RequestReason  reason{ RequestReason::kExternalPolicy };
		Priority       priority{ Priority::kMedium };
		AnimationStyle style{ AnimationStyle::kFull };
		std::uint64_t  serial{ 0 };
	};

	struct Context
	{
		double           nowSeconds{ 0.0 };
		EnvironmentClass environment{ EnvironmentClass::kUnknown };
		bool             playerStable{ true };
		bool             playerMoving{ false };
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
		bool                  committed{ false };
		bool                  transitioning{ false };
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

