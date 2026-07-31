#pragma once

#include "Core/EnvironmentClassifier.h"

#include <atomic>
#include <cstdint>
#include <optional>

namespace SuitProtocol
{
	struct EnvironmentIdentity
	{
		std::uint32_t cellFormID{ 0 };
		std::uint32_t locationFormID{ 0 };
		std::uint32_t shipFormID{ 0 };

		bool operator==(const EnvironmentIdentity&) const = default;
	};

	struct EnvironmentProbe
	{
		EnvironmentIdentity identity;
		std::uint32_t       worldspaceFormID{ 0 };
		bool                playerPresent{ false };
		bool                cellAttached{ false };
		bool                cellInterior{ false };
		bool                cellExterior{ false };
		bool                usesPlanetGravity{ false };
		bool                locationNotSealed{ false };
		bool                shipNotSealed{ false };
		bool                shipInSpace{ false };
		std::optional<bool> breathablePlanetAtmosphere;
		float               vanillaHideValue{ 0.0F };

		[[nodiscard]] bool NotSealedEnvironment() const
		{
			return locationNotSealed || shipNotSealed;
		}
	};

	// Owns every piece of environment evidence and the generation counter that
	// keeps delayed explicit reports honest. Callers apply probes and reports;
	// Classify() folds the current evidence through ClassifyEnvironment.
	//
	// The generation is atomic because report producers stamp it from arbitrary
	// threads (Papyrus enqueue); every mutation of the evidence itself happens
	// on the game thread.
	class EnvironmentEvidenceTracker
	{
	public:
		[[nodiscard]] std::uint64_t Generation() const noexcept
		{
			return _generation.load(std::memory_order_acquire);
		}

		// Adopts a fresh probe. When the caller observed an identity change,
		// prior explicit and vanilla-policy evidence is invalidated and the
		// generation advances so in-flight reports for the old identity go
		// stale.
		void UpdateProbe(const EnvironmentProbe& a_probe, bool a_identityChanged);

		// Applies an explicit report stamped with a_generation. Returns false
		// when the stamp is stale. kUnknown releases the explicit report back
		// to the automatic evidence.
		[[nodiscard]] bool ApplyExplicitReport(
			EnvironmentClass a_environment, std::uint64_t a_generation);

		// Vanilla helmet policy observed hiding (true) or showing (false) the
		// helmet; the weakest breathable evidence.
		void SetVanillaBreathableEvidence(bool a_breathable);

		// Invalidates everything and advances the generation, so reports
		// enqueued before a load can never land after it.
		void Reset();

		[[nodiscard]] EnvironmentClassification Classify() const;

		[[nodiscard]] const EnvironmentIdentity& Identity() const noexcept
		{
			return _identity;
		}
		[[nodiscard]] const EnvironmentProbe& Probe() const noexcept
		{
			return _probe;
		}
		[[nodiscard]] bool HaveProbe() const noexcept { return _haveProbe; }

	private:
		std::atomic_uint64_t            _generation{ 1 };
		std::optional<EnvironmentClass> _explicitReport;
		bool                            _vanillaBreathableEvidence{ false };
		EnvironmentIdentity             _identity;
		EnvironmentProbe                _probe;
		bool                            _haveProbe{ false };
	};
}
