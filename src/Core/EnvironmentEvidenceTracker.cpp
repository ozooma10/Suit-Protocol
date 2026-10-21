#include "Core/EnvironmentEvidenceTracker.h"

namespace SuitProtocol
{
    void EnvironmentEvidenceTracker::UpdateProbe(const EnvironmentProbe& probe, bool identityChanged)
    {
        if (identityChanged) {
            m_generation.fetch_add(1, std::memory_order_acq_rel);
            m_explicitReport.reset();
            m_vanillaBreathableEvidence = false;
        }
        m_probe = probe;
        m_haveProbe = probe.playerPresent;
    }

    bool EnvironmentEvidenceTracker::ApplyExplicitReport(EnvironmentClass environment, std::uint64_t generation)
    {
        if (generation != m_generation.load(std::memory_order_acquire)) return false;
        if (environment == EnvironmentClass::Unknown) m_explicitReport.reset();
        else m_explicitReport = environment;
        return true;
    }

    void EnvironmentEvidenceTracker::Reset()
    {
        m_generation.fetch_add(1, std::memory_order_acq_rel);
        m_explicitReport.reset();
        m_vanillaBreathableEvidence = false;
        m_probe = {};
        m_haveProbe = false;
    }

    EnvironmentClassification EnvironmentEvidenceTracker::Classify() const
    {
        return ClassifyEnvironment({
            .explicitReport = m_explicitReport,
            .notSealedEnvironment = m_haveProbe && m_probe.NotSealedEnvironment(),
            .exterior = m_haveProbe && m_probe.cellExterior,
            .breathablePlanetAtmosphere = m_haveProbe ? m_probe.breathablePlanetAtmosphere : std::nullopt,
            .vanillaBreathablePolicy = m_vanillaBreathableEvidence,
            .sealedAirlockInterior = m_haveProbe && m_probe.sealedAirlockInterior
        });
    }
}
