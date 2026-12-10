#pragma once

// Development-only multi-threaded profiler core for Suit Protocol (docs/PROFILING.md).
// Engine-free: zero SFSE / CommonLibSF includes, so `suit-protocol-profiler-test` compiles it directly.
//
// Threading model:
// - Each instrumented thread owns one ThreadState (allocated on first use, never freed).
//   Only the owner writes its per-site aggregates, nesting stack, and trace ring.
// - Reset() bumps a global capture epoch; threads lazily clear their tables on next entry.
// - Capture() reads aggregates with relaxed atomics and validates ring slots via per-slot
//   sequence locks (odd = writing, even = committed).
// - Tracks BOTH inclusive and exclusive (self) time AND inclusive/self heap allocations per site,
//   plus 32-bucket log2 duration histograms so per-scope p50/p95/p99 are always available.

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace SuitProtocol::Profiling
{
    // Embedded in every profiling DLL. Deploy and release packagers refuse any binary containing it.
    inline constexpr char kProfilingBuildMarker[] = "SuitProtocolProfilingBuild";

    inline constexpr std::uint32_t kMaxDescs = 512;          // registered sites per process (id 0 is invalid)
    inline constexpr std::uint32_t kMaxThreads = 256;        // instrumented threads per process
    inline constexpr std::uint32_t kMaxNestDepth = 64;       // tracked exclusive-time nesting depth
    inline constexpr std::uint32_t kHistogramBuckets = 32;   // bucket b counts durations in [2^(b-1), 2^b) QPC ticks
    inline constexpr std::uint32_t kDefaultRingEvents = 1u << 17;
    inline constexpr double        kGapFrameMs = 250.0;      // frames longer than this are loads/pauses/focus-loss

    enum class Mode : std::uint8_t
    {
        kOff,    // frame boundaries only (overhead baseline)
        kStats,  // per-thread aggregates + self time + histograms + allocs + per-frame mod cost
        kTrace   // stats + per-thread ring buffer for Chrome/Perfetto timeline
    };

    enum class Kind : std::uint8_t
    {
        kScope,
        kWait,     // SP_PROFILE_LOCK acquisition wait
        kCounter,
        kGauge
    };

    struct ScopeDesc
    {
        const char*                name;
        const char*                file;
        int                        line;
        std::atomic<std::uint32_t> id{ 0 }; // 0 unresolved, UINT32_MAX dropped (registry full)

        constexpr ScopeDesc(const char* a_name, const char* a_file, int a_line) noexcept :
            name(a_name), file(a_file), line(a_line)
        {}
    };

    namespace detail
    {
        struct ThreadState;

        inline std::atomic<Mode> g_mode{ Mode::kOff };

        std::uint64_t Ticks() noexcept;
        std::uint64_t Frequency() noexcept;
        void          RecordIntervalSlow(ScopeDesc& a_desc, std::uint64_t a_begin, std::uint64_t a_end) noexcept;
        void          CounterSlow(ScopeDesc& a_desc, std::int64_t a_delta) noexcept;
        void          GaugeSlow(ScopeDesc& a_desc, std::int64_t a_value) noexcept;

        // Nearest-rank percentile over an ascending span; 0 for empty.
        double NearestRank(std::span<const double> a_sorted, double a_percent) noexcept;
        // Upper-bound tick estimate from a 32-bucket log2 histogram; 0 for empty.
        std::uint64_t HistogramPercentileTicks(std::span<const std::uint64_t, kHistogramBuckets> a_hist,
            std::uint64_t a_count, std::uint64_t a_maxTicks, double a_percent) noexcept;

        // Defined in AllocationHooks.cpp: per-thread global operator new/delete counters.
        extern thread_local std::uint64_t t_allocCount;
        extern thread_local std::uint64_t t_allocBytes;
        extern thread_local std::uint64_t t_freeCount;
    }

    inline bool Enabled() noexcept { return detail::g_mode.load(std::memory_order_relaxed) != Mode::kOff; }
    inline std::uint64_t Now() noexcept { return Enabled() ? detail::Ticks() : 0; }

    class ScopeGuard
    {
    public:
        explicit ScopeGuard(ScopeDesc& a_desc) noexcept
        {
            if (Enabled()) {
                Begin(a_desc);
            }
        }
        ~ScopeGuard()
        {
            if (m_thread) {
                End();
            }
        }
        ScopeGuard(const ScopeGuard&) = delete;
        ScopeGuard& operator=(const ScopeGuard&) = delete;

    private:
        void Begin(ScopeDesc& a_desc) noexcept;
        void End() noexcept;

        detail::ThreadState* m_thread = nullptr;
        std::uint64_t        m_begin = 0;
        std::uint64_t        m_epoch = 0;
        std::uint64_t        m_allocs = 0;
        std::uint64_t        m_bytes = 0;
        std::uint32_t        m_id = 0;
        std::uint8_t         m_depth = 0;
    };

    inline void RecordInterval(ScopeDesc& a_desc, std::uint64_t a_begin, std::uint64_t a_end) noexcept
    {
        if (a_begin != 0 && a_end >= a_begin) {
            detail::RecordIntervalSlow(a_desc, a_begin, a_end);
        }
    }

    inline void Counter(ScopeDesc& a_desc, std::int64_t a_delta) noexcept
    {
        if (Enabled()) {
            detail::CounterSlow(a_desc, a_delta);
        }
    }

    inline void Gauge(ScopeDesc& a_desc, std::int64_t a_value) noexcept
    {
        if (Enabled()) {
            detail::GaugeSlow(a_desc, a_value);
        }
    }

    template <class F>
    auto Tagged(ScopeDesc& a_desc, F a_fn)
    {
        return [desc = &a_desc, fn = std::move(a_fn)](auto&&... a_args) mutable -> decltype(auto) {
            const ScopeGuard guard{ *desc };
            return fn(std::forward<decltype(a_args)>(a_args)...);
        };
    }

    // Call once per gameplay frame from the frame-drain thread.
    void FrameMark() noexcept;

    // Name the calling thread in stats/traces (and debugger via SetThreadDescription).
    void NameCurrentThread(const char* a_name) noexcept;

    // Instant annotation on the trace timeline.
    void Mark(std::string_view a_label);

    Mode CurrentMode() noexcept;
    void SetMode(Mode a_mode) noexcept;
    void Reset() noexcept;

    void          SetRingCapacity(std::uint32_t a_events) noexcept;
    std::uint32_t RingCapacity() noexcept;

    std::string_view ModeName(Mode a_mode) noexcept;

    struct DescInfo
    {
        std::string name;
        std::string category;
        std::string site; // file:line
        Kind        kind = Kind::kScope;
    };

    struct AggCopy
    {
        std::uint32_t                                id = 0;
        std::uint64_t                                count = 0;
        std::int64_t                                 total = 0;
        std::int64_t                                 selfTotal = 0;
        std::int64_t                                 min = 0;
        std::int64_t                                 max = 0;
        std::int64_t                                 last = 0;
        std::uint64_t                                lastAt = 0;
        std::uint64_t                                allocs = 0;
        std::uint64_t                                allocBytes = 0;
        std::uint64_t                                selfAllocs = 0;
        std::uint64_t                                selfAllocBytes = 0;
        std::array<std::uint32_t, kHistogramBuckets> histogram{};
    };

    struct EventCopy
    {
        std::uint64_t begin = 0;
        std::uint64_t end = 0; // counter delta or gauge value for kCounter / kGauge
        std::uint32_t tid = 0;
        std::uint32_t id = 0;
        std::uint32_t allocs = 0;
        std::uint32_t allocBytes = 0;
        Kind          kind = Kind::kScope;
        std::uint8_t  depth = 0;
    };

    struct ThreadCopy
    {
        std::uint32_t        tid = 0;
        std::uint32_t        osTid = 0;
        std::string          name;
        bool                 isMain = false;
        bool                 exited = false;
        bool                 current = false;
        std::uint64_t        events = 0;
        std::uint64_t        torn = 0;
        bool                 wrapped = false;
        std::vector<AggCopy> aggs;
    };

    struct FrameCopy
    {
        std::uint64_t index = 0;
        std::uint64_t begin = 0;
        std::uint64_t ticks = 0;
        std::uint64_t modTicks = 0;
        std::uint64_t modMainTicks = 0;
        std::uint64_t modWorkerTicks = 0;
        bool          modFinal = false;
    };

    struct MarkCopy
    {
        std::uint64_t at = 0;
        std::uint32_t tid = 0;
        std::string   label;
    };

    struct Snapshot
    {
        Mode                    mode = Mode::kOff;
        std::uint64_t           frequency = 0;
        std::uint64_t           startTicks = 0;
        std::uint64_t           endTicks = 0;
        std::string             startedAt; // UTC ISO-8601
        std::string             endedAt;
        std::uint32_t           ringCapacity = 0;
        std::uint32_t           droppedDescs = 0;
        std::uint32_t           droppedThreads = 0;
        std::vector<DescInfo>   descs; // index == id
        std::vector<ThreadCopy> threads;
        std::vector<EventCopy>  events; // trace mode only
        std::vector<FrameCopy>  frames;
        std::vector<MarkCopy>   marks;
    };

    Snapshot Capture();

    struct DumpMeta
    {
        std::string label;
        std::string reason;
        std::string plugin = "Suit Protocol";
        std::string dllVersion;
        std::string buildId;
        std::string gameVersion;
    };

    struct DumpResult
    {
        std::filesystem::path    stats;
        std::filesystem::path    trace; // empty unless trace mode
        std::vector<std::string> summary;
        std::string              error;
    };

    // Writes <stamp>-<label>.stats.json (and .trace.json in trace mode) via atomic temp-file rename.
    DumpResult Write(const Snapshot& a_snapshot, const std::filesystem::path& a_dir, const DumpMeta& a_meta);
} // namespace SuitProtocol::Profiling
