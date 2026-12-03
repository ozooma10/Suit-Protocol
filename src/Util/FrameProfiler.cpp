#include "Util/FrameProfiler.h"

#include <algorithm>
#include <format>
#include <utility>

namespace SuitProtocol
{
    namespace
    {
        constexpr std::array kZoneNames{ "environmentProbe", "drainCommands", "proxyMaintenance", "availabilityCheck",
            "policyObservation", "protocolTick", "hairMaintenance", "proxyClone", "proxyTargetLookup", "proxyAttach",
            "proxyDetach", "sceneStart", "sceneStop", "profilesPoll", "hairLookup", "hairSnapshot", "hairMatch", "hairUpdate",
            "proxyCloneNative", "proxyAttachNative", "proxyDetachNative", "helmetInventoryScan", "proxyTransformUpdate",
            "departureScan", "ownedRigSync", "presentationRead", "environmentIdentity", "conditionEvaluation",
            "companionTick", "protocolLockWait", "commandLockWait", "initialization"
        };
        static_assert(kZoneNames.size() == static_cast<std::size_t>(PerfZone::Count));

        // Detail zones nest inside the phase zones before them, so only the
        // phases participate in the "other" remainder.
        constexpr std::size_t kFirstDetailZone = static_cast<std::size_t>(PerfZone::ProxyClone);

        // Below one microsecond a zone did not meaningfully run this frame.
        constexpr double kDisplayFloorMs = 0.001;
    }

    FrameProfiler& FrameProfiler::Get()
    {
        static FrameProfiler profiler;
        return profiler;
    }

    double FrameProfiler::NowMs()
    {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    void FrameProfiler::BeginFrameAt(double nowMs)
    {
        m_frameActive = true;
        m_frameStartMs = nowMs;
        m_frameZoneMs.fill(0.0);
    }

    double FrameProfiler::EndFrameAt(double nowMs)
    {
        if (!std::exchange(m_frameActive, false)) return 0.0;
        const double totalMs = nowMs - m_frameStartMs;
        m_lastFrameTotalMs = totalMs;
        m_lastFrameZoneMs = m_frameZoneMs;
        ++m_frames;
        m_totalFrameMs += totalMs;
#ifdef SUIT_PROTOCOL_TEST_HOOKS
        m_frameLatency.Record(totalMs);
#endif
        if (totalMs >= m_spikeThresholdMs) ++m_spikes;
        if (totalMs > m_worstFrameTotalMs) {
            m_worstFrameTotalMs = totalMs;
            m_worstFrameZoneMs = m_frameZoneMs;
        }
        return totalMs;
    }

    void FrameProfiler::Record(PerfZone zone, double milliseconds)
    {
        const auto index = static_cast<std::size_t>(zone);
        if (index >= m_zones.size()) return;
        if (m_frameActive) m_frameZoneMs[index] += milliseconds;
        auto& stats = m_zones[index];
        ++stats.calls;
        stats.totalMs += milliseconds;
        stats.maxMs = std::max(stats.maxMs, milliseconds);
#ifdef SUIT_PROTOCOL_TEST_HOOKS
        m_zoneLatency[index].Record(milliseconds);
#endif
    }

    std::string FrameProfiler::FormatFrame(const ZoneArray& zones, double totalMs)
    {
        auto result = std::format("total {:.3f} ms", totalMs);
        double attributed = 0.0;
        for (std::size_t index = 0; index < zones.size(); ++index) {
            if (index < kFirstDetailZone) attributed += zones[index];
            if (zones[index] >= kDisplayFloorMs) result += std::format(" | {} {:.3f}", kZoneNames[index], zones[index]);
        }
        if (const double otherMs = totalMs - attributed; otherMs >= kDisplayFloorMs) result += std::format(" | other {:.3f}", otherMs);
        return result;
    }

    std::vector<std::string> FrameProfiler::SummaryLines() const
    {
        if (m_frames == 0) return { "no frames recorded" };
        std::vector<std::string> lines;
        lines.push_back(std::format("frames {}, mod time total {:.3f} ms, avg {:.4f} ms, spikes(>={:.3f} ms) {}", m_frames,
            m_totalFrameMs, m_totalFrameMs / static_cast<double>(m_frames), m_spikeThresholdMs, m_spikes));
        lines.push_back("worst frame: " + FormatFrame(m_worstFrameZoneMs, m_worstFrameTotalMs));
        lines.push_back(std::format("helmet policy reads {}, follower roster reads {}, follower change notifications {}",
            m_helmetPolicyReads, m_followerReads, m_followerEvents));
        for (std::size_t index = 0; index < m_zones.size(); ++index) {
            const auto& stats = m_zones[index];
            if (stats.calls == 0) continue;
            lines.push_back(std::format("zone {}: calls {}, total {:.3f} ms, avg {:.4f} ms, max {:.3f} ms", kZoneNames[index],
                stats.calls, stats.totalMs, stats.totalMs / static_cast<double>(stats.calls), stats.maxMs));
        }
#ifdef SUIT_PROTOCOL_TEST_HOOKS
        const auto latency = [](std::string_view name, const PerfHistogram& samples) {
            return std::format("test latency {}: samples {}, p50<={:.6f} ms, p95<={:.6f} ms, p99<={:.6f} ms, overflow {} (fixed histogram; no sample drops)",
                name, samples.Count(), samples.UpperPercentile(0.50), samples.UpperPercentile(0.95), samples.UpperPercentile(0.99), samples.Overflow());
        };
        lines.push_back(latency("tick", m_frameLatency));
        lines.push_back(std::format("test counts: scan references {}, base acquisitions {}, max references/scan {}, commands drained {}, max commands/drain {}",
            m_scanReferences, m_scanBases, m_maxScanReferences, m_commands, m_maxCommands));
        for (std::size_t index = 0; index < m_zones.size(); ++index) {
            if (m_zoneLatency[index].Count()) lines.push_back(latency(kZoneNames[index], m_zoneLatency[index]));
        }
#endif
        return lines;
    }
}
