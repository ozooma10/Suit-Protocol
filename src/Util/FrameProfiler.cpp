#include "Util/FrameProfiler.h"

#include <algorithm>
#include <format>

namespace SuitProtocol
{
	namespace
	{
		constexpr std::array kZoneNames{
			"environmentProbe",
			"drainCommands",
			"proxyMaintenance",
			"availabilityCheck",
			"policyObservation",
			"protocolTick",
			"hairMaintenance",
			"proxyClone",
			"proxyTargetLookup",
			"proxyAttach",
			"proxyDetach",
			"sceneStart",
			"sceneStop",
			"profilesPoll",
			"hairLookup",
			"hairSnapshot",
			"hairMatch",
			"hairUpdate",
			"hoodLookup",
			"proxyCloneNative",
			"proxyAttachNative",
			"proxyDetachNative",
			"helmetInventoryScan"
		};
		static_assert(kZoneNames.size() ==
			static_cast<std::size_t>(PerfZone::kCount));

		// The detail zones after this index nest inside the phase zones before
		// it, so only the phases participate in the "other" remainder.
		constexpr std::size_t kFirstDetailZone =
			static_cast<std::size_t>(PerfZone::kProxyClone);

		// Below one microsecond a zone did not meaningfully run this frame.
		constexpr double kDisplayFloorMs = 0.001;
	}

	FrameProfiler::FrameProfiler(double a_spikeThresholdMs) :
		_spikeThresholdMs(a_spikeThresholdMs)
	{}

	double FrameProfiler::NowMs()
	{
		return std::chrono::duration<double, std::milli>(
			std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	void FrameProfiler::BeginFrame()
	{
		BeginFrameAt(NowMs());
	}

	double FrameProfiler::EndFrame()
	{
		return EndFrameAt(NowMs());
	}

	void FrameProfiler::BeginFrameAt(double a_nowMs)
	{
		_frameActive = true;
		_frameStartMs = a_nowMs;
		_frameZoneMs.fill(0.0);
	}

	double FrameProfiler::EndFrameAt(double a_nowMs)
	{
		if (!_frameActive) {
			return 0.0;
		}
		_frameActive = false;

		const double totalMs = a_nowMs - _frameStartMs;
		_lastFrameTotalMs = totalMs;
		_lastFrameZoneMs = _frameZoneMs;

		++_frames;
		_totalFrameMs += totalMs;
		if (totalMs >= _spikeThresholdMs) {
			++_spikes;
		}
		if (totalMs > _worstFrameTotalMs) {
			_worstFrameTotalMs = totalMs;
			_worstFrameZoneMs = _frameZoneMs;
		}
		return totalMs;
	}

	void FrameProfiler::Record(PerfZone a_zone, double a_milliseconds)
	{
		const auto index = static_cast<std::size_t>(a_zone);
		if (index >= _zones.size()) {
			return;
		}
		if (_frameActive) {
			_frameZoneMs[index] += a_milliseconds;
		}
		auto& stats = _zones[index];
		++stats.calls;
		stats.totalMs += a_milliseconds;
		stats.maxMs = std::max(stats.maxMs, a_milliseconds);
	}

	void FrameProfiler::Reset()
	{
		_frameActive = false;
		_lastFrameTotalMs = 0.0;
		_frameZoneMs.fill(0.0);
		_lastFrameZoneMs.fill(0.0);
		_worstFrameZoneMs.fill(0.0);
		_worstFrameTotalMs = 0.0;
		_frames = 0;
		_spikes = 0;
		_totalFrameMs = 0.0;
		_zones.fill(ZoneStats{});
	}

	const FrameProfiler::ZoneStats& FrameProfiler::Zone(PerfZone a_zone) const
	{
		return _zones[static_cast<std::size_t>(a_zone)];
	}

	std::string FrameProfiler::FormatFrame(
		const ZoneArray& a_zones, double a_totalMs)
	{
		std::string result = std::format("total {:.3f} ms", a_totalMs);
		double attributed = 0.0;
		for (std::size_t index = 0; index < a_zones.size(); ++index) {
			if (index < kFirstDetailZone) {
				attributed += a_zones[index];
			}
			if (a_zones[index] >= kDisplayFloorMs) {
				result += std::format(" | {} {:.3f}",
					kZoneNames[index], a_zones[index]);
			}
		}
		const double otherMs = a_totalMs - attributed;
		if (otherMs >= kDisplayFloorMs) {
			result += std::format(" | other {:.3f}", otherMs);
		}
		return result;
	}

	std::string FrameProfiler::FormatLastFrame() const
	{
		return FormatFrame(_lastFrameZoneMs, _lastFrameTotalMs);
	}

	std::vector<std::string> FrameProfiler::SummaryLines() const
	{
		std::vector<std::string> lines;
		if (_frames == 0) {
			lines.emplace_back("no frames recorded");
			return lines;
		}

		lines.push_back(std::format(
			"frames {}, mod time total {:.3f} ms, avg {:.4f} ms, "
			"spikes(>={:.3f} ms) {}",
			_frames, _totalFrameMs, _totalFrameMs / static_cast<double>(_frames),
			_spikeThresholdMs, _spikes));
		lines.push_back("worst frame: " +
			FormatFrame(_worstFrameZoneMs, _worstFrameTotalMs));

		for (std::size_t index = 0; index < _zones.size(); ++index) {
			const auto& stats = _zones[index];
			if (stats.calls == 0) {
				continue;
			}
			lines.push_back(std::format(
				"zone {}: calls {}, total {:.3f} ms, avg {:.4f} ms, max {:.3f} ms",
				kZoneNames[index], stats.calls, stats.totalMs,
				stats.totalMs / static_cast<double>(stats.calls), stats.maxMs));
		}
		return lines;
	}

	FrameProfiler& GetFrameProfiler()
	{
		static FrameProfiler profiler;
		return profiler;
	}
}
