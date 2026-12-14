#include "Core/HelmetBoundsGrip.h"
#include "Core/StarfieldNif.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>
#include <string_view>

namespace SuitProtocol::Grip
{
    namespace
    {
        using Detail::BinaryReader;
        using Detail::ByteView;
        using Detail::IsFinite3;
        using Detail::IsValidTransform;
        using RigidTransform = Detail::NifRigidTransform;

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

        bool IsValidExtent(const std::array<float, 3>& e) noexcept
        {
            return IsFinite3(e) && e[0] > 1e-4F && e[1] > 1e-4F && e[2] > 1e-4F && e[0] < 5.0F && e[1] < 5.0F && e[2] < 5.0F;
        }

        bool ParseGeometryBlock(ByteView block, const RigidTransform& parentWorld, GroundGeometryPart& out)
        {
            BinaryReader in{ block };
            RigidTransform local{};
            if (!Detail::ReadAVObjectHeader(in, &local)) return false;
            const auto world = Compose(parentWorld, local);
            if (!IsValidTransform(world)) return false;
            out.rotation = world.r;
            out.translation = world.t;
            out.scale = world.s;

            // BSGeometry: bounding sphere (4f), AABB center (3f) & half-extents (3f),
            // skin ref (i32), shader ref (i32), geometry flags (u32), up to 4 LOD entries.
            if (!in.Skip(16)) return false; // bounding sphere
            for (float& v : out.boundCenter) v = in.Get<float>();
            for (float& v : out.boundHalfExtents) v = in.Get<float>();
            const auto skinRef = in.Get<std::int32_t>();
            (void)in.Get<std::int32_t>();  // shader
            (void)in.Get<std::uint32_t>(); // geo flags
            if (!in.ok) return false;

            out.hasSkin = skinRef >= 0;
            out.hasBounds = IsFinite3(out.boundCenter) && IsValidExtent(out.boundHalfExtents);
            Detail::ReadLod0ExternalMesh(in, out.lod0Vertices, out.lod0MeshPath);
            return true;
        }

        double Percentile(std::vector<float>& values, double fraction) noexcept
        {
            if (values.empty()) return 0.0;
            const double pos = std::clamp(fraction, 0.0, 1.0) * static_cast<double>(values.size() - 1);
            const auto idx = static_cast<std::size_t>(pos);
            std::nth_element(values.begin(), values.begin() + idx, values.end());
            return static_cast<double>(values[idx]);
        }

        // Reject sparse thin protrusions (rangefinders, antennas, comms stalks) when
        // computing shell extents along each axis by keeping the main contiguous run
        // of 2.5 cm slabs whose orthogonal cross-section spans at least 8 cm x 5 cm.
        void ComputeRobustShellBounds(std::span<const std::array<float, 3>> cloud,
                                      const std::array<float, 3>& rawMin,
                                      const std::array<float, 3>& rawMax,
                                      std::array<float, 3>& outMin,
                                      std::array<float, 3>& outMax) noexcept
        {
            outMin = rawMin;
            outMax = rawMax;
            constexpr float kSlabSize = 0.025F;
            struct Slab
            {
                std::uint32_t count{};
                float minAxis{ std::numeric_limits<float>::max() };
                float maxAxis{ -std::numeric_limits<float>::max() };
                float minA{ std::numeric_limits<float>::max() };
                float maxA{ -std::numeric_limits<float>::max() };
                float minB{ std::numeric_limits<float>::max() };
                float maxB{ -std::numeric_limits<float>::max() };
            };
            std::array<std::array<Slab, 80>, 3> slabs{};
            std::array<int, 3> numBins{};
            std::array<float, 3> invStep{};
            std::array<bool, 3> activeAxis{};
            bool anyActive = false;
            for (int axis = 0; axis < 3; ++axis) {
                const float span = rawMax[axis] - rawMin[axis];
                if (!std::isfinite(span) || span <= 1e-4F || span > 2.0F) continue;
                numBins[axis] = std::clamp(static_cast<int>(std::ceil(span / kSlabSize)), 1, 80);
                invStep[axis] = static_cast<float>(numBins[axis]) / span;
                activeAxis[axis] = true;
                anyActive = true;
            }
            if (!anyActive) return;

            for (const auto& p : cloud) {
                for (int axis = 0; axis < 3; ++axis) {
                    if (!activeAxis[axis]) continue;
                    const int bi = std::clamp(static_cast<int>((p[axis] - rawMin[axis]) * invStep[axis]), 0, numBins[axis] - 1);
                    const int a = (axis + 1) % 3;
                    const int b = (axis + 2) % 3;
                    auto& s = slabs[axis][bi];
                    ++s.count;
                    s.minAxis = std::min(s.minAxis, p[axis]);
                    s.maxAxis = std::max(s.maxAxis, p[axis]);
                    s.minA = std::min(s.minA, p[a]);
                    s.maxA = std::max(s.maxA, p[a]);
                    s.minB = std::min(s.minB, p[b]);
                    s.maxB = std::max(s.maxB, p[b]);
                }
            }

            for (int axis = 0; axis < 3; ++axis) {
                if (!activeAxis[axis]) continue;
                int bestLo = -1, bestHi = -1, bestSpan = 0;
                std::uint64_t bestVerts = 0;
                int runLo = -1, runHi = -1;
                std::uint64_t runVerts = 0;
                auto flushRun = [&]() {
                    if (runLo < 0) return;
                    const int runSpan = runHi - runLo + 1;
                    if (runSpan > bestSpan || (runSpan == bestSpan && runVerts > bestVerts)) {
                        bestLo = runLo;
                        bestHi = runHi;
                        bestSpan = runSpan;
                        bestVerts = runVerts;
                    }
                    runLo = runHi = -1;
                    runVerts = 0;
                };
                for (int i = 0; i < numBins[axis]; ++i) {
                    const auto& s = slabs[axis][i];
                    const float spanA = s.count ? (s.maxA - s.minA) : 0.0F;
                    const float spanB = s.count ? (s.maxB - s.minB) : 0.0F;
                    const bool isShell = s.count >= 4 && std::max(spanA, spanB) >= 0.08F && std::min(spanA, spanB) >= 0.05F;
                    if (!isShell) continue;
                    // Allow a 1-slab gap for low-poly vertical walls (e.g., straight cheek panels).
                    if (runLo >= 0 && i - runHi <= 2) {
                        runHi = i;
                        runVerts += s.count;
                    } else {
                        flushRun();
                        runLo = runHi = i;
                        runVerts = s.count;
                    }
                }
                flushRun();
                if (bestLo < 0) continue;
                outMin[axis] = slabs[axis][bestLo].minAxis;
                outMax[axis] = slabs[axis][bestHi].maxAxis;
            }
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
        constexpr double kRefBotZ = 0.0020;
        constexpr double kRefTopZ = 0.2846;
        constexpr double kRefBrimZ = 0.1667;
        constexpr double kRefHalfWidthX = 0.1220;
        constexpr double kRefHalfDepthY = 0.1567;
        // 0.5th-percentile vertex projection of Constellation along kHelmetHipOutwardDir (metres).
        constexpr double kRefHipBodyProj = -0.04603;

        // Rear-right radial outward unit vector in C_Hips local space
        // (maps to ~(+0.75 right, -0.66 rear, 0.00 up) in Starfield actor-root space).
        constexpr std::array<float, 3> kHipsOutwardDir{ 0.330F, 0.484F, -0.810F };
        // Same outward direction rotated into Constellation ground space via R_stow^T
        // for the built-in stow rotation (16.745165, -150.558502, -58.589766) deg.
        constexpr std::array<float, 3> kHelmetHipOutwardDir{ -0.18825788F, 0.74890124F, 0.63537855F };

        float MeasureWaistInset(const HelmetProfile& profile,
                                std::span<const std::array<float, 3>> cloud,
                                std::vector<float>& projections)
        {
            if (profile.hasWideBrim || profile.leftPalmX <= kRefLeftPalmX) return 0.0F;

            // R_AnimObject1 in helmet_hold.af with the rightArm mask over a neutral torso.
            // Seat the rim first, then compare the body-facing edge with Constellation's
            // 0.5th percentile. A few isolated antenna vertices shouldn't set the reach.
            float hold[16]{
                0.997744F, -0.028092F, 0.060969F, 0.0F,
                0.054545F, 0.868676F, -0.492369F, 0.0F,
                -0.039131F, 0.494584F, 0.868249F, 0.0F,
                0.305001F, 0.008396F, 1.045036F, 1.0F
            };
            if (const auto pose = EstimateWaistHoldPose(profile))
                ApplyWaistHoldCarrierPose(hold, *pose, 1.0F);
            projections.clear();
            for (const auto& p : cloud)
                projections.push_back(hold[0] * p[0] + hold[4] * p[1] + hold[8] * p[2] + hold[12]);

            constexpr double kRefInnerEdge = 0.177532;
            const double gap = Percentile(projections, 0.005) - kRefInnerEdge;
            return gap > 0.002 ? static_cast<float>(std::min(gap, 0.025)) : 0.0F;
        }

        // Orthonormal F62 palm axes (along, across, normal) in Constellation helmet space.
        constexpr std::array<std::array<std::array<double, 3>, 3>, 2> kPalmAxes{ {
            { { { 0.086, -0.836, 0.541 }, { -0.441, -0.519, -0.732 }, { 0.893, -0.176, -0.413 } } },
            { { { -0.243, -0.514, 0.823 }, { -0.227, 0.855, 0.467 }, { -0.943, -0.073, -0.325 } } },
        } };
    } // namespace

    std::vector<GroundGeometryPart> ParseGroundNifGeometry(std::span<const std::uint8_t> nif)
    {
        const auto parsed = Detail::ParseNifContainer(nif, false, true);
        if (!parsed) return {};
        const auto blockCount = static_cast<std::uint32_t>(parsed->blocks.size());

        std::vector<GroundGeometryPart> parts;
        std::vector<std::uint8_t> visited(blockCount, 0);

        auto walk = [&](auto& self, std::uint32_t id, const RigidTransform& parentWorld, int depth) -> void {
            if (id >= blockCount || visited[id] || depth > 64) return;
            visited[id] = 1;
            const auto type = parsed->BlockType(id);
            if (type == "BSGeometry") {
                GroundGeometryPart part{};
                if (ParseGeometryBlock(parsed->blocks[id], parentWorld, part)) parts.push_back(std::move(part));
                return;
            }
            if (Detail::IsNiNodeType(type)) {
                BinaryReader node{ parsed->blocks[id] };
                RigidTransform local{};
                if (!Detail::ReadAVObjectHeader(node, &local)) return;
                // Clone3D attachment replaces the root node's local transform, so child
                // geometry coordinates are always relative to the NIF root node.
                const auto world = depth == 0 ? RigidTransform{} : Compose(parentWorld, local);
                if (!IsValidTransform(world)) return;
                const auto childCount = node.Get<std::uint32_t>();
                if (!node.ok || childCount > 4096) return;
                for (std::uint32_t c = 0; c < childCount; ++c) {
                    const auto childId = node.Get<std::int32_t>();
                    if (!node.ok) return;
                    if (childId >= 0) self(self, static_cast<std::uint32_t>(childId), world, depth + 1);
                }
            }
        };

        for (const auto root : parsed->roots) walk(walk, root, RigidTransform{}, 0);
        // Catch any BSGeometry sitting under an unrecognized NiNode subclass.
        for (std::uint32_t id = 0; id < blockCount; ++id) {
            if (!visited[id] && parsed->BlockType(id) == "BSGeometry") {
                GroundGeometryPart part{};
                if (ParseGeometryBlock(parsed->blocks[id], RigidTransform{}, part)) parts.push_back(std::move(part));
            }
        }
        return parts;
    }

    std::vector<std::array<float, 3>> ReadMeshVertices(std::span<const std::uint8_t> mesh)
    {
        const auto buf = Detail::ParseMeshHeader(mesh);
        if (!buf) return {};
        std::vector<std::array<float, 3>> out;
        out.reserve(buf->count);
        for (std::uint32_t i = 0; i < buf->count; ++i) {
            std::int16_t xyz[3]{};
            std::memcpy(xyz, buf->rawVerts.data() + std::size_t(i) * 6, 6);
            out.push_back({ float(xyz[0]) * buf->scale, float(xyz[1]) * buf->scale, float(xyz[2]) * buf->scale });
        }
        return out;
    }

    bool HasSkinnedGroundGeometry(std::span<const GroundGeometryPart> parts,
                                  const MeshBytesLoader& loadMesh)
    {
        for (const auto& part : parts) {
            if (part.hasSkin) return true;
        }
        if (!loadMesh) return false;
        for (const auto& part : parts) {
            if (part.lod0MeshPath.empty()) continue;
            const auto bytes = loadMesh(part.lod0MeshPath);
            if (!bytes.empty() && Detail::MeshHasSkinWeights(bytes)) return true;
        }
        return false;
    }

    std::vector<std::vector<std::array<float, 3>>> LoadGroundPartVertices(
        std::span<const GroundGeometryPart> parts,
        const MeshBytesLoader& loadMesh,
        bool* outHasSkinnedGeometry)
    {
        if (outHasSkinnedGeometry) *outHasSkinnedGeometry = false;
        std::vector<std::vector<std::array<float, 3>>> out;
        if (parts.empty()) return out;
        for (const auto& part : parts) {
            if (part.hasSkin) {
                if (outHasSkinnedGeometry) *outHasSkinnedGeometry = true;
                return {};
            }
        }
        if (!loadMesh) return out;
        std::uint64_t declaredVertices{};
        for (const auto& part : parts) {
            if (!part.lod0MeshPath.empty()) declaredVertices += part.lod0Vertices;
            if (declaredVertices > Detail::kMaxFitVertices) {
                if (outHasSkinnedGeometry) *outHasSkinnedGeometry = HasSkinnedGroundGeometry(parts, loadMesh);
                return {};
            }
        }
        auto remaining = Detail::kMaxFitVertices;
        out.resize(parts.size());
        for (std::size_t pi = 0; pi < parts.size(); ++pi) {
            const auto& part = parts[pi];
            if (part.lod0MeshPath.empty()) continue;
            const auto bytes = loadMesh(part.lod0MeshPath);
            if (bytes.empty()) continue;
            const auto buf = Detail::ParseMeshHeader(bytes);
            if (!buf) {
                if (Detail::MeshHasSkinWeights(bytes)) {
                    if (outHasSkinnedGeometry) *outHasSkinnedGeometry = true;
                    return {};
                }
                continue;
            }
            if (buf->weightsPerVertex > 0) {
                if (outHasSkinnedGeometry) *outHasSkinnedGeometry = true;
                return {};
            }
            // External meshes can disagree with the NIF. Fall back to the
            // model bounds as a whole instead of estimating from a partial shell.
            if (buf->count > remaining) {
                if (outHasSkinnedGeometry) {
                    for (std::size_t rest = pi + 1; rest < parts.size(); ++rest) {
                        if (parts[rest].lod0MeshPath.empty()) continue;
                        const auto restBytes = loadMesh(parts[rest].lod0MeshPath);
                        if (!restBytes.empty() && Detail::MeshHasSkinWeights(restBytes)) {
                            *outHasSkinnedGeometry = true;
                            break;
                        }
                    }
                }
                return {};
            }
            remaining -= buf->count;
            RigidTransform xf{ part.rotation, part.translation, part.scale };
            if (!IsValidTransform(xf)) continue;
            xf.s *= buf->scale;
            if (!std::isfinite(xf.s)) continue;
            auto& dst = out[pi];
            dst.reserve(buf->count);
            const auto* raw = buf->rawVerts.data();
            for (std::uint32_t i = 0; i < buf->count; ++i) {
                std::int16_t xyz[3]{};
                std::memcpy(xyz, raw + std::size_t(i) * 6, 6);
                const auto p = ApplyTransform(xf, float(xyz[0]), float(xyz[1]), float(xyz[2]));
                if (IsFinite3(p)) dst.push_back(p);
            }
        }
        return out;
    }

    std::optional<HelmetProfile> MeasureBoundsFromParts(std::span<const GroundGeometryPart> parts,
                                                        const HelmetModelFit* fit) noexcept
    {
        if (parts.empty()) return std::nullopt;
        RigidTransform fitXf{};
        if (fit) {
            fitXf.r = fit->rotation;
            fitXf.t = fit->translation;
            if (!IsValidTransform(fitXf)) return std::nullopt;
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
            if (!IsValidTransform(xf)) continue;
            for (int sx : { -1, 1 })
                for (int sy : { -1, 1 })
                    for (int sz : { -1, 1 }) {
                        const auto p = ApplyTransform(xf,
                            part.boundCenter[0] + float(sx) * part.boundHalfExtents[0],
                            part.boundCenter[1] + float(sy) * part.boundHalfExtents[1],
                            part.boundCenter[2] + float(sz) * part.boundHalfExtents[2]);
                        if (!IsFinite3(p)) continue;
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
        if (!std::isfinite(width) || width < 0.13 || width > 0.65) return std::nullopt;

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

    std::optional<HelmetProfile> MeasureHelmetProfileFromVertices(
        std::span<const GroundGeometryPart> parts,
        std::span<const std::vector<std::array<float, 3>>> partVertices,
        const HelmetModelFit* fit)
    {
        if (parts.empty()) return std::nullopt;

            RigidTransform fitXf{};
            const bool hasFit = fit != nullptr;
            if (hasFit) {
                fitXf.r = fit->rotation;
                fitXf.t = fit->translation;
                if (!IsValidTransform(fitXf)) return std::nullopt;
            }

            std::size_t totalVerts = 0;
            std::size_t nonEmptyParts = 0;
            const std::vector<std::array<float, 3>>* singlePart = nullptr;
            for (const auto& pv : partVertices) {
                if (!pv.empty()) {
                    totalVerts += pv.size();
                    ++nonEmptyParts;
                    singlePart = &pv;
                }
            }

            std::vector<std::array<float, 3>> ownedCloud;
            std::span<const std::array<float, 3>> cloud;
            float minX = std::numeric_limits<float>::max(), maxX = -minX;
            float minY = minX, maxY = -minX;
            float minZ = minX, maxZ = -minX;

            bool zeroCopyOk = !hasFit && nonEmptyParts == 1 && singlePart != nullptr;
            if (zeroCopyOk) {
                for (const auto& p : *singlePart) {
                    if (!IsFinite3(p)) {
                        zeroCopyOk = false;
                        break;
                    }
                    minX = std::min(minX, p[0]);
                    maxX = std::max(maxX, p[0]);
                    minY = std::min(minY, p[1]);
                    maxY = std::max(maxY, p[1]);
                    minZ = std::min(minZ, p[2]);
                    maxZ = std::max(maxZ, p[2]);
                }
                if (zeroCopyOk) cloud = *singlePart;
            }
            if (!zeroCopyOk) {
                minX = minY = minZ = std::numeric_limits<float>::max();
                maxX = maxY = maxZ = -minX;
                ownedCloud.reserve(totalVerts);
                for (const auto& pv : partVertices) {
                    for (const auto& v : pv) {
                        const auto p = hasFit ? ApplyTransform(fitXf, v[0], v[1], v[2]) : v;
                        if (!IsFinite3(p)) continue;
                        minX = std::min(minX, p[0]);
                        maxX = std::max(maxX, p[0]);
                        minY = std::min(minY, p[1]);
                        maxY = std::max(maxY, p[1]);
                        minZ = std::min(minZ, p[2]);
                        maxZ = std::max(maxZ, p[2]);
                        ownedCloud.push_back(p);
                    }
                }
                cloud = ownedCloud;
            }

            if (cloud.size() >= 64) {
                std::array<float, 3> shellMin{ minX, minY, minZ };
                std::array<float, 3> shellMax{ maxX, maxY, maxZ };
                ComputeRobustShellBounds(cloud, { minX, minY, minZ }, { maxX, maxY, maxZ }, shellMin, shellMax);
                const double centerX = 0.5 * (double(shellMin[0]) + double(shellMax[0]));
                const double centerY = 0.5 * (double(shellMin[1]) + double(shellMax[1]));
                const double centerZ = 0.5 * (double(shellMin[2]) + double(shellMax[2]));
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

                std::vector<float> leftPalm, rightPalm;
                // Only shift the vertical sampling band when both bottom and top bounds moved
                // together (an offset ground origin). A hanging lower mask or tall crown shifts
                // only one end and should keep head-space sampling at Constellation palm height.
                const double dzCenter = centerZ - kRefCenterZ;
                const double dzBot = double(shellMin[2]) - kRefBotZ;
                const double dzTop = double(shellMax[2]) - kRefTopZ;
                const bool shiftedZ = std::abs(dzCenter) > 0.025 && std::abs(dzBot) > 0.025 &&
                                      std::abs(dzTop) > 0.025 && (dzBot * dzTop > 0.0);
                const bool shiftedY = std::abs(centerY - kRefCenterY) > 0.025;
                double bandDz = shiftedZ ? dzCenter : 0.0;
                double bandDy = shiftedY ? (centerY - kRefCenterY) : 0.0;
                collectBand(0.125 + bandDz, 0.195 + bandDz, -0.03 + bandDy, 0.10 + bandDy, leftPalm, rightPalm);
                if (!shiftedZ && !shiftedY && (leftPalm.size() < 16 || rightPalm.size() < 16)) {
                    bandDz = dzCenter;
                    bandDy = centerY - kRefCenterY;
                    collectBand(0.125 + bandDz, 0.195 + bandDz, -0.03 + bandDy, 0.10 + bandDy, leftPalm, rightPalm);
                }
                if (leftPalm.size() < 16 || rightPalm.size() < 16) {
                    collectBand(double(shellMin[2]) + 0.3 * (double(shellMax[2]) - double(shellMin[2])),
                                double(shellMin[2]) + 0.75 * (double(shellMax[2]) - double(shellMin[2])),
                                double(shellMin[1]), double(shellMax[1]), leftPalm, rightPalm);
                }

                if (leftPalm.size() >= 8 && rightPalm.size() >= 8) {
                    // Single combined pass for tip band, wide-brim side wings, waist-hold zones,
                    // and stowed hip-intrusion projection.
                    const float tipZLo = static_cast<float>(0.195 + bandDz), tipZHi = static_cast<float>(0.255 + bandDz);
                    const float tipYLo = static_cast<float>(-0.07 + bandDy), tipYHi = static_cast<float>(0.07 + bandDy);
                    const float wingZLo = static_cast<float>(0.09 + bandDz), wingZHi = static_cast<float>(0.24 + bandDz);
                    const float wingYLo = static_cast<float>(-0.12 + bandDy), wingYHi = static_cast<float>(0.12 + bandDy);
                    const float wingLeftThresh = static_cast<float>(centerX - 0.145);
                    const float wingRightThresh = static_cast<float>(centerX + 0.145);

                    std::vector<float> leftTip, rightTip;
                    std::vector<float> wingLx, wingRx;
                    std::vector<std::array<float, 2>> wingYZ;
                    float lMinY = std::numeric_limits<float>::max(), lMaxY = -lMinY;
                    float rMinY = lMinY, rMaxY = -lMinY;
                    std::vector<float> cradleZ, backZ;
                    std::vector<float> projections;
                    projections.reserve(cloud.size());
                    const float collarZHi = shellMin[2] + 0.025F;
                    std::vector<std::array<float, 3>> collarPts;

                    for (const auto& p : cloud) {
                        if (p[2] >= tipZLo && p[2] <= tipZHi && p[1] >= tipYLo && p[1] <= tipYHi) {
                            if (p[0] < centerXf) leftTip.push_back(p[0]);
                            else rightTip.push_back(p[0]);
                        }
                        if (p[2] >= wingZLo && p[2] <= wingZHi && p[1] >= wingYLo && p[1] <= wingYHi) {
                            if (p[0] < wingLeftThresh) {
                                wingLx.push_back(p[0]);
                                wingYZ.push_back({ p[1], p[2] });
                                lMinY = std::min(lMinY, p[1]);
                                lMaxY = std::max(lMaxY, p[1]);
                            } else if (p[0] > wingRightThresh) {
                                wingRx.push_back(p[0]);
                                wingYZ.push_back({ p[1], p[2] });
                                rMinY = std::min(rMinY, p[1]);
                                rMaxY = std::max(rMaxY, p[1]);
                            }
                        }
                        if (p[0] >= 0.00F && p[0] <= 0.14F && p[1] >= 0.05F && p[1] <= 0.18F)
                            cradleZ.push_back(p[2]);
                        if (p[0] >= -0.10F && p[0] <= 0.10F && p[1] <= -0.04F)
                            backZ.push_back(p[2]);
                        if (p[2] <= collarZHi) collarPts.push_back(p);
                        projections.push_back(
                            p[0] * kHelmetHipOutwardDir[0] +
                            p[1] * kHelmetHipOutwardDir[1] +
                            p[2] * kHelmetHipOutwardDir[2]);
                    }

                    HelmetProfile profile{};
                    profile.leftPalmX = Percentile(leftPalm, 0.02);
                    profile.rightPalmX = Percentile(rightPalm, 0.98);
                    profile.center = { centerX, centerY, centerZ };
                    profile.halfWidthX = 0.5 * (double(shellMax[0]) - double(shellMin[0]));
                    profile.halfDepthY = 0.5 * (double(shellMax[1]) - double(shellMin[1]));
                    profile.halfHeightZ = 0.5 * (double(shellMax[2]) - double(shellMin[2]));
                    profile.fromMesh = true;
                    profile.hasShiftedZ = shiftedZ;
                    if (leftTip.size() >= 16 && rightTip.size() >= 16) {
                        profile.leftTipX = Percentile(leftTip, 0.02);
                        profile.rightTipX = Percentile(rightTip, 0.98);
                        profile.hasTipBand = true;
                    } else {
                        profile.leftTipX = profile.leftPalmX + kRefLeftTaperMm * 0.001;
                        profile.rightTipX = profile.rightPalmX - kRefRightTaperMm * 0.001;
                    }

                    // Detect a wide hat brim protruding symmetrically past a narrower crown.
                    if (wingLx.size() >= 8 && wingRx.size() >= 8 &&
                        (lMaxY - lMinY) >= 0.08F && (rMaxY - rMinY) >= 0.08F) {
                        const double brimL = Percentile(wingLx, 0.05);
                        const double brimR = Percentile(wingRx, 0.95);
                        if (brimL <= centerX - 0.160 && brimR >= centerX + 0.160) {
                            double sumY = 0.0, sumZ = 0.0;
                            for (const auto& yz : wingYZ) {
                                sumY += double(yz[0]) - bandDy;
                                sumZ += double(yz[1]);
                            }
                            const double invN = 1.0 / static_cast<double>(wingYZ.size());
                            const double meanY = sumY * invN;
                            const double meanZ = sumZ * invN;
                            double varY = 0.0, covYZ = 0.0;
                            for (const auto& yz : wingYZ) {
                                const double dy = (double(yz[0]) - bandDy) - meanY;
                                varY += dy * dy;
                                covYZ += dy * (double(yz[1]) - meanZ);
                            }
                            const double slopeY = varY > 1e-6 ? std::clamp(covYZ / varY, -0.6, 0.8) : 0.0;
                            std::vector<float> wingPlaneZ;
                            wingPlaneZ.reserve(wingYZ.size());
                            for (const auto& yz : wingYZ) {
                                wingPlaneZ.push_back(static_cast<float>(double(yz[1]) - slopeY * (double(yz[0]) - bandDy)));
                            }
                            const double brimSideZ = Percentile(wingPlaneZ, 0.50);

                            std::vector<float> crownLx, crownRx;
                            for (const auto& p : cloud) {
                                const double dy = double(p[1]) - bandDy;
                                if (std::abs(dy) > 0.08) continue;
                                const double above = double(p[2]) - (brimSideZ + slopeY * dy);
                                if (above < 0.025 || above > 0.110) continue;
                                if (p[0] < centerXf) crownLx.push_back(p[0]);
                                else crownRx.push_back(p[0]);
                            }
                            bool isBrim = false;
                            if (crownLx.size() >= 8 && crownRx.size() >= 8) {
                                const double crownL = Percentile(crownLx, 0.05);
                                const double crownR = Percentile(crownRx, 0.95);
                                isBrim = (crownL - brimL) >= 0.040 && (brimR - crownR) >= 0.040;
                            } else {
                                const double wingThick = Percentile(wingPlaneZ, 0.95) - Percentile(wingPlaneZ, 0.05);
                                isBrim = wingThick <= 0.065;
                            }
                            if (isBrim) {
                                profile.hasWideBrim = true;
                                profile.brimLeftX = brimL;
                                profile.brimRightX = brimR;
                                profile.brimSideZ = brimSideZ;
                                profile.leftPalmX = std::min(profile.leftPalmX, brimL);
                                profile.rightPalmX = std::max(profile.rightPalmX, brimR);
                            }
                        }
                    }

                    if (cradleZ.size() >= 8) {
                        profile.waistCradleZ = Percentile(cradleZ, 0.02);
                        profile.hasWaistCradle = true;
                    }
                    if (backZ.size() >= 8) {
                        profile.waistBackZ = Percentile(backZ, 0.02);
                        profile.hasWaistBack = true;
                    }

                    profile.hipBodyProj = Percentile(projections, 0.005);
                    profile.hasHipBodyProj = true;
                    profile.waistInset = MeasureWaistInset(profile, cloud, projections);

                    // Extract the chin-collar rim hook point at azimuth +115 deg (Candidate B)
                    // from the bottom 2.5 cm neck-seal band.
                    if (collarPts.size() >= 8) {
                        float cMinX = collarPts[0][0], cMaxX = collarPts[0][0];
                        float cMinY = collarPts[0][1], cMaxY = collarPts[0][1];
                        for (const auto& cp : collarPts) {
                            cMinX = std::min(cMinX, cp[0]);
                            cMaxX = std::max(cMaxX, cp[0]);
                            cMinY = std::min(cMinY, cp[1]);
                            cMaxY = std::max(cMaxY, cp[1]);
                        }
                        const double ccx = 0.5 * (double(cMinX) + double(cMaxX));
                        const double ccy = 0.5 * (double(cMinY) + double(cMaxY));
                        constexpr double kCollarAzDeg = 115.0;
                        constexpr double kCollarAzRad = kCollarAzDeg * (std::numbers::pi / 180.0);
                        const double ux = std::cos(kCollarAzRad);
                        const double uy = std::sin(kCollarAzRad);

                        std::vector<float> secR, secZ, allR, allZ;
                        allR.reserve(collarPts.size());
                        allZ.reserve(collarPts.size());
                        for (const auto& cp : collarPts) {
                            const double dx = double(cp[0]) - ccx;
                            const double dy = double(cp[1]) - ccy;
                            const double rad = std::hypot(dx, dy);
                            allR.push_back(static_cast<float>(rad));
                            allZ.push_back(cp[2]);
                            if (rad > 1e-4) {
                                const double dot = (dx * ux + dy * uy) / rad;
                                if (dot >= 0.9396926) { // cos(20 deg)
                                    secR.push_back(static_cast<float>(rad));
                                    secZ.push_back(cp[2]);
                                }
                            }
                        }
                        auto& useR = secR.size() >= 4 ? secR : allR;
                        auto& useZ = secZ.size() >= 4 ? secZ : allZ;
                        if (!useR.empty()) {
                            const double rInner = Percentile(useR, 0.15);
                            const double rOuter = Percentile(useR, 0.92);
                            const double rMid = std::clamp(0.5 * (rInner + rOuter), 0.04, 0.18);
                            const double zHook = Percentile(useZ, 0.15) + 0.004;
                            if (std::isfinite(rMid) && std::isfinite(zHook)) {
                                profile.collarHookPoint = { ccx + rMid * ux, ccy + rMid * uy, zHook };
                                profile.collarRimOut = { ux, uy, 0.0 };
                                profile.collarOuterRadius = std::clamp(rOuter, 0.05, 0.20);
                                profile.hasCollarHook = true;
                            }
                        }
                    }

                    const double width = profile.rightPalmX - profile.leftPalmX;
                    if (std::isfinite(width) && width >= 0.13 && width <= 0.65) return profile;
                }
            }

            return MeasureBoundsFromParts(parts, fit);
    }

    std::optional<HelmetProfile> MeasureHelmetProfileFromParts(std::span<const GroundGeometryPart> parts,
                                                               const HelmetModelFit* fit,
                                                               const MeshBytesLoader& loadMesh)
    {
        if (parts.empty()) return std::nullopt;
        const auto partVerts = loadMesh ? LoadGroundPartVertices(parts, loadMesh) : std::vector<std::vector<std::array<float, 3>>>{};
        return MeasureHelmetProfileFromVertices(parts, partVerts, fit);
    }

    std::optional<HelmetProfile> MeasureHelmetProfile(std::span<const std::uint8_t> nif,
                                                      const HelmetModelFit* fit,
                                                      const MeshBytesLoader& loadMesh)
    {
        const auto parts = ParseGroundNifGeometry(nif);
        return MeasureHelmetProfileFromParts(parts, fit, loadMesh);
    }

    Adjustment EstimateParametricAdjustment(const HelmetProfile& profile) noexcept
    {
        Adjustment edit{};
        if (profile.hasWideBrim) {
            // Pinch the outer brim edges: wrists and thumbs sit underneath the rim,
            // four fingers tilt flatter over the top surface, forearms clear the brim.
            edit.wideBrim = true;
            const double brimZ = std::isfinite(profile.brimSideZ) && profile.brimSideZ != 0.0 ? profile.brimSideZ : kRefBrimZ;
            const double dzMm = std::clamp((brimZ - kRefBrimZ) * 1000.0 + 2.0, -45.0, 45.0);
            const std::array<double, 2> dxMm{
                std::clamp((profile.brimLeftX - kRefLeftPalmX) * 1000.0 - 4.0, -135.0, -25.0),
                std::clamp((profile.brimRightX - kRefRightPalmX) * 1000.0 + 4.0, 25.0, 135.0),
            };
            for (std::size_t s = 0; s < 2; ++s) {
                const auto& axes = kPalmAxes[s];
                const auto project = [&](std::size_t axis) {
                    return axes[axis][0] * dxMm[s] + axes[axis][2] * dzMm;
                };
                edit.hands[s][0] = std::clamp(project(0), -140.0, 140.0); // alongMm
                edit.hands[s][1] = std::clamp(project(1), -140.0, 140.0); // acrossMm
                edit.hands[s][2] = std::clamp(project(2), -140.0, 140.0); // inwardMm
                edit.hands[s][4] = -16.0;                                 // tiltDegrees
                edit.hands[s][6] = 18.0;                                  // thumbCurlDegrees
                edit.hands[s][7] = 6.0;                                   // thumbBendDegrees
                for (std::size_t digit = 1; digit < 5; ++digit) {
                    edit.hands[s][6 + digit * 3] = 18.0;
                    edit.hands[s][7 + digit * 3] = 8.0;
                }
            }
            return edit;
        }

        const bool applyCenterDz = !profile.fromMesh || profile.hasShiftedZ;
        const double rawDz = applyCenterDz ? (profile.center[2] - kRefCenterZ) * 1000.0 : 0.0;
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
        auto validExtent = [](double h, double lo) { return std::isfinite(h) && h >= lo && h <= 0.325; };
        if (!validExtent(rawGroundProfile.halfWidthX, 0.065) || !validExtent(rawGroundProfile.halfDepthY, 0.065) ||
            !validExtent(rawGroundProfile.halfHeightZ, 0.045))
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
        const double maxExtra = profile.hasWideBrim ? 0.095 : 0.045;
        double rawExtra = 0.0;
        if (profile.hasHipBodyProj && std::isfinite(profile.hipBodyProj)) {
            rawExtra = std::max(0.0, kRefHipBodyProj - profile.hipBodyProj);
        } else {
            if (!std::isfinite(profile.halfWidthX) || !std::isfinite(profile.halfDepthY)) return std::nullopt;
            const double widthHalf = profile.hasWideBrim
                ? std::max(profile.halfWidthX, 0.5 * (profile.brimRightX - profile.brimLeftX))
                : profile.halfWidthX;
            const double extraX = std::max(0.0, widthHalf - kRefHalfWidthX);
            const double extraY = std::max(0.0, profile.halfDepthY - kRefHalfDepthY);
            rawExtra = extraX + 0.45 * extraY;
        }
        const double extra = std::clamp(rawExtra, 0.0, maxExtra);
        if (extra <= 0.001) return std::nullopt;
        const float amount = static_cast<float>(extra);
        return std::array<float, 3>{ kHipsOutwardDir[0] * amount, kHipsOutwardDir[1] * amount, kHipsOutwardDir[2] * amount };
    }

    std::optional<WaistHoldPose> EstimateWaistHoldPose(const HelmetProfile& profile) noexcept
    {
        if (!profile.fromMesh || profile.hasWideBrim || !profile.hasWaistCradle || !std::isfinite(profile.waistCradleZ))
            return std::nullopt;
        // All vanilla spacesuit helmets sit with cradle p02 Z <= 10.6 mm (Constellation = 3.1 mm)
        // and front-vs-back bottom slope <= +1.7 mm. Short/jawline-cut or backward-pitched helmets
        // sit higher at the front rim and stand upright instead of tucking under the forearm.
        constexpr double kDeadzoneZ = 0.0135;
        constexpr double kTargetCradleZ = 0.008;
        constexpr double kMaxPitchRad = 22.0 * (std::numbers::pi / 180.0);

        const double backZ = (profile.hasWaistBack && std::isfinite(profile.waistBackZ)) ? profile.waistBackZ : profile.waistCradleZ;
        const double slope = profile.waistCradleZ - backZ;
        double pitchRad = 0.0;
        if (slope > 0.008) {
            const double rampPitch = std::clamp((slope - 0.008) / 0.012, 0.0, 1.0);
            pitchRad = -std::clamp(rampPitch * std::atan2(slope, 0.165), 0.0, kMaxPitchRad);
        }
        if (profile.waistCradleZ <= kDeadzoneZ && std::abs(pitchRad) < 1e-4) return std::nullopt;

        const std::array<double, 3> pivot{
            std::isfinite(profile.center[0]) ? profile.center[0] : 0.0,
            std::isfinite(profile.center[1]) ? profile.center[1] : kRefCenterY,
            std::isfinite(profile.center[2]) ? profile.center[2] : kRefCenterZ
        };
        // Track where the front-right rim (Y ~ +120 mm, Z = waistCradleZ) moves after pivoting.
        const double cp = std::cos(pitchRad);
        const double sp = std::sin(pitchRad);
        const double dy0 = 0.12 - pivot[1];
        const double dz0 = profile.waistCradleZ - pivot[2];
        const double yAfter = pivot[1] + dy0 * cp - dz0 * sp;
        const double zAfter = pivot[2] + dy0 * sp + dz0 * cp;

        const double dy = std::clamp(0.55 * (0.12 - yAfter), 0.0, 0.018);
        double dz = 0.0;
        if (zAfter > kDeadzoneZ) {
            const double rampZ = std::clamp((zAfter - kDeadzoneZ) / 0.010, 0.0, 1.0);
            dz = -std::clamp(rampZ * std::max(0.0, zAfter - kTargetCradleZ), 0.0, 0.045);
        } else if (pitchRad < -0.01 && zAfter > kTargetCradleZ) {
            dz = -(zAfter - kTargetCradleZ);
        }
        if (std::abs(pitchRad) < 1e-4 && std::abs(dy) < 0.001 && std::abs(dz) < 0.001) return std::nullopt;
        return WaistHoldPose{
            .pitchRad = static_cast<float>(pitchRad),
            .pivot = { static_cast<float>(pivot[0]), static_cast<float>(pivot[1]), static_cast<float>(pivot[2]) },
            .translation = { 0.0F, static_cast<float>(dy), static_cast<float>(dz) }
        };
    }

    void ApplyWaistHoldCarrierPose(float* shellMatrix, const WaistHoldPose& pose, float weight) noexcept
    {
        if (!shellMatrix || !std::isfinite(weight) || weight <= 0.0F) return;
        const float angle = pose.pitchRad * weight;
        if (!std::isfinite(angle) || !IsFinite3(pose.pivot) || !IsFinite3(pose.translation)) return;
        for (int i = 0; i < 15; ++i) {
            if (i == 3 || i == 7 || i == 11) continue;
            if (!std::isfinite(shellMatrix[i])) return;
        }
        const bool hasPitch = std::abs(angle) >= 1e-6F;
        float tx = pose.translation[0] * weight;
        float ty = pose.translation[1] * weight;
        float tz = pose.translation[2] * weight;
        float c = 1.0F, s = 0.0F;
        if (hasPitch) {
            c = std::cos(angle);
            s = std::sin(angle);
            const float py = pose.pivot[1];
            const float pz = pose.pivot[2];
            ty += py - (py * c - pz * s);
            tz += pz - (py * s + pz * c);
        }
        if (!std::isfinite(tx) || !std::isfinite(ty) || !std::isfinite(tz)) return;

        // Right-multiply column-major 4x4 R_AnimObject1 local transform by [Rx(angle), t].
        shellMatrix[12] += shellMatrix[0] * tx + shellMatrix[4] * ty + shellMatrix[8] * tz;
        shellMatrix[13] += shellMatrix[1] * tx + shellMatrix[5] * ty + shellMatrix[9] * tz;
        shellMatrix[14] += shellMatrix[2] * tx + shellMatrix[6] * ty + shellMatrix[10] * tz;
        if (hasPitch) {
            for (int row = 0; row < 3; ++row) {
                const float c1 = shellMatrix[4 + row];
                const float c2 = shellMatrix[8 + row];
                shellMatrix[4 + row] = c1 * c + c2 * s;
                shellMatrix[8 + row] = -c1 * s + c2 * c;
            }
        }
    }
} // namespace SuitProtocol::Grip
