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

	// Automatic is stored by OSF Settings as the option id "follow_game": the
	// id of the former Smart mode, kept so saved selections carry over.
	enum class BehaviorMode : std::uint8_t
	{
		kAutomatic,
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

	// Why automatic motion is waiting for a clean window instead of starting.
	// Manual requests never consult it; critical seals and instant styles do
	// not need a clean window.
	enum class DeferralReason : std::uint8_t
	{
		kNone,
		kCombat,
		kWeaponDrawn,
		kSprinting,
		// Jumping, falling, or jetpack use; one kinematic signal covers all three.
		kAirborne,
		kSwimming,
		kMenu,
		kLoading,
		kDialogue,
		// Seated or otherwise using furniture.
		kFurniture,
		kScriptedScene,
		kExternalScene,
		// The equipped helmet has no fitted profile. Waiting cannot fix that, so
		// the request falls back to the vanilla instant swap immediately.
		kNoFittedProfile,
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
		DeferralReason   deferral{ DeferralReason::kNone };
	};

	struct ProtocolConfig
	{
		double safeDwellSeconds{ 0.6 };
		double transitionCooldownSeconds{ 0.25 };
		bool   rejectUnsafeUnseal{ true };
		// How long automatic motion waits for a clean window before it yields
		// to the vanilla instant swap.
		double deferralTimeoutSeconds{ 5.0 };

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
		// Automatic requests that yielded to the vanilla instant swap.
		std::uint32_t         automaticFallbacks{ 0 };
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

	// Requests that perform a vanilla or policy decision rather than an explicit
	// player choice. Only these are deferred or fall back to an instant swap;
	// critical safety seals already resolve instantly.
	[[nodiscard]] constexpr bool IsAutomaticRequest(const Request& a_request)
	{
		return a_request.reason != RequestReason::kManual &&
		       a_request.priority != Priority::kCritical;
	}

	[[nodiscard]] constexpr bool IsPermanentDeferral(DeferralReason a_reason)
	{
		return a_reason == DeferralReason::kNoFittedProfile;
	}

	// Availability blockers shared with interruption map onto deferral reasons.
	[[nodiscard]] constexpr DeferralReason DeferralFromInterrupt(InterruptReason a_reason)
	{
		switch (a_reason) {
		case InterruptReason::kCombat:
		case InterruptReason::kHit:
			return DeferralReason::kCombat;
		case InterruptReason::kWeaponDrawn:
			return DeferralReason::kWeaponDrawn;
		case InterruptReason::kMenu:
			return DeferralReason::kMenu;
		case InterruptReason::kDialogue:
			return DeferralReason::kDialogue;
		case InterruptReason::kFurniture:
			return DeferralReason::kFurniture;
		case InterruptReason::kMovement:
			return DeferralReason::kSprinting;
		case InterruptReason::kLoading:
		case InterruptReason::kCellChanged:
		case InterruptReason::kEquipmentChanged:
			return DeferralReason::kLoading;
		case InterruptReason::kExternalScene:
		default:
			return DeferralReason::kExternalScene;
		}
	}

	// Scene-cued scalp-hair fade durations (render-only opacity).
	inline constexpr float kHairFadeOutSeconds = 0.30F;
	inline constexpr float kHairFadeInSeconds = 0.45F;
	// Scene-cued scalp-hair compression (render-only): a partial press as the
	// shell approaches or clears the hair, full at contact, released after.
	inline constexpr float kHairCompressPartial = 0.25F;
	inline constexpr float kHairCompressPartialSeconds = 0.30F;
	inline constexpr float kHairCompressSeconds = 0.25F;
	inline constexpr float kHairRelaxSeconds = 0.60F;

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

