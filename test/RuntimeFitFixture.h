#pragma once

#include "Core/RuntimeHelmetFit.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string_view>
#include <unordered_map>

namespace SuitProtocol::Grip::Test
{
    // The checker verifies both recovered transforms. Benchmarks use the same
    // binary resources, including external meshes and a distractor armor addon.
    struct RuntimeFitFixture
    {
        GroundGeometryPart groundPart, rotGroundPart;
        std::vector<std::array<float, 3>> groundVerts, groundRot90;
        const std::vector<std::string> multiWorn{ "clothes/test/cap.nif", "clothes/test/boba.nif" };
        const std::vector<std::string> shufWorn{ "clothes/test/boba_shuf.nif" };
        std::unordered_map<std::string, std::vector<std::uint8_t>> vfs;
        std::shared_ptr<const GroundPartVertices> decodedGeometricGround;

        std::vector<std::uint8_t> operator()(const std::string& path) const
        {
            const auto it = vfs.find(path);
            return it != vfs.end() ? it->second : std::vector<std::uint8_t>{};
        }

        std::optional<RuntimeFitResult> SolveExact() const
        {
            return SolveRuntimeHelmetFit(std::span{ &groundPart, 1 }, multiWorn, std::cref(*this));
        }

        std::optional<RuntimeFitResult> SolveGeometric() const
        {
            return SolveRuntimeHelmetFit(std::span{ &rotGroundPart, 1 }, shufWorn, std::cref(*this));
        }

        GeometricHelmetFitJob PrepareGeometric() const
        {
            GeometricHelmetFitJob job;
            PrepareRuntimeHelmetFit(decodedGeometricGround, shufWorn, std::cref(*this), job);
            return job;
        }

        RuntimeFitFixture()
        {
            auto appendU8 = [](std::vector<std::uint8_t>& b, std::uint8_t v) { b.push_back(v); };
            auto appendU16 = [](std::vector<std::uint8_t>& b, std::uint16_t v) {
                const auto off = b.size(); b.resize(off + 2); std::memcpy(b.data() + off, &v, 2);
            };
            auto appendU32 = [](std::vector<std::uint8_t>& b, std::uint32_t v) {
                const auto off = b.size(); b.resize(off + 4); std::memcpy(b.data() + off, &v, 4);
            };
            auto appendI32 = [](std::vector<std::uint8_t>& b, std::int32_t v) {
                const auto off = b.size(); b.resize(off + 4); std::memcpy(b.data() + off, &v, 4);
            };
            auto appendF32 = [](std::vector<std::uint8_t>& b, float v) {
                const auto off = b.size(); b.resize(off + 4); std::memcpy(b.data() + off, &v, 4);
            };
            auto appendStr32 = [&](std::vector<std::uint8_t>& b, std::string_view s) {
                appendU32(b, static_cast<std::uint32_t>(s.size()));
                b.insert(b.end(), s.begin(), s.end());
            };

            auto buildMesh = [&](const std::vector<std::array<float, 3>>& verts, bool skinned, std::uint16_t boneIdx = 0) {
                std::vector<std::uint8_t> out;
                appendU32(out, 2U); // version
                appendU32(out, 0U); // numIndices
                const float maxBorder = 1.0F;
                appendF32(out, maxBorder);
                appendU32(out, skinned ? 1U : 0U);
                appendU32(out, static_cast<std::uint32_t>(verts.size()));
                for (const auto& v : verts) {
                    for (float c : v) {
                        const auto q = static_cast<std::int16_t>(std::lround(std::clamp(c / maxBorder, -1.0F, 1.0F) * 32767.0F));
                        const auto off = out.size(); out.resize(off + 2); std::memcpy(out.data() + off, &q, 2);
                    }
                }
                if (skinned) {
                    for (int a = 0; a < 5; ++a) appendU32(out, 0U); // uv1, uv2, colors, normals, tangents
                    appendU32(out, static_cast<std::uint32_t>(verts.size()));
                    for (std::size_t i = 0; i < verts.size(); ++i) {
                        appendU16(out, boneIdx);
                        appendU16(out, 65535U);
                    }
                }
                return out;
            };

            auto buildNif = [&](const std::vector<std::string>& types,
                                const std::vector<std::uint16_t>& typeIds,
                                const std::vector<std::vector<std::uint8_t>>& blocks,
                                const std::vector<std::string>& strings) {
                std::vector<std::uint8_t> out;
                constexpr std::string_view kMagic = "Gamebryo File Format, Version 20.2.0.7\n";
                out.insert(out.end(), kMagic.begin(), kMagic.end());
                appendU32(out, 0x14020007U);
                appendU8(out, 1);
                appendU32(out, 12);
                appendU32(out, static_cast<std::uint32_t>(blocks.size()));
                appendU32(out, 172);
                appendU8(out, 0);
                appendU32(out, 0);
                appendU8(out, 0);
                appendU8(out, 0);
                appendU16(out, static_cast<std::uint16_t>(types.size()));
                for (const auto& t : types) appendStr32(out, t);
                for (const auto tid : typeIds) appendU16(out, tid);
                for (const auto& blk : blocks) appendU32(out, static_cast<std::uint32_t>(blk.size()));
                appendU32(out, static_cast<std::uint32_t>(strings.size()));
                appendU32(out, 64);
                for (const auto& s : strings) appendStr32(out, s);
                appendU32(out, 0); // groupCount
                for (const auto& blk : blocks) out.insert(out.end(), blk.begin(), blk.end());
                appendU32(out, 1); // rootCount
                appendU32(out, 0); // root = block 0
                return out;
            };

            auto buildWornNif = [&](std::string_view meshFactory, std::uint32_t numVerts,
                                    const std::array<float, 9>& skinR, const std::array<float, 3>& skinT,
                                    std::span<const std::uint8_t> embedded = {}) {
                std::vector<std::uint8_t> root;
                appendU32(root, 0); appendU32(root, 0); appendI32(root, -1); appendU32(root, 0);
                for (int k = 0; k < 3; ++k) appendF32(root, 0.0F);
                const float eye[9]{ 1,0,0, 0,1,0, 0,0,1 };
                for (float v : eye) appendF32(root, v);
                appendF32(root, 1.0F); appendI32(root, -1);
                appendU32(root, 1); appendI32(root, 1); // child = block 1 (BSGeometry)

                std::vector<std::uint8_t> geo;
                appendU32(geo, 1); appendU32(geo, 1); appendI32(geo, 2); // extra = block 2 (SkinAttach)
                appendI32(geo, -1); appendU32(geo, embedded.empty() ? 0 : 0x200);
                for (int k = 0; k < 3; ++k) appendF32(geo, 0.0F);
                for (float v : eye) appendF32(geo, v);
                appendF32(geo, 1.0F); appendI32(geo, -1);
                for (int k = 0; k < 10; ++k) appendF32(geo, 0.0F); // sphere + aabb
                appendI32(geo, 3); appendI32(geo, -1); appendU32(geo, 0); // skin = block 3
                appendU8(geo, 1); appendU32(geo, 0); appendU32(geo, numVerts); appendU32(geo, 0x40U);
                if (embedded.empty()) appendStr32(geo, meshFactory);
                else geo.insert(geo.end(), embedded.begin(), embedded.end());

                // Duplicate C_Head entries with bone refs = -1 (mirrors modded Boba Fett 1313 NIFs).
                std::vector<std::uint8_t> sa;
                appendU32(sa, 2); appendU32(sa, 2);
                appendStr32(sa, "C_Head");
                appendStr32(sa, embedded.empty() ? "C_Head" : "C_Neck1");

                std::vector<std::uint8_t> skinInst;
                appendI32(skinInst, 0); appendI32(skinInst, 4); appendU32(skinInst, 2);
                appendI32(skinInst, -1); appendI32(skinInst, -1);

                std::vector<std::uint8_t> boneData;
                appendU32(boneData, 2);
                for (int b = 0; b < 2; ++b) {
                    for (int k = 0; k < 4; ++k) appendF32(boneData, 0.0F);
                    for (float v : skinR) appendF32(boneData, v);
                    for (int k = 0; k < 3; ++k) appendF32(boneData, b == 0 ? skinT[k] : skinT[k] + 0.15F);
                    appendF32(boneData, 1.0F);
                }

                return buildNif(
                    { "NiNode", "BSGeometry", "SkinAttach", "BSSkin::Instance", "BSSkin::BoneData" },
                    { 0, 1, 2, 3, 4 },
                    { root, geo, sa, skinInst, boneData },
                    { "ExportScene", "TestHelmet:0", "SkinBMP" });
            };

            // Asymmetric helmet point cloud (dome + protruding visor + right-side rangefinder stalk).
            for (int iz = 0; iz <= 14; ++iz) {
                const double z = 0.02 + 0.24 * (double(iz) / 14.0);
                const double radius = 0.125 * std::sqrt(std::max(0.05, 1.0 - std::pow((z - 0.12) / 0.16, 2.0)));
                for (int ia = 0; ia < 24; ++ia) {
                    const double ang = 2.0 * 3.14159265358979323846 * (double(ia) / 24.0);
                    double x = radius * std::cos(ang);
                    double y = radius * 1.18 * std::sin(ang);
                    if (y > 0.05 && z > 0.08 && z < 0.18) y += 0.035; // protruding front visor
                    groundVerts.push_back({ float(x), float(y), float(z) });
                }
            }
            // Asymmetric right-side rangefinder pod & stalk.
            for (int k = 0; k < 40; ++k) {
                const float z = 0.14F + 0.0045F * float(k);
                groundVerts.push_back({ 0.132F, 0.015F, z });
                groundVerts.push_back({ 0.124F, 0.030F, z });
            }

            // Apply known rigid transform (ground -> worn local): -11 deg pitch around X + translation.
            const double pitch = -11.0 * 3.14159265358979323846 / 180.0;
            const double cp = std::cos(pitch), sp = std::sin(pitch);
            const std::array<double, 9> rFit{ 1, 0, 0, 0, cp, -sp, 0, sp, cp };
            const std::array<double, 3> tFit{ 0.0, -0.0153, -0.0785 };
            std::vector<std::array<float, 3>> wornVerts;
            wornVerts.reserve(groundVerts.size());
            for (const auto& p : groundVerts) {
                wornVerts.push_back({
                    float(rFit[0] * p[0] + rFit[1] * p[1] + rFit[2] * p[2] + tFit[0]),
                    float(rFit[3] * p[0] + rFit[4] * p[1] + rFit[5] * p[2] + tFit[1]),
                    float(rFit[6] * p[0] + rFit[7] * p[1] + rFit[8] * p[2] + tFit[2])
                });
            }

            // Realistic C_Head skin matrix (same orientation convention as Starfield helmets).
            const std::array<float, 9> skinR{
                -6.5e-5F,  0.013655F,  0.999907F,
                -2.3e-5F,  0.999907F, -0.013655F,
                -1.0F,    -2.3e-5F,   -6.4e-5F
            };
            const std::array<float, 3> skinT{ 0.0F, 0.0F, 0.0F };

            groundPart = GroundGeometryPart{
                .rotation = { 1, 0, 0, 0, 1, 0, 0, 0, 1 },
                .translation = { 0, 0, 0 },
                .scale = 1.0F,
                .hasBounds = true,
                .boundCenter = { 0.0F, 0.02647F, 0.10415F }, // Deliberately stale donor AABB!
                .boundHalfExtents = { 0.135F, 0.175F, 0.114F },
                .lod0Vertices = static_cast<std::uint32_t>(groundVerts.size()),
                .lod0MeshPath = "geometries/test/boba_go.mesh"
            };

            vfs["geometries/test/boba_go.mesh"] = buildMesh(groundVerts, false);
            vfs["geometries/test/boba_worn.mesh"] = buildMesh(wornVerts, true, 0);
            // An embedded LOD with stale outer counts and the external factory flag.
            vfs["meshes/test/inline.nif"] = buildWornNif("", 4, skinR, skinT, vfs.at("geometries/test/boba_worn.mesh"));
            vfs["meshes/clothes/test/boba.nif"] = buildWornNif("test\\boba_worn", static_cast<std::uint32_t>(wornVerts.size()), skinR, skinT);
            // Unrelated flightcap addon to verify multi-addon filtering.
            std::vector<std::array<float, 3>> capVerts;
            for (int i = 0; i < 150; ++i) {
                const float a = 0.04F * float(i);
                capVerts.push_back({ 0.08F * std::cos(a), 0.08F * std::sin(a), 0.02F + 0.0005F * float(i) });
            }
            vfs["geometries/test/cap.mesh"] = buildMesh(capVerts, true, 0);
            vfs["meshes/clothes/test/cap.nif"] = buildWornNif("test\\cap", static_cast<std::uint32_t>(capVerts.size()), skinR, skinT);

            // Case B: Shuffled, decimated worn cloud + extra ground collar + 90-degree Z-rotated ground mesh -> ICP tier.
            groundRot90.reserve(groundVerts.size() + 120);
            for (const auto& p : groundVerts) groundRot90.push_back({ -p[1], p[0], p[2] }); // +90 deg around Z
            for (int i = 0; i < 120; ++i) {
                const double ang = 2.0 * 3.14159265358979323846 * (double(i) / 120.0);
                groundRot90.push_back({ float(0.11 * std::cos(ang)), float(0.11 * std::sin(ang)), -0.025F }); // ground-only collar
            }
            std::vector<std::array<float, 3>> wornShuffled;
            for (std::size_t i = 0; i < wornVerts.size(); ++i)
                if (i % 7 != 0) wornShuffled.push_back(wornVerts[i]);
            std::reverse(wornShuffled.begin(), wornShuffled.end());

            vfs["geometries/test/boba_rot_go.mesh"] = buildMesh(groundRot90, false);
            vfs["geometries/test/boba_shuf.mesh"] = buildMesh(wornShuffled, true, 0);
            vfs["meshes/clothes/test/boba_shuf.nif"] = buildWornNif("test\\boba_shuf", static_cast<std::uint32_t>(wornShuffled.size()), skinR, skinT);
            rotGroundPart = groundPart;
            rotGroundPart.lod0MeshPath = "geometries/test/boba_rot_go.mesh";
            rotGroundPart.lod0Vertices = static_cast<std::uint32_t>(groundRot90.size());
            decodedGeometricGround = std::make_shared<const GroundPartVertices>(
                LoadGroundPartVertices(std::span{ &rotGroundPart, 1 }, std::cref(*this)));
        }
    };
}
