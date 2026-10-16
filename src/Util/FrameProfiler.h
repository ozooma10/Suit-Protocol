#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace SuitProtocol
{
	// Wall-clock cost of Suit Protocol's game-thread work, attributed per zone.
	// Everything the plugin does per frame happens inside RuntimeService::Tick,
	// so a "frame" here is one Tick. Single-threaded by design: recording and
	// reporting both run on the game thread (the dump command arrives through
	// the drained command queue), so there is no lock on the hot path.
	enum class PerfZone : std::uint8_t
	{
		// Disjoint phases of RuntimeService::Tick; their sum plus "other" is
		// the frame total.
		kEnvironmentProbe,
		kDrainCommands,
		kProxyMaintenance,
		kAvailabilityCheck,
		kPolicyObservation,
		kProtocolTick,
		kHairMaintenance,
		// One-shot operations. These nest INSIDE the phases above (a helmet
		// clone triggered by a cue runs under kDrainCommands), so the phase
		// rows already contain them; they exist to attribute a spike to the
		// specific expensive call.
		kProxyClone,
		kProxyTargetLookup,
		kProxyAttach,
		kProxyDetach,
		kSceneStart,
		kSceneStop,
		kProfilesPoll,
		kHairLookup,
		kHairSnapshot,
		kHairMatch,
		kHairUpdate,
		kHoodLookup,
		// Native calls only, nested inside proxyClone/proxyAttach/proxyDetach.
		// Their parent zone includes validation and postconditions as well.
		kProxyCloneNative,
		kProxyAttachNative,
		kProxyDetachNative,
		kCount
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
			std::uint64_t calls{ 0 };
			double        totalMs{ 0.0 };
			double        maxMs{ 0.0 };
		};

		class Scope
		{
		public:
			Scope(FrameProfiler& a_profiler, PerfZone a_zone) :
				_profiler(a_profiler),
				_zone(a_zone),
				_start(std::chrono::steady_clock::now())
			{}

			~Scope()
			{
				const auto elapsed = std::chrono::duration<double, std::milli>(
					std::chrono::steady_clock::now() - _start);
				_profiler.Record(_zone, elapsed.count());
			}

			Scope(const Scope&) = delete;
			Scope& operator=(const Scope&) = delete;

		private:
			FrameProfiler&                        _profiler;
			PerfZone                              _zone;
			std::chrono::steady_clock::time_point _start;
		};

		explicit FrameProfiler(
			double a_spikeThresholdMs = kDefaultSpikeThresholdMs);

		void BeginFrame();
		// Ends the frame and folds it into the cumulative stats; returns the
		// frame's total wall time in milliseconds.
		double EndFrame();
		void Record(PerfZone a_zone, double a_milliseconds);
		void Reset();

		[[nodiscard]] double SpikeThresholdMs() const { return _spikeThresholdMs; }
		[[nodiscard]] const ZoneStats& Zone(PerfZone a_zone) const;
		[[nodiscard]] std::uint64_t Frames() const { return _frames; }
		[[nodiscard]] std::uint64_t Spikes() const { return _spikes; }
		[[nodiscard]] double WorstFrameMs() const { return _worstFrameTotalMs; }

		// One line: the last-ended frame's total and every nonzero zone.
		[[nodiscard]] std::string FormatLastFrame() const;
		// Cumulative report since construction or the last Reset(), one
		// logging-ready line per entry.
		[[nodiscard]] std::vector<std::string> SummaryLines() const;

		// Deterministic-clock variants for the unit tests; the public
		// BeginFrame/EndFrame feed these from steady_clock.
		void BeginFrameAt(double a_nowMs);
		double EndFrameAt(double a_nowMs);

	private:
		using ZoneArray = std::array<double,
			static_cast<std::size_t>(PerfZone::kCount)>;

		[[nodiscard]] static std::string FormatFrame(
			const ZoneArray& a_zones, double a_totalMs);
		[[nodiscard]] static double NowMs();

		double        _spikeThresholdMs;
		bool          _frameActive{ false };
		double        _frameStartMs{ 0.0 };
		double        _lastFrameTotalMs{ 0.0 };
		ZoneArray     _frameZoneMs{};
		ZoneArray     _lastFrameZoneMs{};
		ZoneArray     _worstFrameZoneMs{};
		double        _worstFrameTotalMs{ 0.0 };
		std::uint64_t _frames{ 0 };
		std::uint64_t _spikes{ 0 };
		double        _totalFrameMs{ 0.0 };
		std::array<ZoneStats, static_cast<std::size_t>(PerfZone::kCount)>
			_zones{};
	};

	// Process-wide instance shared by RuntimeService and StarfieldRuntime.
	[[nodiscard]] FrameProfiler& GetFrameProfiler();
}
