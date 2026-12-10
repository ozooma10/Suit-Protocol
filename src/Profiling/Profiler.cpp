// Development-only multi-threaded profiler core for Suit Protocol.
// Engine-free (no SFSE/CommonLibSF dependencies) so offline tests compile it directly.

#include "Profiling/Profiler.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <string_view>
#include <unordered_map>

#ifndef NOMINMAX
#    define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace SuitProtocol::Profiling
{
    namespace detail
    {
        namespace
        {
            // Keep the build safety marker unstripped in profiling DLLs so deploy/package guards always detect it.
            volatile const char* const g_keepMarker = kProfilingBuildMarker;

            constexpr std::uint32_t kDroppedId = std::numeric_limits<std::uint32_t>::max();
            constexpr std::size_t   kMaxFrames = 1u << 20;
            constexpr std::size_t   kMaxMarks = 4096;

            struct Agg
            {
                std::atomic<std::uint64_t> count{ 0 };
                std::atomic<std::int64_t>  total{ 0 };
                std::atomic<std::int64_t>  selfTotal{ 0 };
                std::atomic<std::int64_t>  min{ std::numeric_limits<std::int64_t>::max() };
                std::atomic<std::int64_t>  max{ std::numeric_limits<std::int64_t>::min() };
                std::atomic<std::int64_t>  last{ 0 };
                std::atomic<std::uint64_t> lastAt{ 0 };
                std::atomic<std::uint64_t> allocs{ 0 };
                std::atomic<std::uint64_t> allocBytes{ 0 };
                std::atomic<std::uint64_t> selfAllocs{ 0 };
                std::atomic<std::uint64_t> selfAllocBytes{ 0 };
                std::array<std::atomic<std::uint32_t>, kHistogramBuckets> histogram{};

                void Clear() noexcept
                {
                    count.store(0, std::memory_order_relaxed);
                    total.store(0, std::memory_order_relaxed);
                    selfTotal.store(0, std::memory_order_relaxed);
                    min.store(std::numeric_limits<std::int64_t>::max(), std::memory_order_relaxed);
                    max.store(std::numeric_limits<std::int64_t>::min(), std::memory_order_relaxed);
                    last.store(0, std::memory_order_relaxed);
                    lastAt.store(0, std::memory_order_relaxed);
                    allocs.store(0, std::memory_order_relaxed);
                    allocBytes.store(0, std::memory_order_relaxed);
                    selfAllocs.store(0, std::memory_order_relaxed);
                    selfAllocBytes.store(0, std::memory_order_relaxed);
                    for (auto& b : histogram) b.store(0, std::memory_order_relaxed);
                }
            };

            struct Slot
            {
                std::atomic<std::uint32_t> seq{ 0 }; // even = committed, odd = writing
                std::atomic<std::uint16_t> id{ 0 };
                std::atomic<std::uint8_t>  kind{ 0 };
                std::atomic<std::uint8_t>  depth{ 0 };
                std::atomic<std::uint64_t> begin{ 0 };
                std::atomic<std::uint64_t> end{ 0 };
                std::atomic<std::uint32_t> allocs{ 0 };
                std::atomic<std::uint32_t> allocBytes{ 0 };
            };
            static_assert(sizeof(Slot) == 32);

            struct Ring
            {
                explicit Ring(std::uint32_t a_capacity) :
                    capacity(a_capacity),
                    shift(static_cast<std::uint32_t>(std::countr_zero(a_capacity))),
                    slots(new (std::nothrow) Slot[a_capacity])
                {}

                const std::uint32_t        capacity;
                const std::uint32_t        shift;
                std::unique_ptr<Slot[]>    slots;
                std::atomic<std::uint64_t> head{ 0 };
            };

            struct DescEntry
            {
                const char* name = nullptr;
                const char* file = nullptr;
                int         line = 0;
                Kind        kind = Kind::kScope;
            };

            struct FrameRecord
            {
                std::uint64_t index = 0;
                std::uint64_t begin = 0;
                std::uint64_t ticks = 0;
                std::uint64_t modTicks = 0;
                std::uint64_t modMainTicks = 0;
                std::uint64_t modWorkerTicks = 0;
                bool          modFinal = false;
            };

            struct MarkRecord
            {
                std::uint64_t at = 0;
                std::uint32_t tid = 0;
                std::string   label;
            };

            std::uint64_t QueryFreq() noexcept
            {
                LARGE_INTEGER f{};
                ::QueryPerformanceFrequency(&f);
                return f.QuadPart > 0 ? static_cast<std::uint64_t>(f.QuadPart) : 10'000'000ULL;
            }

            std::string UtcNowIso()
            {
                return std::format("{:%FT%T}Z", std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now()));
            }

            std::uint32_t HistogramBucket(std::uint64_t a_ticks) noexcept
            {
                if (a_ticks == 0) return 0;
                const auto b = static_cast<std::uint32_t>(std::bit_width(a_ticks));
                return std::min(b, kHistogramBuckets - 1);
            }

            std::string ExtractCategory(std::string_view a_name)
            {
                const auto dot = a_name.find('.');
                return dot == std::string_view::npos ? std::string(a_name) : std::string(a_name.substr(0, dot));
            }

            std::string ShortFileName(const char* a_file)
            {
                if (!a_file) return {};
                std::string_view sv{ a_file };
                const auto slash = sv.find_last_of("\\/");
                if (slash != std::string_view::npos) sv = sv.substr(slash + 1);
                return std::string(sv);
            }

            std::string SanitizeLabel(std::string_view a_label)
            {
                std::string out;
                out.reserve(std::min<std::size_t>(a_label.size(), 64));
                for (const char c : a_label) {
                    if (out.size() >= 64) break;
                    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_') {
                        out.push_back(c);
                    } else if (c == ' ' || c == '.' || c == '/' || c == '\\') {
                        out.push_back('-');
                    }
                }
                return out.empty() ? "session" : out;
            }
            struct ScopedAllocIgnore
            {
                std::uint64_t allocs = t_allocCount;
                std::uint64_t bytes = t_allocBytes;
                std::uint64_t frees = t_freeCount;

                ~ScopedAllocIgnore() noexcept
                {
                    t_allocCount = allocs;
                    t_allocBytes = bytes;
                    t_freeCount = frees;
                }
            };
        } // namespace

        struct ThreadState
        {
            std::uint32_t                               tid = 0;
            std::uint32_t                               osTid = 0;
            std::atomic<bool>                           exited{ false };
            std::atomic<std::uint64_t>                  epoch{ 0 };
            std::uint32_t                               depth = 0;
            std::shared_ptr<Ring>                       ring;
            bool                                        traceAllocationFailed = false;
            std::uint64_t                               completedTicks = 0;
            // While idle: completedTicks. While in root scope: completedTicks - entryTicks (negative).
            std::atomic<std::int64_t>                   rootClock{ 0 };
            std::array<std::uint64_t, kMaxNestDepth>    childTicks{};
            std::array<std::uint64_t, kMaxNestDepth>    childAllocs{};
            std::array<std::uint64_t, kMaxNestDepth>    childAllocBytes{};
            std::array<Agg, kMaxDescs>                  aggs{};
            std::uint64_t                               lastSampledModTicks = 0; // FrameMark reader only
            std::mutex                                  nameLock;
            std::string                                 name;
            std::atomic<bool>                           isMain{ false };

            void SyncEpoch(std::uint64_t a_targetEpoch) noexcept
            {
                if (epoch.load(std::memory_order_relaxed) == a_targetEpoch) return;
                for (auto& agg : aggs) agg.Clear();
                completedTicks = 0;
                rootClock.store(0, std::memory_order_relaxed);
                childTicks.fill(0);
                childAllocs.fill(0);
                childAllocBytes.fill(0);
                traceAllocationFailed = false;
                epoch.store(a_targetEpoch, std::memory_order_release);
            }

            void EnsureRing(std::uint32_t a_capacity) noexcept;

            void AppendRing(std::uint32_t a_id, Kind a_kind, std::uint32_t a_depth,
                            std::uint64_t a_begin, std::uint64_t a_end,
                            std::uint64_t a_allocs, std::uint64_t a_allocBytes) noexcept
            {
                if (!ring) return;
                const std::uint64_t idx = ring->head.load(std::memory_order_relaxed);
                const std::uint32_t slotIdx = static_cast<std::uint32_t>(idx & (ring->capacity - 1));
                const std::uint32_t lap = static_cast<std::uint32_t>(idx >> ring->shift);
                auto& slot = ring->slots[slotIdx];
                const std::uint32_t oddSeq = ((lap + 1U) << 1U) - 1U;
                slot.seq.store(oddSeq, std::memory_order_release);
                slot.id.store(static_cast<std::uint16_t>(a_id), std::memory_order_relaxed);
                slot.kind.store(static_cast<std::uint8_t>(a_kind), std::memory_order_relaxed);
                slot.depth.store(static_cast<std::uint8_t>(std::min<std::uint32_t>(a_depth, 255U)), std::memory_order_relaxed);
                slot.begin.store(a_begin, std::memory_order_relaxed);
                slot.end.store(a_end, std::memory_order_relaxed);
                slot.allocs.store(static_cast<std::uint32_t>(std::min<std::uint64_t>(a_allocs, UINT32_MAX)), std::memory_order_relaxed);
                slot.allocBytes.store(static_cast<std::uint32_t>(std::min<std::uint64_t>(a_allocBytes, UINT32_MAX)), std::memory_order_relaxed);
                slot.seq.store(oddSeq + 1U, std::memory_order_release);
                ring->head.store(idx + 1, std::memory_order_release);
            }
        };

        namespace
        {
            struct Registry
            {
                std::uint64_t                 frequency = QueryFreq();
                std::mutex                    lock;
                std::array<DescEntry, kMaxDescs> descs{};
                std::uint32_t                 descCount = 1; // 0 is reserved/invalid
                std::atomic<std::uint32_t>    droppedDescs{ 0 };

                std::array<ThreadState*, kMaxThreads> threads{};
                std::atomic<std::uint32_t>    threadCount{ 0 };
                std::atomic<std::uint32_t>    droppedThreads{ 0 };

                std::atomic<std::uint64_t>    epoch{ 1 };
                std::atomic<std::uint32_t>    ringCapacity{ kDefaultRingEvents };
                std::uint64_t                 windowStartTicks = 0;
                std::string                   windowStartIso;

                std::mutex                    frameLock;
                std::vector<FrameRecord>      frames;
                std::uint64_t                 lastFrameTicks = 0;
                std::uint64_t                 frameIndex = 0;
                std::uint64_t                 frameEpoch = 0;

                std::mutex                    markLock;
                std::vector<MarkRecord>       marks;

                Registry()
                {
                    (void)g_keepMarker;
                    windowStartTicks = Ticks();
                    windowStartIso = UtcNowIso();
                    frames.reserve(4096);
                }
            };

            // Intentionally leaked process-lifetime singleton so detached threads / TLS teardown never race destruction.
            Registry& Reg()
            {
                static auto* reg = new Registry;
                return *reg;
            }

            struct ThreadLifetime
            {
                ThreadState* state = nullptr;
                ~ThreadLifetime()
                {
                    if (state) {
                        state->exited.store(true, std::memory_order_release);
                    }
                }
            };

            thread_local ThreadLifetime t_thread;

            ThreadState* GetOrRegisterThread() noexcept
            {
                if (t_thread.state) return t_thread.state;
                ScopedAllocIgnore ignoreProfilerAllocs;
                try {
                    auto& reg = Reg();
                    std::scoped_lock lock{ reg.lock };
                    const std::uint32_t count = reg.threadCount.load(std::memory_order_relaxed);
                    if (count >= kMaxThreads) {
                        reg.droppedThreads.fetch_add(1, std::memory_order_relaxed);
                        return nullptr;
                    }
                    auto* state = new (std::nothrow) ThreadState();
                    if (!state) return nullptr;
                    state->tid = count + 1;
                    state->osTid = ::GetCurrentThreadId();
                    try {
                        state->name = std::format("thread-{}", state->osTid);
                    } catch (...) {}
                    state->epoch.store(reg.epoch.load(std::memory_order_acquire), std::memory_order_relaxed);
                    reg.threads[count] = state;
                    reg.threadCount.store(count + 1, std::memory_order_release);
                    t_thread.state = state;
                    return state;
                } catch (...) {
                    return nullptr;
                }
            }

            std::uint32_t ResolveDesc(ScopeDesc& a_desc, Kind a_kind) noexcept
            {
                std::uint32_t id = a_desc.id.load(std::memory_order_acquire);
                if (id != 0) return id;
                auto& reg = Reg();
                std::scoped_lock lock{ reg.lock };
                id = a_desc.id.load(std::memory_order_relaxed);
                if (id != 0) return id;
                const std::string_view targetName = a_desc.name ? a_desc.name : "";
                for (std::uint32_t existing = 1; existing < reg.descCount; ++existing) {
                    const auto& entry = reg.descs[existing];
                    if (entry.kind == a_kind && entry.name && std::string_view{ entry.name } == targetName) {
                        a_desc.id.store(existing, std::memory_order_release);
                        return existing;
                    }
                }
                if (reg.descCount >= kMaxDescs) {
                    a_desc.id.store(kDroppedId, std::memory_order_release);
                    reg.droppedDescs.fetch_add(1, std::memory_order_relaxed);
                    return kDroppedId;
                }
                id = reg.descCount++;
                reg.descs[id] = DescEntry{ a_desc.name, a_desc.file, a_desc.line, a_kind };
                a_desc.id.store(id, std::memory_order_release);
                return id;
            }

            void RecordDurationAgg(Agg& a_agg, std::uint64_t a_elapsed, std::uint64_t a_self,
                                   std::uint64_t a_allocs, std::uint64_t a_allocBytes,
                                   std::uint64_t a_selfAllocs, std::uint64_t a_selfAllocBytes) noexcept
            {
                const auto e = static_cast<std::int64_t>(a_elapsed);
                const auto s = static_cast<std::int64_t>(a_self);
                a_agg.count.store(a_agg.count.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
                a_agg.total.store(a_agg.total.load(std::memory_order_relaxed) + e, std::memory_order_relaxed);
                a_agg.selfTotal.store(a_agg.selfTotal.load(std::memory_order_relaxed) + s, std::memory_order_relaxed);
                if (e < a_agg.min.load(std::memory_order_relaxed)) a_agg.min.store(e, std::memory_order_relaxed);
                if (e > a_agg.max.load(std::memory_order_relaxed)) a_agg.max.store(e, std::memory_order_relaxed);
                a_agg.allocs.store(a_agg.allocs.load(std::memory_order_relaxed) + a_allocs, std::memory_order_relaxed);
                a_agg.allocBytes.store(a_agg.allocBytes.load(std::memory_order_relaxed) + a_allocBytes, std::memory_order_relaxed);
                a_agg.selfAllocs.store(a_agg.selfAllocs.load(std::memory_order_relaxed) + a_selfAllocs, std::memory_order_relaxed);
                a_agg.selfAllocBytes.store(a_agg.selfAllocBytes.load(std::memory_order_relaxed) + a_selfAllocBytes, std::memory_order_relaxed);
                const auto bucket = HistogramBucket(a_elapsed);
                a_agg.histogram[bucket].store(a_agg.histogram[bucket].load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
            }
        } // namespace

        void ThreadState::EnsureRing(std::uint32_t a_capacity) noexcept
        {
            if (ring && ring->capacity == a_capacity) return;
            if (traceAllocationFailed) return;
            ScopedAllocIgnore ignoreProfilerAllocs;
            try {
                auto* raw = new (std::nothrow) Ring(a_capacity);
                if (!raw || !raw->slots) {
                    delete raw;
                    traceAllocationFailed = true;
                    return;
                }
                std::shared_ptr<Ring> fresh(raw);
                std::scoped_lock lock{ Reg().lock };
                ring = std::move(fresh);
            } catch (...) {
                traceAllocationFailed = true;
            }
        }

        std::uint64_t Ticks() noexcept
        {
            LARGE_INTEGER v{};
            ::QueryPerformanceCounter(&v);
            return static_cast<std::uint64_t>(v.QuadPart);
        }

        std::uint64_t Frequency() noexcept
        {
            return Reg().frequency;
        }

        double NearestRank(std::span<const double> a_sorted, double a_percent) noexcept
        {
            if (a_sorted.empty()) return 0.0;
            const double p = std::clamp(a_percent, 0.0, 100.0);
            if (p <= 0.0) return a_sorted.front();
            const auto rank = static_cast<std::size_t>(std::ceil((p / 100.0) * static_cast<double>(a_sorted.size())));
            const std::size_t idx = rank > 0 ? std::min(rank - 1, a_sorted.size() - 1) : 0;
            return a_sorted[idx];
        }

        std::uint64_t HistogramPercentileTicks(std::span<const std::uint64_t, kHistogramBuckets> a_hist,
                                               std::uint64_t a_count, std::uint64_t a_maxTicks, double a_percent) noexcept
        {
            if (a_count == 0) return 0;
            const double p = std::clamp(a_percent, 0.0, 100.0);
            const auto rank = std::max<std::uint64_t>(1,
                static_cast<std::uint64_t>(std::ceil((p / 100.0) * static_cast<double>(a_count))));
            std::uint64_t cumulative = 0;
            for (std::uint32_t b = 0; b < kHistogramBuckets; ++b) {
                cumulative += a_hist[b];
                if (cumulative >= rank) {
                    const std::uint64_t upper = b == 0 ? 0ULL : ((1ULL << b) - 1ULL);
                    return std::min(upper, a_maxTicks);
                }
            }
            return a_maxTicks;
        }

        void RecordIntervalSlow(ScopeDesc& a_desc, std::uint64_t a_begin, std::uint64_t a_end) noexcept
        {
            if (!Enabled()) return;
            auto* thread = GetOrRegisterThread();
            if (!thread) return;
            const auto id = ResolveDesc(a_desc, Kind::kWait);
            if (id == kDroppedId || id >= kMaxDescs) return;
            auto& reg = Reg();
            const std::uint64_t ep = reg.epoch.load(std::memory_order_acquire);
            thread->SyncEpoch(ep);
            const std::uint64_t elapsed = a_end >= a_begin ? (a_end - a_begin) : 0;
            if (thread->depth == 0) {
                thread->completedTicks += elapsed;
                thread->rootClock.store(static_cast<std::int64_t>(thread->completedTicks), std::memory_order_release);
            } else if (thread->depth <= kMaxNestDepth) {
                thread->childTicks[thread->depth - 1] += elapsed;
            }
            RecordDurationAgg(thread->aggs[id], elapsed, elapsed, 0, 0, 0, 0);
            if (g_mode.load(std::memory_order_relaxed) == Mode::kTrace) {
                thread->EnsureRing(reg.ringCapacity.load(std::memory_order_relaxed));
                thread->AppendRing(id, Kind::kWait, thread->depth, a_begin, a_end, 0, 0);
            }
        }

        void CounterSlow(ScopeDesc& a_desc, std::int64_t a_delta) noexcept
        {
            auto* thread = GetOrRegisterThread();
            if (!thread) return;
            const auto id = ResolveDesc(a_desc, Kind::kCounter);
            if (id == kDroppedId || id >= kMaxDescs) return;
            auto& reg = Reg();
            const std::uint64_t ep = reg.epoch.load(std::memory_order_acquire);
            thread->SyncEpoch(ep);
            auto& agg = thread->aggs[id];
            agg.count.store(agg.count.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
            agg.total.store(agg.total.load(std::memory_order_relaxed) + a_delta, std::memory_order_relaxed);
            agg.last.store(a_delta, std::memory_order_relaxed);
            const auto now = Ticks();
            agg.lastAt.store(now, std::memory_order_relaxed);
            if (g_mode.load(std::memory_order_relaxed) == Mode::kTrace) {
                thread->EnsureRing(reg.ringCapacity.load(std::memory_order_relaxed));
                thread->AppendRing(id, Kind::kCounter, thread->depth, now, static_cast<std::uint64_t>(a_delta), 0, 0);
            }
        }

        void GaugeSlow(ScopeDesc& a_desc, std::int64_t a_value) noexcept
        {
            auto* thread = GetOrRegisterThread();
            if (!thread) return;
            const auto id = ResolveDesc(a_desc, Kind::kGauge);
            if (id == kDroppedId || id >= kMaxDescs) return;
            auto& reg = Reg();
            const std::uint64_t ep = reg.epoch.load(std::memory_order_acquire);
            thread->SyncEpoch(ep);
            auto& agg = thread->aggs[id];
            agg.count.store(agg.count.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
            agg.total.store(agg.total.load(std::memory_order_relaxed) + a_value, std::memory_order_relaxed);
            if (a_value < agg.min.load(std::memory_order_relaxed)) agg.min.store(a_value, std::memory_order_relaxed);
            if (a_value > agg.max.load(std::memory_order_relaxed)) agg.max.store(a_value, std::memory_order_relaxed);
            agg.last.store(a_value, std::memory_order_relaxed);
            const auto now = Ticks();
            agg.lastAt.store(now, std::memory_order_relaxed);
            if (g_mode.load(std::memory_order_relaxed) == Mode::kTrace) {
                thread->EnsureRing(reg.ringCapacity.load(std::memory_order_relaxed));
                thread->AppendRing(id, Kind::kGauge, thread->depth, now, static_cast<std::uint64_t>(a_value), 0, 0);
            }
        }
    } // namespace detail

    void ScopeGuard::Begin(ScopeDesc& a_desc) noexcept
    {
        auto* thread = detail::GetOrRegisterThread();
        if (!thread) return;
        const auto id = detail::ResolveDesc(a_desc, Kind::kScope);
        if (id == detail::kDroppedId || id >= kMaxDescs) return;
        auto& reg = detail::Reg();
        const std::uint64_t ep = reg.epoch.load(std::memory_order_acquire);
        thread->SyncEpoch(ep);

        m_thread = thread;
        m_id = id;
        m_epoch = ep;
        m_depth = thread->depth;
        if (m_depth < kMaxNestDepth) {
            thread->childTicks[m_depth] = 0;
            thread->childAllocs[m_depth] = 0;
            thread->childAllocBytes[m_depth] = 0;
        }
        ++thread->depth;

        m_allocs = detail::t_allocCount;
        m_bytes = detail::t_allocBytes;
        m_begin = detail::Ticks();
        if (m_depth == 0) {
            const auto rc = static_cast<std::int64_t>(thread->completedTicks) - static_cast<std::int64_t>(m_begin);
            thread->rootClock.store(rc, std::memory_order_release);
        }
    }

    void ScopeGuard::End() noexcept
    {
        const std::uint64_t endTicks = detail::Ticks();
        const std::uint64_t allocsDelta = detail::t_allocCount - m_allocs;
        const std::uint64_t bytesDelta = detail::t_allocBytes - m_bytes;
        const std::uint64_t elapsed = endTicks >= m_begin ? (endTicks - m_begin) : 0;

        auto* thread = m_thread;
        m_thread = nullptr;
        if (thread->depth > 0) --thread->depth;

        auto& reg = detail::Reg();
        const std::uint64_t currentEpoch = reg.epoch.load(std::memory_order_acquire);
        if (thread->epoch.load(std::memory_order_relaxed) != currentEpoch) {
            thread->SyncEpoch(currentEpoch);
            return;
        }
        if (m_epoch != currentEpoch) {
            if (m_depth == 0) {
                thread->rootClock.store(static_cast<std::int64_t>(thread->completedTicks), std::memory_order_release);
            }
            return;
        }

        std::uint64_t selfTicks = elapsed;
        std::uint64_t selfAllocs = allocsDelta;
        std::uint64_t selfBytes = bytesDelta;
        if (m_depth < kMaxNestDepth) {
            const std::uint64_t ct = thread->childTicks[m_depth];
            const std::uint64_t ca = thread->childAllocs[m_depth];
            const std::uint64_t cb = thread->childAllocBytes[m_depth];
            selfTicks = elapsed > ct ? (elapsed - ct) : 0;
            selfAllocs = allocsDelta > ca ? (allocsDelta - ca) : 0;
            selfBytes = bytesDelta > cb ? (bytesDelta - cb) : 0;
        }
        if (m_depth > 0 && (m_depth - 1) < kMaxNestDepth) {
            thread->childTicks[m_depth - 1] += elapsed;
            thread->childAllocs[m_depth - 1] += allocsDelta;
            thread->childAllocBytes[m_depth - 1] += bytesDelta;
        } else if (m_depth == 0) {
            thread->completedTicks += elapsed;
            thread->rootClock.store(static_cast<std::int64_t>(thread->completedTicks), std::memory_order_release);
        }

        detail::RecordDurationAgg(thread->aggs[m_id], elapsed, selfTicks, allocsDelta, bytesDelta, selfAllocs, selfBytes);
        if (detail::g_mode.load(std::memory_order_relaxed) == Mode::kTrace) {
            thread->EnsureRing(reg.ringCapacity.load(std::memory_order_relaxed));
            thread->AppendRing(m_id, Kind::kScope, m_depth, m_begin, endTicks, allocsDelta, bytesDelta);
        }
    }

    void FrameMark() noexcept
    {
        auto& reg = detail::Reg();
        const std::uint64_t now = detail::Ticks();
        auto* mainThread = detail::GetOrRegisterThread();
        if (mainThread) {
            mainThread->isMain.store(true, std::memory_order_relaxed);
        }

        std::scoped_lock lock{ reg.frameLock };
        const std::uint64_t currentEpoch = reg.epoch.load(std::memory_order_acquire);
        const std::uint32_t count = reg.threadCount.load(std::memory_order_acquire);
        if (reg.frameEpoch != currentEpoch) {
            reg.frameEpoch = currentEpoch;
            reg.lastFrameTicks = now;
            reg.frameIndex = 0;
            reg.frames.clear();
            for (std::uint32_t i = 0; i < count; ++i) {
                auto* t = reg.threads[i];
                if (!t) continue;
                t->lastSampledModTicks = 0;
            }
            return;
        }

        const std::uint64_t prev = reg.lastFrameTicks;
        reg.lastFrameTicks = now;
        const std::uint64_t frameTicks = now >= prev ? (now - prev) : 0;

        std::uint64_t modMainTicks = 0;
        std::uint64_t modWorkerTicks = 0;
        const bool active = Enabled();
        if (active) {
            for (std::uint32_t i = 0; i < count; ++i) {
                auto* t = reg.threads[i];
                if (!t || t->epoch.load(std::memory_order_acquire) != currentEpoch) continue;
                const std::int64_t rc = t->rootClock.load(std::memory_order_acquire);
                std::uint64_t cum = 0;
                if (rc >= 0) {
                    cum = static_cast<std::uint64_t>(rc);
                } else {
                    const std::int64_t activeCum = rc + static_cast<std::int64_t>(now);
                    cum = activeCum > 0 ? static_cast<std::uint64_t>(activeCum) : 0;
                }
                const std::uint64_t delta = cum >= t->lastSampledModTicks ? (cum - t->lastSampledModTicks) : 0;
                t->lastSampledModTicks = std::max(t->lastSampledModTicks, cum);
                if (t == mainThread || t->isMain.load(std::memory_order_relaxed)) {
                    modMainTicks += delta;
                } else {
                    modWorkerTicks += delta;
                }
            }
        }

        if (reg.frames.size() < detail::kMaxFrames) {
            reg.frames.push_back(detail::FrameRecord{
                .index = ++reg.frameIndex,
                .begin = prev,
                .ticks = frameTicks,
                .modTicks = modMainTicks + modWorkerTicks,
                .modMainTicks = modMainTicks,
                .modWorkerTicks = modWorkerTicks,
                .modFinal = active
            });
        }
    }

    void NameCurrentThread(const char* a_name) noexcept
    {
        if (!a_name || !*a_name) return;
        if (auto* thread = detail::GetOrRegisterThread()) {
            try {
                std::scoped_lock lock{ thread->nameLock };
                thread->name = a_name;
            } catch (...) {}
        }
        // Best-effort debugger thread naming via kernel32 SetThreadDescription.
        using SetThreadDescFn = HRESULT(WINAPI*)(HANDLE, PCWSTR);
        static const auto fn = reinterpret_cast<SetThreadDescFn>(
            ::GetProcAddress(::GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription"));
        if (fn) {
            wchar_t wide[128]{};
            const int n = ::MultiByteToWideChar(CP_UTF8, 0, a_name, -1, wide, 127);
            if (n > 0) (void)fn(::GetCurrentThread(), wide);
        }
    }

    void Mark(std::string_view a_label)
    {
        detail::ScopedAllocIgnore ignoreProfilerAllocs;
        auto& reg = detail::Reg();
        auto* thread = detail::GetOrRegisterThread();
        const std::uint32_t tid = thread ? thread->tid : 0;
        const std::uint64_t now = detail::Ticks();
        std::scoped_lock lock{ reg.markLock };
        if (reg.marks.size() < detail::kMaxMarks) {
            reg.marks.push_back(detail::MarkRecord{ now, tid, std::string(a_label) });
        }
    }

    Mode CurrentMode() noexcept { return detail::g_mode.load(std::memory_order_acquire); }
    void SetMode(Mode a_mode) noexcept { detail::g_mode.store(a_mode, std::memory_order_release); }

    void Reset() noexcept
    {
        auto& reg = detail::Reg();
        const std::uint64_t now = detail::Ticks();
        const std::uint64_t nextEpoch = reg.epoch.fetch_add(1, std::memory_order_acq_rel) + 1;
        {
            std::scoped_lock lock{ reg.lock };
            reg.windowStartTicks = now;
            reg.windowStartIso = detail::UtcNowIso();
        }
        {
            std::scoped_lock lock{ reg.frameLock };
            reg.frames.clear();
            reg.lastFrameTicks = now;
            reg.frameIndex = 0;
            reg.frameEpoch = nextEpoch;
            const std::uint32_t count = reg.threadCount.load(std::memory_order_acquire);
            for (std::uint32_t i = 0; i < count; ++i) {
                if (auto* t = reg.threads[i]) t->lastSampledModTicks = 0;
            }
        }
        {
            std::scoped_lock lock{ reg.markLock };
            reg.marks.clear();
        }
    }

    void SetRingCapacity(std::uint32_t a_events) noexcept
    {
        const std::uint32_t clamped = std::clamp(a_events, 1024U, 1U << 22);
        detail::Reg().ringCapacity.store(std::bit_ceil(clamped), std::memory_order_release);
    }

    std::uint32_t RingCapacity() noexcept
    {
        return detail::Reg().ringCapacity.load(std::memory_order_acquire);
    }

    std::string_view ModeName(Mode a_mode) noexcept
    {
        switch (a_mode) {
        case Mode::kOff: return "off";
        case Mode::kStats: return "stats";
        case Mode::kTrace: return "trace";
        }
        return "off";
    }

    Snapshot Capture()
    {
        auto& reg = detail::Reg();
        Snapshot snap;
        snap.mode = CurrentMode();
        snap.frequency = reg.frequency;
        snap.endTicks = detail::Ticks();
        snap.endedAt = detail::UtcNowIso();
        snap.ringCapacity = RingCapacity();
        snap.droppedDescs = reg.droppedDescs.load(std::memory_order_relaxed);
        snap.droppedThreads = reg.droppedThreads.load(std::memory_order_relaxed);

        std::uint64_t currentEpoch = 0;
        std::vector<std::pair<detail::ThreadState*, std::shared_ptr<detail::Ring>>> pinnedThreads;
        {
            std::scoped_lock lock{ reg.lock };
            currentEpoch = reg.epoch.load(std::memory_order_acquire);
            snap.startTicks = reg.windowStartTicks;
            snap.startedAt = reg.windowStartIso;
            snap.descs.resize(reg.descCount);
            for (std::uint32_t i = 1; i < reg.descCount; ++i) {
                const auto& d = reg.descs[i];
                snap.descs[i] = DescInfo{
                    .name = d.name ? d.name : "",
                    .category = d.name ? detail::ExtractCategory(d.name) : "",
                    .site = std::format("{}:{}", detail::ShortFileName(d.file), d.line),
                    .kind = d.kind
                };
            }
            const std::uint32_t count = reg.threadCount.load(std::memory_order_acquire);
            pinnedThreads.reserve(count);
            for (std::uint32_t i = 0; i < count; ++i) {
                if (auto* t = reg.threads[i]) pinnedThreads.emplace_back(t, t->ring);
            }
        }

        const std::uint32_t descLimit = static_cast<std::uint32_t>(snap.descs.size());
        for (const auto& [t, ring] : pinnedThreads) {
            ThreadCopy tc;
            tc.tid = t->tid;
            tc.osTid = t->osTid;
            {
                std::scoped_lock nlock{ t->nameLock };
                tc.name = t->name;
            }
            tc.isMain = t->isMain.load(std::memory_order_relaxed);
            tc.exited = t->exited.load(std::memory_order_acquire);
            tc.current = (t->epoch.load(std::memory_order_acquire) == currentEpoch);

            if (tc.current) {
                for (std::uint32_t id = 1; id < descLimit; ++id) {
                    const auto& agg = t->aggs[id];
                    const std::uint64_t c = agg.count.load(std::memory_order_relaxed);
                    if (c == 0) continue;
                    AggCopy copy;
                    copy.id = id;
                    copy.count = c;
                    copy.total = agg.total.load(std::memory_order_relaxed);
                    copy.selfTotal = agg.selfTotal.load(std::memory_order_relaxed);
                    copy.min = agg.min.load(std::memory_order_relaxed);
                    copy.max = agg.max.load(std::memory_order_relaxed);
                    copy.last = agg.last.load(std::memory_order_relaxed);
                    copy.lastAt = agg.lastAt.load(std::memory_order_relaxed);
                    copy.allocs = agg.allocs.load(std::memory_order_relaxed);
                    copy.allocBytes = agg.allocBytes.load(std::memory_order_relaxed);
                    copy.selfAllocs = agg.selfAllocs.load(std::memory_order_relaxed);
                    copy.selfAllocBytes = agg.selfAllocBytes.load(std::memory_order_relaxed);
                    for (std::uint32_t b = 0; b < kHistogramBuckets; ++b) {
                        copy.histogram[b] = agg.histogram[b].load(std::memory_order_relaxed);
                    }
                    tc.aggs.push_back(copy);
                }

                if (snap.mode == Mode::kTrace && ring) {
                    const std::uint64_t head = ring->head.load(std::memory_order_acquire);
                    const std::uint64_t startIdx = head > ring->capacity ? (head - ring->capacity) : 0;
                    for (std::uint64_t idx = startIdx; idx < head; ++idx) {
                        const std::uint32_t slotIdx = static_cast<std::uint32_t>(idx & (ring->capacity - 1));
                        const auto& slot = ring->slots[slotIdx];
                        const std::uint32_t s1 = slot.seq.load(std::memory_order_acquire);
                        if ((s1 & 1U) != 0U || s1 == 0U) {
                            ++tc.torn;
                            continue;
                        }
                        EventCopy ev;
                        ev.tid = tc.tid;
                        ev.id = slot.id.load(std::memory_order_relaxed);
                        ev.kind = static_cast<Kind>(slot.kind.load(std::memory_order_relaxed));
                        ev.depth = slot.depth.load(std::memory_order_relaxed);
                        ev.begin = slot.begin.load(std::memory_order_relaxed);
                        ev.end = slot.end.load(std::memory_order_relaxed);
                        ev.allocs = slot.allocs.load(std::memory_order_relaxed);
                        ev.allocBytes = slot.allocBytes.load(std::memory_order_relaxed);
                        std::atomic_thread_fence(std::memory_order_acquire);
                        const std::uint32_t s2 = slot.seq.load(std::memory_order_relaxed);
                        if (s1 != s2) {
                            ++tc.torn;
                            continue;
                        }
                        if (ev.begin < snap.startTicks || ev.begin > snap.endTicks || ev.id == 0 || ev.id >= descLimit) {
                            continue;
                        }
                        snap.events.push_back(ev);
                        ++tc.events;
                    }
                    if (head > ring->capacity) {
                        const std::uint32_t oldestIdx = static_cast<std::uint32_t>(startIdx & (ring->capacity - 1));
                        if (ring->slots[oldestIdx].begin.load(std::memory_order_relaxed) >= snap.startTicks) {
                            tc.wrapped = true;
                        }
                    }
                }
            }
            snap.threads.push_back(std::move(tc));
        }

        {
            std::scoped_lock flock{ reg.frameLock };
            if (reg.frameEpoch == currentEpoch) {
                snap.frames.reserve(reg.frames.size());
                for (const auto& f : reg.frames) {
                    snap.frames.push_back(FrameCopy{
                        .index = f.index,
                        .begin = f.begin,
                        .ticks = f.ticks,
                        .modTicks = f.modTicks,
                        .modMainTicks = f.modMainTicks,
                        .modWorkerTicks = f.modWorkerTicks,
                        .modFinal = f.modFinal
                    });
                }
            }
        }
        {
            std::scoped_lock mlock{ reg.markLock };
            snap.marks.reserve(reg.marks.size());
            for (const auto& m : reg.marks) {
                if (m.at >= snap.startTicks && m.at <= snap.endTicks) {
                    snap.marks.push_back(MarkCopy{ m.at, m.tid, m.label });
                }
            }
        }
        return snap;
    }

    DumpResult Write(const Snapshot& a_snapshot, const std::filesystem::path& a_dir, const DumpMeta& a_meta)
    {
        using json = nlohmann::ordered_json;
        DumpResult result;
        try {
            std::filesystem::create_directories(a_dir);

            const auto now = std::chrono::system_clock::now();
            const std::time_t tt = std::chrono::system_clock::to_time_t(now);
            std::tm localTm{};
            ::localtime_s(&localTm, &tt);
            char stampBuf[32]{};
            std::strftime(stampBuf, sizeof(stampBuf), "%Y%m%d-%H%M%S", &localTm);
            const std::string label = detail::SanitizeLabel(a_meta.label);
            const std::string stem = std::format("{}-{}", stampBuf, label);

            const double freq = a_snapshot.frequency > 0 ? static_cast<double>(a_snapshot.frequency) : 10'000'000.0;
            const auto ticksToNs = [freq](double t) { return t * (1e9 / freq); };
            const auto ticksToMs = [freq](double t) { return t * (1e3 / freq); };
            const auto ticksToUs = [freq](double t) { return t * (1e6 / freq); };

            // Frame distribution (excluding gaps > 250 ms).
            std::vector<double> frameMs, modMs, modMainMs, modWorkerMs, share;
            frameMs.reserve(a_snapshot.frames.size());
            modMs.reserve(a_snapshot.frames.size());
            modMainMs.reserve(a_snapshot.frames.size());
            modWorkerMs.reserve(a_snapshot.frames.size());
            share.reserve(a_snapshot.frames.size());
            std::uint64_t gapCount = 0;
            double gapTotalMs = 0.0;
            for (const auto& f : a_snapshot.frames) {
                const double fm = ticksToMs(static_cast<double>(f.ticks));
                if (fm > kGapFrameMs) {
                    ++gapCount;
                    gapTotalMs += fm;
                    continue;
                }
                frameMs.push_back(fm);
                if (f.modFinal) {
                    const double mm = ticksToMs(static_cast<double>(f.modTicks));
                    const double mainm = ticksToMs(static_cast<double>(f.modMainTicks));
                    const double workm = ticksToMs(static_cast<double>(f.modWorkerTicks));
                    modMs.push_back(mm);
                    modMainMs.push_back(mainm);
                    modWorkerMs.push_back(workm);
                    share.push_back(fm > 0.0 ? (mm / fm) : 0.0);
                }
            }

            auto summarizeDist = [](std::vector<double>& vals) -> json {
                if (vals.empty()) {
                    return { { "samples", 0 }, { "mean", 0.0 }, { "p50", 0.0 }, { "p95", 0.0 }, { "p99", 0.0 }, { "max", 0.0 } };
                }
                std::ranges::sort(vals);
                double sum = 0.0;
                for (double v : vals) sum += v;
                return {
                    { "samples", vals.size() },
                    { "mean", sum / static_cast<double>(vals.size()) },
                    { "p50", detail::NearestRank(vals, 50.0) },
                    { "p95", detail::NearestRank(vals, 95.0) },
                    { "p99", detail::NearestRank(vals, 99.0) },
                    { "max", vals.back() }
                };
            };

            const json frameDist = summarizeDist(frameMs);
            const json modDist = summarizeDist(modMs);
            const json modMainDist = summarizeDist(modMainMs);
            const json modWorkerDist = summarizeDist(modWorkerMs);
            const json shareDist = summarizeDist(share);
            const std::uint64_t timedFrames = frameMs.size();

            // Merge per-thread aggregates by site ID.
            struct MergedScope
            {
                std::uint32_t id = 0;
                std::uint64_t count = 0;
                std::int64_t  total = 0;
                std::int64_t  selfTotal = 0;
                std::int64_t  min = std::numeric_limits<std::int64_t>::max();
                std::int64_t  max = std::numeric_limits<std::int64_t>::min();
                std::int64_t  last = 0;
                std::uint64_t lastAt = 0;
                std::uint64_t allocs = 0;
                std::uint64_t allocBytes = 0;
                std::uint64_t selfAllocs = 0;
                std::uint64_t selfAllocBytes = 0;
                std::array<std::uint64_t, kHistogramBuckets> histogram{};
                std::vector<std::string> threads;
            };
            std::unordered_map<std::uint32_t, MergedScope> merged;
            bool ringWrapped = false;
            std::uint64_t tornEvents = 0;
            json threadsJson = json::array();

            for (const auto& t : a_snapshot.threads) {
                ringWrapped |= t.wrapped;
                tornEvents += t.torn;
                std::uint64_t tScopes = 0;
                double tSelfMs = 0.0;
                std::uint64_t tSelfAllocs = 0;
                for (const auto& agg : t.aggs) {
                    if (agg.id == 0 || agg.id >= a_snapshot.descs.size()) continue;
                    const auto kind = a_snapshot.descs[agg.id].kind;
                    if (kind == Kind::kScope || kind == Kind::kWait) {
                        tScopes += agg.count;
                        tSelfMs += ticksToMs(static_cast<double>(agg.selfTotal));
                        tSelfAllocs += agg.selfAllocs;
                    }
                    auto& m = merged[agg.id];
                    m.id = agg.id;
                    m.count += agg.count;
                    m.total += agg.total;
                    m.selfTotal += agg.selfTotal;
                    if (agg.min < m.min) m.min = agg.min;
                    if (agg.max > m.max) m.max = agg.max;
                    if (agg.lastAt >= m.lastAt) {
                        m.lastAt = agg.lastAt;
                        m.last = agg.last;
                    }
                    m.allocs += agg.allocs;
                    m.allocBytes += agg.allocBytes;
                    m.selfAllocs += agg.selfAllocs;
                    m.selfAllocBytes += agg.selfAllocBytes;
                    for (std::uint32_t b = 0; b < kHistogramBuckets; ++b) {
                        m.histogram[b] += agg.histogram[b];
                    }
                    m.threads.push_back(t.name);
                }
                threadsJson.push_back({
                    { "tid", t.tid },
                    { "osTid", t.osTid },
                    { "name", t.name },
                    { "isMain", t.isMain },
                    { "exited", t.exited },
                    { "current", t.current },
                    { "events", t.events },
                    { "torn", t.torn },
                    { "wrapped", t.wrapped },
                    { "scopeCalls", tScopes },
                    { "selfMs", tSelfMs },
                    { "selfAllocs", tSelfAllocs }
                });
            }

            std::vector<MergedScope> scopesList, countersList;
            for (auto& [id, m] : merged) {
                const auto kind = a_snapshot.descs[id].kind;
                if (kind == Kind::kScope || kind == Kind::kWait) scopesList.push_back(std::move(m));
                else countersList.push_back(std::move(m));
            }
            std::ranges::sort(scopesList, [](const MergedScope& a, const MergedScope& b) {
                return a.selfTotal != b.selfTotal ? a.selfTotal > b.selfTotal : a.total > b.total;
            });

            json scopesJson = json::array();
            for (const auto& m : scopesList) {
                const auto& desc = a_snapshot.descs[m.id];
                const double countD = static_cast<double>(std::max<std::uint64_t>(m.count, 1));
                const std::uint64_t maxTicks = m.max > 0 ? static_cast<std::uint64_t>(m.max) : 0;
                const auto p50T = detail::HistogramPercentileTicks(m.histogram, m.count, maxTicks, 50.0);
                const auto p95T = detail::HistogramPercentileTicks(m.histogram, m.count, maxTicks, 95.0);
                const auto p99T = detail::HistogramPercentileTicks(m.histogram, m.count, maxTicks, 99.0);
                scopesJson.push_back({
                    { "name", desc.name },
                    { "category", desc.category },
                    { "site", desc.site },
                    { "kind", desc.kind == Kind::kWait ? "wait" : "scope" },
                    { "count", m.count },
                    { "callsPerFrame", timedFrames > 0 ? (static_cast<double>(m.count) / static_cast<double>(timedFrames)) : 0.0 },
                    { "totalNs", ticksToNs(static_cast<double>(m.total)) },
                    { "selfTotalNs", ticksToNs(static_cast<double>(m.selfTotal)) },
                    { "meanNs", ticksToNs(static_cast<double>(m.total)) / countD },
                    { "selfMeanNs", ticksToNs(static_cast<double>(m.selfTotal)) / countD },
                    { "minNs", ticksToNs(static_cast<double>(m.min > 0 ? m.min : 0)) },
                    { "p50Ns", ticksToNs(static_cast<double>(p50T)) },
                    { "p95Ns", ticksToNs(static_cast<double>(p95T)) },
                    { "p99Ns", ticksToNs(static_cast<double>(p99T)) },
                    { "maxNs", ticksToNs(static_cast<double>(maxTicks)) },
                    { "allocs", m.allocs },
                    { "allocBytes", m.allocBytes },
                    { "selfAllocs", m.selfAllocs },
                    { "selfAllocBytes", m.selfAllocBytes },
                    { "allocsPerCall", static_cast<double>(m.allocs) / countD },
                    { "selfAllocsPerCall", static_cast<double>(m.selfAllocs) / countD },
                    { "threads", m.threads }
                });
            }

            json countersJson = json::array();
            for (const auto& m : countersList) {
                const auto& desc = a_snapshot.descs[m.id];
                if (desc.kind == Kind::kCounter) {
                    countersJson.push_back({
                        { "name", desc.name },
                        { "category", desc.category },
                        { "kind", "counter" },
                        { "total", m.total },
                        { "increments", m.count }
                    });
                } else {
                    countersJson.push_back({
                        { "name", desc.name },
                        { "category", desc.category },
                        { "kind", "gauge" },
                        { "samples", m.count },
                        { "min", m.min },
                        { "max", m.max },
                        { "last", m.last }
                    });
                }
            }

            const double durationMs = ticksToMs(static_cast<double>(
                a_snapshot.endTicks >= a_snapshot.startTicks ? (a_snapshot.endTicks - a_snapshot.startTicks) : 0));

            const json doc{
                { "schema", 1 },
                { "kind", "suit-protocol-live-profile" },
                { "plugin", a_meta.plugin },
                { "build", kProfilingBuildMarker },
                { "dllVersion", a_meta.dllVersion },
                { "buildId", a_meta.buildId },
                { "gameVersion", a_meta.gameVersion },
                { "label", label },
                { "mode", ModeName(a_snapshot.mode) },
                { "capture", {
                    { "reason", a_meta.reason },
                    { "startedAt", a_snapshot.startedAt },
                    { "endedAt", a_snapshot.endedAt },
                    { "durationMs", durationMs },
                    { "frequency", a_snapshot.frequency },
                    { "ringCapacity", a_snapshot.ringCapacity },
                    { "ringWrapped", ringWrapped },
                    { "tornEvents", tornEvents },
                    { "droppedDescs", a_snapshot.droppedDescs },
                    { "droppedThreads", a_snapshot.droppedThreads }
                } },
                { "frames", {
                    { "count", timedFrames },
                    { "gaps", gapCount },
                    { "gapMs", gapTotalMs },
                    { "frameMs", frameDist },
                    { "modMsPerFrame", modDist },
                    { "modMainMsPerFrame", modMainDist },
                    { "modWorkerMsPerFrame", modWorkerDist },
                    { "modShareOfFrame", shareDist }
                } },
                { "threads", std::move(threadsJson) },
                { "scopes", std::move(scopesJson) },
                { "counters", std::move(countersJson) }
            };

            const auto statsPath = a_dir / (stem + ".stats.json");
            const auto statsTmp = a_dir / (stem + ".stats.json.tmp");
            {
                std::ofstream out(statsTmp, std::ios::binary | std::ios::trunc);
                out << doc.dump(2) << '\n';
                if (!out) {
                    result.error = "Failed writing " + statsTmp.string();
                    return result;
                }
            }
            std::error_code ec;
            std::filesystem::rename(statsTmp, statsPath, ec);
            if (ec) {
                result.error = "Failed renaming stats file: " + ec.message();
                return result;
            }
            result.stats = statsPath;

            // Write Chrome/Perfetto trace JSON in trace mode.
            if (a_snapshot.mode == Mode::kTrace) {
                const auto tracePath = a_dir / (stem + ".trace.json");
                const auto traceTmp = a_dir / (stem + ".trace.json.tmp");
                std::ofstream out(traceTmp, std::ios::binary | std::ios::trunc);
                if (!out) {
                    result.error = "Failed opening " + traceTmp.string();
                    return result;
                }
                out << "{\"displayTimeUnit\":\"ms\",\"traceEvents\":[\n";
                bool first = true;
                auto emit = [&](const json& ev) {
                    if (!first) out << ",\n";
                    first = false;
                    out << ev.dump();
                };

                emit({ { "name", "process_name" }, { "ph", "M" }, { "pid", 1 }, { "tid", 0 },
                       { "args", { { "name", a_meta.plugin } } } });
                emit({ { "name", "thread_name" }, { "ph", "M" }, { "pid", 1 }, { "tid", 0 },
                       { "args", { { "name", "Frames" } } } });
                for (const auto& t : a_snapshot.threads) {
                    emit({ { "name", "thread_name" }, { "ph", "M" }, { "pid", 1 }, { "tid", t.tid },
                           { "args", { { "name", t.name } } } });
                }

                const std::uint64_t origin = a_snapshot.startTicks;
                for (const auto& f : a_snapshot.frames) {
                    const double ts = ticksToUs(static_cast<double>(f.begin >= origin ? (f.begin - origin) : 0));
                    const double dur = ticksToUs(static_cast<double>(f.ticks));
                    const bool isGap = (dur / 1000.0) > kGapFrameMs;
                    emit({
                        { "name", isGap ? "Frame (gap)" : "Frame" },
                        { "cat", "Frame" },
                        { "ph", "X" },
                        { "pid", 1 },
                        { "tid", 0 },
                        { "ts", ts },
                        { "dur", dur },
                        { "args", {
                            { "index", f.index },
                            { "modUs", ticksToUs(static_cast<double>(f.modTicks)) },
                            { "mainUs", ticksToUs(static_cast<double>(f.modMainTicks)) },
                            { "workerUs", ticksToUs(static_cast<double>(f.modWorkerTicks)) },
                            { "gap", isGap }
                        } }
                    });
                }

                std::vector<EventCopy> sortedEvents = a_snapshot.events;
                std::ranges::sort(sortedEvents, [](const EventCopy& a, const EventCopy& b) {
                    return a.begin != b.begin ? a.begin < b.begin : a.depth < b.depth;
                });
                for (const auto& ev : sortedEvents) {
                    if (ev.id == 0 || ev.id >= a_snapshot.descs.size()) continue;
                    const auto& desc = a_snapshot.descs[ev.id];
                    const double ts = ticksToUs(static_cast<double>(ev.begin >= origin ? (ev.begin - origin) : 0));
                    if (ev.kind == Kind::kScope || ev.kind == Kind::kWait) {
                        const double dur = ticksToUs(static_cast<double>(ev.end >= ev.begin ? (ev.end - ev.begin) : 0));
                        json item{
                            { "name", desc.name },
                            { "cat", desc.category },
                            { "ph", "X" },
                            { "pid", 1 },
                            { "tid", ev.tid },
                            { "ts", ts },
                            { "dur", dur }
                        };
                        if (ev.allocs > 0) {
                            item["args"] = { { "allocs", ev.allocs }, { "allocBytes", ev.allocBytes } };
                        }
                        emit(item);
                    } else {
                        emit({
                            { "name", desc.name },
                            { "cat", desc.category },
                            { "ph", "C" },
                            { "pid", 1 },
                            { "tid", ev.tid },
                            { "ts", ts },
                            { "args", { { "value", static_cast<std::int64_t>(ev.end) } } }
                        });
                    }
                }

                for (const auto& m : a_snapshot.marks) {
                    const double ts = ticksToUs(static_cast<double>(m.at >= origin ? (m.at - origin) : 0));
                    emit({
                        { "name", m.label },
                        { "cat", "Mark" },
                        { "ph", "i" },
                        { "s", "g" },
                        { "pid", 1 },
                        { "tid", m.tid },
                        { "ts", ts }
                    });
                }

                out << "\n]}\n";
                out.close();
                if (!out) {
                    result.error = "Failed writing trace file " + traceTmp.string();
                    return result;
                }
                std::filesystem::rename(traceTmp, tracePath, ec);
                if (ec) {
                    result.error = "Failed renaming trace file: " + ec.message();
                    return result;
                }
                result.trace = tracePath;
            }

            // Human-readable log summary lines.
            result.summary.push_back(std::format("dump '{}' ({}, {}): {:.1f}s, {} timed frames ({} gaps)",
                label, ModeName(a_snapshot.mode), a_meta.reason, durationMs / 1000.0, timedFrames, gapCount));
            if (timedFrames > 0) {
                result.summary.push_back(std::format(
                    "mod ms/frame: mean {:.3f} p50 {:.3f} p95 {:.3f} p99 {:.3f} max {:.3f} (main mean {:.3f}, worker mean {:.3f})",
                    modDist["mean"].get<double>(), modDist["p50"].get<double>(), modDist["p95"].get<double>(),
                    modDist["p99"].get<double>(), modDist["max"].get<double>(),
                    modMainDist["mean"].get<double>(), modWorkerDist["mean"].get<double>()));
            }
            const std::size_t topN = std::min<std::size_t>(scopesList.size(), 10);
            for (std::size_t i = 0; i < topN; ++i) {
                const auto& m = scopesList[i];
                const auto& desc = a_snapshot.descs[m.id];
                const double countD = static_cast<double>(std::max<std::uint64_t>(m.count, 1));
                result.summary.push_back(std::format(
                    "top[{}] {}: self {:.3f}ms total {:.3f}ms calls {} mean {:.1f}us max {:.1f}us selfAllocs {}",
                    i + 1, desc.name, ticksToMs(static_cast<double>(m.selfTotal)), ticksToMs(static_cast<double>(m.total)),
                    m.count, ticksToUs(static_cast<double>(m.total)) / countD,
                    ticksToUs(static_cast<double>(m.max > 0 ? m.max : 0)), m.selfAllocs));
            }
            result.summary.push_back(std::format("stats: {}", statsPath.string()));
            if (!result.trace.empty()) result.summary.push_back(std::format("trace: {}", result.trace.string()));
        } catch (const std::exception& e) {
            result.error = e.what();
        }
        return result;
    }
} // namespace SuitProtocol::Profiling
