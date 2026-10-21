#pragma once

#include "Core/EnvironmentClassifier.h"

#include <atomic>
#include <cstdint>
#include <optional>

namespace SuitProtocol
{
    struct EnvironmentIdentity
    {
        std::uint32_t cellFormID{};
        std::uint32_t locationFormID{};
        std::uint32_t shipFormID{};

        bool operator==(const EnvironmentIdentity&) const = default;
    };

    struct EnvironmentProbe
    {
        EnvironmentIdentity identity;
        std::uint32_t worldspaceFormID{};
        bool playerPresent{};
        bool cellAttached{};
        bool cellInterior{};
        bool cellExterior{};
        bool usesPlanetGravity{};
        bool locationNotSealed{};
        bool shipNotSealed{};
        bool shipInSpace{};
        std::optional<bool> breathablePlanetAtmosphere;
        float vanillaHideValue{};
        bool sealedAirlockInterior{};

        bool NotSealedEnvironment() const { return locationNotSealed || shipNotSealed; }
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
        std::uint64_t Generation() const noexcept { return m_generation.load(std::memory_order_acquire); }

        // Adopts a fresh probe. When the caller observed an identity change,
        // prior explicit and vanilla-policy evidence is invalidated and the
        // generation advances so in-flight reports for the old identity go
        // stale.
        void UpdateProbe(const EnvironmentProbe& probe, bool identityChanged);

        // Applies an explicit report stamped with generation. Returns false
        // when the stamp is stale. Unknown releases the explicit report back
        // to the automatic evidence.
        bool ApplyExplicitReport(EnvironmentClass environment, std::uint64_t generation);

        // Vanilla helmet policy observed hiding (true) or showing (false) the
        // helmet; the weakest breathable evidence.
        void SetVanillaBreathableEvidence(bool breathable) { m_vanillaBreathableEvidence = breathable; }

        // Invalidates everything and advances the generation, so reports
        // enqueued before a load can never land after it.
        void Reset();

        EnvironmentClassification Classify() const;

        const EnvironmentIdentity& Identity() const noexcept { return m_probe.identity; }
        const EnvironmentProbe& Probe() const noexcept { return m_probe; }
        bool HaveProbe() const noexcept { return m_haveProbe; }

    private:
        std::atomic_uint64_t m_generation{ 1 };
        std::optional<EnvironmentClass> m_explicitReport;
        bool m_vanillaBreathableEvidence{};
        EnvironmentProbe m_probe;
        bool m_haveProbe{};
    };
}
