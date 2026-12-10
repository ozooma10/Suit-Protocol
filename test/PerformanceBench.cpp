#include "Core/AirlockCycle.h"
#include "Core/AutoPolicy.h"
#include "Core/BeltTether.h"
#include "Core/CarriedAlignment.h"
#include "Core/CollarVaporEffect.h"
#include "Core/CompanionStagger.h"
#include "Core/DeferredHelmetFit.h"
#include "Core/FirstPersonJuice.h"
#include "Core/FollowerDiscovery.h"
#include "Core/GeometryFadeState.h"
#include "Core/GripMotion.h"
#include "Core/HairGeometryNames.h"
#include "Core/HapticPatterns.h"
#include "Core/HeadlampPolicy.h"
#include "Core/HelmetAudio.h"
#include "Core/HelmetBoundsGrip.h"
#include "Core/HelmetFitCatalog.h"
#include "Core/HelmetModelFits.h"
#include "Core/HelmetPresentation.h"
#include "Core/HelmetProfiles.h"
#include "Core/HelmetScenes.h"
#include "Core/HelmetVariation.h"
#include "Core/ModelPath.h"
#include "Core/PacingPolicy.h"
#include "Core/PlayerActivityTracker.h"
#include "Core/PoseTelemetryMath.h"
#include "Core/PresentationState.h"
#include "Core/ProceduralPoseJuice.h"
#include "Core/Protocol.h"
#include "Core/RuntimeHelmetFit.h"
#include "Core/SettingsBridge.h"
#include "Core/StarfieldNif.h"
#include "Util/FrameProfiler.h"
#include "FirstPersonPoseFixture.h"
#include "HelmetAssetBench.h"
#include "RuntimeFitFixture.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <malloc.h>
#include <new>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// Thread-local heap allocation counter (compiled only into the standalone benchmark binary).
namespace
{
    thread_local std::uint64_t t_benchAllocs = 0;
    thread_local std::uint64_t t_benchAllocBytes = 0;

    void* BenchAlloc(std::size_t size)
    {
        const std::size_t n = size ? size : 1;
        for (;;) {
            if (void* p = std::malloc(n)) {
                ++t_benchAllocs;
                t_benchAllocBytes += size;
                return p;
            }
            const auto handler = std::get_new_handler();
            if (!handler) return nullptr;
            handler();
        }
    }

    void* BenchAllocAligned(std::size_t size, std::align_val_t align)
    {
        const std::size_t n = size ? size : 1;
        for (;;) {
            if (void* p = _aligned_malloc(n, static_cast<std::size_t>(align))) {
                ++t_benchAllocs;
                t_benchAllocBytes += size;
                return p;
            }
            const auto handler = std::get_new_handler();
            if (!handler) return nullptr;
            handler();
        }
    }
} // namespace

void* operator new(std::size_t size)
{
    if (void* p = BenchAlloc(size)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size)
{
    if (void* p = BenchAlloc(size)) return p;
    throw std::bad_alloc();
}
void* operator new(std::size_t size, const std::nothrow_t&) noexcept
{
    try { return BenchAlloc(size); } catch (...) { return nullptr; }
}
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept
{
    try { return BenchAlloc(size); } catch (...) { return nullptr; }
}
void* operator new(std::size_t size, std::align_val_t align)
{
    if (void* p = BenchAllocAligned(size, align)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size, std::align_val_t align)
{
    if (void* p = BenchAllocAligned(size, align)) return p;
    throw std::bad_alloc();
}
void* operator new(std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept
{
    try { return BenchAllocAligned(size, align); } catch (...) { return nullptr; }
}
void* operator new[](std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept
{
    try { return BenchAllocAligned(size, align); } catch (...) { return nullptr; }
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete(void* p, std::align_val_t) noexcept { _aligned_free(p); }
void operator delete[](void* p, std::align_val_t) noexcept { _aligned_free(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { _aligned_free(p); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { _aligned_free(p); }
void operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept { _aligned_free(p); }
void operator delete[](void* p, std::align_val_t, const std::nothrow_t&) noexcept { _aligned_free(p); }

namespace
{
    using namespace SuitProtocol;
    using namespace SuitProtocol::Grip;
    using Clock = std::chrono::steady_clock;

    const std::filesystem::path kDist = "dist";
    const std::filesystem::path kAssets = "dist/SFSE/Plugins/SuitProtocol";
    constexpr double kFrame60HzUs = 16666.6666667;

    Json ReadJson(const std::filesystem::path& file)
    {
        std::ifstream input(file);
        if (!input) throw std::runtime_error("Cannot open " + file.string());
        return Json::parse(input);
    }

    std::vector<std::uint8_t> ReadBinaryFile(const std::filesystem::path& file)
    {
        std::ifstream in(file, std::ios::binary | std::ios::ate);
        if (!in) throw std::runtime_error("Cannot open binary file " + file.string());
        const auto sz = static_cast<std::size_t>(in.tellg());
        in.seekg(0, std::ios::beg);
        std::vector<std::uint8_t> bytes(sz);
        if (sz && !in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(sz))) {
            throw std::runtime_error("Failed reading " + file.string());
        }
        return bytes;
    }

    bool ContainsCaseInsensitive(std::string_view haystack, std::string_view needle)
    {
        if (needle.empty()) return true;
        auto lower = [](char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c; };
        const auto it = std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
            [&](char a, char b) { return lower(a) == lower(b); });
        return it != haystack.end();
    }

    double NearestRank(const std::vector<double>& sorted, double pct)
    {
        if (sorted.empty()) return 0.0;
        const auto rank = static_cast<std::size_t>(std::ceil((pct / 100.0) * static_cast<double>(sorted.size())));
        const auto idx = rank > 0 ? std::min(rank - 1, sorted.size() - 1) : 0;
        return sorted[idx];
    }

    struct BenchOptions
    {
        std::filesystem::path output = "build/suit-protocol-bench.json";
        std::string budgets = "test/performance-budgets.json";
        std::filesystem::path csvOutput;
        std::string filter;
        std::string category;
        std::string tier;
        std::size_t samples = 21;
        bool budgetsOnly = false;
        bool listOnly = false;
    };

    struct Bench
    {
        Json limits;
        BenchOptions opts;
        Json rows = Json::array();
        bool passed = true;

        bool IsFiltered() const noexcept
        {
            return !opts.filter.empty() || !opts.category.empty() || !opts.tier.empty() || opts.budgetsOnly;
        }

        bool ShouldRun(const char* name, const char* category, const char* tier, const char* desc) const
        {
            if (opts.budgetsOnly && !limits.contains(name)) return false;
            if (!opts.category.empty() && !ContainsCaseInsensitive(category, opts.category)) return false;
            if (!opts.tier.empty() && !ContainsCaseInsensitive(tier, opts.tier)) return false;
            if (!opts.filter.empty()) {
                if (!ContainsCaseInsensitive(name, opts.filter) &&
                    !ContainsCaseInsensitive(category, opts.filter) &&
                    !ContainsCaseInsensitive(desc, opts.filter)) {
                    return false;
                }
            }
            return true;
        }

        template <class Fn>
        void Measure(const char* name, const char* category, const char* tier, const char* desc, unsigned batch, Fn work)
        {
            if (opts.listOnly) {
                const bool gated = limits.contains(name);
                std::cout << std::format("{:<34} {:<13} {:<22} {:<7} {}\n",
                    name, category, tier, gated ? "BUDGET" : "AUDIT", desc);
                return;
            }
            if (!ShouldRun(name, category, tier, desc)) return;

            // Warmup once outside timing and allocation measurement.
            double checksum = static_cast<double>(work(0));
            std::vector<double> samples(opts.samples, 0.0);
            std::uint64_t totalAllocs = 0;
            std::uint64_t totalBytes = 0;

            for (auto& sample : samples) {
                const std::uint64_t allocBefore = t_benchAllocs;
                const std::uint64_t bytesBefore = t_benchAllocBytes;
                const auto start = Clock::now();
                for (unsigned i = 0; i < batch; ++i) {
                    checksum += static_cast<double>(work(i));
                }
                const auto elapsedUs = std::chrono::duration<double, std::micro>(Clock::now() - start).count();
                totalAllocs += (t_benchAllocs - allocBefore);
                totalBytes += (t_benchAllocBytes - bytesBefore);
                sample = elapsedUs / static_cast<double>(batch);
            }
            if (!std::isfinite(checksum)) {
                throw std::runtime_error(std::string(name) + " produced non-finite output");
            }
            const double totalOps = static_cast<double>(batch) * static_cast<double>(opts.samples);
            Record(name, category, tier, desc, batch, std::move(samples),
                static_cast<double>(totalAllocs) / totalOps,
                static_cast<double>(totalBytes) / totalOps);
        }

        void Record(const char* name, const char* category, const char* tier, const char* desc,
                    unsigned batch, std::vector<double> samples, double allocsPerOp, double allocBytesPerOp)
        {
            std::optional<double> limit;
            if (limits.contains(name)) {
                limit = limits.at(name).get<double>();
                limits.erase(name);
                if (!std::isfinite(*limit) || *limit <= 0.0) {
                    throw std::runtime_error(std::string("Invalid budget for ") + name);
                }
            }
            std::ranges::sort(samples);
            const double minUs = samples.front();
            const double p50 = NearestRank(samples, 50.0);
            const double p95 = NearestRank(samples, 95.0);
            const double p99 = NearestRank(samples, 99.0);
            const double maxUs = samples.back();
            const double meanUs = std::accumulate(samples.begin(), samples.end(), 0.0) / static_cast<double>(samples.size());
            double var = 0.0;
            for (double v : samples) {
                const double d = v - meanUs;
                var += d * d;
            }
            const double stddevUs = std::sqrt(var / static_cast<double>(samples.size()));
            const double opsPerSec = meanUs > 0.0 ? (1e6 / meanUs) : 0.0;
            const double frame60Pct = (p95 / kFrame60HzUs) * 100.0;

            const bool ok = !limit || p95 <= *limit;
            passed &= ok;

            Json row{
                { "workload", name },
                { "category", category },
                { "tier", tier },
                { "description", desc },
                { "operations_per_sample", batch },
                { "samples", samples.size() },
                { "min_us", minUs },
                { "median_us", p50 },
                { "mean_us", meanUs },
                { "p95_us", p95 },
                { "p99_us", p99 },
                { "max_us", maxUs },
                { "stddev_us", stddevUs },
                { "ops_per_sec", opsPerSec },
                { "frame_60hz_pct", frame60Pct },
                { "allocs_per_op", allocsPerOp },
                { "alloc_bytes_per_op", allocBytesPerOp },
                { "budget_us", limit ? Json(*limit) : Json(nullptr) },
                { "passed", ok }
            };
            rows.push_back(std::move(row));

            const char* tag = !limit ? "AUDIT" : (ok ? "PASS " : "OVER ");
            if (limit) {
                std::cout << std::format("{} {:<34} [{:<12}] p50 {:8.3f}  p95 {:8.3f} / {:8.1f} us  allocs {:5.2f} ({:6.0f} B)\n",
                    tag, name, category, p50, p95, *limit, allocsPerOp, allocBytesPerOp);
            } else {
                std::cout << std::format("{} {:<34} [{:<12}] p50 {:8.3f}  p95 {:8.3f}  max {:8.3f} us  allocs {:5.2f} ({:6.0f} B)\n",
                    tag, name, category, p50, p95, maxUs, allocsPerOp, allocBytesPerOp);
            }
        }
    };

    // Lightweight IRuntime stub for benchmarking Protocol state machine transitions without engine calls.
    class BenchRuntime final : public IRuntime
    {
    public:
        bool HelmetPresentationExcluded() const override { return false; }
        bool VisualSealed() const override { return visualSealed; }
        void SetVisualSealed(bool sealed) override { visualSealed = sealed; }
        void SetHairFade(float target, float) override { hairAlpha = target; }
        std::int32_t CurrentActorScene() override { return activeScene; }
        std::int32_t StartTransition(const Request&) override
        {
            activeScene = ++nextHandle;
            return activeScene;
        }
        std::int32_t StartHelmetHold() override
        {
            activeScene = ++nextHandle;
            return activeScene;
        }
        bool AdvanceHelmetHold(std::int32_t handle) override { return handle != 0 && handle == activeScene; }
        void StopTransition(std::int32_t handle) override { if (handle == activeScene) activeScene = 0; }
        bool RedirectTransition(std::int32_t handle, const RedirectPlan&) override { return handle != 0 && handle == activeScene; }
        bool SwitchPerspective(std::int32_t handle, bool, const Request&, bool) override { return handle != 0 && handle == activeScene; }
        bool RedirectPending(std::int32_t) const override { return false; }
        float SceneSpeed(std::int32_t handle) const override { return handle == activeScene ? speed : -1.0F; }
        bool SetSceneSpeed(std::int32_t handle, float s) override
        {
            if (handle != activeScene) return false;
            speed = s;
            return true;
        }
        bool SetSceneAutoAdvance(std::int32_t handle, bool) override { return handle == activeScene; }
        bool AdvanceUnsealHold(std::int32_t handle) override { return handle == activeScene; }
        void SetStowedHelmetVisible(bool visible) override { stowedVisible = visible; }
        void BeginStowedHelmetHandoff() override { handoffCount++; }
        void Notify(std::string_view) override {}

        bool visualSealed = true;
        bool stowedVisible = false;
        float hairAlpha = 1.0F;
        float speed = 1.0F;
        std::int32_t activeScene = 0;
        std::int32_t nextHandle = 1;
        std::uint64_t handoffCount = 0;
    };

    Grip::HelmetProfile MakeReferenceHelmetProfile()
    {
        Grip::HelmetProfile p{};
        p.leftPalmX = -0.118;
        p.rightPalmX = 0.118;
        p.leftTipX = -0.102;
        p.rightTipX = 0.102;
        p.center = { 0.0, 0.012, 0.115 };
        p.halfWidthX = 0.125;
        p.halfDepthY = 0.142;
        p.halfHeightZ = 0.132;
        p.fromMesh = true;
        p.hasTipBand = true;
        p.waistCradleZ = 0.028;
        p.hasWaistCradle = true;
        p.waistBackZ = 0.040;
        p.hasWaistBack = true;
        p.collarHookPoint = { -0.0410, 0.0879, 0.0060 };
        p.collarRimOut = { -0.42261826, 0.90630779, 0.0 };
        p.collarOuterRadius = 0.108;
        p.hasCollarHook = true;
        return p;
    }

    // -------------------------------------------------------------------------
    // Category 1: policy (gameplay, protocol, companions, airlock, persistence, settings, VFX controllers)
    // -------------------------------------------------------------------------
    void BenchPolicy(Bench& bench)
    {
        AutoPolicy policy;
        bench.Measure("policy_tick", "policy", "per_frame_main",
            "AutoPolicy::Update decision step", 8192, [&](unsigned i) {
                return int(policy.Update({ .now = i / 60.0, .breathable = (i % 120) < 60,
                    .busy = (i % 13) < 2, .areaChanged = (i % 128) == 0, .current = TargetState::Sealed }));
            });

        {
            BenchRuntime rt;
            Protocol proto{ rt };
            proto.Reconcile(TargetState::Sealed);
            const Context steadyCtx{ .playerStable = true, .animationAvailable = true, .dtSeconds = 1.0 / 60.0 };
            bench.Measure("protocol_steady_tick", "policy", "per_frame_main",
                "Protocol::Tick steady idle frame", 4096, [&](unsigned) {
                    proto.Tick(steadyCtx);
                    return int(proto.GetStatus().phase);
                });
        }

        {
            BenchRuntime rt;
            Protocol proto{ rt };
            proto.Reconcile(TargetState::Sealed);
            const Context ctx{ .playerStable = true, .animationAvailable = true, .dtSeconds = 1.0 / 60.0,
                .carryDwell = { .active = true, .breathable = true, .moveSpeedMps = 1.1F } };
            bench.Measure("protocol_full_cycle", "policy", "per_event",
                "Protocol full unseal -> cues -> dwell -> stow -> seal cycle", 256, [&](unsigned) {
                    proto.Submit(Request{ .target = TargetState::Unsealed, .kind = RequestKind::Automatic });
                    proto.Tick(ctx);
                    const auto h1 = proto.GetStatus().sceneHandle;
                    proto.OnCue(h1, "suitprotocol.hide_head");
                    proto.OnCue(h1, "suitprotocol.stow.handoff");
                    proto.OnSceneEnd(h1, true);
                    proto.Submit(Request{ .target = TargetState::Sealed, .kind = RequestKind::Automatic });
                    proto.Tick(ctx);
                    const auto h2 = proto.GetStatus().sceneHandle;
                    proto.OnCue(h2, "suitprotocol.show_head");
                    proto.OnCue(h2, "suitprotocol.seat.settled");
                    proto.OnSceneEnd(h2, true);
                    return int(proto.GetStatus().stable) + int(rt.handoffCount & 7);
                });
        }

        {
            BenchRuntime rt;
            Protocol proto{ rt };
            proto.Reconcile(TargetState::Sealed);
            const Context ctx{ .playerStable = true, .animationAvailable = true, .dtSeconds = 1.0 / 60.0 };
            bench.Measure("protocol_redirect_countermand", "policy", "per_event",
                "Protocol in-flight manual reversal / RedirectTransition", 512, [&](unsigned) {
                    proto.Submit(Request{ .target = TargetState::Unsealed, .kind = RequestKind::Manual });
                    proto.Tick(ctx);
                    const auto h = proto.GetStatus().sceneHandle;
                    proto.OnCue(h, "suitprotocol.hide_head");
                    proto.Submit(Request{ .target = TargetState::Sealed, .kind = RequestKind::Manual });
                    proto.Tick(ctx);
                    proto.OnNodeTransition(h);
                    proto.OnCue(h, "suitprotocol.show_head");
                    proto.OnSceneEnd(h, true);
                    return int(proto.GetStatus().stable);
                });
        }

        {
            BenchRuntime rt;
            Protocol proto{ rt };
            proto.Reconcile(TargetState::Sealed);
            const Context ctx{ .playerStable = true, .animationAvailable = true, .dtSeconds = 1.0 / 60.0 };
            bench.Measure("protocol_perspective_handoff", "policy", "per_event",
                "Protocol mid-motion 3P<->1P TrySwitchPerspective", 512, [&](unsigned i) {
                    proto.Submit(Request{ .target = TargetState::Unsealed, .kind = RequestKind::Manual });
                    proto.Tick(ctx);
                    const auto h = proto.GetStatus().sceneHandle;
                    const bool switched = proto.TrySwitchPerspective((i & 1U) == 0U);
                    proto.OnNodeTransition(h);
                    proto.OnCue(h, "suitprotocol.hide_head");
                    proto.OnSceneEnd(h, true);
                    proto.Snap(TargetState::Sealed);
                    return int(switched);
                });
        }

        {
            BenchRuntime rt;
            Protocol proto{ rt };
            proto.Reconcile(TargetState::Unsealed);
            const Context ctx{ .playerStable = true, .animationAvailable = true, .dtSeconds = 1.0 / 60.0 };
            bench.Measure("protocol_helmet_hold_cycle", "policy", "per_event",
                "Protocol ToggleHelmetHold enter -> hold -> release", 512, [&](unsigned) {
                    const bool entered = proto.ToggleHelmetHold();
                    proto.Tick(ctx);
                    const auto h = proto.GetStatus().helmetHoldSceneHandle;
                    proto.OnNodeTransition(h);
                    const bool released = proto.ToggleHelmetHold();
                    proto.OnSceneEnd(h, true);
                    return int(entered) + int(released);
                });
        }

        {
            BenchRuntime rt;
            Protocol proto{ rt };
            bench.Measure("protocol_reconcile", "policy", "per_event",
                "Protocol::Reconcile load/equipment state reset", 2048, [&](unsigned i) {
                    proto.Reconcile((i & 1U) ? TargetState::Sealed : TargetState::Unsealed);
                    return int(proto.GetStatus().phase);
                });
        }

        {
            PlayerActivityTracker tracker;
            bench.Measure("activity_tracker_update", "policy", "per_frame_main",
                "PlayerActivityTracker::UpdateAutomatic + tempo window", 8192, [&](unsigned i) {
                    const double t = i / 60.0;
                    const bool combat = (i % 240) < 30;
                    const bool started = tracker.UpdateAutomatic(true, combat, true, t, kPostCombatCalmSeconds);
                    return int(started) + int(tracker.AutomaticUnsealHeld(t)) + int(tracker.InPostCombatTempoWindow(t));
                });
        }

        FollowerDiscovery roster;
        const FollowerMembers followers{ {1, FollowerState::Following}, {2, FollowerState::Waiting},
            {3, FollowerState::Following}, {4, FollowerState::Following} };
        bench.Measure("follower_snapshot", "policy", "per_event",
            "FollowerDiscovery observe & state lookup (4 actors)", 256, [&](unsigned i) {
                roster.Observe(followers, i);
                return int(roster.StateFor(i % 4 + 1, i));
            });

        {
            CompanionStagger stagger;
            const std::vector<FollowerProximity> squad4{
                { 0x5986, 3.2F, true }, { 0x59A9, 5.1F, false }, { 0x5998, 2.4F, true }, { 0x59A1, 8.7F, false }
            };
            Status playerStatus{};
            playerStatus.active = Request{ .target = TargetState::Unsealed };
            bench.Measure("companion_stagger_4", "policy", "per_frame_main",
                "CompanionStagger::Observe + Until (4 companions)", 512, [&](unsigned i) {
                    playerStatus.sceneHandle = static_cast<std::int32_t>((i & 7U) == 0U ? (i + 1) : (i - (i & 7U) + 1));
                    stagger.Observe(i * 0.1, 0x2BE3A9, playerStatus, true, squad4);
                    return stagger.Until(0x2BE3A9, TargetState::Unsealed, squad4[i % 4].actorID);
                });

            const std::vector<FollowerProximity> squad8{
                { 101, 2.1F, true }, { 102, 4.5F, false }, { 103, 1.8F, true }, { 104, 6.2F, false },
                { 105, 3.9F, true }, { 106, 9.1F, false }, { 107, 5.4F, true }, { 108, 2.9F, false }
            };
            bench.Measure("companion_stagger_8", "policy", "per_frame_main",
                "CompanionStagger::Observe + Until (8 companions)", 256, [&](unsigned i) {
                    playerStatus.sceneHandle = static_cast<std::int32_t>(i + 1);
                    stagger.Observe(i * 0.1, 0x2BE3A9, playerStatus, true, squad8);
                    return stagger.Until(0x2BE3A9, TargetState::Unsealed, squad8[i % 8].actorID);
                });
        }

        {
            ManualCompanionFollow follow;
            Status player{}, comp{};
            player.desired = TargetState::Unsealed;
            comp.desired = TargetState::Sealed;
            bench.Measure("manual_companion_follow", "policy", "per_frame_main",
                "ManualCompanionFollow Queue + TakeReady stagger", 2048, [&](unsigned i) {
                    const double t = i * 0.5;
                    follow.Queue(Request{ .target = TargetState::Unsealed, .kind = RequestKind::Manual });
                    const auto r1 = follow.TakeReady(t, player, comp, i % 3, 0x5986);
                    const auto r2 = follow.TakeReady(t + 2.5, player, comp, i % 3, 0x5986);
                    return int(r1.has_value()) + int(r2.has_value());
                });
        }

        PresentationState saved;
        for (const auto& [id, state] : followers) saved.BindCompanion(id, true);
        bench.Measure("persistence_roundtrip", "policy", "per_event",
            "PresentationState save/load/take/publish", 128, [&](unsigned i) {
                saved.Load(saved.Save());
                std::uint32_t bits{};
                std::uint64_t epoch{};
                const auto id = i % 4 + 1;
                if (!saved.TakeLoaded(id, bits, epoch) || !saved.Publish(id, i & 63, epoch))
                    throw std::runtime_error("persistence round trip failed");
                return bits;
            });

        AirlockCycle airlock;
        const AirlockSnapshot chamber{1, 2, {1, 3, 4}, 3, 2, true};
        bench.Measure("airlock_cycle", "policy", "per_event",
            "AirlockCycle TryStart + Update", 256, [&](unsigned i) {
                airlock.Reset();
                if (!airlock.TryStart(3, 2, chamber, true, true, i)) throw std::runtime_error("airlock start failed");
                airlock.Update(chamber, true, true, i + 0.25);
                return airlock.Companions().size();
            });

        bench.Measure("pacing_transition_tempo", "policy", "per_event",
            "ComputeTransitionTempo + ClassifyAutoUrgency", 8192, [&](unsigned i) {
                const auto urg = ClassifyAutoUrgency((i & 1U) ? TargetState::Sealed : TargetState::Unsealed,
                    (i & 2U) != 0U, (i & 4U) != 0U, (i & 8U) != 0U, (i & 16U) != 0U);
                return ComputeTransitionTempo({ .urgency = urg, .actorFormID = 0x5986 + (i & 7U),
                    .transitionSequence = i, .isCompanion = (i & 1U) != 0U });
            });

        {
            SmartCarryDwell dwell;
            bench.Measure("pacing_carry_dwell", "policy", "per_frame_main",
                "SmartCarryDwell::Update context-aware carry timer", 4096, [&](unsigned i) {
                    if ((i & 63U) == 0U) dwell.Begin();
                    const CarryDwellContext c{ .active = true, .breathable = true, .scannerOpen = (i % 19) == 0,
                        .moveSpeedMps = 0.5F + float(i % 20) * 0.15F, .approachingNpc = (i % 7) == 0,
                        .nearestNpcDistanceM = 3.2F };
                    return int(dwell.Update(1.0 / 60.0, c));
                });
        }

        bench.Measure("pacing_npc_cone", "policy", "per_frame_main",
            "IsNpcAheadInApproachCone forward cone filter", 8192, [&](unsigned i) {
                const float h = float(i & 63U) * 0.1F;
                return int(IsNpcAheadInApproachCone({ 10.0F, 20.0F, 1.5F }, h,
                    { 10.0F - 3.0F * std::sin(h), 20.0F + 3.0F * std::cos(h), 1.6F }));
            });

        bench.Measure("pacing_social_glance_compute", "policy", "per_event",
            "ComputeSocialGlance companion relative bearing", 8192, [&](unsigned i) {
                const float h = float(i & 63U) * 0.08F;
                const auto g = ComputeSocialGlance({ 0.0F, 0.0F, 0.0F }, h, { 2.5F, 3.0F, 0.2F });
                return g.yawRightRad + g.pitchUpRad;
            });

        {
            auto neck = SuitProtocol::Grip::Test::IdentityAt(0.0F, 0.0F, 0.1F);
            auto head = SuitProtocol::Grip::Test::IdentityAt(0.0F, 0.0F, 0.09F);
            const auto glance = ComputeSocialGlance({ 0.0F, 0.0F, 0.0F }, 0.0F, { 1.8F, 3.0F, 0.15F });
            bench.Measure("pacing_social_glance_apply", "policy", "per_frame_worker",
                "ApplySocialGlance 4x4 additive neck+head compose", 4096, [&](unsigned i) {
                    neck = SuitProtocol::Grip::Test::IdentityAt(0.0F, 0.0F, 0.1F);
                    head = SuitProtocol::Grip::Test::IdentityAt(0.0F, 0.0F, 0.09F);
                    const bool applied = ApplySocialGlance(neck.data(), head.data(), 0.05F + float(i % 20) * 0.012F, glance);
                    return (applied ? 1.0 : 0.0) + head[0] + neck[5];
                });
        }

        {
            HeadlampPolicy headlamp;
            bench.Measure("headlamp_policy_tick", "policy", "per_frame_main",
                "HeadlampPolicy::Tick steady per-frame check", 8192, [&](unsigned i) {
                    const auto cmd = headlamp.Tick(i / 60.0, true, (i & 1U) != 0U);
                    return int(cmd.Any());
                });
            bench.Measure("headlamp_policy_cycle", "policy", "per_event",
                "HeadlampPolicy unseal suppress -> seal -> delayed boot", 4096, [&](unsigned i) {
                    const double t = i * 2.0;
                    const auto c1 = headlamp.OnUnsealStart(true);
                    headlamp.ConfirmSuppressedOff();
                    const auto c2 = headlamp.OnSealSettled(t);
                    const auto c3 = headlamp.Tick(t + 0.20, true, false);
                    return int(c1.Any()) + int(c2.Any()) + int(c3.Any());
                });
        }

        {
            CollarVaporEffect vapor;
            vapor.ObserveEnvironment(10.0, true, false);
            vapor.TryTrigger(10.5);
            bench.Measure("collar_vapor_tick", "policy", "per_frame_main",
                "CollarVaporEffect::ObserveEnvironment + Evaluate", 8192, [&](unsigned i) {
                    const double t = 10.5 + double(i % 30) * 0.018;
                    if (i % 30 == 0) {
                        vapor.ObserveEnvironment(t - 0.1, true, false);
                        vapor.TryTrigger(t);
                    }
                    const auto s = vapor.Evaluate(t);
                    return s.opacity + s.scale + s.upwardDrift;
                });
        }

        {
            HelmetPresentation pres;
            bench.Measure("helmet_presentation_eval", "policy", "per_frame_main",
                "HelmetPresentation Observe + Present + Snapshot", 8192, [&](unsigned i) {
                    const bool canHide = (i & 1U) != 0U;
                    pres.Observe({ canHide, false, true });
                    const auto v = pres.Present((i & 2U) != 0U, canHide, true);
                    return int(pres.Snapshot()) + int(v.forceHide);
                });
        }

        {
            HelmetVariation var;
            bench.Measure("helmet_variation_pick", "policy", "per_event",
                "HelmetVariation ChooseEquip + CommitEquip (4 actors)", 2048, [&](unsigned i) {
                    const std::uint32_t actor = 0x5986 + (i & 3U);
                    const auto pick = var.ChooseEquip(actor, i * 1.5);
                    var.CommitEquip(actor, pick, i * 1.5);
                    return int(pick);
                });
        }

        {
            LiveSettings live{};
            const Json vAuto = "automatic", vClip = "clipped", vTrue = true;
            bench.Measure("settings_bridge_apply", "policy", "per_event",
                "SettingsBridge::ApplySetting across live settings", 4096, [&](unsigned) {
                    int acc = int(ApplySetting("mode", vAuto, live));
                    acc += int(ApplySetting("stowMode", vClip, live));
                    acc += int(ApplySetting("companionEnabled", vTrue, live));
                    acc += int(ApplySetting("firstPersonEnabled", vTrue, live));
                    return acc;
                });
        }

        {
            const auto examplePath = kAssets / "profiles.example.json";
            std::ifstream in(examplePath);
            const std::string exampleText((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            bench.Measure("helmet_profiles_load", "policy", "startup_or_cold",
                "HelmetProfileSet::Load shipped profiles.example.json", 32, [&](unsigned) {
                    HelmetProfileSet set;
                    std::istringstream ss(exampleText);
                    std::string err;
                    if (!set.Load(ss, err)) throw std::runtime_error(err);
                    return set.Profiles().size() + 1;
                });
        }

        {
            constexpr std::array<std::string_view, 6> kFaceParts{
                "Human_Female_Hair_ShortBob:0", "Human_Male_FacialHair_Beard_04:0",
                "Hair_Ponytail_High:1", "CustomModHairStyle:0",
                "HeadRear_Skin:0", "Human_Eyes_Left:0"
            };
            bench.Measure("hair_geometry_match", "policy", "per_event",
                "IsScalpHairGeometry + HairModelStem across 6 face parts", 1024, [&](unsigned i) {
                    const auto stem = HairModelStem("Meshes/Actors/Human/Hair/CustomModHairStyle.nif");
                    int hits = 0;
                    for (const auto part : kFaceParts) hits += IsScalpHairGeometry(part, stem) ? 1 : 0;
                    return hits + int(i & 1U);
                });
        }

        {
            FadeGeometryBinding binding;
            bench.Measure("geometry_fade_bind", "policy", "per_frame_main",
                "FadeGeometryBinding::Apply + ChooseFadeCleanup", 8192, [&](unsigned i) {
                    const bool ok = binding.Apply(100U + (i & 3U), 0x0000000100000010ULL, 0x00000020U,
                        [](std::uint64_t) { return true; }, []() { return true; });
                    const auto c = ChooseFadeCleanup(false, false, &binding, &binding);
                    return int(ok) + int(c);
                });
        }

        bench.Measure("haptic_pattern_lookup", "policy", "per_event",
            "HapticPatternFor + SanitizeHapticPulse", 8192, [&](unsigned i) {
                const auto p = SanitizeHapticPulse(HapticPatternFor(static_cast<HapticCue>(i % 4)));
                return p.leftStrength + p.rightStrength + p.durationSeconds;
            });
    }

    // -------------------------------------------------------------------------
    // Category 2: audio (acoustics classification, exposure tracker, rattle detector)
    // -------------------------------------------------------------------------
    void BenchAudio(Bench& bench)
    {
        const auto refProfile = MakeReferenceHelmetProfile();
        const std::array<std::string_view, 3> kws{ "ArmorTypeSpacesuitHelmet", "Spacesuit_Heavy", "ObjectTypeArmor" };
        bench.Measure("audio_classify_archetype", "audio", "per_event",
            "ClassifyHelmetArchetype (weight + profile + keywords)", 4096, [&](unsigned i) {
                const HelmetAcousticInput input{
                    .weightKg = (i % 3 == 0) ? 5.2F : ((i % 3 == 1) ? 1.6F : 2.6F),
                    .profile = &refProfile,
                    .editorID = (i % 3 == 0) ? "Spacesuit_BountyHunter_Helmet" : "Spacesuit_Constellation_Helmet",
                    .fullName = "Mark I Spacesuit Helmet",
                    .modelPath = "clothes/spacesuit_constellation/spacesuit_constellation_helmet_go.nif",
                    .keywords = kws
                };
                return int(ClassifyHelmetArchetype(input));
            });

        {
            ExposureAudioTracker tracker;
            bench.Measure("audio_exposure_tracker", "audio", "per_frame_main",
                "ExposureAudioTracker::Observe + ConsumeUnsealPressureState", 8192, [&](unsigned i) {
                    const double t = i * 0.25;
                    tracker.Observe(t, (i % 16) >= 4, (i % 32) == 3);
                    return int(tracker.WasRecentlyExposed(t)) + ((i % 16 == 5) ? int(tracker.ConsumeUnsealPressureState(t)) : 0);
                });
        }

        {
            RattleImpulseDetector detector;
            bench.Measure("audio_rattle_idle", "audio", "per_frame_main",
                "RattleImpulseDetector::Observe steady walk", 8192, [&](unsigned i) {
                    const double t = i / 60.0;
                    const float s = std::sin(float(i) * 0.1F);
                    const TetherVelocity v{ 0.3F * s, 0.4F * s, 0.6F * s, 0.5F * s, 0.2F * s };
                    return int(detector.Observe(t, 1.0F / 60.0F, true, v, 0.1F, false));
                });
            bench.Measure("audio_rattle_spike", "audio", "per_frame_main",
                "RattleImpulseDetector::Observe high-jerk impact spike", 4096, [&](unsigned i) {
                    const double t = i * 3.5;
                    const TetherVelocity v{ 2.5F, 3.2F, 5.4F, 4.1F, 1.8F };
                    return int(detector.Observe(t, 1.0F / 60.0F, true, v, 3.1F, false));
                });
        }
    }

    // -------------------------------------------------------------------------
    // Category 3: tether (belt carabiner layout, LBS skinning, coupled 2-link pendulum, IK)
    // -------------------------------------------------------------------------
    void BenchTether(Bench& bench)
    {
        const auto refProfile = MakeReferenceHelmetProfile();
        SuitHipProfile suit{};
        suit.measured = true;
        suit.morphMeasured = true;
        suit.morphHeavyDelta = 0.022F;
        suit.morphMuscularDelta = 0.011F;
        suit.morphThinDelta = -0.012F;
        suit.beltSkinWeights = { 0.32F, 0.28F, 0.14F, 0.05F, 0.0F, 0.10F, 0.03F, 0.02F, 0.0F, 0.06F };
        const auto layout = SolveBeltTetherLayout(suit, &refProfile);

        bench.Measure("tether_solve_layout", "tether", "per_event",
            "SolveBeltTetherLayout Candidate-B rigid-body hang solve", 2048, [&](unsigned i) {
                SuitHipProfile s = suit;
                s.beltRadius = 0.170F + float(i & 15U) * 0.002F;
                const auto l = SolveBeltTetherLayout(s, &refProfile);
                return l.loadedRestOutRad + l.helmetInPivot.translation[2];
            });

        bench.Measure("tether_apply_body_morph", "tether", "per_event",
            "ApplyBodyMorphToSuitProfile", 8192, [&](unsigned i) {
                const float w = float(i & 15U) / 15.0F;
                const auto m = ApplyBodyMorphToSuitProfile(suit, { 0.2F * w, 0.5F * w, 0.3F * (1.0F - w) });
                return m.beltRadius + m.upperHipRadius + m.lowerHipRadius;
            });

        {
            std::array<BeltSkinBoneWorld, kBeltSkinBoneCount> liveBones{};
            for (std::size_t b = 0; b < kBeltSkinBoneCount; ++b) {
                const float a = 0.04F * float(b);
                const float c = std::cos(a), s = std::sin(a);
                liveBones[b].valid = true;
                liveBones[b].world.rotation = { c, -s, 0.0F, s, c, 0.0F, 0.0F, 0.0F, 1.0F };
                liveBones[b].world.translation = { 0.01F * float(b), -0.005F * float(b), 0.95F + 0.03F * float(b) };
                liveBones[b].world.scale = 1.0F;
            }
            bench.Measure("tether_live_lbs_anchor", "tether", "per_frame_main",
                "EvaluateLiveBeltAnchorInHips (10-bone LBS matrix blend)", 2048, [&](unsigned i) {
                    liveBones[1].world.translation[2] = 0.98F + 0.01F * std::sin(float(i) * 0.1F);
                    const auto anchor = EvaluateLiveBeltAnchorInHips(layout, liveBones);
                    return anchor.translation[0] + anchor.translation[2] + anchor.rotation[0];
                });
        }

        {
            TetherPendulum pend;
            pend.Reset(layout.loadedRestOutRad);
            const std::array<float, 9> idRot{ 1, 0, 0, 0, 1, 0, 0, 0, 1 };
            bench.Measure("tether_pendulum_step_loaded", "tether", "per_frame_main",
                "TetherPendulum::Step (loaded 2-link pendulum + stride)", 4096, [&](unsigned i) {
                    const float t = float(i) / 60.0F;
                    const float yaw = 0.4F * std::sin(t);
                    const float c = std::cos(yaw), s = std::sin(yaw);
                    const std::array<float, 9> rot{ c, -s, 0, s, c, 0, 0, 0, 1 };
                    const std::array<float, 3> pos{ 3.5F * t, 0.25F * std::sin(t * 2.0F), 0.95F + 0.04F * std::sin(t * 8.0F) };
                    pend.Step(1.0F / 60.0F, rot, pos, layout.loadedRestOutRad, true,
                        0.25F * std::max(0.0F, std::sin(t * 6.0F)), {}, 0.2F * std::cos(t * 6.0F));
                    const auto p = pend.Pose();
                    return p.strapOutRad + p.helmOutRad + p.helmTwistRad;
                });

            TetherEnvironment windZeroG{};
            windZeroG.gravityG = 0.0F;
            ApplySkyWindToEnvironment(windZeroG, 0.85F, 1.2F, 0.7F);
            bench.Measure("tether_pendulum_step_wind_zerog", "tether", "per_frame_main",
                "TetherPendulum::Step (zero-G + turbulent exterior wind)", 4096, [&](unsigned i) {
                    const float t = float(i) / 60.0F;
                    const std::array<float, 3> pos{ 1.2F * t, 0.5F * std::cos(t), 1.0F };
                    pend.Step(1.0F / 60.0F, idRot, pos, layout.loadedRestOutRad, true, 0.0F, {}, 0.0F, windZeroG);
                    return pend.Pose().helmTanRad + pend.Pose().strapTanRad;
                });
        }

        {
            CarabinerGateSpring gate;
            bench.Measure("tether_gate_spring_step", "tether", "per_frame_main",
                "CarabinerGateSpring::Step articulated spring latch", 8192, [&](unsigned i) {
                    if ((i & 31U) == 0U) gate.Trigger();
                    gate.Step(1.0F / 60.0F);
                    return gate.AngleRad();
                });
        }

        {
            const HelmetModelFit sampleFit{ .id = "bench", .rotation = { 0, -1, 0, 1, 0, 0, 0, 0, 1 },
                .translation = { 0.005F, -0.012F, 0.008F } };
            const TetherPose pose{ 0.24F, 0.08F, -0.11F, 0.09F, 0.14F };
            bench.Measure("tether_eval_helmet_in_hips", "tether", "per_frame_main",
                "EvaluateTetheredHelmetInHips 5-DOF matrix composition", 4096, [&](unsigned i) {
                    TetherPose p = pose;
                    p.helmOutRad += float(i & 15U) * 0.01F;
                    const auto out = EvaluateTetheredHelmetInHips(layout, p, &sampleFit);
                    return out.translation[0] + out.translation[2] + out.rotation[4];
                });

            const auto liveHelmet = EvaluateTetheredHelmetInHips(layout, pose, &sampleFit);
            bench.Measure("tether_solve_strap_to_hook", "tether", "per_frame_main",
                "SolveBeltTetherStrapToHook analytical Link-1 IK", 4096, [&](unsigned i) {
                    auto h = liveHelmet;
                    h.translation[1] += float(i & 7U) * 0.004F;
                    const auto s = SolveBeltTetherStrapToHook(layout, h, &sampleFit, layout.emptyRestOutRad);
                    return s.strapOutRad + s.strapTanRad + s.cradleGapM;
                });

            bench.Measure("tether_decompose_release", "tether", "per_event",
                "DecomposeBeltTetherRelease 5-DOF clip-on handoff", 2048, [&](unsigned i) {
                    auto h = liveHelmet;
                    h.translation[2] -= float(i & 7U) * 0.003F;
                    const auto r = DecomposeBeltTetherRelease(layout, h, &sampleFit);
                    return r.strapOutRad + r.helmOutRad + r.helmTwistRad;
                });

            bench.Measure("tether_reach_delta", "tether", "per_event",
                "SolveBeltTetherReachDeltaActor ergonomic arm delta", 4096, [&](unsigned) {
                    const auto d = SolveBeltTetherReachDeltaActor(layout);
                    return d[0] + d[1] + d[2];
                });

            bench.Measure("tether_pivot_and_gate_placement", "tether", "per_frame_main",
                "BuildTetherPivot + BuildCarabinerGate + ComposePlacement", 4096, [&](unsigned i) {
                    const float a = float(i & 31U) * 0.02F;
                    const auto piv = BuildTetherPivotPlacement(layout.pivotOriginInAnchor, 0.2F + a, 0.05F);
                    const auto gt = BuildCarabinerGatePlacement({ 0.025F, 0.0F, -0.089F }, a);
                    const auto comp = ComposePlacement(piv, gt);
                    return comp.translation[0] + comp.rotation[8];
                });

            bench.Measure("tether_sky_wind_env", "tether", "per_frame_main",
                "ApplySkyWindToEnvironment bounded wind vector", 8192, [&](unsigned i) {
                    TetherEnvironment env{};
                    ApplySkyWindToEnvironment(env, 0.65F, float(i & 63U) * 0.1F, 0.45F);
                    return env.windWorldAccel[0] + env.windWorldAccel[1] + env.windTurbulence;
                });
        }
    }

    // -------------------------------------------------------------------------
    // Category 4: pose (GripMotion, ProceduralPoseJuice & full composite animation worker frames)
    // -------------------------------------------------------------------------
    void BenchPoseAndWorkers(Bench& bench, CompiledLibrary& library, std::shared_ptr<const Motion>& motion)
    {
        const std::string preset = "constellation-v1";
        const auto libraryPath = kAssets / "grip-library.json";
        const auto libraryJson = ReadJson(libraryPath);

        bench.Measure("grip_library_startup", "pose", "startup_or_cold",
            "ReadJson + CompileLibrary on shipped grip-library.json", 1, [&](unsigned) {
                library = CompileLibrary(ReadJson(libraryPath));
                if (!library.HasPreset(preset)) throw std::runtime_error("missing shipped grip");
                return 1;
            });
        bench.Measure("grip_library_compile_only", "pose", "startup_or_cold",
            "CompileLibrary from parsed JSON (isolates compile vs JSON parse)", 1, [&](unsigned) {
                library = CompileLibrary(libraryJson);
                if (!library.HasPreset(preset)) throw std::runtime_error("missing shipped grip");
                return 1;
            });
        if (!library) library = CompileLibrary(libraryJson);

        bench.Measure("grip_prepare", "pose", "per_event",
            "CompiledLibrary::Prepare preset motion", 1, [&](unsigned) {
                motion = library.Prepare(preset, {});
                if (!motion || motion->frames.size() != kGripFrames) throw std::runtime_error("incomplete motion");
                return motion->frames.size();
            });
        if (!motion) motion = library.Prepare(preset, {});

        const auto base = SuitProtocol::Grip::Test::MakeFirstPersonPose(0.0);
        auto pose = base;
        std::array<float*, kFirstPersonBones> slots{};
        for (std::size_t j = 0; j < pose.size(); ++j) slots[j] = pose[j].data();

        auto measurePose = [&](const char* name, const char* desc, auto apply) {
            bench.Measure(name, "pose", "per_frame_worker", desc, 256, [&](unsigned i) {
                pose = base;
                apply(i);
                if (pose == base) throw std::runtime_error(std::string(name) + " wrote no pose");
                return pose.back()[12] + pose[8][0];
            });
        };
        measurePose("third_person_remove", "Motion::Apply 3P helmet removal", [&](unsigned i) {
            motion->Apply((50.0F + float(i % 32)) / 30.0F, slots.data() + 2, kOutputBones);
        });
        measurePose("third_person_equip", "Motion::ApplyEquip 3P Lin/Heller equip", [&](unsigned i) {
            motion->ApplyEquip(i % 2 ? EquipClip::Lin : EquipClip::Heller, (32.0F + float(i % 24)) / 30.0F, slots.data() + 2, kOutputBones);
        });
        measurePose("first_person_remove", "Motion::ApplyFirstPerson 1P helmet removal", [&](unsigned i) {
            motion->ApplyFirstPerson((22.0F + float(i % 16)) / 30.0F, false, slots.data(), kFirstPersonBones);
        });
        measurePose("first_person_equip", "Motion::ApplyFirstPerson 1P helmet equip", [&](unsigned i) {
            motion->ApplyFirstPerson((12.0F + float(i % 24)) / 30.0F, true, slots.data(), kFirstPersonBones);
        });

        const auto refProfile = MakeReferenceHelmetProfile();
        const WaistHoldPose waistPose{ .pitchRad = 0.14F, .pivot = { 0.0F, 0.02F, 0.05F }, .translation = { 0.01F, -0.015F, 0.008F } };
        const std::array<float, 3> reachDelta{ 0.022F, 0.015F, -0.008F };
        const auto massProf = Juice::ComputeHelmetMassProfile(4.2F, &refProfile);

        bench.Measure("pose_waist_hold_carrier", "pose", "per_frame_worker",
            "ApplyWaistHoldCarrierPose shell matrix pitch+translate", 4096, [&](unsigned i) {
                auto shell = SuitProtocol::Grip::Test::IdentityAt(-0.19F, -0.02F, 0.03F);
                ApplyWaistHoldCarrierPose(shell.data(), waistPose, 0.25F + float(i & 7U) * 0.1F);
                return shell[12] + shell[5];
            });

        bench.Measure("pose_tether_reach_shift", "pose", "per_frame_worker",
            "ApplyTetherReachShift rigid 2-bone right-arm IK", 2048, [&](unsigned i) {
                pose = base;
                const bool ok = ApplyTetherReachShift(slots.data() + 5, 3, reachDelta, 0.5F + float(i & 3U) * 0.15F);
                return (ok ? 1.0 : 0.0) + pose[5][0] + pose[6][5];
            });

        {
            Juice::ActorKinematicsTracker tracker;
            bench.Measure("pose_kinematics_tracker_step", "pose", "per_frame_main",
                "Juice::ActorKinematicsTracker::Step locomotion filter", 8192, [&](unsigned i) {
                    const float t = float(i) / 60.0F;
                    const auto s = tracker.Step(1.0F / 60.0F, { 2.4F * t, 0.5F * std::sin(t), 0.0F }, 0.3F * std::cos(t), false);
                    return s.horizontalSpeedMps + s.yawRateRadPerSec + s.stridePhaseRad;
                });
        }

        bench.Measure("pose_eval_hold_idle", "pose", "per_frame_worker",
            "Juice::EvaluateHoldIdle living carry breathing/regrip/bob/lag", 4096, [&](unsigned i) {
                const Juice::ActorKinematicsSnapshot kin{
                    .horizontalSpeedMps = 1.6F, .yawRateRadPerSec = 0.85F,
                    .monotonicSeconds = float(i) / 60.0F, .stridePhaseRad = float(i) * 0.14F, .valid = true
                };
                const auto d = Juice::EvaluateHoldIdle(kin, massProf);
                return d.clavicleDroopDeg + d.wristShiftActor[2] + d.wristYawDeg;
            });

        bench.Measure("pose_upper_body_mass_balance", "pose", "per_frame_worker",
            "EvaluateUpperBodyMassBalance + ApplySpineClavicleBalance", 4096, [&](unsigned i) {
                auto spine1 = SuitProtocol::Grip::Test::IdentityAt(0.0F, 0.0F, 0.12F);
                auto rClav = SuitProtocol::Grip::Test::IdentityAt(0.15F, 0.0F, 0.0F);
                const float f = 66.0F + float(i % 60);
                const auto bal = Juice::EvaluateUpperBodyMassBalance(
                    Juice::SmoothWindowEnvelope(f, 66.0F, 84.0F, 134.0F, 141.0F),
                    Juice::SmoothWindowEnvelope(f, 86.0F, 114.0F, 141.0F, 142.0F),
                    Juice::SmoothWindowEnvelope(f, 84.0F, 95.0F, 100.0F, 122.0F),
                    massProf, false);
                Juice::ApplySpineClavicleBalance(spine1.data(), rClav.data(),
                    bal.spineLeanLeftDeg, bal.spineLeanBackDeg, bal.clavicleDroopDeg);
                return spine1[0] + rClav[5];
            });

        bench.Measure("pose_head_neck_additives", "pose", "per_frame_worker",
            "ChinTuck + HipGlance + ComfortNod + ApplyHeadNeckAdditive", 4096, [&](unsigned i) {
                auto neck = SuitProtocol::Grip::Test::IdentityAt(0.0F, 0.0F, 0.10F);
                auto head = SuitProtocol::Grip::Test::IdentityAt(0.0F, 0.0F, 0.09F);
                const float f = 64.0F + float(i % 24);
                const auto delta = Juice::EvaluateBulkyChinTuck(f, 64.0F, 88.0F, 4.5F) +
                                   Juice::EvaluateHipGlance(f - 58.0F, 3.0F, 12.0F, 21.0F) +
                                   Juice::EvaluatePostSealComfortNod(f + 12.0F, 74.0F, massProf.massFactor);
                Juice::ApplyHeadNeckAdditive(neck.data(), head.data(), delta);
                return neck[0] + head[5];
            });

        {
            const auto neck = SuitProtocol::Grip::Test::IdentityAt(0.0F, 0.0F, 0.10F);
            const auto neck1 = SuitProtocol::Grip::Test::IdentityAt(0.0F, 0.0F, 0.06F);
            const auto head = SuitProtocol::Grip::Test::IdentityAt(0.0F, 0.0F, 0.08F);
            const auto rClav = SuitProtocol::Grip::Test::IdentityAt(0.14F, 0.0F, 0.0F);
            const auto rBic = SuitProtocol::Grip::Test::IdentityAt(0.04F, 0.0F, 0.0F);
            const auto rFor = SuitProtocol::Grip::Test::IdentityAt(0.0F, 0.20F, -0.18F);
            const auto rWr = SuitProtocol::Grip::Test::IdentityAt(0.0F, 0.14F, 0.21F);
            bench.Measure("pose_head_handoff_convergence", "pose", "per_frame_worker",
                "ApplyLiveHeadHandoffConvergence 8-bone chain + clamp", 2048, [&](unsigned i) {
                    auto carrier = SuitProtocol::Grip::Test::IdentityAt(-0.14F, -0.02F, 0.18F);
                    const bool ok = Juice::ApplyLiveHeadHandoffConvergence(
                        neck.data(), neck1.data(), head.data(),
                        rClav.data(), rBic.data(), rFor.data(), rWr.data(), carrier.data(),
                        0.2F + float(i & 3U) * 0.2F);
                    return (ok ? 1.0 : 0.0) + carrier[12] + carrier[0];
                });

            bench.Measure("pose_wrist_actor_rotation", "pose", "per_frame_worker",
                "ApplyWristActorRotation chain projection into R_Wrist", 4096, [&](unsigned i) {
                    auto wr = rWr;
                    const bool ok = Juice::ApplyWristActorRotation(
                        rClav.data(), rBic.data(), rFor.data(), wr.data(),
                        -2.5F + float(i & 7U) * 0.4F, 1.2F, -1.8F);
                    return (ok ? 1.0 : 0.0) + wr[0] + wr[5];
                });
        }

        bench.Measure("pose_finger_roll_5digits", "pose", "per_frame_worker",
            "Juice::FingerRollHoldEnvelope across all 5 digits", 8192, [&](unsigned i) {
                const double f = 49.0 + double(i % 38);
                double sum = 0.0;
                for (std::size_t d = 0; d < Juice::kDigitCount; ++d) {
                    sum += Juice::FingerRollHoldEnvelope(f, 49.0, 58.0, 78.0, 87.0, d);
                }
                return sum;
            });

        bench.Measure("pose_mass_profile_compute", "pose", "per_event",
            "ComputeHelmetMassProfile + ComputeBulkyChinTuckMaxDeg", 8192, [&](unsigned i) {
                const auto m = Juice::ComputeHelmetMassProfile(1.8F + float(i % 10) * 0.45F, &refProfile);
                return m.tempoMultiplier + Juice::ComputeBulkyChinTuckMaxDeg(&refProfile);
            });

        // Composite full animation worker frame kernels (exact mirror of HelmetGripRuntime callbacks!).
        {
            constexpr std::size_t kUpperBones = kOutputBones + 5;
            std::array<std::array<float, 16>, kUpperBones> upperBase{};
            for (std::size_t j = 0; j < kOutputBones; ++j) upperBase[j] = base[j + 2];
            upperBase[kOutputBones + 0] = SuitProtocol::Grip::Test::IdentityAt(0.0F, 0.0F, 0.12F); // C_Spine1
            upperBase[kOutputBones + 1] = SuitProtocol::Grip::Test::IdentityAt(0.0F, 0.0F, 0.10F); // C_Neck
            upperBase[kOutputBones + 2] = SuitProtocol::Grip::Test::IdentityAt(0.0F, 0.0F, 0.06F); // C_Neck1
            upperBase[kOutputBones + 3] = SuitProtocol::Grip::Test::IdentityAt(0.0F, 0.0F, 0.08F); // C_Head
            upperBase[kOutputBones + 4] = base[1];                                                 // R_Clavicle
            auto upper = upperBase;
            std::array<float*, kUpperBones> uSlots{};
            for (std::size_t j = 0; j < kUpperBones; ++j) uSlots[j] = upper[j].data();
            const auto glance = ComputeSocialGlance({ 0.0F, 0.0F, 0.0F }, 0.0F, { 1.5F, 3.0F, 0.1F });

            bench.Measure("worker_frame_sample_grip", "pose", "per_frame_worker",
                "Full SampleGrip worker callback (Motion+Waist+Chin+Glance+Balance+Handoff)", 256, [&](unsigned i) {
                    upper = upperBase;
                    const float frame = 64.0F + float(i % 22);
                    const float sec = frame / 30.0F;
                    motion->Apply(sec, uSlots.data(), static_cast<unsigned>(kOutputBones));
                    ApplyWaistHoldCarrierPose(uSlots[kShellBone], waistPose, 0.5F);
                    const auto ct = Juice::EvaluateBulkyChinTuck(frame, 64.0F, 88.0F, 3.5F);
                    Juice::ApplyHeadNeckAdditive(uSlots[kOutputBones + 1], uSlots[kOutputBones + 3], ct);
                    (void)ApplySocialGlance(uSlots[kOutputBones + 1], uSlots[kOutputBones + 3], sec * 0.1F, glance);
                    const auto bal = Juice::EvaluateUpperBodyMassBalance(0.8F, 0.6F, 0.5F, massProf, false);
                    Juice::ApplySpineClavicleBalance(uSlots[kOutputBones + 0], uSlots[kOutputBones + 4],
                        bal.spineLeanLeftDeg, bal.spineLeanBackDeg, bal.clavicleDroopDeg);
                    (void)Juice::ApplyWristActorRotation(uSlots[kOutputBones + 4], uSlots[3], uSlots[4], uSlots[5],
                        -bal.wristCatchDroopDeg, 0.0F, 0.0F);
                    (void)Juice::ApplyLiveHeadHandoffConvergence(
                        uSlots[kOutputBones + 1], uSlots[kOutputBones + 2], uSlots[kOutputBones + 3],
                        uSlots[kOutputBones + 4], uSlots[3], uSlots[4], uSlots[5], uSlots[kShellBone], 0.5F);
                    return upper[kShellBone][12] + upper[5][0];
                });

            std::array<std::array<float, 16>, 5> holdBase{ base[1], base[5], base[6], base[7], base[28] };
            auto hold = holdBase;
            std::array<float*, 5> hSlots{};
            for (std::size_t j = 0; j < 5; ++j) hSlots[j] = hold[j].data();
            bench.Measure("worker_frame_sample_waist_hold", "pose", "per_frame_worker",
                "Full SampleWaistHold worker callback (living carry + IK + wrist)", 1024, [&](unsigned i) {
                    hold = holdBase;
                    ApplyWaistHoldCarrierPose(hSlots[4], waistPose, 1.0F);
                    const Juice::ActorKinematicsSnapshot kin{
                        .horizontalSpeedMps = 1.8F, .yawRateRadPerSec = 0.7F,
                        .monotonicSeconds = float(i) / 60.0F, .stridePhaseRad = float(i) * 0.12F, .valid = true
                    };
                    const auto idle = Juice::EvaluateHoldIdle(kin, massProf);
                    Juice::ApplySpineClavicleBalance(nullptr, hSlots[0], 0.0F, 0.0F, idle.clavicleDroopDeg);
                    (void)ApplyTetherReachShift(hSlots.data() + 1, 3, idle.wristShiftActor, 1.0F);
                    (void)Juice::ApplyWristActorRotation(hSlots[0], hSlots[1], hSlots[2], hSlots[3],
                        idle.wristPitchDeg, idle.wristRollDeg, idle.wristYawDeg);
                    return hold[4][12] + hold[3][5];
                });

            const FirstPerson::ViewmodelLagPose lag{ 0.032F, -0.021F, 0.003F, 0.002F };
            bench.Measure("worker_frame_sample_1p", "pose", "per_frame_worker",
                "Full SampleFirstPerson worker callback (ApplyFirstPerson + ViewmodelLag)", 256, [&](unsigned i) {
                    pose = base;
                    motion->ApplyFirstPerson((16.0F + float(i % 20)) / 30.0F, (i & 1U) != 0U, slots.data(), kFirstPersonBones);
                    (void)FirstPerson::ApplyViewmodelLag(slots.data(), kFirstPersonBones, lag);
                    return pose[0][12] + pose.back()[12];
                });
        }
    }

    // -------------------------------------------------------------------------
    // Category 5: first_person (1P visceral lag, camera impulse, hook quat, beats, fade, handoff)
    // -------------------------------------------------------------------------
    void BenchFirstPerson(Bench& bench)
    {
        {
            FirstPerson::ViewmodelLag lag;
            bench.Measure("fp_viewmodel_lag_update", "first_person", "per_frame_main",
                "FirstPerson::ViewmodelLag::Update critically-damped spring", 8192, [&](unsigned i) {
                    const float t = float(i) / 60.0F;
                    const auto out = lag.Update(1.0F / 60.0F, 0.5F * std::sin(t), 0.2F * std::cos(t), 2.0F * t, 0.3F * t);
                    return out.yawLagRad + out.pitchLagRad + out.bobUpM;
                });
        }

        {
            const auto base = SuitProtocol::Grip::Test::MakeFirstPersonPose(0.0);
            auto pose = base;
            std::array<float*, kFirstPersonBones> slots{};
            for (std::size_t j = 0; j < pose.size(); ++j) slots[j] = pose[j].data();
            const FirstPerson::ViewmodelLagPose lagPose{ 0.035F, -0.018F, 0.0035F, -0.0022F };
            bench.Measure("fp_apply_viewmodel_lag", "first_person", "per_frame_worker",
                "FirstPerson::ApplyViewmodelLag clavicle rigid transform", 4096, [&](unsigned) {
                    pose = base;
                    const bool ok = FirstPerson::ApplyViewmodelLag(slots.data(), kFirstPersonBones, lagPose);
                    return (ok ? 1.0 : 0.0) + pose[0][12] + pose[1][0];
                });
        }

        {
            FirstPerson::CameraImpulse impulse;
            bench.Measure("fp_camera_impulse_update", "first_person", "per_frame_main",
                "FirstPerson::CameraImpulse::Update 3-DOF spring + pan guard", 8192, [&](unsigned i) {
                    if ((i & 63U) == 0U) impulse.Trigger(FirstPerson::CameraImpulseBeat::CollarLock);
                    const auto out = impulse.Update(1.0F / 60.0F, 0.4F + float(i & 7U) * 0.2F);
                    return out.pitchDownRad + out.rollCwRad + out.yawRightRad;
                });
        }

        {
            const FirstPerson::QuatWxyz baseQ{ 0.8660254F, 0.1F, -0.2F, 0.4472136F };
            const FirstPerson::CameraImpulseOutput imp{ 0.021F, 0.007F, 0.004F };
            bench.Measure("fp_compose_camera_quat", "first_person", "per_frame_camera_hook",
                "FirstPerson::ComposeCameraImpulseQuat (inside GetRotation hook)", 8192, [&](unsigned i) {
                    auto q = baseQ;
                    q.z += float(i & 7U) * 0.001F;
                    const auto out = FirstPerson::ComposeCameraImpulseQuat(q, imp);
                    return out.w + out.x + out.y + out.z;
                });
        }

        {
            FirstPerson::BeatTracker beats;
            bench.Measure("fp_beat_tracker_poll", "first_person", "per_frame_main",
                "FirstPerson::BeatTracker ObserveFrame + ObserveCue", 8192, [&](unsigned i) {
                    const float frame = float(i % 60);
                    if (frame == 0.0F) beats.Reset(HelmetScenes::Equip1P, 0.0F);
                    const auto b1 = beats.ObserveFrame(HelmetScenes::Equip1P, frame);
                    const auto b2 = (frame == 53.0F) ? beats.ObserveCue(HelmetScenes::Equip1P, "suitprotocol.seat.settled")
                                                     : std::nullopt;
                    return int(b1.has_value()) + int(b2.has_value());
                });
        }

        bench.Measure("fp_brow_sweep_alpha", "first_person", "per_frame_main",
            "FirstPerson::EvaluateBrowSweepAlpha asymmetric near-plane ramp", 8192, [&](unsigned i) {
                const float t = float(i & 63U) / 63.0F;
                return FirstPerson::EvaluateBrowSweepAlpha(t, (i & 64U) != 0U, 0.25F);
            });

        bench.Measure("fp_plan_perspective_handoff", "first_person", "per_event",
            "FirstPerson::PlanPerspectiveHandoff 3P<->1P planner", 4096, [&](unsigned i) {
                const bool to1P = (i & 1U) != 0U;
                const auto plan = FirstPerson::PlanPerspectiveHandoff({
                    .currentNode = to1P ? HelmetScenes::Seal : HelmetScenes::Equip1P,
                    .currentTimeSec = 0.85F + float(i & 7U) * 0.05F,
                    .toFirstPerson = to1P,
                    .committed = false,
                    .manualRequest = true,
                    .beltClip = true,
                    .equipStyle = HelmetEquip::Lin
                });
                return plan ? (plan->startTimeSec + plan->blendInSec) : 0.0F;
            });
    }

    // -------------------------------------------------------------------------
    // Category 6: assets (fit catalog, shipped NIF/mesh decode, bounds/profile, runtime fitting)
    // -------------------------------------------------------------------------
    void BenchAssets(Bench& bench)
    {
        HelmetFitCatalog catalog;
        std::string error;
        bench.Measure("fit_catalog_load", "assets", "startup_or_cold",
            "HelmetFitCatalog::LoadDirectory shipped fits", 1, [&](unsigned) {
                if (!catalog.LoadDirectory(kAssets / "HelmetFits", error) || !catalog.Size())
                    throw std::runtime_error(error);
                return catalog.Size();
            });
        if (!catalog.Size()) {
            if (!catalog.LoadDirectory(kAssets / "HelmetFits", error)) throw std::runtime_error(error);
        }

        const auto fits = ReadJson(kAssets / "HelmetFits/60-vanilla-reviewed.json").at("fits");
        std::vector<std::pair<std::string, std::string>> pairs;
        for (const auto& fit : fits) {
            if (!fit.value("disabled", false)) {
                pairs.emplace_back(fit.at("ground").get<std::string>(), fit.at("worn").get<std::string>());
            }
        }
        if (pairs.empty()) throw std::runtime_error("empty fit catalog");

        bench.Measure("fit_lookup", "assets", "per_event",
            "HelmetFitCatalog::Find (ground + worn lookup)", 1024, [&](unsigned i) {
                const auto& [ground, worn] = pairs[i % pairs.size()];
                const auto* fit = catalog.Find(ground, worn);
                if (!fit) throw std::runtime_error("missing catalog fit");
                return fit->rotation[0];
            });

        // Shipped NIF & .mesh binary decode benchmarks (loaded in memory to isolate pure CPU parse cost).
        const auto carabinerNif = ReadBinaryFile(kDist / "Meshes/SuitProtocol/helmet_carabiner.nif");
        const auto vaporNif = ReadBinaryFile(kDist / "Meshes/SuitProtocol/collar_vapor_puff.nif");
        bench.Measure("nif_parse_shipped_carabiner", "assets", "startup_or_cold",
            "ParseGroundNifGeometry on shipped helmet_carabiner.nif", 64, [&](unsigned) {
                const auto parts = ParseGroundNifGeometry(carabinerNif);
                return parts.size();
            });
        bench.Measure("nif_parse_shipped_vapor", "assets", "startup_or_cold",
            "ParseGroundNifGeometry on shipped collar_vapor_puff.nif", 64, [&](unsigned) {
                const auto parts = ParseGroundNifGeometry(vaporNif);
                return parts.size();
            });

        const auto carabinerParts = ParseGroundNifGeometry(carabinerNif);
        std::vector<std::vector<std::uint8_t>> carabinerMeshes;
        for (const auto& p : carabinerParts) {
            if (!p.lod0MeshPath.empty()) {
                const auto path = kDist / p.lod0MeshPath;
                if (std::filesystem::exists(path)) carabinerMeshes.push_back(ReadBinaryFile(path));
            }
        }
        if (!carabinerMeshes.empty()) {
            bench.Measure("mesh_decode_shipped_carabiner", "assets", "startup_or_cold",
                "ReadMeshVertices across all shipped carabiner .mesh files", 32, [&](unsigned) {
                    std::size_t verts = 0;
                    for (const auto& m : carabinerMeshes) verts += ReadMeshVertices(m).size();
                    return verts;
                });
        }

        const SuitProtocol::Grip::Test::RuntimeFitFixture fixture;
        bench.Measure("bounds_measure_aabb", "assets", "per_event",
            "MeasureBoundsFromParts fast AABB helmet profile", 4096, [&](unsigned) {
                const auto p = MeasureBoundsFromParts(std::span{ &fixture.groundPart, 1 }, nullptr);
                return p ? p->halfWidthX : 0.0;
            });
        bench.Measure("bounds_measure_mesh_profile", "assets", "startup_or_cold",
            "MeasureHelmetProfileFromVertices (560-vert mesh scan)", 64, [&](unsigned) {
                const auto p = MeasureHelmetProfileFromVertices(
                    std::span{ &fixture.groundPart, 1 }, *fixture.decodedGeometricGround, nullptr);
                return p ? (p->leftPalmX + p->collarOuterRadius) : 0.0;
            });

        const auto refProfile = MakeReferenceHelmetProfile();
        bench.Measure("bounds_estimate_parametric", "assets", "per_event",
            "EstimateParametric + WaistHold + HipClearance + AutoCenter", 4096, [&](unsigned) {
                const auto adj = EstimateParametricAdjustment(refProfile);
                const auto wh = EstimateWaistHoldPose(refProfile);
                const auto hc = EstimateHipClearanceOffset(refProfile);
                const auto ac = EstimateAutoCenterFit(refProfile);
                return adj.hands[0][2] + (wh ? wh->pitchRad : 0.0) + (hc ? (*hc)[0] : 0.0) + (ac ? ac->translation[0] : 0.0);
            });

        bench.Measure("carried_alignment_roundtrip", "assets", "per_event",
            "CarriedAlignment Fit/FromFit + JSON roundtrip", 512, [&](unsigned i) {
                const CarriedAlignment a{ .positionMm = { 4.5F + float(i & 7U), -8.2F, 3.1F },
                    .rotationDegrees = { 12.0F, -5.5F, 90.0F } };
                const auto fit = a.Fit();
                const auto back = CarriedAlignment::FromFit(&fit);
                const Json j = back;
                const auto parsed = j.get<CarriedAlignment>();
                return parsed.positionMm[0] + parsed.rotationDegrees[2];
            });

        bench.Measure("runtime_fit_exact", "assets", "startup_or_cold",
            "SolveRuntimeHelmetFit exact vertex-correspondence solve", 4, [&](unsigned) {
                const auto fit = fixture.SolveExact();
                if (!fit || !fit->exact) throw std::runtime_error("exact solver missed");
                return fit->rigidVertices;
            });

        bench.Measure("runtime_fit_geometric_sync", "assets", "startup_or_cold",
            "GeometricHelmetFitJob synchronous solve (direct CPU + alloc audit)", 1, [&](unsigned) {
                auto job = fixture.PrepareGeometric();
                const auto fit = job();
                if (!fit || fit->exact) throw std::runtime_error("geometric solver missed");
                return fit->rigidVertices;
            });

        if (bench.opts.listOnly) {
            bench.Measure("runtime_fit_submit", "assets", "per_frame_main",
                "DeferredHelmetFit::Start frame-thread job submission", 1, [](unsigned) { return 1; });
            bench.Measure("runtime_fit_worker", "assets", "startup_or_cold",
                "DeferredHelmetFit background geometric worker latency", 1, [](unsigned) { return 1; });
        } else if (bench.ShouldRun("runtime_fit_submit", "assets", "per_frame_main", "DeferredHelmetFit submit") ||
                   bench.ShouldRun("runtime_fit_worker", "assets", "startup_or_cold", "DeferredHelmetFit worker")) {
            std::vector<double> submission(bench.opts.samples, 0.0), computation(bench.opts.samples, 0.0);
            std::uint64_t submitAllocs = 0, submitBytes = 0;
            DeferredHelmetFit worker;
            for (std::size_t i = 0; i <= bench.opts.samples; ++i) {
                const std::uint64_t ab = t_benchAllocs, bb = t_benchAllocBytes;
                const auto start = Clock::now();
                if (!worker.Start("fixture", fixture.PrepareGeometric())) throw std::runtime_error("missing geometric work");
                const double submittedUs = std::chrono::duration<double, std::micro>(Clock::now() - start).count();
                const std::uint64_t da = t_benchAllocs - ab, db = t_benchAllocBytes - bb;
                std::optional<DeferredHelmetFit::Result> finished;
                const auto deadline = start + std::chrono::seconds(5);
                while (!(finished = worker.Poll()) && Clock::now() < deadline) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                if (!finished || finished->error || !finished->fit || finished->fit->exact) {
                    throw std::runtime_error("geometric solver missed");
                }
                if (i > 0) {
                    submission[i - 1] = submittedUs;
                    computation[i - 1] = finished->workerMs * 1000.0;
                    submitAllocs += da;
                    submitBytes += db;
                }
            }
            if (bench.ShouldRun("runtime_fit_submit", "assets", "per_frame_main", "DeferredHelmetFit submit")) {
                bench.Record("runtime_fit_submit", "assets", "per_frame_main",
                    "DeferredHelmetFit::Start frame-thread job submission", 1, std::move(submission),
                    static_cast<double>(submitAllocs) / static_cast<double>(bench.opts.samples),
                    static_cast<double>(submitBytes) / static_cast<double>(bench.opts.samples));
            }
            if (bench.ShouldRun("runtime_fit_worker", "assets", "startup_or_cold", "DeferredHelmetFit worker")) {
                bench.Record("runtime_fit_worker", "assets", "startup_or_cold",
                    "DeferredHelmetFit background geometric worker latency", 1, std::move(computation), 0.0, 0.0);
            }
        }
    }

    // -------------------------------------------------------------------------
    // Category 7: util (ModelPath, FrameProfiler overhead, PoseTelemetryMath)
    // -------------------------------------------------------------------------
    void BenchUtil(Bench& bench)
    {
        bench.Measure("model_path_normalize", "util", "per_event",
            "NormalizeModelPath + SameModelPath", 4096, [&](unsigned) {
                const auto norm = NormalizeModelPath("Data\\Meshes\\Clothes\\Spacesuit_Constellation\\Helmet_GO.NIF");
                return norm.size() + (SameModelPath(norm, "clothes/spacesuit_constellation/helmet_go.nif") ? 1U : 0U);
            });

        {
            FrameProfiler fp;
            bench.Measure("frame_profiler_tick_overhead", "util", "per_frame_main",
                "FrameProfiler full 8-phase + 4-detail-zone frame recording", 512, [&](unsigned) {
                    fp.BeginFrame();
                    { FrameProfiler::Scope s1{ fp, PerfZone::Environment }; }
                    { FrameProfiler::Scope s2{ fp, PerfZone::DrainCommands }; }
                    { FrameProfiler::Scope s3{ fp, PerfZone::ProxyMaintenance }; }
                    { FrameProfiler::Scope s4{ fp, PerfZone::AvailabilityCheck }; }
                    { FrameProfiler::Scope s5{ fp, PerfZone::PolicyObservation }; }
                    { FrameProfiler::Scope s6{ fp, PerfZone::ProtocolTick }; }
                    { FrameProfiler::Scope s7{ fp, PerfZone::HairMaintenance }; }
                    { FrameProfiler::Scope s8{ fp, PerfZone::CompanionTick }; }
                    { FrameProfiler::Scope d1{ fp, PerfZone::ProxyTransformUpdate }; }
                    { FrameProfiler::Scope d2{ fp, PerfZone::HairUpdate }; }
                    { FrameProfiler::Scope d3{ fp, PerfZone::FirstPersonFade }; }
                    { FrameProfiler::Scope d4{ fp, PerfZone::SceneEvent }; }
                    return fp.EndFrame();
                });
        }

        {
            const Telemetry::Transform root{ .row0 = { 0.866F, 0.5F, 0.0F }, .row1 = { -0.5F, 0.866F, 0.0F },
                .row2 = { 0.0F, 0.0F, 1.0F }, .pos = { 12.0F, -4.5F, 1.1F }, .scale = 1.0F };
            const Telemetry::Transform bone{ .row0 = { 1.0F, 0.0F, 0.0F }, .row1 = { 0.0F, 0.866F, 0.5F },
                .row2 = { 0.0F, -0.5F, 0.866F }, .pos = { 0.14F, 0.08F, 0.35F }, .scale = 1.0F };
            bench.Measure("pose_telemetry_math_eval", "util", "per_frame_main",
                "Telemetry::Compose + RelativeTo + MatrixToUnitQuat chain", 4096, [&](unsigned) {
                    const auto world = Telemetry::Compose(root, bone);
                    const auto rel = Telemetry::RelativeTo(root, world);
                    const auto q = Telemetry::MatrixToUnitQuat(rel);
                    return q.w + q.x + q.y + q.z;
                });
        }
    }

    void WriteCsv(const std::filesystem::path& csvPath, const Json& rows)
    {
        if (csvPath.has_parent_path()) std::filesystem::create_directories(csvPath.parent_path());
        std::ofstream out(csvPath);
        out << "workload,category,tier,operations_per_sample,samples,min_us,median_us,mean_us,p95_us,p99_us,max_us,stddev_us,ops_per_sec,frame_60hz_pct,allocs_per_op,alloc_bytes_per_op,budget_us,passed\n";
        for (const auto& r : rows) {
            out << r.at("workload").get<std::string>() << ','
                << r.at("category").get<std::string>() << ','
                << r.at("tier").get<std::string>() << ','
                << r.at("operations_per_sample").get<unsigned>() << ','
                << r.at("samples").get<std::size_t>() << ','
                << r.at("min_us").get<double>() << ','
                << r.at("median_us").get<double>() << ','
                << r.at("mean_us").get<double>() << ','
                << r.at("p95_us").get<double>() << ','
                << r.at("p99_us").get<double>() << ','
                << r.at("max_us").get<double>() << ','
                << r.at("stddev_us").get<double>() << ','
                << r.at("ops_per_sec").get<double>() << ','
                << r.at("frame_60hz_pct").get<double>() << ','
                << r.at("allocs_per_op").get<double>() << ','
                << r.at("alloc_bytes_per_op").get<double>() << ',';
            if (!r.at("budget_us").is_null()) out << r.at("budget_us").get<double>();
            out << ',' << (r.at("passed").get<bool>() ? "true" : "false") << '\n';
        }
        if (!out) throw std::runtime_error("Cannot write CSV " + csvPath.string());
    }

    BenchOptions ParseArgs(int argc, char** argv)
    {
        BenchOptions opts;
        int positional = 0;
        for (int i = 1; i < argc; ++i) {
            const std::string_view arg = argv[i];
            auto nextValue = [&]() -> std::string_view {
                if (i + 1 >= argc) throw std::runtime_error("Missing value for " + std::string(arg));
                return argv[++i];
            };
            if (arg == "--help" || arg == "-h") {
                std::cout <<
                    "Usage: suit-protocol-bench [report.json] [budgets.json] [options]\n"
                    "       suit-protocol-bench --helmet-asset DATA_ROOT REPORT.json GROUND.nif WORN.nif [...]\n"
                    "Options:\n"
                    "  --output <path>     JSON report output path (default: build/suit-protocol-bench.json)\n"
                    "  --budgets <path>    Budget JSON file (default: test/performance-budgets.json)\n"
                    "  --csv <path>        Also write flat CSV metrics\n"
                    "  --filter <substr>   Run only matching workloads/categories/descriptions\n"
                    "  --category <name>   Run only one category (policy,audio,tether,pose,first_person,assets,util)\n"
                    "  --tier <name>       Run only one frequency tier\n"
                    "  --samples <N>       Samples per workload (5..201, default 21)\n"
                    "  --budgets-only      Run only workloads gated in budgets.json\n"
                    "  --list              List all workloads and exit\n";
                std::exit(0);
            } else if (arg == "--output" || arg == "--json") {
                opts.output = std::filesystem::path(nextValue());
            } else if (arg == "--budgets") {
                opts.budgets = std::string(nextValue());
            } else if (arg == "--csv") {
                opts.csvOutput = std::filesystem::path(nextValue());
            } else if (arg == "--filter") {
                opts.filter = std::string(nextValue());
            } else if (arg == "--category") {
                opts.category = std::string(nextValue());
            } else if (arg == "--tier") {
                opts.tier = std::string(nextValue());
            } else if (arg == "--samples") {
                const auto n = std::stoul(std::string(nextValue()));
                opts.samples = std::clamp<std::size_t>(n, 5, 201);
            } else if (arg == "--budgets-only") {
                opts.budgetsOnly = true;
            } else if (arg == "--list") {
                opts.listOnly = true;
            } else if (!arg.empty() && arg[0] == '-') {
                throw std::runtime_error("Unknown option: " + std::string(arg));
            } else {
                if (positional == 0) opts.output = std::filesystem::path(arg);
                else if (positional == 1) opts.budgets = std::string(arg);
                else throw std::runtime_error("Unexpected positional argument: " + std::string(arg));
                ++positional;
            }
        }
        return opts;
    }
} // namespace

int main(int argc, char** argv) try
{
    if (argc > 1 && std::string_view(argv[1]) == "--helmet-asset") {
        return SuitProtocol::Grip::Test::HelmetAssetBench::Run(argc, argv);
    }

    const auto opts = ParseArgs(argc, argv);
    Bench bench{ ReadJson(opts.budgets).at("offline_p95_us"), opts };

    CompiledLibrary library;
    std::shared_ptr<const Motion> motion;

    BenchPolicy(bench);
    BenchAudio(bench);
    BenchTether(bench);
    BenchPoseAndWorkers(bench, library, motion);
    BenchFirstPerson(bench);
    BenchAssets(bench);
    BenchUtil(bench);

    if (opts.listOnly) return 0;

    if (!bench.IsFiltered() && !bench.limits.empty()) {
        throw std::runtime_error("No workload measured budget " + bench.limits.begin().key());
    }

    if (opts.output.has_parent_path()) std::filesystem::create_directories(opts.output.parent_path());
    std::ofstream report(opts.output);
    report << Json{
        { "schema", 2 },
        { "kind", "suit-protocol-offline-bench" },
        { "passed", bench.passed },
        { "budgets", opts.budgets },
        { "filtered", bench.IsFiltered() },
        { "workload_count", bench.rows.size() },
        { "workloads", bench.rows }
    }.dump(2) << '\n';
    report.close();
    if (!report) throw std::runtime_error("Cannot write " + opts.output.string());

    if (!opts.csvOutput.empty()) {
        WriteCsv(opts.csvOutput, bench.rows);
    }

    std::cout << std::format("\nCompleted {} workloads -> {} ({})\n",
        bench.rows.size(), opts.output.string(), bench.passed ? "ALL BUDGETS PASSED" : "BUDGET FAILURE");
    return bench.passed ? 0 : 1;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 2;
}
