#include "Core/AirlockCycle.h"
#include "Core/AutoPolicy.h"
#include "Core/DeferredHelmetAssets.h"
#include "Core/FollowerDiscovery.h"
#include "Core/GripMotion.h"
#include "Core/HelmetFitCatalog.h"
#include "Core/PresentationState.h"
#include "RuntimeFitFixture.h"
#include "HelmetAssetBench.h"
#include "FirstPersonPoseFixture.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>


namespace
{
    using namespace SuitProtocol;
    using namespace SuitProtocol::Grip;
    using Clock = std::chrono::steady_clock;
    const std::filesystem::path kAssets = "dist/SFSE/Plugins/SuitProtocol";

    Json ReadJson(const std::filesystem::path& file)
    {
        std::ifstream input(file);
        if (!input) throw std::runtime_error("Cannot open " + file.string());
        return Json::parse(input);
    }

    struct Bench
    {
        Json limits, rows = Json::array();
        bool passed = true;

        template <class Fn>
        void Measure(const char* name, unsigned batch, Fn work)
        {
            // Small kernels run in batches so timer resolution doesn't dominate.
            // Each workload returns an observed result to keep the work observable.
            double checksum = static_cast<double>(work(0));
            std::array<double, 21> samples{};
            for (auto& sample : samples) {
                const auto start = Clock::now();
                for (unsigned i = 0; i < batch; ++i) checksum += static_cast<double>(work(i));
                sample = std::chrono::duration<double, std::micro>(Clock::now() - start).count() / batch;
            }
            if (!std::isfinite(checksum)) throw std::runtime_error(std::string(name) + " produced invalid output");
            Record(name, batch, samples);
        }

        void Record(const char* name, unsigned batch, std::array<double, 21> samples)
        {
            const double limit = limits.at(name).get<double>();
            limits.erase(name);
            if (!std::isfinite(limit) || limit <= 0) throw std::runtime_error(std::string("Invalid budget for ") + name);
            std::ranges::sort(samples);
            const double p95 = samples[19]; // ceil(0.95 * 21) - 1
            const bool ok = p95 <= limit;
            passed &= ok;
            rows.push_back({ {"workload", name}, {"operations_per_sample", batch}, {"samples", samples.size()},
                {"median_us", samples[10]}, {"p95_us", p95}, {"max_us", samples.back()}, {"budget_us", limit},
                {"passed", ok} });
            std::cout << (ok ? "PASS " : "OVER ") << name << "  p95 " << p95 << " / " << limit << " us\n";
        }
    };

    void Gameplay(Bench& bench)
    {
        AutoPolicy policy;
        FollowerDiscovery roster;
        PresentationState saved;
        AirlockCycle airlock;
        const FollowerMembers followers{ {1, FollowerState::Following}, {2, FollowerState::Waiting},
            {3, FollowerState::Following}, {4, FollowerState::Following} };
        bench.Measure("policy_tick", 8192, [&](unsigned i) {
            return int(policy.Update({ .now = i / 60., .breathable = (i % 120) < 60,
                .busy = (i % 13) < 2, .areaChanged = (i % 128) == 0, .current = TargetState::Sealed }));
        });
        bench.Measure("follower_snapshot", 256, [&](unsigned i) {
            roster.Observe(followers, i);
            return int(roster.StateFor(i % 4 + 1, i));
        });
        for (const auto& [id, state] : followers) saved.BindCompanion(id, true);
        bench.Measure("persistence_roundtrip", 128, [&](unsigned i) {
            saved.Load(saved.Save());
            std::uint32_t bits{};
            std::uint64_t epoch{};
            const auto id = i % 4 + 1;
            if (!saved.TakeLoaded(id, bits, epoch) || !saved.Publish(id, i & 63, epoch))
                throw std::runtime_error("persistence round trip failed");
            return bits;
        });
        const AirlockSnapshot chamber{1, 2, {1, 3, 4}, 3, 2, true};
        bench.Measure("airlock_cycle", 256, [&](unsigned i) {
            airlock.Reset();
            if (!airlock.TryStart(3, 2, chamber, true, true, i)) throw std::runtime_error("airlock start failed");
            airlock.Update(chamber, true, true, i + 0.25);
            return airlock.Companions().size();
        });
    }

    void Assets(Bench& bench)
    {
        HelmetFitCatalog catalog;
        std::string error;
        bench.Measure("fit_catalog_load", 1, [&](unsigned) {
            if (!catalog.LoadDirectory(kAssets / "HelmetFits", error) || !catalog.Size()) throw std::runtime_error(error);
            return catalog.Size();
        });
        const auto fits = ReadJson(kAssets / "HelmetFits/60-vanilla-reviewed.json").at("fits");
        std::vector<std::pair<std::string, std::string>> pairs;
        for (const auto& fit : fits) if (!fit.value("disabled", false))
            pairs.emplace_back(fit.at("ground").get<std::string>(), fit.at("worn").get<std::string>());
        if (pairs.empty()) throw std::runtime_error("empty fit catalog");
        bench.Measure("fit_lookup", 1024, [&](unsigned i) {
            const auto& [ground, worn] = pairs[i % pairs.size()];
            const auto* fit = catalog.Find(ground, worn);
            if (!fit) throw std::runtime_error("missing catalog fit");
            return fit->rotation[0];
        });
        const std::string preset = "constellation-v1";
        CompiledLibrary library;
        bench.Measure("grip_library_startup", 1, [&](unsigned) {
            library = CompileLibrary(ReadJson(kAssets / "grip-library.json"));
            if (!library.HasPreset(preset)) throw std::runtime_error("missing shipped grip");
            return 1;
        });
        std::shared_ptr<const Motion> motion;
        bench.Measure("grip_prepare", 1, [&](unsigned) {
            motion = library.Prepare(preset, {});
            if (!motion || motion->frames.size() != kGripFrames) throw std::runtime_error("incomplete motion");
            return motion->frames.size();
        });
        const auto base = SuitProtocol::Grip::Test::MakeFirstPersonPose(0.);
        auto pose = base;
        std::array<float*, kFirstPersonBones> slots{};
        for (std::size_t j = 0; j < pose.size(); ++j) {
            slots[j] = pose[j].data();
        }
        auto poses = [&](const char* name, auto apply) {
            bench.Measure(name, 256, [&](unsigned i) {
                pose = base;
                apply(i);
                if (pose == base) throw std::runtime_error(std::string(name) + " wrote no pose");
                return pose.back()[12] + pose[8][0];
            });
        };
        poses("third_person_remove", [&](unsigned i) {
            motion->Apply((50.f + i % 32) / 30.f, slots.data() + 2, kOutputBones);
        });
        poses("third_person_equip", [&](unsigned i) {
            motion->ApplyEquip(i % 2 ? EquipClip::Lin : EquipClip::Heller, (32.f + i % 24) / 30.f, slots.data() + 2, kOutputBones);
        });
        poses("first_person_remove", [&](unsigned i) {
            motion->ApplyFirstPerson((22.f + i % 16) / 30.f, false, slots.data(), kFirstPersonBones);
        });
        poses("first_person_equip", [&](unsigned i) {
            motion->ApplyFirstPerson((12.f + i % 24) / 30.f, true, slots.data(), kFirstPersonBones);
        });
        const SuitProtocol::Grip::Test::RuntimeFitFixture fixture;
        bench.Measure("runtime_fit_exact", 4, [&](unsigned) {
            const auto fit = fixture.SolveExact();
            if (!fit || !fit->exact) throw std::runtime_error("exact solver missed");
            return fit->rigidVertices;
        });
        // Separate submission, the slowest frame-side pump in each cold fit,
        // and worker computation. The fixture stands in for engine VFS reads.
        using Microseconds = std::chrono::duration<double, std::micro>;
        std::array<double, 21> submission{}, pump{}, computation{};
        DeferredHelmetAssets<double> worker;
        for (std::size_t i = 0; i <= submission.size(); ++i) {
            const auto start = Clock::now();
            const bool started = worker.Start([&fixture](const MeshBytesLoader& load) {
                const auto began = Clock::now();
                Clock::duration waiting{};
                auto fit = SolveRuntimeHelmetFit(std::span{ &fixture.rotGroundPart, 1 }, fixture.shufWorn,
                    [&](const std::string& path) {
                        const auto request = Clock::now();
                        auto bytes = load(path);
                        waiting += Clock::now() - request;
                        return bytes;
                    });
                if (!fit || fit->exact) throw std::runtime_error("geometric solver missed");
                return Microseconds(Clock::now() - began - waiting).count();
            });
            if (!started) throw std::runtime_error("failed to submit cold fit");
            const double submittedUs = Microseconds(Clock::now() - start).count();
            std::optional<double> finished;
            double maxPumpUs = 0;
            const auto deadline = start + std::chrono::seconds(5);
            do {
                const auto tick = Clock::now();
                finished = worker.Poll(std::cref(fixture));
                maxPumpUs = std::max(maxPumpUs, Microseconds(Clock::now() - tick).count());
                if (!finished) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            } while (!finished && Clock::now() < deadline);
            if (!finished) throw std::runtime_error("cold fit timed out");
            if (i) {
                submission[i - 1] = submittedUs;
                pump[i - 1] = maxPumpUs;
                computation[i - 1] = *finished;
            }
        }
        bench.Record("runtime_fit_submit", 1, submission);
        bench.Record("runtime_fit_pump", 1, pump);
        bench.Record("runtime_fit_worker", 1, computation);
    }
}

int main(int argc, char** argv) try
{
    if (argc > 1 && std::string_view(argv[1]) == "--helmet-asset")
        return SuitProtocol::Grip::Test::HelmetAssetBench::Run(argc, argv);
    if (argc > 3) throw std::runtime_error("Usage: suit-protocol-bench [report.json] [budgets.json]");
    const std::filesystem::path output = argc > 1 ? argv[1] : "build/suit-protocol-bench.json";
    const std::string budgets = argc > 2 ? argv[2] : "test/performance-budgets.json";
    Bench bench{ ReadJson(budgets).at("offline_p95_us") };
    Gameplay(bench);
    Assets(bench);
    if (!bench.limits.empty()) throw std::runtime_error("No workload measured budget " + bench.limits.begin().key());
    if (output.has_parent_path()) std::filesystem::create_directories(output.parent_path());
    std::ofstream report(output);
    report << Json{ {"passed", bench.passed}, {"budgets", budgets}, {"workloads", bench.rows} }.dump(2) << '\n';
    report.close();
    if (!report) throw std::runtime_error("Cannot write " + output.string());
    return bench.passed ? 0 : 1;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 2;
}
