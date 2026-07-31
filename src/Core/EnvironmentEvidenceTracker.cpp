#include "Core/EnvironmentEvidenceTracker.h"

namespace SuitProtocol
{
	void EnvironmentEvidenceTracker::UpdateProbe(
		const EnvironmentProbe& a_probe, bool a_identityChanged)
	{
		if (a_identityChanged) {
			_generation.fetch_add(1, std::memory_order_acq_rel);
			_explicitReport.reset();
			_vanillaBreathableEvidence = false;
		}

		_identity = a_probe.identity;
		_probe = a_probe;
		_haveProbe = a_probe.playerPresent;
	}

	bool EnvironmentEvidenceTracker::ApplyExplicitReport(
		EnvironmentClass a_environment, std::uint64_t a_generation)
	{
		if (a_generation != _generation.load(std::memory_order_acquire)) {
			return false;
		}

		if (a_environment == EnvironmentClass::kUnknown) {
			_explicitReport.reset();
		} else {
			_explicitReport = a_environment;
		}
		return true;
	}

	void EnvironmentEvidenceTracker::SetVanillaBreathableEvidence(
		bool a_breathable)
	{
		_vanillaBreathableEvidence = a_breathable;
	}

	void EnvironmentEvidenceTracker::Reset()
	{
		_generation.fetch_add(1, std::memory_order_acq_rel);
		_explicitReport.reset();
		_vanillaBreathableEvidence = false;
		_identity = {};
		_probe = {};
		_haveProbe = false;
	}

	EnvironmentClassification EnvironmentEvidenceTracker::Classify() const
	{
		return ClassifyEnvironment(EnvironmentEvidence{
			.explicitReport = _explicitReport,
			.notSealedEnvironment = _haveProbe && _probe.NotSealedEnvironment(),
			.exterior = _haveProbe && _probe.cellExterior,
			.breathablePlanetAtmosphere =
				_haveProbe ? _probe.breathablePlanetAtmosphere : std::nullopt,
			.vanillaBreathablePolicy = _vanillaBreathableEvidence
		});
	}
}
