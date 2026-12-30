// Offline, neutral-body clearance survey. See survey_hip_fits.py.
#include "Core/BeltTether.h"
#include "Core/HelmetFitCatalog.h"
#include "Core/HipFits.h"
#include "Core/RuntimeHelmetFit.h"
#include "Core/StarfieldNif.h"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace
{
    using namespace SuitProtocol;
    using Json = nlohmann::json;
    using Vec = std::array<float, 3>;
    using Paths = std::vector<std::string>;
    namespace fs = std::filesystem;

    // Orthographic projection in millimetres. A HipFit translates directly in
    // these coordinates (along the belt, up, out). Keep the outermost surface.
    Vec Project(Vec a)
    {
        constexpr float s = 0.81915204F, c = 0.57357644F;
        return { 1000 * (s * a[0] + c * a[1]), 1000 * a[2], 1000 * (c * a[0] - s * a[1]) };
    }

    Vec Place(const ModelPlacement& pose, Vec v)
    {
        Vec p = pose.translation;
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                p[i] += pose.scale * pose.rotation[3 * i + j] * v[j];
        return Project({ -p[2], -p[1], -p[0] });
    }

    struct Surface
    {
        static constexpr int width = 640, height = 704, left = -320, bottom = -544;
        std::vector<float> depth;

        Surface() : depth(width * height, -1000.F) {}

        void Triangle(Vec a, Vec b, Vec c)
        {
            const int x0 = std::max(left, int(std::ceil(std::min({ a[0], b[0], c[0] }))));
            const int x1 = std::min(left + width - 1, int(std::floor(std::max({ a[0], b[0], c[0] }))));
            const int y0 = std::max(bottom, int(std::ceil(std::min({ a[1], b[1], c[1] }))));
            const int y1 = std::min(bottom + height - 1, int(std::floor(std::max({ a[1], b[1], c[1] }))));
            if (x0 > x1 || y0 > y1) return;
            for (int i = 0; i < 3; ++i) {
                b[i] -= a[i];
                c[i] -= a[i];
            }
            const float det = b[0] * c[1] - b[1] * c[0];
            if (std::abs(det) < 1e-6F) return;
            for (int y = y0; y <= y1; ++y) {
                for (int x = x0; x <= x1; ++x) {
                    const float u = ((x - a[0]) * c[1] - (y - a[1]) * c[0]) / det;
                    const float v = ((y - a[1]) * b[0] - (x - a[0]) * b[1]) / det;
                    if (u < 0 || v < 0 || u + v > 1) continue;
                    const float z = a[2] + u * b[2] + v * c[2];
                    auto& cell = depth[(y - bottom) * width + x - left];
                    cell = std::max(cell, z);
                }
            }
        }

        int Area() const
        {
            return static_cast<int>(std::count_if(depth.begin(), depth.end(), [](float d) { return d > -1000; }));
        }

        // Projected area (mm²) obscured by the suit, allowing 2 mm for grazing contact.
        int Covered(const Surface& prop, const HipOffsets& mm) const
        {
            int covered = 0;
            for (int y = std::max(0, -mm[1]); y < height - std::max(0, mm[1]); ++y) {
                for (int x = std::max(0, -mm[0]); x < width - std::max(0, mm[0]); ++x) {
                    const float d = prop.depth[y * width + x];
                    if (d > -1000 && depth[(y + mm[1]) * width + x + mm[0]] > d + mm[2] + 2) ++covered;
                }
            }
            return covered;
        }

        // Sample each flat face inside the chamfer of the 14 x 23 x 29 mm clamp.
        int Embedded(const ModelPlacement& pose, float face, const HipOffsets& mm) const
        {
            int count = 0;
            for (int y = -9; y <= 9; ++y) {
                for (int z = -12; z <= 12; ++z) {
                    const auto p = Place(pose, { face, y * .001F, z * .001F });
                    const auto col = std::lround(p[0]) + mm[0] - left;
                    const auto row = std::lround(p[1]) + mm[1] - bottom;
                    if (depth.at(row * width + col) > p[2] + mm[2]) ++count;
                }
            }
            return count;
        }
    };

    Surface body;

    std::vector<std::uint8_t> Read(const fs::path& path)
    {
        if (path.extension() == ".dat") return {}; // neutral body
        std::ifstream input(path, std::ios::binary | std::ios::ate);
        if (!input) throw std::runtime_error("Missing " + path.string());
        std::vector<std::uint8_t> data(static_cast<size_t>(input.tellg()));
        input.seekg(0);
        if (!input.read(reinterpret_cast<char*>(data.data()), data.size())) throw std::runtime_error("Short read");
        return data;
    }

    struct Prop
    {
        std::vector<Grip::GroundGeometryPart> parts;
        std::vector<std::vector<Vec>> points;
        std::vector<std::vector<std::uint16_t>> indices;

        Prop(const std::string& path, const Grip::MeshBytesLoader& load) :
            parts(Grip::ParseGroundNifGeometry(load("meshes/" + path))),
            points(Grip::LoadGroundPartVertices(parts, load))
        {
            if (parts.empty() || points.size() != parts.size()) throw std::runtime_error("Invalid prop " + path);
            for (size_t i = 0; i < parts.size(); ++i) {
                const auto bytes = load(parts[i].lod0MeshPath);
                const auto h = Grip::Detail::ParseMeshHeader(bytes);
                if (!h || h->indexCount % 3 || points[i].size() != h->count)
                    throw std::runtime_error("Invalid mesh " + path);
                auto& tri = indices.emplace_back(h->indexCount);
                std::memcpy(tri.data(), h->rawIndices.data(), tri.size() * sizeof(std::uint16_t));
            }
        }

        void Draw(Surface& map, const ModelPlacement& pose) const
        {
            for (size_t i = 0; i < parts.size(); ++i) {
                std::vector<Vec> projected;
                projected.reserve(points[i].size());
                for (auto v : points[i]) projected.push_back(Place(pose, v));
                const auto& tri = indices[i];
                for (size_t j = 0; j < tri.size(); j += 3)
                    map.Triangle(projected.at(tri[j]), projected.at(tri[j + 1]), projected.at(tri[j + 2]));
            }
        }
    };

    struct Helmet
    {
        Prop prop;
        HelmetModelFit runtime{};
        const HelmetModelFit* fit;
        Grip::HelmetProfile profile;
        Surface tucked;
        Paths forms;

        Helmet(const Json& item, const HelmetFitCatalog& fits, const Grip::MeshBytesLoader& load) :
            prop(item.at("ground"), load), fit(fits.Find(item.at("ground").get<std::string>(), item.at("worn").get<std::string>()))
        {
            if (!fit) {
                const Paths worn{ item.at("worn") };
                if (fits.Disabled(item.at("ground").get<std::string>(), worn.front()))
                    throw std::runtime_error("Disabled helmet " + worn.front());
                if (auto solved = Grip::SolveRuntimeHelmetFitFromVertices(prop.points, worn, load)) {
                    runtime = solved->fit;
                    fit = &runtime;
                } else if (auto raw = Grip::MeasureHelmetProfileFromVertices(prop.parts, prop.points, nullptr)) {
                    if (auto centered = Grip::EstimateAutoCenterFit(*raw)) {
                        runtime = *centered;
                        fit = &runtime;
                        std::cout << "Auto-centered " << worn.front() << '\n';
                    }
                }
            }
            const auto measured = Grip::MeasureHelmetProfileFromVertices(prop.parts, prop.points, fit);
            if (!fit || !measured || !measured->fromMesh)
                throw std::runtime_error("Check helmet fit " + item.at("name").get<std::string>());
            profile = *measured;
            auto pose = HelmetProfile{}.stow;
            if (const auto shift = Grip::EstimateHipClearanceOffset(profile))
                for (int i = 0; i < 3; ++i) pose.position[i] += (*shift)[i];
            prop.Draw(tucked, AlignHelmetPlacement(pose, fit));
        }
    };

    Paths WaistPaths(Paths paths)
    {
        std::erase_if(paths, [](const auto& p) { return p.contains("_1st") || p.contains("1stperson"); });
        auto filtered = paths;
        std::erase_if(filtered, IsLikelyNonWaistSuitMesh);
        return filtered.empty() ? paths : filtered;
    }
}

namespace SuitProtocol
{
    void SampleSuitTriangle(const Vec& a, const Vec& b, const Vec& c)
    {
        body.Triangle(Project(a), Project(b), Project(c));
    }
}

int main(int argc, char** argv) try
{
    if (argc != 4) return 1;
    const fs::path output = argv[2], data = "dist/SFSE/Plugins/SuitProtocol";
    const auto catalog = Json::parse(std::ifstream(output / "catalog.json"));
    const auto load = [&](const std::string& name) { return Read(fs::path(argv[1]) / name); };
    HelmetFitCatalog fits;
    std::string error;
    if (!fits.LoadDirectory(data / "HelmetFits", error)) throw std::runtime_error(error);
    const auto adjustments = HipFits::Read(argv[3]);
    std::map<Paths, Helmet> helmets;
    for (const auto& [form, item] : catalog.at("helmets").items()) {
        const Paths key{ item.at("ground"), item.at("worn") };
        helmets.try_emplace(key, item, fits, load).first->second.forms.push_back(form);
    }

    std::map<Paths, Json> bodies;
    for (const auto& [form, item] : catalog.at("suits").items()) {
        for (const auto* sex : { "male", "female" })
            bodies[WaistPaths(item.at(sex))].push_back({ form, sex });
    }
    std::cout << bodies.size() << " waist sets, " << helmets.size() << " helmets\n";
    Prop tether("SuitProtocol/helmet_carabiner.nif", [](const std::string& name) { return Read(fs::path("dist") / name); });
    // Only the clamp extends above the anchor. Move the remaining parts to TetherPivot space.
    int movingParts = 0;
    for (size_t i = 0; i < tether.parts.size(); ++i) {
        auto& vertices = tether.points[i];
        if (std::ranges::any_of(vertices, [](Vec p) { return p[2] > 0; })) {
            tether.indices[i].clear();
            continue;
        }
        for (auto& v : vertices) {
            v[0] -= .012F;
            v[2] += .015F;
        }
        ++movingParts;
    }
    if (movingParts != 3) throw std::runtime_error("Check carabiner geometry");
    std::ofstream report(output / "survey.csv");
    report.exceptions(std::ios::failbit | std::ios::badbit);
    report << "suit,sex,helmet,along,height,clearance,belt_area,tucked_area,strap_area,"
              "auto_belt,auto_tucked,auto_strap,auto_front,auto_back,"
              "fit_belt,fit_tucked,fit_strap,fit_front,fit_back\n";
    for (const auto& [paths, forms] : bodies) {
        body = Surface{};
        const auto shape = MeasureSuitHipProfile(paths, load);
        if (!shape.measured) throw std::runtime_error("Unmeasured " + forms.dump());
        for (const auto& [key, helmet] : helmets) {
            const auto layout = SolveBeltTetherLayout(shape, &helmet.profile);
            const auto pose = EvaluateHipPreview(layout, {}, {}, helmet.fit);
            Surface shell, strap;
            tether.Draw(strap, ComposePlacement(pose.clipInHips, pose.pivotInClip));
            helmet.prop.Draw(shell, pose.helmetInHips);
            const std::array areas{ shell.Area(), helmet.tucked.Area(), strap.Area() };
            if (std::ranges::min(areas) == 0) throw std::runtime_error("Missing geometry for " + key.front());

            // Cache identical model pairs. Named variants may still have distinct form overrides.
            std::map<HipOffsets, std::array<int, 5>> scores;
            for (const auto& pair : forms) {
                const auto suit = pair.at(0).get<std::string>();
                for (const auto& form : helmet.forms) {
                    const auto fit = adjustments.Resolve({ suit, form }).fit;
                    if (fit.leftClip || fit.clipAngleDeg || fit.helmetTiltDeg)
                        throw std::runtime_error("The fixed right-side projection cannot score a left clip, clip angle or helmet tilt");
                    report << suit << ',' << pair.at(1).get<std::string>() << ',' << form;
                    for (int v : fit.mm) report << ',' << v;
                    for (int v : areas) report << ',' << v;
                    for (const auto& mm : { HipOffsets{}, fit.mm }) {
                        if (!scores.contains(mm)) {
                            scores[mm] = { body.Covered(shell, mm), body.Covered(helmet.tucked, mm),
                                body.Covered(strap, mm), body.Embedded(pose.clipInHips, .009F, mm),
                                body.Embedded(pose.clipInHips, -.005F, mm) };
                        }
                        for (int v : scores.at(mm)) report << ',' << v;
                    }
                    report << '\n';
                }
            }
        }
    }
    report.close();
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
