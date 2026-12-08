#pragma once

#include "Core/ModelPath.h"
#include "Core/RuntimeHelmetFit.h"
#include "Core/StarfieldNif.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>

namespace SuitProtocol::Grip::Test::HelmetAssetBench
{
    namespace fs = std::filesystem;
    using Bytes = std::vector<std::uint8_t>;
    using Times = std::map<std::string, double>;
    using Clock = std::chrono::steady_clock;

    inline std::string NifPath(std::string_view argument)
    {
        auto path = NormalizeModelPath(argument);
        const fs::path relative{path};
        if (!path.ends_with(".nif") || relative.has_root_path() || path.find(':') != path.npos ||
            std::ranges::find(relative, fs::path{".."}) != relative.end())
            throw std::runtime_error("Expected a mesh-relative NIF path: " + std::string(argument));
        return path;
    }

    inline Bytes ReadAsset(const fs::path& root, const std::string& name)
    {
        // canonical() resolves symlinks and directory junctions before the containment check.
        const auto path = fs::canonical(root / name);
        const auto relative = path.lexically_relative(root);
        if (relative.empty() || relative.has_root_path() || *relative.begin() == ".." || !fs::is_regular_file(path))
            throw std::runtime_error("Resource outside the extracted Data root or not a file: " + name);
        const auto size = fs::file_size(path);
        if (size == 0 || size > 32 * 1024 * 1024) throw std::runtime_error("Empty or oversized asset: " + name);
        std::ifstream in(path, std::ios::binary);
        Bytes bytes(static_cast<std::size_t>(size));
        if (!in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size)))
            throw std::runtime_error("Failed to read asset: " + path.string());
        return bytes;
    }

    template<class Fn>
    auto Measure(Times& times, const char* name, Fn work)
    {
        const auto start = Clock::now();
        auto value = work();
        times[name] = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        return value;
    }

    inline Json Fit(const std::string& ground, const std::vector<std::string>& worn, const MeshBytesLoader& load, Times& times)
    {
        const auto parts = Measure(times, "ground_nif_read_parse", [&] { return ParseGroundNifGeometry(load(ground)); });
        if (parts.empty()) throw std::runtime_error("Ground NIF has no readable geometry: " + ground);
        auto vertices = Measure(times, "ground_mesh_read_decode", [&] {
            return std::make_shared<const GroundPartVertices>(LoadGroundPartVertices(parts, load));
        });
        const auto bounds = Measure(times, "aabb_profile", [&] { return MeasureBoundsFromParts(parts, nullptr); });
        const auto profile = Measure(times, "mesh_profile", [&] { return MeasureHelmetProfileFromVertices(parts, *vertices, nullptr); });
        GeometricHelmetFitJob job;
        auto fit = Measure(times, "indexed_preparation", [&] { return PrepareRuntimeHelmetFit(vertices, worn, load, job); });
        const bool deferred = static_cast<bool>(job);
        if (job) fit = Measure(times, "geometric_compute", [&] { return job(); });

        Json result{
            {"outcome", fit ? (fit->exact ? "exact" : "geometric") : "no-match"},
            {"geometric_attempted", deferred}, {"ground_parts", parts.size()},
            {"aabb_profile_available", bounds.has_value()}, {"mesh_profile_available", profile && profile->fromMesh},
            {"ground_part_vertices", Json::array()}
        };
        for (const auto& part : *vertices) result["ground_part_vertices"].push_back(part.size());
        if (fit) {
            result["fit"] = {
                {"id", fit->fit.id}, {"worn", fit->matchedWorn}, {"rigid_vertices", fit->rigidVertices},
                {"residual_mm", fit->residualMm}, {"reverse_coverage", fit->reverseCoverage},
                {"rotation", fit->fit.rotation}, {"translation", fit->fit.translation}
            };
        }
        return result;
    }

    inline int Run(int argc, char** argv)
    {
        if (argc < 6) throw std::runtime_error(
            "Usage: suit-protocol-bench --helmet-asset DATA_ROOT REPORT.json GROUND.nif WORN.nif [WORN.nif ...]");
        const auto root = fs::canonical(argv[2]);
        const fs::path output = argv[3];
        if (!fs::is_directory(root) || !SameModelPath(output.extension().string(), ".json"))
            throw std::runtime_error("Expected an extracted Data directory and a JSON output path");
        const std::string ground = "meshes/" + NifPath(argv[4]);
        std::vector<std::string> worn;
        for (int i = 5; i < argc; ++i) worn.push_back(NifPath(argv[i]));
        std::ranges::sort(worn);
        worn.erase(std::unique(worn.begin(), worn.end()), worn.end());

        std::set<std::string> resources{ground};
        for (const auto& path : worn) resources.insert("meshes/" + path);
        Times first;
        const auto result = Fit(ground, worn, [&](const std::string& path) {
            resources.insert(path);
            return ReadAsset(root, path);
        }, first);

        // Freeze the exact bytes outside the timed loop. Repeated runs still
        // pay the production loader's byte-vector copy, decode and CPU solve.
        std::map<std::string, Bytes> memory;
        Json sizes = Json::object();
        for (const auto& path : resources) {
            auto bytes = ReadAsset(root, path);
            if ((path.ends_with(".nif") && !Detail::ParseNifContainer(bytes, false, false)) ||
                (path.ends_with(".mesh") && !Detail::ParseMeshHeader(bytes)))
                throw std::runtime_error("Unreadable NIF or mesh header: " + path);
            sizes[path] = bytes.size();
            memory.emplace(path, std::move(bytes));
        }
        constexpr std::size_t samples = 21;
        std::map<std::string, std::vector<double>> observations;
        for (std::size_t i = 0; i < samples; ++i) {
            Times times;
            if (Fit(ground, worn, [&](const std::string& path) { return memory.at(path); }, times) != result)
                throw std::runtime_error("Repeated fit changed the outcome");
            for (const auto& [name, ms] : times) observations[name].push_back(ms);
        }
        Json repeated = Json::object();
        for (auto& [name, values] : observations) {
            if (values.size() != samples) throw std::runtime_error("Inconsistent timing stage: " + name);
            std::ranges::sort(values);
            repeated[name] = {{"median", values[10]}, {"p95", values[19]}, {"max", values.back()}};
        }
        const Json report{
            {"schema", 1}, {"asset_root", root.string()}, {"ground", ground}, {"worn", worn}, {"asset_sizes_bytes", sizes},
            {"result", result}, {"first_loose_read_ms", first}, {"repeat_in_memory_ms", repeated}, {"repeat_samples", samples}
        };
        if (output.has_parent_path()) fs::create_directories(output.parent_path());
        std::ofstream file(output);
        file << report.dump(2) << '\n';
        file.close();
        if (!file) throw std::runtime_error("Failed to write report: " + output.string());
        std::cout << result.at("outcome").get<std::string>() << "  " << ground << '\n';
        for (const auto& [name, values] : repeated.items())
            std::cout << "  " << name << " p95 " << values.at("p95").get<double>() << " ms\n";
        return 0;
    }
}
