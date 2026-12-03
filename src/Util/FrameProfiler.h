#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>
#ifdef SUIT_PROTOCOL_TEST_HOOKS
#include "Util/PerfHistogram.h"
#endif

namespace SuitProtocol
{
    // Wall-clock cost of Suit Protocol's game-thread work, attributed per zone.
    // A "frame" here is one RuntimeService::Tick. Synchronous scene cues can
    // also record detail zones outside that tick; those contribute to zone totals,
    // not tick totals. Recording and reporting run in the engine frame context.
    enum class PerfZone : std::uint8_t
    {
        // Disjoint phases of RuntimeService::Tick; their sum plus "other" is
        // the frame total.
        EnvironmentProbe,
        DrainCommands,
        ProxyMaintenance,
        AvailabilityCheck,
        PolicyObservation,
        ProtocolTick,
        HairMaintenance,
        // Detail zones may nest inside the phases above or run in scene cues.
        // Do not add them to the phase totals when attributing tick cost.
        ProxyClone,
        ProxyTargetLookup,
        ProxyAttach,
        ProxyDetach,
        SceneStart,
        SceneStop,
        ProfilesPoll,
        HairLookup,
        HairSnapshot,
        HairMatch,
        HairUpdate,
        // Native calls only, nested inside proxyClone/proxyAttach/proxyDetach.
        // Their parent zone includes validation and postconditions as well.
        ProxyCloneNative,
        ProxyAttachNative,
        ProxyDetachNative,
        HelmetInventoryScan,
        ProxyTransformUpdate,
        DepartureScan,
        OwnedRigSync,
        // Recorded only by test-hook builds (TestScope).
        PresentationRead,
        EnvironmentIdentity,
        ConditionEvaluation,
        CompanionTick,
        ProtocolLockWait,
        CommandLockWait,
        Initialization,
        Count
    };

    class FrameProfiler
    {
    public:
        // One rendered frame at 60 fps is ~16.7 ms and steady-state mod work
        // is microseconds. 4 ms (a quarter of the frame budget) separates
        // real regressions from the benign 1-2 ms OSF scene launches that a
        // 1 ms threshold logged on every transition.
        static constexpr double kDefaultSpikeThresholdMs = 4.0;

        struct ZoneStats
        {
            std::uint64_t calls{};
            double totalMs{};
            double maxMs{};
        };

        class Scope
        {
        public:
            explicit Scope(PerfZone zone) : Scope(Get(), zone) {}
            Scope(FrameProfiler& profiler, PerfZone zone) : m_profiler(profiler), m_zone(zone), m_start(std::chrono::steady_clock::now()) {}
            ~Scope() { m_profiler.Record(m_zone, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - m_start).count()); }
            Scope(const Scope&) = delete;
            Scope& operator=(const Scope&) = delete;

        private:
            FrameProfiler& m_profiler;
            PerfZone m_zone;
            std::chrono::steady_clock::time_point m_start;
        };

        // Extra private-fixture timing: a Scope in test-hook builds, nothing in
        // production, so production call sites need no #ifdef.
#ifdef SUIT_PROTOCOL_TEST_HOOKS
        using TestScope = Scope;
#else
        struct TestScope { explicit TestScope(PerfZone) {} };
#endif

        class ZoneDelta
        {
        public:
            ZoneDelta(const FrameProfiler& profiler, PerfZone first, PerfZone second = PerfZone::Count) :
                m_profiler(profiler), m_first(first), m_second(second), m_before(Total()) {}
            double Milliseconds() const { return Total() - m_before; }
        private:
            double Total() const { return m_profiler.Zone(m_first).totalMs +
                (m_second == PerfZone::Count ? 0.0 : m_profiler.Zone(m_second).totalMs); }
            const FrameProfiler& m_profiler;
            PerfZone m_first, m_second;
            double m_before;
        };

        // Process-wide instance shared by RuntimeService and StarfieldRuntime.
        static FrameProfiler& Get();

        explicit FrameProfiler(double spikeThresholdMs = kDefaultSpikeThresholdMs) : m_spikeThresholdMs(spikeThresholdMs) {}

        void BeginFrame() { BeginFrameAt(NowMs()); }
        // Folds the frame into the cumulative stats; returns its wall time in milliseconds.
        double EndFrame() { return EndFrameAt(NowMs()); }
        // Deterministic-clock variants for the unit tests.
        void BeginFrameAt(double nowMs);
        double EndFrameAt(double nowMs);
        void Record(PerfZone zone, double milliseconds);
        void Reset() { *this = FrameProfiler{ m_spikeThresholdMs }; }

        double SpikeThresholdMs() const { return m_spikeThresholdMs; }
        const ZoneStats& Zone(PerfZone zone) const { return m_zones[static_cast<std::size_t>(zone)]; }
        std::uint64_t Frames() const { return m_frames; }
        std::uint64_t Spikes() const { return m_spikes; }
        double WorstFrameMs() const { return m_worstFrameTotalMs; }
        void CountHelmetPolicyRead() { ++m_helmetPolicyReads; }
        void CountFollowerRead() { ++m_followerReads; }
        void CountFollowerEvent() { ++m_followerEvents; }
        // Test-hook counters; no-ops in production builds.
        void CountDepartureScan([[maybe_unused]] std::uint64_t references, [[maybe_unused]] std::uint64_t bases)
        {
#ifdef SUIT_PROTOCOL_TEST_HOOKS
            m_scanReferences += references; m_scanBases += bases; m_maxScanReferences = std::max(m_maxScanReferences, references);
#endif
        }
        void CountCommands([[maybe_unused]] std::uint64_t size)
        {
#ifdef SUIT_PROTOCOL_TEST_HOOKS
            m_commands += size; m_maxCommands = std::max(m_maxCommands, size);
#endif
        }

        // One line: the last-ended frame's total and every nonzero zone.
        std::string FormatLastFrame() const { return FormatFrame(m_lastFrameZoneMs, m_lastFrameTotalMs); }
        // Cumulative report since construction or the last Reset(), one logging-ready line per entry.
        std::vector<std::string> SummaryLines() const;

    private:
        using ZoneArray = std::array<double, static_cast<std::size_t>(PerfZone::Count)>;

        static std::string FormatFrame(const ZoneArray& zones, double totalMs);
        static double NowMs();

        double m_spikeThresholdMs;
        bool m_frameActive{};
        double m_frameStartMs{};
        double m_lastFrameTotalMs{};
        ZoneArray m_frameZoneMs{};
        ZoneArray m_lastFrameZoneMs{};
        ZoneArray m_worstFrameZoneMs{};
        double m_worstFrameTotalMs{};
        std::uint64_t m_frames{};
        std::uint64_t m_spikes{};
        std::uint64_t m_helmetPolicyReads{}, m_followerReads{}, m_followerEvents{};
        double m_totalFrameMs{};
        std::array<ZoneStats, static_cast<std::size_t>(PerfZone::Count)> m_zones{};
#ifdef SUIT_PROTOCOL_TEST_HOOKS
        PerfHistogram m_frameLatency;
        std::array<PerfHistogram, static_cast<std::size_t>(PerfZone::Count)> m_zoneLatency{};
        std::uint64_t m_scanReferences{}, m_scanBases{}, m_maxScanReferences{}, m_commands{}, m_maxCommands{};
#endif
    };
}
