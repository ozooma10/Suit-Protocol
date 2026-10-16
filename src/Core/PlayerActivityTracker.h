#pragma once

namespace SuitProtocol
{
	// Combat edge detection and the post-combat hold window, extracted from
	// RuntimeService so the timing logic is offline-testable. The tracker
	// reports edges; deciding whether a combat should hold automatic motion
	// afterwards (mode, settings) stays with the caller, which arms the hold.
	class PlayerActivityTracker
	{
	public:
		enum class CombatEdge
		{
			kNone,
			kEntered,
			kExited
		};

		// Folds one frame's observation in. Entering combat clears any
		// leftover post-combat hold before the edge is reported.
		CombatEdge Update(
			bool a_playerPresent, bool a_inCombat) noexcept;

		// The caller decided this combat should hold automatic motion after it.
		void ArmPostCombatHold() noexcept { _holdArmed = true; }

		// Combat ended. Returns true (and starts the hold window) only when the
		// hold was armed; an unarmed combat must not delay automatic motion.
		[[nodiscard]] bool StartPostCombatHold(
			double a_nowSeconds, double a_holdSeconds) noexcept;

		// Automatic mode was turned off; drop the armed hold and any running
		// window immediately.
		void CancelPostCombatHold() noexcept;

		void Reset() noexcept;

		[[nodiscard]] bool InCombat() const noexcept { return _inCombat; }
		[[nodiscard]] double HoldUntil() const noexcept { return _holdUntil; }
		[[nodiscard]] bool AutomaticUnsealHeld(double a_nowSeconds) const noexcept
		{
			return _inCombat || a_nowSeconds < _holdUntil;
		}

	private:
		bool   _inCombat{ false };
		bool   _holdArmed{ false };
		double _holdUntil{ -1.0 };
	};
}
