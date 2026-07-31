#pragma once

#include <array>

namespace SuitProtocol
{
	// Movement detection, combat edge detection, and the tactical-seal /
	// post-combat-hold window, extracted from RuntimeService so the timing
	// logic is offline-testable. The tracker reports edges; deciding what a
	// tactical seal requires (mode, settings, protocol status) stays with the
	// caller, which arms the seal back into the tracker.
	class PlayerActivityTracker
	{
	public:
		struct Sample
		{
			bool                 playerPresent{ false };
			std::array<float, 3> position{ 0.0F, 0.0F, 0.0F };
			bool                 inCombat{ false };
			// True when the frame crossed a cell/location/ship boundary; the
			// position delta spans a teleport and must not read as movement.
			bool                 resetMovement{ false };
		};

		enum class CombatEdge
		{
			kNone,
			kEntered,
			kExited
		};

		// Folds one frame's observation in. Entering combat clears any
		// leftover post-combat hold before the edge is reported.
		CombatEdge Update(const Sample& a_sample) noexcept;

		// The caller decided an armed tactical seal was warranted this combat.
		void ArmTacticalSeal() noexcept { _tacticalSealActive = true; }

		// Combat ended. Returns true (and starts the hold window) only when a
		// tactical seal was armed; a combat the tracker never sealed for must
		// not delay automatic unsealing afterwards.
		[[nodiscard]] bool EndTacticalSeal(
			double a_nowSeconds, double a_holdSeconds) noexcept;

		// The tactical-seal setting was turned off; drop the armed seal and
		// any running hold immediately.
		void CancelTacticalHold() noexcept;

		void Reset() noexcept;

		[[nodiscard]] bool Moving() const noexcept { return _moving; }
		[[nodiscard]] bool InCombat() const noexcept { return _inCombat; }
		[[nodiscard]] bool TacticalSealActive() const noexcept
		{
			return _tacticalSealActive;
		}
		[[nodiscard]] double HoldUntil() const noexcept { return _holdUntil; }
		[[nodiscard]] bool AutomaticUnsealHeld(double a_nowSeconds) const noexcept
		{
			return _inCombat || a_nowSeconds < _holdUntil;
		}

	private:
		bool                 _moving{ false };
		bool                 _inCombat{ false };
		bool                 _wasInCombat{ false };
		bool                 _tacticalSealActive{ false };
		double               _holdUntil{ -1.0 };
		bool                 _havePosition{ false };
		std::array<float, 3> _lastPosition{ 0.0F, 0.0F, 0.0F };
	};
}
