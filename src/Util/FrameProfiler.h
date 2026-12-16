#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#ifndef SUIT_PROTOCOL_FRAME_PROFILER
#    if defined(SUIT_PROTOCOL_PROFILING) && SUIT_PROTOCOL_PROFILING
#        define SUIT_PROTOCOL_FRAME_PROFILER 1
#    else
#        define SUIT_PROTOCOL_FRAME_PROFILER 0
#    endif
#endif

namespace SuitProtocol
{
    enum class PerfZone : std::uint8_t
    {
        // Disjoint phases of RuntimeService::Tick.
        DrainCommands,
        ProxyMaintenance,
        AvailabilityCheck,
        PolicyObservation,
        ProtocolTick,
        HairMaintenance,
        Environment,
        CompanionTick,
        // Detail zones may nest inside the phases above or run in scene cues.
        ProxyClone,
        ProxyTargetLookup,
        ProxyAttach,
        ProxyDetach,
        SceneStart,
        SceneStop,
        HairLookup,
        HairSnapshot,
        HairMatch,
        HairUpdate,
        ProxyCloneNative,
        ProxyAttachNative,
        ProxyDetachNative,
        HelmetInventoryScan,
        ProxyTransformUpdate,
        OwnedRigSync,
        InitializeRuntime,
        AirlockPoll,
        FollowerRead,
        SceneEvent,
        Reconciliation,
        GroundGeometryLoad,
        RuntimeFitSolve,
        GripPrepare,
        MaterialSwap,
        FirstPersonFade,
        Count
    };

#if SUIT_PROTOCOL_FRAME_PROFILER
    class FrameProfiler
    {
    public:
        static constexpr bool kEnabled = true;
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

        static FrameProfiler& Get();

        explicit FrameProfiler(double spikeThresholdMs = kDefaultSpikeThresholdMs) : m_spikeThresholdMs(spikeThresholdMs) {}

        void BeginFrame() { BeginFrameAt(NowMs()); }
        double EndFrame() { return EndFrameAt(NowMs()); }
        void BeginFrameAt(double nowMs);
        double EndFrameAt(double nowMs);
        void Record(PerfZone zone, double milliseconds);
        void Reset() { *this = FrameProfiler{ m_spikeThresholdMs }; }

        double SpikeThresholdMs() const { return m_spikeThresholdMs; }
        const ZoneStats& Zone(PerfZone zone) const { return m_zones[static_cast<std::size_t>(zone)]; }
        std::uint64_t Frames() const { return m_frames; }
        std::uint64_t Spikes() const { return m_spikes; }
        double WorstFrameMs() const { return m_worstFrameTotalMs; }
        double PercentileUpperMs(unsigned percentile) const;
        void CountHelmetPolicyRead() { ++m_helmetPolicyReads; }
        void CountFollowerRead() { ++m_followerReads; }
        void CountFollowerEvent() { ++m_followerEvents; }

        std::string FormatLastFrame() const { return FormatFrame(m_lastFrameZoneMs, m_lastFrameTotalMs); }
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
        // One bounded increment per completed gameplay tick. The overflow
        // bucket uses the observed maximum as its upper bound.
        static constexpr std::array kTickBoundsMs{ 0.01, 0.025, 0.05, 0.1, 0.25, 0.5, 1., 2., 4., 8., 16. };
        std::array<std::uint64_t, kTickBoundsMs.size() + 1> m_tickHistogram{};
        std::array<ZoneStats, static_cast<std::size_t>(PerfZone::Count)> m_zones{};
    };
#else
    class FrameProfiler
    {
    public:
        static constexpr bool kEnabled = false;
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
            constexpr explicit Scope(PerfZone) noexcept {}
            constexpr Scope(FrameProfiler&, PerfZone) noexcept {}
            ~Scope() = default;
            Scope(const Scope&) = delete;
            Scope& operator=(const Scope&) = delete;
        };

        class ZoneDelta
        {
        public:
            constexpr ZoneDelta(const FrameProfiler&, PerfZone, PerfZone = PerfZone::Count) noexcept {}
            constexpr double Milliseconds() const noexcept { return 0.0; }
        };

        static FrameProfiler& Get() noexcept
        {
            static FrameProfiler profiler;
            return profiler;
        }

        constexpr explicit FrameProfiler(double = kDefaultSpikeThresholdMs) noexcept {}

        constexpr void BeginFrame() noexcept {}
        constexpr double EndFrame() noexcept { return 0.0; }
        constexpr void BeginFrameAt(double) noexcept {}
        constexpr double EndFrameAt(double) noexcept { return 0.0; }
        constexpr void Record(PerfZone, double) noexcept {}
        constexpr void Reset() noexcept {}

        constexpr double SpikeThresholdMs() const noexcept { return kDefaultSpikeThresholdMs; }
        const ZoneStats& Zone(PerfZone) const noexcept
        {
            static constexpr ZoneStats kEmpty{};
            return kEmpty;
        }
        constexpr std::uint64_t Frames() const noexcept { return 0; }
        constexpr std::uint64_t Spikes() const noexcept { return 0; }
        constexpr double WorstFrameMs() const noexcept { return 0.0; }
        constexpr double PercentileUpperMs(unsigned) const noexcept { return 0.0; }
        constexpr void CountHelmetPolicyRead() noexcept {}
        constexpr void CountFollowerRead() noexcept {}
        constexpr void CountFollowerEvent() noexcept {}

        std::string FormatLastFrame() const { return {}; }
        std::vector<std::string> SummaryLines() const
        {
            return { "frame profiler disabled in production build (build with --profiling=y)" };
        }
    };
#endif
}
