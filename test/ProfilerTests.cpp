#include "Profiling/Profile.h"
#include "Profiling/Profiler.h"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace SuitProtocol::Profiling::Test
{
    void RunNoopMacroChecks();
}

namespace
{
    using namespace SuitProtocol::Profiling;
    using Clock = std::chrono::steady_clock;

    void Require(bool cond, const char* msg)
    {
        if (!cond) throw std::runtime_error(msg);
    }

    void BusyWaitUs(int us)
    {
        const auto end = Clock::now() + std::chrono::microseconds(us);
        volatile std::uint64_t spin = 0;
        while (Clock::now() < end) {
            spin = spin + 1;
        }
    }

    void TestNestedSelfTimeAndAllocations()
    {
        SetMode(Mode::kStats);
        Reset();
        NameCurrentThread("Test Main");

        std::vector<std::unique_ptr<std::uint8_t[]>> keep;
        {
            SP_PROFILE_SCOPE("Audit.Parent");
            keep.push_back(std::make_unique<std::uint8_t[]>(256));
            BusyWaitUs(400);
            {
                SP_PROFILE_SCOPE("Audit.Child");
                keep.push_back(std::make_unique<std::uint8_t[]>(1024));
                keep.push_back(std::make_unique<std::uint8_t[]>(512));
                BusyWaitUs(1200);
            }
            BusyWaitUs(400);
        }
        SP_PROFILE_COUNTER("Audit.Items", 7);
        SP_PROFILE_GAUGE("Audit.ActiveActors", 3);
        SP_PROFILE_GAUGE("Audit.ActiveActors", 5);
        SP_PROFILE_FRAME();
        BusyWaitUs(500);
        SP_PROFILE_FRAME();

        const auto snap = Capture();
        const auto dir = std::filesystem::temp_directory_path() / "suit-protocol-profiler-test";
        std::filesystem::remove_all(dir);
        const auto res = Write(snap, dir, DumpMeta{
            .label = "nested-test",
            .reason = "unit-test",
            .dllVersion = "0.2.0",
            .buildId = "test-build-1",
            .gameVersion = "1.16.244"
        });
        Require(res.error.empty(), "Write failed");
        Require(std::filesystem::exists(res.stats), "Stats file not created");

        nlohmann::json doc;
        {
            std::ifstream in(res.stats);
            doc = nlohmann::json::parse(in);
        }
        Require(doc.at("schema") == 1, "Wrong schema");
        Require(doc.at("build") == kProfilingBuildMarker, "Missing profiling build marker");

        const nlohmann::json* parent = nullptr;
        const nlohmann::json* child = nullptr;
        for (const auto& s : doc.at("scopes")) {
            if (s.at("name") == "Audit.Parent") parent = &s;
            if (s.at("name") == "Audit.Child") child = &s;
        }
        Require(parent && child, "Missing parent/child scopes");
        Require(parent->at("count") == 1 && child->at("count") == 1, "Wrong scope counts");
        // Inclusive parent time must exceed child time, while parent self time must be strictly less than parent total!
        Require(parent->at("totalNs").get<double>() > child->at("totalNs").get<double>(),
            "Parent total must exceed child total");
        Require(parent->at("selfTotalNs").get<double>() < parent->at("totalNs").get<double>() * 0.75,
            "Parent self time did not subtract child time");
        // Child allocated 2 buffers (1536 bytes), Parent directly allocated 1 buffer (256 bytes) + vector growth.
        Require(child->at("selfAllocs").get<std::uint64_t>() >= 2, "Child selfAllocs missing");
        Require(child->at("selfAllocBytes").get<std::uint64_t>() >= 1536, "Child selfAllocBytes missing");
        Require(parent->at("allocs").get<std::uint64_t>() > child->at("allocs").get<std::uint64_t>(),
            "Parent inclusive allocs must exceed child allocs");
        Require(parent->at("selfAllocs").get<std::uint64_t>() < parent->at("allocs").get<std::uint64_t>(),
            "Parent selfAllocs must subtract child allocs");
        Require(child->at("p95Ns").get<double>() > 0.0, "Missing histogram p95");

        bool foundCounter = false, foundGauge = false;
        for (const auto& c : doc.at("counters")) {
            if (c.at("name") == "Audit.Items") {
                Require(c.at("total") == 7, "Counter total mismatch");
                foundCounter = true;
            }
            if (c.at("name") == "Audit.ActiveActors") {
                Require(c.at("min") == 3 && c.at("max") == 5 && c.at("last") == 5, "Gauge stats mismatch");
                foundGauge = true;
            }
        }
        Require(foundCounter && foundGauge, "Missing counter/gauge");
        std::filesystem::remove_all(dir);
    }

    void TestMultiThreadTraceAndLockWait()
    {
        SetRingCapacity(4096);
        SetMode(Mode::kTrace);
        Reset();
        SP_PROFILE_FRAME();

        std::mutex shared;
        std::atomic_bool workerReady{ false };
        std::thread worker([&]() {
            SP_PROFILE_THREAD_NAME("Anim Worker");
            SP_PROFILE_SCOPE("Anim.SampleGrip");
            BusyWaitUs(300);
            workerReady.store(true, std::memory_order_release);
            {
                SP_PROFILE_LOCK(std::scoped_lock<std::mutex>, lk, "Lock.Shared", shared);
                BusyWaitUs(200);
            }
        });

        {
            std::scoped_lock lk{ shared };
            while (!workerReady.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
            BusyWaitUs(800);
        }
        worker.join();
        SP_PROFILE_MARK("sync-done");
        SP_PROFILE_FRAME();

        const auto snap = Capture();
        const auto dir = std::filesystem::temp_directory_path() / "suit-protocol-profiler-trace-test";
        std::filesystem::remove_all(dir);
        const auto res = Write(snap, dir, DumpMeta{
            .label = "trace-test",
            .reason = "unit-test",
            .dllVersion = "0.2.0",
            .buildId = "test-build-2",
            .gameVersion = "1.16.244"
        });
        Require(res.error.empty(), "Trace write failed");
        Require(std::filesystem::exists(res.stats) && std::filesystem::exists(res.trace), "Missing stats or trace file");

        nlohmann::json traceDoc;
        {
            std::ifstream traceIn(res.trace);
            traceDoc = nlohmann::json::parse(traceIn);
        }
        const auto& events = traceDoc.at("traceEvents");
        bool sawWorkerScope = false, sawLockWait = false, sawMark = false, sawThreadName = false;
        for (const auto& ev : events) {
            const auto name = ev.value("name", "");
            if (name == "Anim.SampleGrip" && ev.value("ph", "") == "X") sawWorkerScope = true;
            if (name == "Lock.Shared" && ev.value("ph", "") == "X") sawLockWait = true;
            if (name == "sync-done" && ev.value("ph", "") == "i") sawMark = true;
            if (name == "thread_name" && ev.contains("args") && ev["args"].value("name", "") == "Anim Worker") sawThreadName = true;
        }
        Require(sawWorkerScope, "Trace missing Anim.SampleGrip");
        Require(sawLockWait, "Trace missing Lock.Shared wait");
        Require(sawMark, "Trace missing sync-done mark");
        Require(sawThreadName, "Trace missing Anim Worker thread metadata");
        std::filesystem::remove_all(dir);
        SetMode(Mode::kOff);
    }

    void TestDeepRecursionAndZeroAllocRingIsolation()
    {
        // 1. Deep recursion (> 256) must not wrap nesting depth to 0 or corrupt rootClock / subsequent scopes.
        SetRingCapacity(4096);
        SetMode(Mode::kTrace);
        Reset();

        auto recurse = [](auto& self, int remaining) -> void {
            SP_PROFILE_SCOPE("Audit.DeepRecurse");
            if (remaining > 0) self(self, remaining - 1);
        };
        recurse(recurse, 270);

        {
            SP_PROFILE_SCOPE("Audit.PostDeepRecurse");
            BusyWaitUs(50);
        }
        const auto deepSnap = Capture();
        std::uint64_t deepCalls = 0;
        std::uint64_t postCalls = 0;
        for (const auto& t : deepSnap.threads) {
            for (const auto& agg : t.aggs) {
                if (agg.id < deepSnap.descs.size()) {
                    const auto& name = deepSnap.descs[agg.id].name;
                    if (name == "Audit.DeepRecurse") deepCalls += agg.count;
                    if (name == "Audit.PostDeepRecurse") postCalls += agg.count;
                }
            }
        }
        Require(deepCalls == 271, "Expected 271 calls for 270-deep recursion");
        Require(postCalls == 1, "Expected 1 call for PostDeepRecurse");

        // 2. First-time trace ring allocation in a child scope must not charge selfAllocs to a zero-alloc parent.
        SetMode(Mode::kOff);
        Reset();
        std::thread([&] {
            SP_PROFILE_THREAD_NAME("RingIsolationWorker");
            SetMode(Mode::kTrace);
            SetRingCapacity(16384);
            {
                SP_PROFILE_SCOPE("Audit.ZeroAllocParent");
                {
                    SP_PROFILE_SCOPE("Audit.ZeroAllocChild");
                }
            }
        }).join();

        const auto isoSnap = Capture();
        bool foundParent = false;
        for (const auto& t : isoSnap.threads) {
            if (t.name != "RingIsolationWorker") continue;
            for (const auto& agg : t.aggs) {
                if (agg.id < isoSnap.descs.size() && isoSnap.descs[agg.id].name == "Audit.ZeroAllocParent") {
                    foundParent = true;
                    Require(agg.selfAllocs == 0 && agg.selfAllocBytes == 0,
                        "Profiler ring allocation leaked into parent selfAllocs");
                }
            }
        }
        Require(foundParent, "Missing Audit.ZeroAllocParent scope");
        SetMode(Mode::kOff);
    }

    void RunOverheadBench()
    {
        constexpr int kIterations = 200'000;
        auto measure = [&](const char* label, Mode mode) {
            SetMode(mode);
            Reset();
            const auto start = Clock::now();
            for (int i = 0; i < kIterations; ++i) {
                SP_PROFILE_SCOPE("Bench.Overhead");
            }
            const double nsPerScope = std::chrono::duration<double, std::nano>(Clock::now() - start).count() / kIterations;
            std::cout << "profiler overhead (" << label << "): " << nsPerScope << " ns/scope\n";
        };
        measure("off", Mode::kOff);
        measure("stats", Mode::kStats);
        measure("trace", Mode::kTrace);
        SetMode(Mode::kOff);
    }
} // namespace

int main(int argc, char** argv) try
{
    bool bench = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--overhead-bench") bench = true;
    }
    SuitProtocol::Profiling::Test::RunNoopMacroChecks();
    TestNestedSelfTimeAndAllocations();
    TestMultiThreadTraceAndLockWait();
    TestDeepRecursionAndZeroAllocRingIsolation();
    if (bench) RunOverheadBench();
    std::cout << "Suit Protocol profiler tests: PASS\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "FAIL: " << e.what() << '\n';
    return 1;
}
