#include "Core/HelmetBoundsGrip.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <limits>
#include <string_view>

namespace SuitProtocol::Grip
{
    namespace
    {
        using View = std::span<const std::uint8_t>;

        struct Reader
        {
            View rest;
            bool ok{ true };

            bool Skip(std::size_t n) noexcept
            {
                if (!ok || n > rest.size()) {
                    ok = false;
                    return false;
                }
                rest = rest.subspan(n);
                return true;
            }

            View Take(std::size_t n) noexcept
            {
                if (!ok || n > rest.size()) {
                    ok = false;
                    return {};
                }
                auto part = rest.first(n);
                rest = rest.subspan(n);
                return part;
            }

            template <class T>
            T Get() noexcept
            {
                T value{};
                auto part = Take(sizeof(T));
                if (ok) std::memcpy(&value, part.data(), sizeof(T));
                return value;
            }

            std::string_view SizedView32() noexcept
            {
                const auto len = Get<std::uint32_t>();
                if (!ok || len > 4096) {
                    ok = false;
                    return {};
                }
                auto part = Take(len);
                if (!ok) return {};
                return { reinterpret_cast<const char*>(part.data()), part.size() };
            }
        };

        struct RigidTransform
        {
            std::array<float, 9> r{ 1, 0, 0, 0, 1, 0, 0, 0, 1 };
            std::array<float, 3> t{};
            float s{ 1.0F };
        };

        std::array<float, 3> ApplyTransform(const RigidTransform& xf, float x, float y, float z) noexcept
        {
            const float sx = xf.s * x;
            const float sy = xf.s * y;
            const float sz = xf.s * z;
            return {
                xf.t[0] + xf.r[0] * sx + xf.r[1] * sy + xf.r[2] * sz,
                xf.t[1] + xf.r[3] * sx + xf.r[4] * sy + xf.r[5] * sz,
                xf.t[2] + xf.r[6] * sx + xf.r[7] * sy + xf.r[8] * sz,
            };
        }

        RigidTransform Compose(const RigidTransform& a, const RigidTransform& b) noexcept
        {
            RigidTransform out{};
            for (int row = 0; row < 3; ++row) {
                for (int col = 0; col < 3; ++col) {
                    out.r[row * 3 + col] = a.r[row * 3 + 0] * b.r[0 * 3 + col] + a.r[row * 3 + 1] * b.r[1 * 3 + col] +
                                           a.r[row * 3 + 2] * b.r[2 * 3 + col];
                }
            }
            out.t = ApplyTransform(a, b.t[0], b.t[1], b.t[2]);
            out.s = a.s * b.s;
            return out;
        }

        bool IsFinite3(const std::array<float, 3>& v) noexcept
        {
            return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
        }

        bool IsValidExtent(const std::array<float, 3>& e) noexcept
        {
            return IsFinite3(e) && e[0] > 1e-4F && e[1] > 1e-4F && e[2] > 1e-4F && e[0] < 5.0F && e[1] < 5.0F && e[2] < 5.0F;
        }

        bool ReadAVObjectHeader(Reader& in, RigidTransform& xf) noexcept
        {
            (void)in.Get<std::uint32_t>(); // name index
            const auto extraCount = in.Get<std::uint32_t>();
            if (!in.ok || extraCount > 1024) return false;
            if (!in.Skip(std::size_t(extraCount) * 4)) return false;
            (void)in.Get<std::int32_t>();  // controller
            (void)in.Get<std::uint32_t>(); // flags
            for (float& v : xf.t) v = in.Get<float>();
            for (float& v : xf.r) v = in.Get<float>();
            xf.s = in.Get<float>();
            (void)in.Get<std::int32_t>(); // collision
            if (!in.ok || !IsFinite3(xf.t) || !std::isfinite(xf.s) || xf.s <= 0.0F || xf.s > 100.0F) return false;
            for (float v : xf.r)
                if (!std::isfinite(v)) return false;
            return true;
        }

        std::string NormalizeMeshResource(std::string_view raw)
        {
            if (raw.empty() || raw.size() > 256 || raw.find(':') != raw.npos || raw.find("..") != raw.npos || raw.find('\0') != raw.npos)
                return {};
            std::string path;
            path.reserve(raw.size() + 18);
            for (char c : raw) path.push_back(c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
            while (!path.empty() && path.front() == '/') path.erase(path.begin());
            if (path.starts_with("data/")) path.erase(0, 5);
            if (!path.starts_with("geometries/")) path.insert(0, "geometries/");
            if (!path.ends_with(".mesh")) path += ".mesh";
            return path;
        }

        bool ParseGeometryBlock(View block, const RigidTransform& parentWorld, GroundGeometryPart& out)
        {
            Reader in{ block };
            RigidTransform local{};
            if (!ReadAVObjectHeader(in, local)) return false;
            const auto world = Compose(parentWorld, local);
            out.rotation = world.r;
            out.translation = world.t;
            out.scale = world.s;

            // BSGeometry: bounding sphere (4f), AABB center (3f) & half-extents (3f),
            // skin ref (i32), shader ref (i32), geometry flags (u32), up to 4 LOD entries.
            if (!in.Skip(16)) return false; // bounding sphere
            for (float& v : out.boundCenter) v = in.Get<float>();
            for (float& v : out.boundHalfExtents) v = in.Get<float>();
            (void)in.Get<std::int32_t>();  // skin
            (void)in.Get<std::int32_t>();  // shader
            (void)in.Get<std::uint32_t>(); // geo flags
            if (!in.ok) return false;

            out.hasBounds = IsFinite3(out.boundCenter) && IsValidExtent(out.boundHalfExtents);

            // First LOD entry (LOD0).
            if (!in.rest.empty()) {
                const auto hasMesh = in.Get<std::uint8_t>();
                if (in.ok && hasMesh == 1) {
                    (void)in.Get<std::uint32_t>(); // numIndices
                    const auto numVerts = in.Get<std::uint32_t>();
                    const auto meshFlags = in.Get<std::uint32_t>();
                    // Flag bit 6 (0x40) marks an external .mesh path; internal meshes carry
                    // inline vertex buffers instead of a path string.
                    if (in.ok && (meshFlags & 0x40U) != 0) {
                        const auto meshStr = in.SizedView32();
                        if (in.ok) {
                            out.lod0Vertices = numVerts;
                            out.lod0MeshPath = NormalizeMeshResource(meshStr);
                        }
                    }
                }
            }
            return true;
        }

        struct QuantizedMeshBuffer
        {
            View rawVerts;
            std::uint32_t count{};
            float scale{};
        };

        std::optional<QuantizedMeshBuffer> ParseMeshVertexBuffer(View mesh) noexcept
        {
            Reader in{ mesh };
            const auto version = in.Get<std::uint32_t>();
            const auto numIndices = in.Get<std::uint32_t>();
            if (!in.ok || (version != 1U && version != 2U)) return std::nullopt;
            const auto indexBytes = std::uint64_t(numIndices) * 2ULL;
            if (indexBytes > in.rest.size() || !in.Skip(static_cast<std::size_t>(indexBytes))) return std::nullopt;

            const auto maxBorder = in.Get<float>();
            (void)in.Get<std::uint32_t>(); // weightsPerVertex
            const auto numVerts = in.Get<std::uint32_t>();
            if (!in.ok || !std::isfinite(maxBorder) || maxBorder <= 0.0F || maxBorder > 100.0F || numVerts == 0 || numVerts > 2'000'000U)
                return std::nullopt;
            const auto vertBytes = std::uint64_t(numVerts) * 6ULL;
            if (vertBytes > in.rest.size()) return std::nullopt;

            return QuantizedMeshBuffer{ in.Take(static_cast<std::size_t>(vertBytes)), numVerts, maxBorder / 32767.0F };
        }

        double Percentile(std::vector<float>& values, double fraction) noexcept
        {
            if (values.empty()) return 0.0;
            const double pos = std::clamp(fraction, 0.0, 1.0) * static_cast<double>(values.size() - 1);
            const auto idx = static_cast<std::size_t>(pos);
            std::nth_element(values.begin(), values.begin() + idx, values.end());
            return static_cast<double>(values[idx]);
        }

        // Measured reference values for Constellation (spacesuit_constellation_helmet_go.nif)
        // in R_AnimObject1 space, metres and millimetres.
        constexpr double kRefLeftPalmX = -0.122074;
        constexpr double kRefRightPalmX = 0.119968;
        constexpr double kRefLeftTaperMm = 14.344;
        constexpr double kRefRightTaperMm = 12.268;
        constexpr double kRefCenterX = -0.001068;
        constexpr double kRefCenterY = 0.008929;
        constexpr double kRefCenterZ = 0.143376;
        constexpr double kRefHalfWidthX = 0.1220;
        constexpr double kRefHalfDepthY = 0.1567;

        // Rear-right radial outward unit vector in C_Hips local space
        // (maps to ~(+0.75 right, -0.66 rear, 0.00 up) in Starfield actor-root space).
        constexpr std::array<float, 3> kHipsOutwardDir{ 0.330F, 0.484F, -0.810F };

        // Orthonormal F62 palm axes (along, across, normal) in Constellation helmet space.
        constexpr std::array<std::array<std::array<double, 3>, 3>, 2> kPalmAxes{ {
            { { { 0.086, -0.836, 0.541 }, { -0.441, -0.519, -0.732 }, { 0.893, -0.176, -0.413 } } },
            { { { -0.243, -0.514, 0.823 }, { -0.227, 0.855, 0.467 }, { -0.943, -0.073, -0.325 } } },
        } };
    } // namespace

    std::vector<GroundGeometryPart> ParseGroundNifGeometry(std::span<const std::uint8_t> nif) noexcept
    {
        try {
            Reader in{ nif };
            constexpr std::string_view kMagic = "Gamebryo File Format, Version 20.2.0.7\n";
            auto sig = in.Take(kMagic.size());
            if (!in.ok || !std::equal(sig.begin(), sig.end(), kMagic.begin())) return {};
            if (in.Get<std::uint32_t>() != 0x14020007U || in.Get<std::uint8_t>() != 1 || in.Get<std::uint32_t>() != 12) return {};
            const auto blockCount = in.Get<std::uint32_t>();
            const auto bsVer = in.Get<std::uint32_t>();
            if (!in.ok || !blockCount || blockCount > 65535 || bsVer < 170 || bsVer > 180) return {};

            if (!in.Skip(in.Get<std::uint8_t>())) return {};
            if (!in.Skip(4)) return {};
            if (!in.Skip(in.Get<std::uint8_t>())) return {};
            if (!in.Skip(in.Get<std::uint8_t>())) return {};

            const auto typeCount = in.Get<std::uint16_t>();
            if (!in.ok || !typeCount || typeCount > 4096) return {};
            std::vector<std::string_view> types;
            types.reserve(typeCount);
            for (std::uint16_t i = 0; i < typeCount; ++i) {
                types.push_back(in.SizedView32());
                if (!in.ok) return {};
            }

            std::vector<std::uint16_t> typeIds(blockCount);
            for (std::uint32_t i = 0; i < blockCount; ++i) {
                typeIds[i] = in.Get<std::uint16_t>();
                if (!in.ok || typeIds[i] >= typeCount) return {};
            }
            std::vector<std::uint32_t> sizes(blockCount);
            for (std::uint32_t i = 0; i < blockCount; ++i) sizes[i] = in.Get<std::uint32_t>();
            if (!in.ok) return {};

            const auto stringCount = in.Get<std::uint32_t>();
            (void)in.Get<std::uint32_t>(); // maxStringLength
            if (!in.ok || stringCount > 100000) return {};
            for (std::uint32_t i = 0; i < stringCount; ++i) {
                const auto len = in.Get<std::uint32_t>();
                if (!in.ok || !in.Skip(len)) return {};
            }
            const auto groupCount = in.Get<std::uint32_t>();
            if (!in.ok || groupCount > 1024 || !in.Skip(std::size_t(groupCount) * 4)) return {};

            std::vector<View> blocks;
            blocks.reserve(blockCount);
            for (std::uint32_t i = 0; i < blockCount; ++i) {
                blocks.push_back(in.Take(sizes[i]));
                if (!in.ok) return {};
            }

            const auto rootCount = in.Get<std::uint32_t>();
            if (!in.ok || rootCount > 64) return {};
            std::vector<std::uint32_t> roots(rootCount);
            for (std::uint32_t i = 0; i < rootCount; ++i) roots[i] = in.Get<std::uint32_t>();
            if (!in.ok) return {};

            std::vector<GroundGeometryPart> parts;
            std::vector<std::uint8_t> visited(blockCount, 0);

            auto walk = [&](auto& self, std::uint32_t id, const RigidTransform& parentWorld, int depth) -> void {
                if (id >= blockCount || visited[id] || depth > 64) return;
                visited[id] = 1;
                const auto type = types[typeIds[id]];
                if (type == "BSGeometry") {
                    GroundGeometryPart part{};
                    if (ParseGeometryBlock(blocks[id], parentWorld, part)) parts.push_back(std::move(part));
                    return;
                }
                if (type == "NiNode" || type == "BSFadeNode" || type == "BSMultiBoundNode" || type == "BSOrderedNode") {
                    Reader node{ blocks[id] };
                    RigidTransform local{};
                    if (!ReadAVObjectHeader(node, local)) return;
                    const auto world = Compose(parentWorld, local);
                    const auto childCount = node.Get<std::uint32_t>();
                    if (!node.ok || childCount > 4096) return;
                    for (std::uint32_t c = 0; c < childCount; ++c) {
                        const auto childId = node.Get<std::int32_t>();
                        if (!node.ok) return;
                        if (childId >= 0) self(self, static_cast<std::uint32_t>(childId), world, depth + 1);
                    }
                }
            };

            for (const auto root : roots) walk(walk, root, RigidTransform{}, 0);
            // Catch any BSGeometry sitting under an unrecognized NiNode subclass.
            for (std::uint32_t id = 0; id < blockCount; ++id) {
                if (!visited[id] && types[typeIds[id]] == "BSGeometry") {
                    GroundGeometryPart part{};
                    if (ParseGeometryBlock(blocks[id], RigidTransform{}, part)) parts.push_back(std::move(part));
                }
            }
            return parts;
        } catch (...) {
            return {};
        }
    }

    std::vector<std::array<float, 3>> ReadMeshVertices(std::span<const std::uint8_t> mesh) noexcept
    {
        try {
            const auto buf = ParseMeshVertexBuffer(mesh);
            if (!buf) return {};
            std::vector<std::array<float, 3>> out;
            out.reserve(buf->count);
            for (std::uint32_t i = 0; i < buf->count; ++i) {
                std::int16_t xyz[3]{};
                std::memcpy(xyz, buf->rawVerts.data() + std::size_t(i) * 6, 6);
                out.push_back({ float(xyz[0]) * buf->scale, float(xyz[1]) * buf->scale, float(xyz[2]) * buf->scale });
            }
            return out;
        } catch (...) {
            return {};
        }
    }

    std::optional<HelmetProfile> MeasureBoundsFromParts(std::span<const GroundGeometryPart> parts,
                                                        const HelmetModelFit* fit) noexcept
    {
        if (parts.empty()) return std::nullopt;
        RigidTransform fitXf{};
        if (fit) {
            fitXf.r = fit->rotation;
            fitXf.t = fit->translation;
        }

        bool haveLargeShell = false;
        for (const auto& part : parts)
            if (part.hasBounds && part.lod0Vertices >= 100) haveLargeShell = true;

        float minX = std::numeric_limits<float>::max(), maxX = -minX;
        float minY = minX, maxY = -minX;
        float minZ = minX, maxZ = -minX;
        bool any = false;
        for (const auto& part : parts) {
            if (!part.hasBounds) continue;
            if (haveLargeShell && part.lod0Vertices > 0 && part.lod0Vertices < 100) continue;
            const auto xf = Compose(fitXf, RigidTransform{ part.rotation, part.translation, part.scale });
            for (int sx : { -1, 1 })
                for (int sy : { -1, 1 })
                    for (int sz : { -1, 1 }) {
                        const auto p = ApplyTransform(xf,
                            part.boundCenter[0] + float(sx) * part.boundHalfExtents[0],
                            part.boundCenter[1] + float(sy) * part.boundHalfExtents[1],
                            part.boundCenter[2] + float(sz) * part.boundHalfExtents[2]);
                        minX = std::min(minX, p[0]);
                        maxX = std::max(maxX, p[0]);
                        minY = std::min(minY, p[1]);
                        maxY = std::max(maxY, p[1]);
                        minZ = std::min(minZ, p[2]);
                        maxZ = std::max(maxZ, p[2]);
                        any = true;
                    }
        }
        if (!any) return std::nullopt;

        const double width = double(maxX) - double(minX);
        if (!std::isfinite(width) || width < 0.13 || width > 0.52) return std::nullopt;

        HelmetProfile profile{};
        profile.leftPalmX = double(minX);
        profile.rightPalmX = double(maxX);
        profile.leftTipX = double(minX) + kRefLeftTaperMm * 0.001;
        profile.rightTipX = double(maxX) - kRefRightTaperMm * 0.001;
        profile.center = { 0.5 * (double(minX) + double(maxX)), 0.5 * (double(minY) + double(maxY)),
                           0.5 * (double(minZ) + double(maxZ)) };
        profile.halfWidthX = 0.5 * width;
        profile.halfDepthY = 0.5 * (double(maxY) - double(minY));
        profile.halfHeightZ = 0.5 * (double(maxZ) - double(minZ));
        profile.fromMesh = false;
        profile.hasTipBand = false;
        return profile;
    }

    std::optional<HelmetProfile> MeasureHelmetProfileFromParts(std::span<const GroundGeometryPart> parts,
                                                               const HelmetModelFit* fit,
                                                               const MeshBytesLoader& loadMesh) noexcept
    {
        try {
            if (parts.empty()) return std::nullopt;

            RigidTransform fitXf{};
            if (fit) {
                fitXf.r = fit->rotation;
                fitXf.t = fit->translation;
            }

            std::vector<std::array<float, 3>> cloud;
            float minX = std::numeric_limits<float>::max(), maxX = -minX;
            float minY = minX, maxY = -minX;
            float minZ = minX, maxZ = -minX;

            if (loadMesh) {
                for (const auto& part : parts) {
                    if (part.lod0MeshPath.empty()) continue;
                    const auto bytes = loadMesh(part.lod0MeshPath);
                    if (bytes.empty()) continue;
                    const auto buf = ParseMeshVertexBuffer(bytes);
                    if (!buf) continue;
                    auto xf = Compose(fitXf, RigidTransform{ part.rotation, part.translation, part.scale });
                    xf.s *= buf->scale;
                    cloud.reserve(cloud.size() + buf->count);
                    const auto* raw = buf->rawVerts.data();
                    for (std::uint32_t i = 0; i < buf->count; ++i) {
                        std::int16_t xyz[3]{};
                        std::memcpy(xyz, raw + std::size_t(i) * 6, 6);
                        const auto p = ApplyTransform(xf, float(xyz[0]), float(xyz[1]), float(xyz[2]));
                        minX = std::min(minX, p[0]);
                        maxX = std::max(maxX, p[0]);
                        minY = std::min(minY, p[1]);
                        maxY = std::max(maxY, p[1]);
                        minZ = std::min(minZ, p[2]);
                        maxZ = std::max(maxZ, p[2]);
                        cloud.push_back(p);
                    }
                }
            }

            if (cloud.size() >= 64) {
                const double centerX = 0.5 * (double(minX) + double(maxX));
                const double centerY = 0.5 * (double(minY) + double(maxY));
                const double centerZ = 0.5 * (double(minZ) + double(maxZ));
                const float centerXf = static_cast<float>(centerX);

                auto collectBand = [&](double zLo, double zHi, double yLo, double yHi,
                                       std::vector<float>& left, std::vector<float>& right) {
                    const float zLoF = static_cast<float>(zLo), zHiF = static_cast<float>(zHi);
                    const float yLoF = static_cast<float>(yLo), yHiF = static_cast<float>(yHi);
                    left.clear();
                    right.clear();
                    for (const auto& p : cloud) {
                        if (p[2] < zLoF || p[2] > zHiF || p[1] < yLoF || p[1] > yHiF) continue;
                        if (p[0] < centerXf) left.push_back(p[0]);
                        else right.push_back(p[0]);
                    }
                };

                std::vector<float> leftPalm, rightPalm, leftTip, rightTip;
                double bandDz = 0.0, bandDy = 0.0;
                const bool shiftedOrigin = std::abs(centerZ - kRefCenterZ) > 0.025 || std::abs(centerY - kRefCenterY) > 0.025;
                if (shiftedOrigin) {
                    bandDz = centerZ - kRefCenterZ;
                    bandDy = centerY - kRefCenterY;
                }
                collectBand(0.125 + bandDz, 0.195 + bandDz, -0.03 + bandDy, 0.10 + bandDy, leftPalm, rightPalm);
                if (!shiftedOrigin && (leftPalm.size() < 16 || rightPalm.size() < 16)) {
                    bandDz = centerZ - kRefCenterZ;
                    bandDy = centerY - kRefCenterY;
                    collectBand(0.125 + bandDz, 0.195 + bandDz, -0.03 + bandDy, 0.10 + bandDy, leftPalm, rightPalm);
                }
                if (leftPalm.size() < 16 || rightPalm.size() < 16) {
                    collectBand(double(minZ) + 0.3 * (double(maxZ) - double(minZ)),
                                double(minZ) + 0.75 * (double(maxZ) - double(minZ)),
                                double(minY), double(maxY), leftPalm, rightPalm);
                }
                if (leftPalm.size() < 8 || rightPalm.size() < 8) return std::nullopt;

                collectBand(0.195 + bandDz, 0.255 + bandDz, -0.07 + bandDy, 0.07 + bandDy, leftTip, rightTip);

                HelmetProfile profile{};
                profile.leftPalmX = Percentile(leftPalm, 0.02);
                profile.rightPalmX = Percentile(rightPalm, 0.98);
                profile.center = { centerX, centerY, centerZ };
                profile.halfWidthX = 0.5 * (double(maxX) - double(minX));
                profile.halfDepthY = 0.5 * (double(maxY) - double(minY));
                profile.halfHeightZ = 0.5 * (double(maxZ) - double(minZ));
                profile.fromMesh = true;
                if (leftTip.size() >= 16 && rightTip.size() >= 16) {
                    profile.leftTipX = Percentile(leftTip, 0.02);
                    profile.rightTipX = Percentile(rightTip, 0.98);
                    profile.hasTipBand = true;
                } else {
                    profile.leftTipX = profile.leftPalmX + kRefLeftTaperMm * 0.001;
                    profile.rightTipX = profile.rightPalmX - kRefRightTaperMm * 0.001;
                }

                const double width = profile.rightPalmX - profile.leftPalmX;
                if (!std::isfinite(width) || width < 0.13 || width > 0.52) return std::nullopt;
                return profile;
            }

            return MeasureBoundsFromParts(parts, fit);
        } catch (...) {
            return std::nullopt;
        }
    }

    std::optional<HelmetProfile> MeasureHelmetProfile(std::span<const std::uint8_t> nif,
                                                      const HelmetModelFit* fit,
                                                      const MeshBytesLoader& loadMesh) noexcept
    {
        const auto parts = ParseGroundNifGeometry(nif);
        return MeasureHelmetProfileFromParts(parts, fit, loadMesh);
    }

    Adjustment EstimateParametricAdjustment(const HelmetProfile& profile) noexcept
    {
        Adjustment edit{};
        const double rawDz = (profile.center[2] - kRefCenterZ) * 1000.0;
        const double dzMm = std::abs(rawDz) > 8.0
            ? std::clamp(std::copysign(std::abs(rawDz) - 8.0, rawDz), -45.0, 45.0)
            : 0.0;

        // Lateral displacement in helmet +X for each hand relative to Constellation.
        const std::array<double, 2> dxMm{
            std::clamp((profile.leftPalmX - kRefLeftPalmX) * 1000.0, -60.0, 45.0),
            std::clamp((profile.rightPalmX - kRefRightPalmX) * 1000.0, -45.0, 60.0),
        };
        const std::array<double, 2> taperDeltaMm{
            profile.hasTipBand ? (profile.leftTipX - profile.leftPalmX) * 1000.0 - kRefLeftTaperMm : 0.0,
            profile.hasTipBand ? (profile.rightPalmX - profile.rightTipX) * 1000.0 - kRefRightTaperMm : 0.0,
        };

        for (std::size_t s = 0; s < 2; ++s) {
            const auto& axes = kPalmAxes[s];
            const auto project = [&](std::size_t axis) {
                return axes[axis][0] * dxMm[s] + axes[axis][2] * dzMm;
            };
            edit.hands[s][0] = std::clamp(project(0), -65.0, 65.0); // alongMm
            edit.hands[s][1] = std::clamp(project(1), -65.0, 65.0); // acrossMm
            edit.hands[s][2] = std::clamp(project(2), -65.0, 65.0); // inwardMm

            if (std::abs(taperDeltaMm[s]) > 1.0) {
                const double baseCurl = std::clamp(taperDeltaMm[s] * 0.55, -25.0, 30.0);
                const double midBend = std::clamp(taperDeltaMm[s] * 0.35, -18.0, 22.0);
                edit.hands[s][6] = std::clamp(baseCurl * 0.35, -15.0, 18.0); // thumbCurlDegrees
                for (std::size_t digit = 1; digit < 5; ++digit) {
                    edit.hands[s][6 + digit * 3] = baseCurl;
                    edit.hands[s][7 + digit * 3] = midBend;
                }
            }
        }
        return edit;
    }

    std::optional<HelmetModelFit> EstimateAutoCenterFit(const HelmetProfile& rawGroundProfile) noexcept
    {
        auto validExtent = [](double h) { return std::isfinite(h) && h >= 0.065 && h <= 0.275; };
        if (!validExtent(rawGroundProfile.halfWidthX) || !validExtent(rawGroundProfile.halfDepthY) ||
            !validExtent(rawGroundProfile.halfHeightZ))
            return std::nullopt;
        const double tx = kRefCenterX - rawGroundProfile.center[0];
        const double ty = kRefCenterY - rawGroundProfile.center[1];
        const double tz = kRefCenterZ - rawGroundProfile.center[2];
        if (!std::isfinite(tx) || !std::isfinite(ty) || !std::isfinite(tz)) return std::nullopt;
        // Reject extreme export offsets (> 50 cm) that likely indicate non-helmet geometry.
        if (std::abs(tx) > 0.50 || std::abs(ty) > 0.50 || std::abs(tz) > 0.50) return std::nullopt;
        // Skip negligible shifts (< 8 mm) when the NIF already shares Constellation's origin.
        if (std::sqrt(tx * tx + ty * ty + tz * tz) < 0.008) return std::nullopt;

        return HelmetModelFit{
            .id = "auto-centered",
            .ground = {},
            .worn = {},
            .rotation = { 1, 0, 0, 0, 1, 0, 0, 0, 1 },
            .translation = { static_cast<float>(tx), static_cast<float>(ty), static_cast<float>(tz) }
        };
    }

    std::optional<std::array<float, 3>> EstimateHipClearanceOffset(const HelmetProfile& profile) noexcept
    {
        if (!std::isfinite(profile.halfWidthX) || !std::isfinite(profile.halfDepthY)) return std::nullopt;
        const double extraX = std::max(0.0, profile.halfWidthX - kRefHalfWidthX);
        const double extraY = std::max(0.0, profile.halfDepthY - kRefHalfDepthY);
        const double extra = std::clamp(extraX + 0.45 * extraY, 0.0, 0.045);
        if (extra <= 0.001) return std::nullopt;
        const float amount = static_cast<float>(extra);
        return std::array<float, 3>{ kHipsOutwardDir[0] * amount, kHipsOutwardDir[1] * amount, kHipsOutwardDir[2] * amount };
    }
} // namespace SuitProtocol::Grip
