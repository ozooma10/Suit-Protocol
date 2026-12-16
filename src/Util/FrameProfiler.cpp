#include "Util/FrameProfiler.h"

#if SUIT_PROTOCOL_FRAME_PROFILER

#include <algorithm>
#include <format>
#include <utility>

namespace SuitProtocol
{
    namespace
    {
        constexpr std::array kZoneNames{ "drainCommands", "proxyMaintenance", "availabilityCheck",
            "policyObservation", "protocolTick", "hairMaintenance", "environment", "companionTick", "proxyClone", "proxyTargetLookup", "proxyAttach",
            "proxyDetach", "sceneStart", "sceneStop", "hairLookup", "hairSnapshot", "hairMatch", "hairUpdate",
            "proxyCloneNative", "proxyAttachNative", "proxyDetachNative", "helmetInventoryScan", "proxyTransformUpdate",
            "ownedRigSync", "initializeRuntime", "airlockPoll", "followerRead", "sceneEvent", "reconciliation",
            "groundGeometryLoad", "runtimeFitSolve", "gripPrepare", "materialSwap", "firstPersonFade"
        };
        static_assert(kZoneNames.size() == static_cast<std::size_t>(PerfZone::Count));

        constexpr std::size_t kFirstDetailZone = static_cast<std::size_t>(PerfZone::ProxyClone);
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
        ++m_tickHistogram[std::lower_bound(kTickBoundsMs.begin(), kTickBoundsMs.end(), totalMs) - kTickBoundsMs.begin()];
        m_totalFrameMs += totalMs;
        if (totalMs >= m_spikeThresholdMs) ++m_spikes;
        if (totalMs > m_worstFrameTotalMs) {
            m_worstFrameTotalMs = totalMs;
            m_worstFrameZoneMs = m_frameZoneMs;
        }
        return totalMs;
    }

    double FrameProfiler::PercentileUpperMs(unsigned percentile) const
    {
        if (!m_frames) return 0.;
        percentile = std::clamp(percentile, 1U, 100U);
        auto rank = (m_frames / 100) * percentile + ((m_frames % 100) * percentile + 99) / 100;
        for (std::size_t i = 0; i < kTickBoundsMs.size(); ++i) {
            if (rank <= m_tickHistogram[i]) return kTickBoundsMs[i];
            rank -= m_tickHistogram[i];
        }
        return m_worstFrameTotalMs;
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
        lines.push_back(std::format("tick distribution: p50<={:.4f} ms, p95<={:.4f} ms, p99<={:.4f} ms",
            PercentileUpperMs(50), PercentileUpperMs(95), PercentileUpperMs(99)));
        lines.push_back(std::format("helmet policy reads {}, follower roster reads {}, follower change notifications {}",
            m_helmetPolicyReads, m_followerReads, m_followerEvents));
        for (std::size_t index = 0; index < m_zones.size(); ++index) {
            const auto& stats = m_zones[index];
            if (stats.calls == 0) continue;
            lines.push_back(std::format("zone {}: calls {}, total {:.3f} ms, avg {:.4f} ms, max {:.3f} ms", kZoneNames[index],
                stats.calls, stats.totalMs, stats.totalMs / static_cast<double>(stats.calls), stats.maxMs));
        }
        return lines;
    }
}
#endif
