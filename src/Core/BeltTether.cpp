#include "Core/BeltTether.h"
#include "Core/RuntimeHelmetFit.h"
#include "Core/StarfieldNif.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <numbers>
#include <string_view>
#include <vector>

namespace SuitProtocol
{
    namespace
    {
        constexpr float kDegToRad = std::numbers::pi_v<float> / 180.0F;
        constexpr float kBeltAzDeg = -55.0F;
        constexpr float kBeltHeightAboveHips = 0.034F; // Z = 1.056 + 0.034 = 1.090 m (visual belt line)
        constexpr float kBeltEmbed = 0.006F;
        constexpr float kCandidateBNetDroopDeg = 58.0F; // World-relative crown droop below horizontal (CoM plumb below cradle)
        constexpr float kCandidateBYawDeg = -18.0F;
        constexpr std::array<float, 3> kBasePivotOrigin{ 0.012F, 0.0F, -0.015F };
        constexpr std::array<float, 3> kCollarCradleInPivot{ 0.004F, 0.0F, -0.090F };

        // Measured Constellation chin-collar hook reference (azimuth +115 deg, ground space).
        constexpr std::array<double, 3> kRefCollarHook{ -0.0410, 0.0879, 0.0060 };
        constexpr std::array<double, 3> kRefCollarRimOut{ -0.42261826, 0.90630779, 0.0 };
        constexpr double kRefHalfWidthX = 0.1220;
        constexpr double kRefHalfDepthY = 0.1567;

        // Exact bind transform from C_Hips local basis to Starfield actor-root basis:
        // actor_x = -hips_z, actor_y = -hips_y, actor_z = -hips_x (symmetric, orthogonal, det = +1).
        constexpr std::array<float, 9> kHipsFromActor{
            0.0F, 0.0F, -1.0F,
            0.0F, -1.0F, 0.0F,
            -1.0F, 0.0F, 0.0F
        };

        struct BindBoneRelHips
        {
            std::string_view name;
            std::array<float, 9> r;
            std::array<float, 3> t;
        };

        // Verified Starfield human skeleton.nif bind transforms relative to C_Hips
        // in actor-root coordinates (+X right, +Y forward, +Z up).
        constexpr std::array<BindBoneRelHips, 13> kHipRegionBindBones{ {
            { "C_Hips",
              { 0.0F, 0.0F, -1.0F, 0.0F, -1.0F, 0.0F, -1.0F, 0.0F, 0.0F },
              { 0.0F, 0.0F, 0.0F } },
            { "C_Spine",
              { 0.0F, 0.0F, -1.0F, 0.065005F, 0.997885F, 0.0F, 0.997885F, -0.065005F, 0.0F },
              { 0.0F, 0.0F, 0.006000F } },
            { "C_Spine1",
              { 0.0F, 0.0F, -1.0F, -0.044693F, 0.999001F, 0.0F, 0.999001F, 0.044693F, 0.0F },
              { 0.0F, 0.003363F, 0.057600F } },
            { "C_Spine2",
              { 0.0F, 0.0F, -1.0F, -0.024779F, 0.999693F, 0.0F, 0.999693F, 0.024779F, 0.0F },
              { 0.0F, 0.000673F, 0.117750F } },
            { "C_Chest",
              { 0.0F, 0.0F, -1.0F, -0.084785F, 0.996399F, 0.0F, 0.996399F, 0.084785F, 0.0F },
              { 0.0F, -0.000760F, 0.175550F } },
            { "R_Thigh",
              { 0.072199F, 0.178425F, 0.981301F, -0.096918F, 0.980468F, -0.171142F, -0.992670F, -0.082749F, 0.088081F },
              { 0.115602F, 0.0F, -0.114007F } },
            { "L_Thigh",
              { -0.072197F, 0.178495F, -0.981288F, -0.096917F, -0.980456F, -0.171213F, -0.992670F, 0.082743F, 0.088086F },
              { -0.115603F, 0.0F, -0.114007F } },
            { "R_Thigh_Twist",
              { 0.072199F, 0.178425F, 0.981301F, -0.096918F, 0.980468F, -0.171142F, -0.992670F, -0.082749F, 0.088082F },
              { 0.117587F, -0.002664F, -0.141296F } },
            { "R_Thigh_Twist1",
              { 0.072200F, 0.178425F, 0.981301F, -0.096918F, 0.980468F, -0.171142F, -0.992670F, -0.082749F, 0.088082F },
              { 0.130926F, -0.020570F, -0.324691F } },
            { "L_Thigh_Twist",
              { -0.072197F, 0.178495F, -0.981288F, -0.096917F, -0.980456F, -0.171213F, -0.992670F, 0.082742F, 0.088085F },
              { -0.117586F, -0.002664F, -0.141296F } },
            { "L_Thigh_Twist1",
              { -0.072197F, 0.178495F, -0.981288F, -0.096917F, -0.980456F, -0.171213F, -0.992670F, 0.082743F, 0.088085F },
              { -0.130925F, -0.020570F, -0.324692F } },
            { "R_Butt",
              { 0.118273F, 0.014715F, 0.992872F, -0.152714F, 0.988264F, 0.003545F, -0.981168F, -0.152045F, 0.119132F },
              { 0.079759F, -0.123064F, -0.087914F } },
            { "L_Butt",
              { -0.118270F, 0.014731F, -0.992872F, -0.152715F, 0.988264F, -0.003529F, -0.981168F, 0.152043F, 0.119132F },
              { -0.079757F, -0.123065F, -0.087914F } },
        } };

        bool EqualNoCase(std::string_view a, std::string_view b) noexcept
        {
            if (a.size() != b.size()) return false;
            for (std::size_t i = 0; i < a.size(); ++i) {
                if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
                    return false;
            }
            return true;
        }

        bool ContainsNoCase(std::string_view haystack, std::string_view needle) noexcept
        {
            if (needle.empty() || needle.size() > haystack.size()) return false;
            for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
                if (EqualNoCase(haystack.substr(i, needle.size()), needle)) return true;
            }
            return false;
        }

        bool IsArmBoneName(std::string_view name) noexcept
        {
            constexpr std::array<std::string_view, 14> kTokens{
                "biceps", "forearm", "wrist", "hand", "elbow", "deltoid",
                "thumb", "index", "middle", "ring", "pinky", "clavicle", "shoulder", "cup"
            };
            for (const auto tok : kTokens) {
                if (ContainsNoCase(name, tok)) return true;
            }
            return false;
        }

        const BindBoneRelHips* FindBindBone(std::string_view name) noexcept
        {
            for (const auto& b : kHipRegionBindBones) {
                if (EqualNoCase(b.name, name)) return &b;
            }
            return nullptr;
        }

        std::array<float, 9> Mul3(const std::array<float, 9>& a, const std::array<float, 9>& b) noexcept
        {
            std::array<float, 9> out{};
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) {
                    out[r * 3 + c] = a[r * 3 + 0] * b[0 * 3 + c] + a[r * 3 + 1] * b[1 * 3 + c] + a[r * 3 + 2] * b[2 * 3 + c];
                }
            }
            return out;
        }

        std::array<float, 9> Transpose3(const std::array<float, 9>& m) noexcept
        {
            return { m[0], m[3], m[6], m[1], m[4], m[7], m[2], m[5], m[8] };
        }

        std::array<float, 3> MulVec3(const std::array<float, 9>& m, const std::array<float, 3>& v) noexcept
        {
            return {
                m[0] * v[0] + m[1] * v[1] + m[2] * v[2],
                m[3] * v[0] + m[4] * v[1] + m[5] * v[2],
                m[6] * v[0] + m[7] * v[1] + m[8] * v[2],
            };
        }

        std::array<float, 9> RotX(float rad) noexcept
        {
            const float c = std::cos(rad), s = std::sin(rad);
            return { 1, 0, 0, 0, c, -s, 0, s, c };
        }

        std::array<float, 9> RotY(float rad) noexcept
        {
            const float c = std::cos(rad), s = std::sin(rad);
            return { c, 0, s, 0, 1, 0, -s, 0, c };
        }

        std::array<float, 9> RotZ(float rad) noexcept
        {
            const float c = std::cos(rad), s = std::sin(rad);
            return { c, -s, 0, s, c, 0, 0, 0, 1 };
        }

        float Percentile(std::vector<float>& values, double fraction) noexcept
        {
            if (values.empty()) return 0.0F;
            const auto idx = static_cast<std::size_t>(std::clamp(fraction, 0.0, 1.0) * static_cast<double>(values.size() - 1));
            std::nth_element(values.begin(), values.begin() + idx, values.end());
            return values[idx];
        }

        bool IsFinite3(const std::array<float, 3>& v) noexcept
        {
            return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
        }

        // Horizontal outward Möller-Trumbore ray-triangle hit from (0, 0, zOrigin) along (dx, dy, 0).
        // Returns hit radius in [0.075, 0.360] m, or 0.0F on miss.
        float HorizontalRayTriangleHit(const std::array<float, 3>& v0,
                                       const std::array<float, 3>& v1,
                                       const std::array<float, 3>& v2,
                                       float zOrigin,
                                       float dx,
                                       float dy) noexcept
        {
            const float e1x = v1[0] - v0[0], e1y = v1[1] - v0[1], e1z = v1[2] - v0[2];
            const float e2x = v2[0] - v0[0], e2y = v2[1] - v0[1], e2z = v2[2] - v0[2];
            // h = dir x e2 with dir = (dx, dy, 0).
            const float hx = dy * e2z;
            const float hy = -dx * e2z;
            const float hz = dx * e2y - dy * e2x;
            const float det = e1x * hx + e1y * hy + e1z * hz;
            if (std::abs(det) < 1e-8F) return 0.0F;
            const float invDet = 1.0F / det;

            const float sx = -v0[0], sy = -v0[1], sz = zOrigin - v0[2];
            const float u = (sx * hx + sy * hy + sz * hz) * invDet;
            if (u < -1e-4F || u > 1.0001F) return 0.0F;

            const float qx = sy * e1z - sz * e1y;
            const float qy = sz * e1x - sx * e1z;
            const float qz = sx * e1y - sy * e1x;
            const float v = (dx * qx + dy * qy) * invDet;
            if (v < -1e-4F || u + v > 1.0001F) return 0.0F;

            const float t = (e2x * qx + e2y * qy + e2z * qz) * invDet;
            return (std::isfinite(t) && t >= 0.075F && t <= 0.360F) ? t : 0.0F;
        }
    } // namespace

    SuitHipProfile MeasureSuitHipProfile(std::span<const std::string> wornSuitNifs,
                                         const Grip::MeshBytesLoader& loadResource)
    {
        SuitHipProfile result{};
        if (wornSuitNifs.empty() || !loadResource) return result;

        constexpr float kAzCenterRad = kBeltAzDeg * kDegToRad;
        const float uOutX = std::cos(kAzCenterRad);
        const float uOutY = std::sin(kAzCenterRad);
        const float kCosNarrowWedge = std::cos(8.0F * kDegToRad);
        const float kCosHipWedge = std::cos(12.0F * kDegToRad);

        // Probe the true skinned triangle surface with horizontal outward rays across:
        //   [0..11]  Belt anchor footprint (4 heights in [+24..+38] mm x 3 azimuths [-59..-51] deg)
        //   [12..23] Upper hip clearance   (4 heights in [-115..-25] mm x 3 azimuths [-63..-47] deg)
        //   [24..32] Lower hip clearance   (3 heights in [-235..-155] mm x 3 azimuths [-63..-47] deg)
        // Raycasting the exact BeltClip footprint prevents protruding lumbar pouches above Z=+48 mm
        // or hip armor skirts below Z=+15 mm from floating the carabiner out into mid-air.
        struct ProbeRay
        {
            float z;
            float dx;
            float dy;
        };
        constexpr std::size_t kBeltRayCount = 12;
        constexpr std::size_t kUpperHipRayCount = 12;
        constexpr std::size_t kLowerHipRayCount = 9;
        constexpr std::size_t kTotalRays = kBeltRayCount + kUpperHipRayCount + kLowerHipRayCount;
        std::array<ProbeRay, kTotalRays> rays{};
        std::size_t rIdx = 0;
        for (float z : { 0.024F, 0.030F, 0.034F, 0.038F }) {
            for (float azDeg : { -59.0F, -55.0F, -51.0F }) {
                const float a = azDeg * kDegToRad;
                rays[rIdx++] = { z, std::cos(a), std::sin(a) };
            }
        }
        for (float z : { -0.025F, -0.055F, -0.085F, -0.115F }) {
            for (float azDeg : { -63.0F, -55.0F, -47.0F }) {
                const float a = azDeg * kDegToRad;
                rays[rIdx++] = { z, std::cos(a), std::sin(a) };
            }
        }
        for (float z : { -0.155F, -0.195F, -0.235F }) {
            for (float azDeg : { -63.0F, -55.0F, -47.0F }) {
                const float a = azDeg * kDegToRad;
                rays[rIdx++] = { z, std::cos(a), std::sin(a) };
            }
        }
        std::array<float, kTotalRays> maxRayHit{};

        std::vector<float> beltFallbackR;
        std::vector<float> upperHipFallbackR;
        std::vector<float> lowerHipFallbackR;
        std::vector<std::array<float, 3>> skinnedPos;
        std::vector<std::uint8_t> vertValid;
        std::uint32_t remainingVerts = Grip::Detail::kMaxFitVertices;

        for (const auto& nifRel : wornSuitNifs) {
            if (nifRel.empty()) continue;
            const std::string query = nifRel.starts_with("meshes/") ? nifRel : ("meshes/" + nifRel);
            const auto nifBytes = loadResource(query);
            if (nifBytes.empty()) continue;

            const auto parts = Grip::ParseWornNifGeometry(nifBytes);
            for (const auto& part : parts) {
                if (part.lod0MeshPath.empty() || part.bones.empty()) continue;

                struct BoneSlot
                {
                    bool isArm{};
                    bool hasBind{};
                    std::array<float, 9> r{};
                    std::array<float, 3> t{};
                };
                std::vector<BoneSlot> slots(part.bones.size());
                bool anyHipBone = false;
                for (std::size_t b = 0; b < part.bones.size(); ++b) {
                    const auto& bone = part.bones[b];
                    slots[b].isArm = IsArmBoneName(bone.boneName);
                    if (const auto* bind = FindBindBone(bone.boneName)) {
                        if (std::isfinite(bone.scale) && std::abs(bone.scale - 1.0F) <= 0.10F &&
                            Grip::Detail::IsFinite3(bone.translation)) {
                            slots[b].hasBind = true;
                            slots[b].r = Mul3(bind->r, bone.rotation);
                            const auto rt = MulVec3(bind->r, bone.translation);
                            slots[b].t = { bind->t[0] + rt[0], bind->t[1] + rt[1], bind->t[2] + rt[2] };
                            anyHipBone = true;
                        }
                    }
                }
                if (!anyHipBone) continue;

                const auto meshBytes = loadResource(part.lod0MeshPath);
                const auto header = Grip::Detail::ParseMeshHeader(meshBytes);
                if (!header || header->weightsPerVertex == 0 || header->weightsPerVertex > 16) continue;
                if (header->count > remainingVerts) break;
                remainingVerts -= header->count;

                auto in = header->afterVerts;
                bool attrsOk = true;
                for (int attr = 0; attr < 5; ++attr) {
                    const auto cnt = in.Get<std::uint32_t>();
                    const auto bytes = static_cast<std::uint64_t>(cnt) * 4ULL;
                    if (!in.ok || bytes > in.rest.size() || !in.Skip(static_cast<std::size_t>(bytes))) {
                        attrsOk = false;
                        break;
                    }
                }
                if (!attrsOk) continue;

                const auto weightCount = in.Get<std::uint32_t>();
                const auto expectedWeights = static_cast<std::uint64_t>(header->count) * header->weightsPerVertex;
                const auto weightBytes = expectedWeights * 4ULL;
                if (!in.ok || weightCount != expectedWeights || weightBytes > in.rest.size()) continue;

                const auto rawWeights = in.Take(static_cast<std::size_t>(weightBytes));
                const auto* vPtr = header->rawVerts.data();
                const auto* wPtr = rawWeights.data();
                const float scale = header->scale;

                skinnedPos.resize(header->count);
                vertValid.assign(header->count, 0U);

                for (std::uint32_t i = 0; i < header->count; ++i) {
                    std::int16_t xyz[3]{};
                    std::memcpy(xyz, vPtr + static_cast<std::size_t>(i) * 6, 6);
                    const std::array<float, 3> p{ float(xyz[0]) * scale, float(xyz[1]) * scale, float(xyz[2]) * scale };

                    std::uint32_t totalW = 0;
                    std::uint32_t armW = 0;
                    std::uint32_t hipW = 0;
                    float ax = 0.0F, ay = 0.0F, az = 0.0F;

                    const std::size_t base = static_cast<std::size_t>(i) * header->weightsPerVertex * 4;
                    for (std::uint32_t k = 0; k < header->weightsPerVertex; ++k) {
                        std::uint16_t pair[2]{};
                        std::memcpy(pair, wPtr + base + static_cast<std::size_t>(k) * 4, 4);
                        const std::uint16_t bi = pair[0];
                        const std::uint16_t wt = pair[1];
                        if (wt == 0 || bi >= slots.size()) continue;
                        totalW += wt;
                        if (slots[bi].isArm) armW += wt;
                        if (slots[bi].hasBind) {
                            const float wf = static_cast<float>(wt);
                            const auto tp = MulVec3(slots[bi].r, p);
                            ax += (tp[0] + slots[bi].t[0]) * wf;
                            ay += (tp[1] + slots[bi].t[1]) * wf;
                            az += (tp[2] + slots[bi].t[2]) * wf;
                            hipW += wt;
                        }
                    }

                    if (totalW == 0 || hipW * 2 < totalW || armW * 4 >= totalW) continue;
                    const float invW = 1.0F / static_cast<float>(hipW);
                    ax *= invW;
                    ay *= invW;
                    az *= invW;
                    if (!std::isfinite(ax) || !std::isfinite(ay) || !std::isfinite(az)) continue;

                    skinnedPos[i] = { ax, ay, az };
                    vertValid[i] = 1U;

                    if (az < -0.270F || az > 0.044F) continue;
                    const float rad = std::hypot(ax, ay);
                    if (rad < 0.06F || rad > 0.45F) continue;
                    const float dot = (ax * uOutX + ay * uOutY) / rad;
                    if (az >= 0.020F) {
                        if (dot >= kCosNarrowWedge) beltFallbackR.push_back(rad);
                    } else if (dot >= kCosHipWedge) {
                        if (az >= -0.140F && az < -0.005F) upperHipFallbackR.push_back(rad);
                        else if (az < -0.140F) lowerHipFallbackR.push_back(rad);
                    }
                }

                // Cast horizontal outward rays against all valid hip/waist triangles in this part.
                const std::uint32_t triCount = header->indexCount / 3U;
                const auto* idxPtr = header->rawIndices.data();
                for (std::uint32_t t = 0; t < triCount; ++t) {
                    std::uint16_t tri[3]{};
                    std::memcpy(tri, idxPtr + static_cast<std::size_t>(t) * 6, 6);
                    if (tri[0] >= header->count || tri[1] >= header->count || tri[2] >= header->count) continue;
                    if (!vertValid[tri[0]] || !vertValid[tri[1]] || !vertValid[tri[2]]) continue;

                    const auto& v0 = skinnedPos[tri[0]];
                    const auto& v1 = skinnedPos[tri[1]];
                    const auto& v2 = skinnedPos[tri[2]];
                    const float zMin = std::min({ v0[2], v1[2], v2[2] });
                    const float zMax = std::max({ v0[2], v1[2], v2[2] });
                    if (zMax < -0.240F || zMin > 0.042F) continue;
                    const float xMax = std::max({ v0[0], v1[0], v2[0] });
                    const float yMin = std::min({ v0[1], v1[1], v2[1] });
                    if (xMax < 0.02F || yMin > 0.02F) continue;

                    for (std::size_t ri = 0; ri < kTotalRays; ++ri) {
                        const auto& ray = rays[ri];
                        if (ray.z < zMin || ray.z > zMax) continue;
                        const float hit = HorizontalRayTriangleHit(v0, v1, v2, ray.z, ray.dx, ray.dy);
                        if (hit > maxRayHit[ri]) maxRayHit[ri] = hit;
                    }
                }
            }
        }

        auto collectHits = [&](std::size_t begin, std::size_t count) {
            std::vector<float> hits;
            hits.reserve(count);
            for (std::size_t i = begin; i < begin + count; ++i) {
                if (maxRayHit[i] > 0.0F) hits.push_back(maxRayHit[i]);
            }
            return hits;
        };

        auto beltHits = collectHits(0, kBeltRayCount);
        if (beltHits.size() >= 4) {
            result.beltRadius = std::clamp(Percentile(beltHits, 0.50), 0.085F, 0.285F);
            result.measured = true;
        } else if (beltFallbackR.size() >= 6) {
            result.beltRadius = std::clamp(Percentile(beltFallbackR, 0.50), 0.085F, 0.285F);
            result.measured = true;
        }

        auto upperHits = collectHits(kBeltRayCount, kUpperHipRayCount);
        if (upperHits.size() >= 4) {
            result.upperHipRadius = std::clamp(Percentile(upperHits, 0.90), 0.085F, 0.300F);
            result.measured = true;
        } else if (upperHipFallbackR.size() >= 12) {
            result.upperHipRadius = std::clamp(Percentile(upperHipFallbackR, 0.96), 0.085F, 0.300F);
            result.measured = true;
        } else if (result.measured) {
            result.upperHipRadius = result.beltRadius;
        }

        auto lowerHits = collectHits(kBeltRayCount + kUpperHipRayCount, kLowerHipRayCount);
        if (lowerHits.size() >= 3) {
            result.lowerHipRadius = std::clamp(Percentile(lowerHits, 0.90), 0.085F, 0.300F);
            result.measured = true;
        } else if (lowerHipFallbackR.size() >= 12) {
            result.lowerHipRadius = std::clamp(Percentile(lowerHipFallbackR, 0.96), 0.085F, 0.300F);
            result.measured = true;
        } else if (result.measured) {
            result.lowerHipRadius = result.upperHipRadius * 0.95F;
        }
        return result;
    }

    SuitHipProfile ApplyBodyMorphToSuitProfile(const SuitHipProfile& base, const BodyMorphWeights& morph) noexcept
    {
        SuitHipProfile out = base;
        const float thin = std::isfinite(morph.thin) ? std::clamp(morph.thin, 0.0F, 1.0F) : 0.0F;
        const float muscular = std::isfinite(morph.muscular) ? std::clamp(morph.muscular, 0.0F, 1.0F) : 0.0F;
        const float heavy = std::isfinite(morph.heavy) ? std::clamp(morph.heavy, 0.0F, 1.0F) : 0.0F;
        const float extra = std::clamp(0.018F * heavy + 0.008F * muscular - 0.006F * thin, -0.006F, 0.022F);
        out.beltRadius = std::clamp(base.beltRadius + extra, 0.085F, 0.300F);
        out.upperHipRadius = std::clamp(base.upperHipRadius + extra, 0.085F, 0.315F);
        out.lowerHipRadius = std::clamp(base.lowerHipRadius + extra, 0.085F, 0.315F);
        return out;
    }

    BeltTetherLayout SolveBeltTetherLayout(const SuitHipProfile& suit,
                                           const Grip::HelmetProfile* helmetProfile,
                                           const TetherTuning& tuning) noexcept
    {
        BeltTetherLayout layout{};
        const float azRad = kBeltAzDeg * kDegToRad;
        const std::array<float, 3> uOut{ std::cos(azRad), std::sin(azRad), 0.0F };
        const std::array<float, 3> uUp{ 0.0F, 0.0F, 1.0F };
        // u_tan = u_up x u_out = (-sin, cos, 0) -> points forward-right along belt.
        const std::array<float, 3> uTan{ -uOut[1], uOut[0], 0.0F };

        // Anchor basis in actor-root coordinates: columns = [uOut, uTan, uUp] (det = +1).
        const std::array<float, 9> rAnchorInActor{
            uOut[0], uTan[0], uUp[0],
            uOut[1], uTan[1], uUp[1],
            uOut[2], uTan[2], uUp[2],
        };
        const float rBelt = std::clamp(suit.beltRadius, 0.085F, 0.300F);
        const std::array<float, 3> tAnchorInActor{
            (rBelt - kBeltEmbed) * uOut[0],
            (rBelt - kBeltEmbed) * uOut[1],
            kBeltHeightAboveHips,
        };

        layout.anchorInHips.rotation = Mul3(kHipsFromActor, rAnchorInActor);
        layout.anchorInHips.translation = MulVec3(kHipsFromActor, tAnchorInActor);
        layout.anchorInHips.scale = 1.0F;

        // Solve hip-bulge & oversized-shell clearance without floating the strap out into mid-air:
        // on tapered/straight hips (e.g. Constellation), the webbing hangs nearly vertical (~11 deg)
        // under gravity; armored/wasp-waisted suits drape gently outward across the hip bulge.
        const float maxHipR = std::max(suit.upperHipRadius, suit.lowerHipRadius);
        const float hipBulge = std::max(0.0F, maxHipR - rBelt);
        const float pivotStandoff = std::clamp(hipBulge * 0.15F, 0.0F, 0.004F);
        layout.pivotOriginInAnchor = {
            kBasePivotOrigin[0] + pivotStandoff,
            kBasePivotOrigin[1],
            kBasePivotOrigin[2],
        };
        layout.cradleInPivot = kCollarCradleInPivot;

        double helmetExtra = 0.0;
        if (helmetProfile) {
            const double w = helmetProfile->hasWideBrim
                ? std::max(helmetProfile->halfWidthX, 0.5 * (helmetProfile->brimRightX - helmetProfile->brimLeftX))
                : helmetProfile->halfWidthX;
            const double d = helmetProfile->halfDepthY;
            if (std::isfinite(w) && std::isfinite(d)) {
                helmetExtra = std::clamp(
                    std::max(0.0, w - kRefHalfWidthX) + 0.5 * std::max(0.0, d - kRefHalfDepthY),
                    0.0, 0.055);
            }
        }
        const float baseStrapDeg = std::isfinite(tuning.restStrapDeg) ? std::clamp(tuning.restStrapDeg, 4.0F, 28.0F) : 11.0F;
        const float bulgeAngle = std::atan2(hipBulge * 0.85F + static_cast<float>(helmetExtra) * 0.50F, 0.145F);
        layout.emptyRestOutRad = 5.0F * kDegToRad;
        layout.loadedRestOutRad = std::clamp(baseStrapDeg * kDegToRad + bulgeAngle, 4.0F * kDegToRad, 44.0F * kDegToRad);

        // Candidate B (Chin-Collar) helmet transform inside TetherPivot local space:
        // In TetherPivot local space: +X = tetherOut, +Y = tetherTan, -Z = tetherDown.
        const auto hookPt = (helmetProfile && helmetProfile->hasCollarHook) ? helmetProfile->collarHookPoint : kRefCollarHook;
        const auto rimRaw = (helmetProfile && helmetProfile->hasCollarHook) ? helmetProfile->collarRimOut : kRefCollarRimOut;
        const double rimLen = std::hypot(rimRaw[0], rimRaw[1]);
        const std::array<float, 3> eRim = rimLen > 1e-6
            ? std::array<float, 3>{ static_cast<float>(rimRaw[0] / rimLen), static_cast<float>(rimRaw[1] / rimLen), 0.0F }
            : std::array<float, 3>{ -0.42261826F, 0.90630779F, 0.0F };
        // eSide = eUpH(0,0,1) x eRim = (-eRim.y, eRim.x, 0).
        const std::array<float, 3> eSide{ -eRim[1], eRim[0], 0.0F };
        const std::array<float, 9> hBasis{
            eRim[0], eSide[0], 0.0F,
            eRim[1], eSide[1], 0.0F,
            0.0F,    0.0F,     1.0F,
        };

        // W_base = [-tetherDown(+Z), -tetherTan(-Y), +tetherOut(+X)] (det = +1).
        constexpr std::array<float, 9> wBase{
            0.0F, 0.0F, 1.0F,
            0.0F, -1.0F, 0.0F,
            1.0F, 0.0F, 0.0F,
        };
        // Express crown droop in world-relative gravity space by compensating for TetherPivot's
        // RotY(-loadedRestOutRad) tilt so the helmet's center of mass hangs heavy and plumb below
        // the carabiner cradle instead of sticking horizontally outward.
        const float droopDeg = std::isfinite(tuning.restDroopDeg) ? std::clamp(tuning.restDroopDeg, 30.0F, 72.0F) : kCandidateBNetDroopDeg;
        const auto rGrav = RotY(droopDeg * kDegToRad + layout.loadedRestOutRad);
        const auto rYaw = RotZ(-kCandidateBYawDeg * kDegToRad);
        const auto wBasis = Mul3(rYaw, Mul3(rGrav, wBase));

        const auto rHelmet = Mul3(wBasis, Transpose3(hBasis));
        const std::array<float, 3> hookF{
            static_cast<float>(hookPt[0]),
            static_cast<float>(hookPt[1]),
            static_cast<float>(hookPt[2]),
        };
        const auto rotatedHook = MulVec3(rHelmet, hookF);
        layout.helmetInPivot.rotation = rHelmet;
        layout.helmetInPivot.translation = {
            kCollarCradleInPivot[0] - rotatedHook[0],
            kCollarCradleInPivot[1] - rotatedHook[1],
            kCollarCradleInPivot[2] - rotatedHook[2],
        };
        layout.helmetInPivot.scale = 1.0F;
        return layout;
    }

    ModelPlacement ComposePlacement(const ModelPlacement& a, const ModelPlacement& b) noexcept
    {
        ModelPlacement out{};
        out.rotation = Mul3(a.rotation, b.rotation);
        const auto bt = MulVec3(a.rotation, b.translation);
        out.translation = {
            a.translation[0] + a.scale * bt[0],
            a.translation[1] + a.scale * bt[1],
            a.translation[2] + a.scale * bt[2],
        };
        out.scale = a.scale * b.scale;
        return out;
    }

    ModelPlacement BuildTetherPivotPlacement(const std::array<float, 3>& pivotOrigin,
                                             float outTiltRad,
                                             float tanSwayRad) noexcept
    {
        ModelPlacement pivot{};
        pivot.translation = pivotOrigin;
        // First swing outward (+outTiltRad around -Y), then fore/aft sway (+tanSwayRad around +X).
        pivot.rotation = Mul3(RotX(tanSwayRad), RotY(-outTiltRad));
        pivot.scale = 1.0F;
        return pivot;
    }

    ModelPlacement EvaluateTetheredHelmetInHips(const BeltTetherLayout& layout,
                                                const TetherPose& pose,
                                                const HelmetModelFit* fit) noexcept
    {
        const auto pivot = BuildTetherPivotPlacement(layout.pivotOriginInAnchor, pose.strapOutRad, pose.strapTanRad);
        // Link 2: pure rotation about layout.cradleInPivot so the chin-collar rim stays mathematically
        // locked to the carabiner ring while swinging and swiveling freely under gravity & inertia.
        const auto rSec = Mul3(RotZ(pose.helmTwistRad), Mul3(RotX(pose.helmTanRad), RotY(-pose.helmOutRad)));
        const auto c = layout.cradleInPivot;
        const auto rc = MulVec3(rSec, c);
        const ModelPlacement secondary{
            .rotation = rSec,
            .translation = { c[0] - rc[0], c[1] - rc[1], c[2] - rc[2] },
            .scale = 1.0F,
        };
        auto placement = ComposePlacement(ComposePlacement(layout.anchorInHips, pivot),
                                          ComposePlacement(secondary, layout.helmetInPivot));
        if (fit) {
            ModelPlacement fitP{};
            fitP.rotation = fit->rotation;
            fitP.translation = fit->translation;
            fitP.scale = 1.0F;
            placement = ComposePlacement(placement, fitP);
        }
        return placement;
    }

    ModelPlacement EvaluateTetheredHelmetInHips(const BeltTetherLayout& layout,
                                                float outTiltRad,
                                                float tanSwayRad,
                                                const HelmetModelFit* fit) noexcept
    {
        return EvaluateTetheredHelmetInHips(layout, TetherPose{
            .strapOutRad = outTiltRad,
            .strapTanRad = tanSwayRad,
        }, fit);
    }

    std::array<float, 3> SolveBeltTetherReachDeltaActor(const BeltTetherLayout& layout) noexcept
    {
        auto evalCradleInHips = [](const BeltTetherLayout& l) noexcept {
            const auto pivot = BuildTetherPivotPlacement(l.pivotOriginInAnchor, l.loadedRestOutRad, 0.0F);
            const auto pivotInHips = ComposePlacement(l.anchorInHips, pivot);
            const auto rCradle = MulVec3(pivotInHips.rotation, l.cradleInPivot);
            return std::array<float, 3>{
                pivotInHips.translation[0] + pivotInHips.scale * rCradle[0],
                pivotInHips.translation[1] + pivotInHips.scale * rCradle[1],
                pivotInHips.translation[2] + pivotInHips.scale * rCradle[2],
            };
        };
        const auto refLayout = SolveBeltTetherLayout(SuitHipProfile{}, nullptr);
        const auto refCradle = evalCradleInHips(refLayout);
        const auto actualCradle = evalCradleInHips(layout);
        const std::array<float, 3> dHips{
            actualCradle[0] - refCradle[0],
            actualCradle[1] - refCradle[1],
            actualCradle[2] - refCradle[2],
        };
        if (!IsFinite3(dHips)) return { 0.0F, 0.0F, 0.0F };
        // kHipsFromActor is symmetric orthogonal (A^T == A), so it converts both ways.
        auto dActor = MulVec3(kHipsFromActor, dHips);
        const float azRad = kBeltAzDeg * kDegToRad;
        const float outProj = dActor[0] * std::cos(azRad) + dActor[1] * std::sin(azRad);
        const float maxDeltaM = outProj < 0.0F ? 0.035F : 0.060F;
        const float len = std::sqrt(dActor[0] * dActor[0] + dActor[1] * dActor[1] + dActor[2] * dActor[2]);
        if (!std::isfinite(len) || len <= 1e-5F) return { 0.0F, 0.0F, 0.0F };
        if (len > maxDeltaM) {
            const float s = maxDeltaM / len;
            dActor[0] *= s;
            dActor[1] *= s;
            dActor[2] *= s;
        }
        return dActor;
    }

    BeltTetherStrapSolve SolveBeltTetherStrapToHook(const BeltTetherLayout& layout,
                                                    const ModelPlacement& helmetInHips,
                                                    const HelmetModelFit* fit,
                                                    float minOutRad) noexcept
    {
        BeltTetherStrapSolve out{};
        if (!IsFinite3(helmetInHips.translation) || !IsFinite3(layout.anchorInHips.translation) ||
            !std::isfinite(helmetInHips.scale) || helmetInHips.scale <= 1e-4F) {
            return out;
        }
        // Recover the exact chin-collar hook point in base ground-helmet space from helmetInPivot:
        // SolveBeltTetherLayout constructed helmetInPivot so R_h * hook + t_h == cradleInPivot.
        const std::array<float, 3> cradleDelta{
            layout.cradleInPivot[0] - layout.helmetInPivot.translation[0],
            layout.cradleInPivot[1] - layout.helmetInPivot.translation[1],
            layout.cradleInPivot[2] - layout.helmetInPivot.translation[2],
        };
        const auto hookInBase = MulVec3(Transpose3(layout.helmetInPivot.rotation), cradleDelta);

        // Undo optional right-multiplied HelmetModelFit so hookInBase maps into live C_Hips space.
        ModelPlacement baseInHips = helmetInHips;
        if (fit) {
            const auto rFitT = Transpose3(fit->rotation);
            const auto invFitT = MulVec3(rFitT, fit->translation);
            ModelPlacement invFit{};
            invFit.rotation = rFitT;
            invFit.translation = { -invFitT[0], -invFitT[1], -invFitT[2] };
            invFit.scale = 1.0F;
            baseInHips = ComposePlacement(helmetInHips, invFit);
        }
        const auto rotHook = MulVec3(baseInHips.rotation, hookInBase);
        const std::array<float, 3> hookInHips{
            baseInHips.translation[0] + baseInHips.scale * rotHook[0],
            baseInHips.translation[1] + baseInHips.scale * rotHook[1],
            baseInHips.translation[2] + baseInHips.scale * rotHook[2],
        };
        const std::array<float, 3> relAnchor{
            hookInHips[0] - layout.anchorInHips.translation[0],
            hookInHips[1] - layout.anchorInHips.translation[1],
            hookInHips[2] - layout.anchorInHips.translation[2],
        };
        const auto hookInAnchor = MulVec3(Transpose3(layout.anchorInHips.rotation), relAnchor);
        const std::array<float, 3> v{
            hookInAnchor[0] - layout.pivotOriginInAnchor[0],
            hookInAnchor[1] - layout.pivotOriginInAnchor[1],
            hookInAnchor[2] - layout.pivotOriginInAnchor[2],
        };
        const float dist = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (!std::isfinite(dist) || dist < 1e-4F) return out;

        // BuildTetherPivotPlacement rotates cradle = (cx, 0, cz) by RotX(tan) * RotY(-out).
        // With alpha0 = atan2(cx, -cz), RotX(tan)*RotY(-out)*cradle = L * (sin(out+alpha0), cos(out+alpha0)*sin(tan), -cos(out+alpha0)*cos(tan)).
        const float alpha0 = std::atan2(layout.cradleInPivot[0], -layout.cradleInPivot[2]);
        const float rawOut = std::asin(std::clamp(v[0] / dist, -0.999F, 0.999F)) - alpha0;
        const float rawTan = std::atan2(v[1], -v[2]);
        if (!std::isfinite(rawOut) || !std::isfinite(rawTan)) return out;

        const float safeMinOut = std::isfinite(minOutRad) ? std::clamp(minOutRad, 0.0F, 0.85F) : layout.emptyRestOutRad;
        out.strapOutRad = std::clamp(rawOut, safeMinOut, 55.0F * kDegToRad);
        out.strapTanRad = std::clamp(rawTan, -45.0F * kDegToRad, 85.0F * kDegToRad);

        const auto solvedRot = Mul3(RotX(out.strapTanRad), RotY(-out.strapOutRad));
        const auto solvedCradle = MulVec3(solvedRot, layout.cradleInPivot);
        const float gx = v[0] - solvedCradle[0];
        const float gy = v[1] - solvedCradle[1];
        const float gz = v[2] - solvedCradle[2];
        out.cradleGapM = std::sqrt(gx * gx + gy * gy + gz * gz);
        out.valid = std::isfinite(out.cradleGapM);
        return out;
    }

    BeltTetherReleaseState DecomposeBeltTetherRelease(const BeltTetherLayout& layout,
                                                      const ModelPlacement& releaseInHips,
                                                      const HelmetModelFit* fit) noexcept
    {
        BeltTetherReleaseState out{};
        out.strapOutRad = layout.loadedRestOutRad;
        out.strapTanRad = 0.0F;
        if (const auto strap = SolveBeltTetherStrapToHook(layout, releaseInHips, fit, layout.loadedRestOutRad); strap.valid) {
            out.strapOutRad = strap.strapOutRad;
            out.strapTanRad = strap.strapTanRad;
        }

        const auto pivot = BuildTetherPivotPlacement(layout.pivotOriginInAnchor, out.strapOutRad, out.strapTanRad);
        const auto pivotInHips = ComposePlacement(layout.anchorInHips, pivot);
        const auto restAtStrap = EvaluateTetheredHelmetInHips(layout, out.strapOutRad, out.strapTanRad, fit);

        // release = pivotInHips * secondary * helmetInPivot * fit, while restAtStrap = pivotInHips * helmetInPivot * fit.
        // Thus R_sec = R_pivot^T * (R_release * R_restAtStrap^T) * R_pivot (fit cancels identically).
        const auto rRelHips = Mul3(releaseInHips.rotation, Transpose3(restAtStrap.rotation));
        const auto rSec = Mul3(Transpose3(pivotInHips.rotation), Mul3(rRelHips, pivotInHips.rotation));

        // rSec = RotZ(twist) * RotX(tan) * RotY(-out).
        const float sinTan = std::clamp(rSec[2 * 3 + 1], -0.999F, 0.999F);
        const float rawTan = std::asin(sinTan);
        const float rawOut = std::atan2(rSec[2 * 3 + 0], rSec[2 * 3 + 2]);
        const float rawTwist = std::atan2(-rSec[0 * 3 + 1], rSec[1 * 3 + 1]);

        if (std::isfinite(rawOut)) out.helmOutRad = std::clamp(rawOut, -0.45F, 2.75F);
        if (std::isfinite(rawTan)) out.helmTanRad = std::clamp(rawTan, -1.40F, 1.40F);
        if (std::isfinite(rawTwist)) out.helmTwistRad = std::clamp(rawTwist, -1.55F, 1.55F);

        const auto hinged = EvaluateTetheredHelmetInHips(layout, TetherPose{
            .strapOutRad = out.strapOutRad,
            .strapTanRad = out.strapTanRad,
            .helmOutRad = out.helmOutRad,
            .helmTanRad = out.helmTanRad,
            .helmTwistRad = out.helmTwistRad,
        }, fit);
        std::array<float, 3> res{
            releaseInHips.translation[0] - hinged.translation[0],
            releaseInHips.translation[1] - hinged.translation[1],
            releaseInHips.translation[2] - hinged.translation[2],
        };
        if (IsFinite3(res)) {
            constexpr float kMaxResidualM = 0.16F;
            const float len = std::sqrt(res[0] * res[0] + res[1] * res[1] + res[2] * res[2]);
            if (len > kMaxResidualM && len > 1e-6F) {
                const float s = kMaxResidualM / len;
                res[0] *= s;
                res[1] *= s;
                res[2] *= s;
            }
            out.residualOffsetInHips = res;
        }
        return out;
    }

    void TetherPendulum::Reset(float restOutRad) noexcept
    {
        m_pose = {};
        m_pose.strapOutRad = std::isfinite(restOutRad) ? std::clamp(restOutRad, 0.0F, 1.2F) : 0.08726646F;
        m_strapOutVel = 0.0F;
        m_strapTanVel = 0.0F;
        m_helmOutVel = 0.0F;
        m_helmTanVel = 0.0F;
        m_helmTwistVel = 0.0F;
        m_fastVel = {};
        m_slowVel = {};
        m_fastYawVel = 0.0F;
        m_slowYawVel = 0.0F;
        m_filteredThighRear = 0.0F;
        m_filteredThighFwd = 0.0F;
        m_prevThighFwd = 0.0F;
        m_releaseDropStrapOutMax = 0.0F;
        m_releaseDropStrapTanMax = 0.0F;
        m_releaseDropOutMax = 0.0F;
        m_releaseDropTanMax = 0.0F;
        m_releaseDropTwistMax = 0.0F;
        m_releaseDropTimer = 0.0F;
        m_hasPrevPos = false;
        m_hasPrevYaw = false;
    }

    void TetherPendulum::SetDrivenStrap(float strapOutRad, float strapTanRad) noexcept
    {
        m_pose = {};
        m_pose.strapOutRad = std::isfinite(strapOutRad) ? std::clamp(strapOutRad, 0.0F, 1.10F) : 0.08726646F;
        m_pose.strapTanRad = std::isfinite(strapTanRad) ? std::clamp(strapTanRad, -1.05F, 1.55F) : 0.0F;
        m_strapOutVel = 0.0F;
        m_strapTanVel = 0.0F;
        m_helmOutVel = 0.0F;
        m_helmTanVel = 0.0F;
        m_helmTwistVel = 0.0F;
        m_releaseDropStrapOutMax = 0.0F;
        m_releaseDropStrapTanMax = 0.0F;
        m_releaseDropOutMax = 0.0F;
        m_releaseDropTanMax = 0.0F;
        m_releaseDropTwistMax = 0.0F;
        m_releaseDropTimer = 0.0F;
    }

    void TetherPendulum::BeginReleaseDrop(float initStrapOutRad,
                                          float initStrapTanRad,
                                          float initHelmOutRad,
                                          float initHelmTanRad,
                                          float initHelmTwistRad,
                                          const TetherVelocity* measuredVel) noexcept
    {
        m_pose = {};
        m_pose.strapOutRad = std::isfinite(initStrapOutRad) ? std::clamp(initStrapOutRad, 0.0F, 1.10F) : 0.19198622F;
        m_pose.strapTanRad = std::isfinite(initStrapTanRad) ? std::clamp(initStrapTanRad, -1.05F, 1.55F) : 0.0F;
        m_pose.helmOutRad = std::isfinite(initHelmOutRad) ? std::clamp(initHelmOutRad, -0.45F, 2.75F) : 0.0F;
        m_pose.helmTanRad = std::isfinite(initHelmTanRad) ? std::clamp(initHelmTanRad, -1.40F, 1.40F) : 0.0F;
        m_pose.helmTwistRad = std::isfinite(initHelmTwistRad) ? std::clamp(initHelmTwistRad, -1.55F, 1.55F) : 0.0F;

        const bool swungDrop = std::abs(m_pose.strapTanRad) > 0.25F || m_pose.helmOutRad > 0.30F;
        m_releaseDropStrapOutMax = swungDrop ? std::max(0.0F, m_pose.strapOutRad + 0.12F) : std::max(0.0F, m_pose.strapOutRad);
        m_releaseDropStrapTanMax = std::abs(m_pose.strapTanRad);
        m_releaseDropOutMax = swungDrop ? std::max(0.0F, m_pose.helmOutRad + 0.08F) : std::max(0.0F, m_pose.helmOutRad);
        m_releaseDropTanMax = std::abs(m_pose.helmTanRad);
        m_releaseDropTwistMax = std::abs(m_pose.helmTwistRad);
        m_releaseDropTimer = swungDrop ? 0.85F : 0.0F;

        if (measuredVel &&
            std::isfinite(measuredVel->strapOut) && std::isfinite(measuredVel->strapTan) &&
            std::isfinite(measuredVel->helmOut) && std::isfinite(measuredVel->helmTan) &&
            std::isfinite(measuredVel->helmTwist)) {
            // True C1 momentum inheritance from the live hand-carried arc at fly-through clip-on,
            // with gentle hitch-protection floors so a frame stall on F16 never freezes the drop
            // while never artificially accelerating a smooth handoff.
            m_strapOutVel = std::clamp(measuredVel->strapOut, -3.50F, 3.50F);
            m_strapTanVel = std::clamp(measuredVel->strapTan, -4.50F, 2.50F);
            m_helmOutVel = std::clamp(measuredVel->helmOut, -5.50F, 2.50F);
            m_helmTanVel = std::clamp(measuredVel->helmTan, -3.50F, 3.50F);
            m_helmTwistVel = std::clamp(measuredVel->helmTwist, -3.50F, 3.50F);
            if (swungDrop) {
                if (m_pose.helmOutRad > 0.45F) m_helmOutVel = std::min(m_helmOutVel, -1.80F);
                if (m_pose.strapTanRad > 0.30F) m_strapTanVel = std::min(m_strapTanVel, -1.30F);
                if (m_pose.helmTwistRad > 0.20F) m_helmTwistVel = std::min(m_helmTwistVel, -0.55F);
            }
        } else if (swungDrop) {
            // Authored Balanced Guided Catch fly-through velocity fallback (matched to F16 stow).
            m_strapOutVel = -0.28F;
            m_strapTanVel = std::abs(m_pose.strapTanRad) > 0.10F ? -std::copysign(2.85F, m_pose.strapTanRad) : 0.0F;
            m_helmOutVel = -3.70F;
            m_helmTanVel = 0.78F;
            m_helmTwistVel = std::abs(m_pose.helmTwistRad) > 0.10F ? -std::copysign(1.25F, m_pose.helmTwistRad) : 0.0F;
        } else {
            m_strapOutVel = 0.35F;
            m_strapTanVel = 0.0F;
            m_helmOutVel = 0.85F;
            m_helmTanVel = 0.0F;
            m_helmTwistVel = 0.0F;
        }
    }

    void TetherPendulum::BeginEmptyRelease(float initStrapOutRad, float initStrapTanRad) noexcept
    {
        m_pose = {};
        m_pose.strapOutRad = std::isfinite(initStrapOutRad) ? std::clamp(initStrapOutRad, 0.0F, 1.10F) : 0.08726646F;
        m_pose.strapTanRad = std::isfinite(initStrapTanRad) ? std::clamp(initStrapTanRad, -1.05F, 1.55F) : 0.0F;
        m_strapOutVel = 0.0F;
        m_strapTanVel = std::abs(m_pose.strapTanRad) > 0.25F ? -std::copysign(1.60F, m_pose.strapTanRad) : 0.0F;
        m_helmOutVel = 0.0F;
        m_helmTanVel = 0.0F;
        m_helmTwistVel = 0.0F;
        m_releaseDropStrapOutMax = std::max(0.0F, m_pose.strapOutRad);
        m_releaseDropStrapTanMax = std::abs(m_pose.strapTanRad);
        m_releaseDropOutMax = 0.0F;
        m_releaseDropTanMax = 0.0F;
        m_releaseDropTwistMax = 0.0F;
        m_releaseDropTimer = std::abs(m_pose.strapTanRad) > 0.20F ? 0.45F : 0.0F;
    }

    void TetherPendulum::KickReleaseImpulse(const TetherTuning& tuning) noexcept
    {
        const float g = std::isfinite(tuning.motionGain) ? std::clamp(tuning.motionGain, 0.20F, 4.00F) : 2.15F;
        const float scale = std::clamp(0.45F + 0.45F * g, 0.50F, 2.20F);
        m_strapOutVel += 0.55F * scale;
        m_strapTanVel -= 0.30F * scale;
        m_helmOutVel += 0.85F * scale;
        m_helmTanVel -= 0.45F * scale;
        m_helmTwistVel += 0.30F * scale;
    }

    void TetherPendulum::Step(float dt,
                              const std::array<float, 9>& anchorWorldRotation,
                              const std::array<float, 3>& pivotWorldPos,
                              float minOutRad,
                              bool loaded,
                              float thighRearward,
                              const TetherTuning& tuning,
                              float thighForward) noexcept
    {
        const float safeMinOut = std::isfinite(minOutRad) ? std::clamp(minOutRad, 0.0F, 0.85F) : 0.08726646F;
        const float safeThigh = std::isfinite(thighRearward) ? std::clamp(thighRearward, 0.0F, 0.75F) : 0.0F;
        const float safeThighFwd = std::isfinite(thighForward) ? std::clamp(thighForward, -0.75F, 0.75F) : 0.0F;
        if (!std::isfinite(dt) || dt <= 1e-5F || !IsFinite3(pivotWorldPos)) {
            m_pose.strapOutRad = std::max(m_pose.strapOutRad, safeMinOut);
            return;
        }
        dt = std::clamp(dt, 0.001F, 0.050F);

        const float gain = std::isfinite(tuning.motionGain) ? std::clamp(tuning.motionGain, 0.20F, 4.00F) : 2.15F;
        const float damp = std::isfinite(tuning.damping) ? std::clamp(tuning.damping, 0.15F, 1.00F) : 0.40F;
        const float omega2 = std::isfinite(tuning.stiffness) ? std::clamp(tuning.stiffness, 2.50F, 10.0F) : 4.10F;
        const float maxDeg = std::isfinite(tuning.maxSwingDeg) ? std::clamp(tuning.maxSwingDeg, 4.0F, 36.0F) : 17.5F;
        const float thighGain = std::isfinite(tuning.thighPush) ? std::clamp(tuning.thighPush, 0.00F, 0.70F) : 0.36F;
        const float strideSway = std::isfinite(tuning.strideSway) ? std::clamp(tuning.strideSway, 0.00F, 0.70F) : 0.28F;
        const float speedTrail = std::isfinite(tuning.speedTrail) ? std::clamp(tuning.speedTrail, 0.00F, 0.06F) : 0.026F;
        const float tauFastV = (std::isfinite(tuning.filterMs) ? std::clamp(tuning.filterMs, 20.0F, 140.0F) : 50.0F) * 0.001F;
        const float tauSlowV = tauFastV * 3.0F;

        // Anchor world basis columns: uOut = col 0, uTan = col 1, uUp = col 2.
        const std::array<float, 3> uOut{ anchorWorldRotation[0], anchorWorldRotation[3], anchorWorldRotation[6] };
        const std::array<float, 3> uTan{ anchorWorldRotation[1], anchorWorldRotation[4], anchorWorldRotation[7] };
        const std::array<float, 3> uUp{ anchorWorldRotation[2], anchorWorldRotation[5], anchorWorldRotation[8] };
        if (!IsFinite3(uOut) || !IsFinite3(uTan) || !IsFinite3(uUp)) return;

        // 1. Band-limited acceleration estimator: (fastVel - slowVel) / (tauSlow - tauFast).
        // Captures sustained start/stop/turn/jump accelerations cleanly while rejecting
        // high-frequency frame-to-frame bone/physics aliasing completely.
        std::array<float, 3> smoothAcc{};
        if (m_hasPrevPos) {
            const std::array<float, 3> dp{
                pivotWorldPos[0] - m_prevPos[0],
                pivotWorldPos[1] - m_prevPos[1],
                pivotWorldPos[2] - m_prevPos[2],
            };
            const float jump = std::sqrt(dp[0] * dp[0] + dp[1] * dp[1] + dp[2] * dp[2]);
            if (jump > 1.25F) {
                Reset(safeMinOut);
                m_prevPos = pivotWorldPos;
                m_hasPrevPos = true;
                return;
            }
            const float alphaFast = std::clamp(dt / (tauFastV + dt), 0.0F, 1.0F);
            const float alphaSlow = std::clamp(dt / (tauSlowV + dt), 0.0F, 1.0F);
            for (std::size_t i = 0; i < 3; ++i) {
                const float rawVel = std::clamp(dp[i] / dt, -18.0F, 18.0F);
                m_fastVel[i] += alphaFast * (rawVel - m_fastVel[i]);
                m_slowVel[i] += alphaSlow * (rawVel - m_slowVel[i]);
                smoothAcc[i] = std::clamp((m_fastVel[i] - m_slowVel[i]) / (tauSlowV - tauFastV), -16.0F, 16.0F);
            }
        }
        m_prevPos = pivotWorldPos;
        m_hasPrevPos = true;

        // 2. Band-limited belt yaw rate & angular acceleration -> smooth turn swing, zero mouse buzz.
        const float tauFastY = tauFastV * 1.10F;
        const float tauSlowY = tauSlowV * 1.10F;
        float smoothYawAcc = 0.0F;
        if (std::hypot(uOut[0], uOut[1]) > 0.25F) {
            const float yaw = std::atan2(uOut[1], uOut[0]);
            if (m_hasPrevYaw) {
                float dYaw = yaw - m_prevYaw;
                constexpr float kPi = std::numbers::pi_v<float>;
                if (dYaw > kPi) dYaw -= 2.0F * kPi;
                else if (dYaw < -kPi) dYaw += 2.0F * kPi;
                const float rawYawVel = std::clamp(dYaw / dt, -8.0F, 8.0F);
                const float alphaFast = std::clamp(dt / (tauFastY + dt), 0.0F, 1.0F);
                const float alphaSlow = std::clamp(dt / (tauSlowY + dt), 0.0F, 1.0F);
                m_fastYawVel += alphaFast * (rawYawVel - m_fastYawVel);
                m_slowYawVel += alphaSlow * (rawYawVel - m_slowYawVel);
                smoothYawAcc = std::clamp((m_fastYawVel - m_slowYawVel) / (tauSlowY - tauFastY), -22.0F, 22.0F);
            }
            m_prevYaw = yaw;
            m_hasPrevYaw = true;
        }

        // 3. Smooth right-thigh stride clearance (soft contact follow, no velocity spikes).
        const float alphaThigh = std::clamp(dt / (0.055F + dt), 0.0F, 1.0F);
        m_filteredThighRear += alphaThigh * (safeThigh - m_filteredThighRear);
        const float prevFwd = m_filteredThighFwd;
        m_filteredThighFwd += alphaThigh * (safeThighFwd - m_filteredThighFwd);
        const float thighFwdVel = std::clamp((m_filteredThighFwd - prevFwd) / dt, -5.0F, 5.0F);
        m_prevThighFwd = m_filteredThighFwd;
        const float dynamicFloor = safeMinOut + (loaded ? m_filteredThighRear * thighGain : m_filteredThighRear * thighGain * 0.45F);

        // 4. Project gravity and inertial forces into the belt anchor basis (with subtle idle deadzone).
        const float gOut = -uOut[2];
        const float gTan = -uTan[2];
        const float gDown = std::max(0.25F, uUp[2]);
        const float gravOut = std::atan2(gOut, gDown);
        const float gravTan = std::atan2(gTan, gDown);

        auto deadzone = [](float v, float dz) noexcept {
            const float av = std::abs(v);
            return av <= dz ? 0.0F : std::copysign(av - dz, v);
        };
        const float accOut = deadzone(smoothAcc[0] * uOut[0] + smoothAcc[1] * uOut[1] + smoothAcc[2] * uOut[2], 0.25F);
        const float accTan = deadzone(smoothAcc[0] * uTan[0] + smoothAcc[1] * uTan[1] + smoothAcc[2] * uTan[2], 0.25F);
        const float accUp = deadzone(smoothAcc[0] * uUp[0] + smoothAcc[1] * uUp[1] + smoothAcc[2] * uUp[2], 0.35F);

        // Subtle rearward trail lean + footstep-synchronized stride sway while walking/jogging/sprinting.
        const float speedTan = std::clamp(m_fastVel[0] * uTan[0] + m_fastVel[1] * uTan[1] + m_fastVel[2] * uTan[2], -7.0F, 7.0F);
        const float horizSpeed = std::hypot(m_fastVel[0], m_fastVel[1]);
        const float strideWeight = std::clamp((horizSpeed - 0.15F) / 1.2F, 0.0F, 1.0F);
        const float trailTan = -speedTan * speedTrail;
        const float strideTanOffset = -m_filteredThighFwd * strideSway * strideWeight;
        const float strideOutLift = std::abs(thighFwdVel) * strideSway * 0.14F * strideWeight;

        const float aCentrifugal = m_fastYawVel * m_fastYawVel * 0.18F;
        const float aTurnTan = deadzone(smoothYawAcc, 0.55F) * 0.18F;
        const float effectiveOutForce = (aCentrifugal - accOut) + accUp * 0.16F;
        const float effectiveTanForce = -(accTan + aTurnTan) - thighFwdVel * strideSway * 1.4F * strideWeight;

        // 5. Link 1 (belt webbing + carabiner) — taut, damped, inward-clamped at dynamicFloor,
        // with a real-1g gravity catch regime that smoothly blends back into normal locomotion tuning.
        const float maxStrapOut = dynamicFloor + (loaded ? maxDeg : maxDeg * 0.65F) * kDegToRad;
        const float maxStrapTan = (loaded ? maxDeg * 0.78F : maxDeg * 0.50F) * kDegToRad;
        const bool strapDropping = m_releaseDropTimer > 0.0F ||
            m_releaseDropStrapOutMax > maxStrapOut + 0.03F ||
            m_releaseDropStrapTanMax > maxStrapTan + 0.03F;
        const float dropBlend = strapDropping
            ? (m_releaseDropTimer > 0.0F ? std::clamp(m_releaseDropTimer / 0.18F, 0.0F, 1.0F) : 1.0F)
            : 0.0F;
        const float effMaxStrapOut = std::max(maxStrapOut, m_releaseDropStrapOutMax);
        const float effMaxStrapTan = std::max(maxStrapTan, m_releaseDropStrapTanMax);
        const float targetStrapOut = std::clamp(std::max(dynamicFloor + strideOutLift, gravOut), dynamicFloor, maxStrapOut);
        const float targetStrapTan = std::clamp(gravTan + trailTan * 0.55F + strideTanOffset * 0.50F, -maxStrapTan, maxStrapTan);

        const float baseOmega1 = loaded ? (omega2 * 1.42F) : (omega2 * 2.00F);
        const float baseZeta1 = loaded ? std::clamp(damp + 0.10F, 0.22F, 1.0F) : std::clamp(damp + 0.20F, 0.30F, 1.0F);
        // True 1g compound-pendulum drop frequencies (L_eff ~ 0.23 m -> sqrt(g/L_eff) ~ 6.5 rad/s)
        // with sin(theta) gravitational torque so large release angles never slingshot faster than 1g.
        const float dropOmega1 = loaded ? 6.70F : 11.50F;
        const float dropZeta1 = loaded ? 0.58F : 0.52F;
        const float omega1 = std::lerp(baseOmega1, dropOmega1, dropBlend);
        const float zeta1 = std::lerp(baseZeta1, dropZeta1, dropBlend);
        const float invLever1 = (loaded ? 1.55F : 2.10F) * gain;
        const float ddStrapOut = (omega1 * omega1) * std::sin(targetStrapOut - m_pose.strapOutRad)
                               - (2.0F * zeta1 * omega1) * m_strapOutVel
                               + effectiveOutForce * invLever1;
        const float ddStrapTan = (omega1 * omega1) * std::sin(targetStrapTan - m_pose.strapTanRad)
                               - (2.0F * zeta1 * omega1) * m_strapTanVel
                               + effectiveTanForce * invLever1;

        m_strapOutVel += ddStrapOut * dt;
        m_strapTanVel += ddStrapTan * dt;
        m_pose.strapOutRad += m_strapOutVel * dt;
        m_pose.strapTanRad += m_strapTanVel * dt;

        // Soft padded contact stop against the spacesuit (no ping-pong bounce).
        if (m_pose.strapOutRad < dynamicFloor) {
            m_pose.strapOutRad = dynamicFloor;
            if (m_strapOutVel < 0.0F) m_strapOutVel = 0.0F;
        } else if (m_pose.strapOutRad > effMaxStrapOut) {
            m_pose.strapOutRad = effMaxStrapOut;
            if (m_strapOutVel > 0.0F) m_strapOutVel = 0.0F;
        }
        if (m_pose.strapTanRad < -effMaxStrapTan) {
            m_pose.strapTanRad = -effMaxStrapTan;
            if (m_strapTanVel < 0.0F) m_strapTanVel = 0.0F;
        } else if (m_pose.strapTanRad > effMaxStrapTan) {
            m_pose.strapTanRad = effMaxStrapTan;
            if (m_strapTanVel > 0.0F) m_strapTanVel = 0.0F;
        }

        if (strapDropping) {
            m_releaseDropStrapOutMax = std::min(m_releaseDropStrapOutMax, std::max(maxStrapOut, m_pose.strapOutRad + 0.04F));
            m_releaseDropStrapTanMax = std::min(m_releaseDropStrapTanMax, std::max(maxStrapTan, std::abs(m_pose.strapTanRad) + 0.04F));
        } else {
            m_releaseDropStrapOutMax = 0.0F;
            m_releaseDropStrapTanMax = 0.0F;
        }

        // 6. Link 2 (helmet hanging on carabiner cradle) — weighty secondary swing + subtle swivel.
        if (!loaded) {
            m_pose.helmOutRad = 0.0F;
            m_pose.helmTanRad = 0.0F;
            m_pose.helmTwistRad = 0.0F;
            m_helmOutVel = 0.0F;
            m_helmTanVel = 0.0F;
            m_helmTwistVel = 0.0F;
            m_releaseDropOutMax = 0.0F;
            m_releaseDropTanMax = 0.0F;
            m_releaseDropTwistMax = 0.0F;
            m_releaseDropTimer = std::max(0.0F, m_releaseDropTimer - dt);
            return;
        }

        const float minHelmOut = -std::min(7.0F, maxDeg * 0.30F) * kDegToRad;
        const float maxHelmOut = (maxDeg * 0.85F) * kDegToRad;
        const float maxHelmTan = (maxDeg * 0.72F) * kDegToRad;
        const float maxHelmTwist = (maxDeg * 0.45F) * kDegToRad;

        const bool dropping = strapDropping ||
            m_releaseDropOutMax > maxHelmOut + 0.03F ||
            m_releaseDropTanMax > maxHelmTan + 0.03F ||
            m_releaseDropTwistMax > maxHelmTwist + 0.03F;
        const float helmDropBlend = dropping
            ? (m_releaseDropTimer > 0.0F ? std::clamp(m_releaseDropTimer / 0.18F, 0.0F, 1.0F) : 1.0F)
            : 0.0F;
        const float effMaxHelmOut = std::max(maxHelmOut, m_releaseDropOutMax);
        const float effMaxHelmTan = std::max(maxHelmTan, m_releaseDropTanMax);
        const float effMaxHelmTwist = std::max(maxHelmTwist, m_releaseDropTwistMax);

        const float targetHelmOut = std::clamp((gravOut - m_pose.strapOutRad) * 0.28F + strideOutLift * 0.65F, minHelmOut, maxHelmOut);
        const float targetHelmTan = std::clamp((gravTan - m_pose.strapTanRad) * 0.32F + trailTan * 0.70F + strideTanOffset * 0.65F, -maxHelmTan, maxHelmTan);

        // Physical 1g compound-pendulum gravity catch: sin(theta) torque at L_eff ~ 0.23 m carries
        // handoff momentum smoothly without a sudden gravity-whip spike, then settles with weight.
        const bool fallingDown = m_pose.helmOutRad > 0.05F && m_helmOutVel < 0.0F;
        const float dropZeta2 = fallingDown ? 0.46F : 0.68F;
        const float effOmega2 = std::lerp(omega2, 6.40F, helmDropBlend);
        const float zeta2 = std::lerp(damp, dropZeta2, helmDropBlend);
        const float invLever2 = 1.45F * gain;

        const float ddHelmOut = (effOmega2 * effOmega2) * std::sin(targetHelmOut - m_pose.helmOutRad)
                              - (2.0F * zeta2 * effOmega2) * m_helmOutVel
                              + effectiveOutForce * invLever2;
        const float ddHelmTan = (effOmega2 * effOmega2) * std::sin(targetHelmTan - m_pose.helmTanRad)
                              - (2.0F * zeta2 * effOmega2) * m_helmTanVel
                              + effectiveTanForce * invLever2
                              - (0.12F * helmDropBlend * ddStrapTan);

        const float omegaTwist = std::lerp(omega2 * 0.85F, 6.70F, helmDropBlend);
        const float zetaTwist = std::lerp(std::clamp(damp + 0.08F, 0.20F, 1.0F), 0.58F, helmDropBlend);
        const float ddTwist = -(omegaTwist * omegaTwist) * std::sin(m_pose.helmTwistRad)
                            - (2.0F * zetaTwist * omegaTwist) * m_helmTwistVel
                            - deadzone(smoothYawAcc, 0.65F) * 0.16F * gain
                            + effectiveTanForce * 0.32F * gain;

        m_helmOutVel += ddHelmOut * dt;
        m_helmTanVel += ddHelmTan * dt;
        m_helmTwistVel += ddTwist * dt;
        m_pose.helmOutRad += m_helmOutVel * dt;
        m_pose.helmTanRad += m_helmTanVel * dt;
        m_pose.helmTwistRad += m_helmTwistVel * dt;

        // Soft hip collision stop: absorb inward momentum gently against the padded suit.
        const float combinedFloor = dynamicFloor - 0.030F;
        const float minAllowedHelmOut = std::max(minHelmOut, (combinedFloor - m_pose.strapOutRad) / 0.65F);
        if (m_pose.helmOutRad < minAllowedHelmOut) {
            m_pose.helmOutRad = minAllowedHelmOut;
            if (m_helmOutVel < 0.0F) m_helmOutVel = dropping ? (-m_helmOutVel * 0.10F) : 0.0F;
        } else if (m_pose.helmOutRad > effMaxHelmOut) {
            m_pose.helmOutRad = effMaxHelmOut;
            if (m_helmOutVel > 0.0F) m_helmOutVel = 0.0F;
        }
        if (m_pose.helmTanRad < -effMaxHelmTan) {
            m_pose.helmTanRad = -effMaxHelmTan;
            if (m_helmTanVel < 0.0F) m_helmTanVel = 0.0F;
        } else if (m_pose.helmTanRad > effMaxHelmTan) {
            m_pose.helmTanRad = effMaxHelmTan;
            if (m_helmTanVel > 0.0F) m_helmTanVel = 0.0F;
        }
        if (m_pose.helmTwistRad < -effMaxHelmTwist) {
            m_pose.helmTwistRad = -effMaxHelmTwist;
            if (m_helmTwistVel < 0.0F) m_helmTwistVel = 0.0F;
        } else if (m_pose.helmTwistRad > effMaxHelmTwist) {
            m_pose.helmTwistRad = effMaxHelmTwist;
            if (m_helmTwistVel > 0.0F) m_helmTwistVel = 0.0F;
        }

        // Monotonically contract the release-drop envelope back down to the normal pendulum band.
        if (dropping) {
            m_releaseDropOutMax = std::min(m_releaseDropOutMax, std::max(maxHelmOut, m_pose.helmOutRad + 0.04F));
            m_releaseDropTanMax = std::min(m_releaseDropTanMax, std::max(maxHelmTan, std::abs(m_pose.helmTanRad) + 0.04F));
            m_releaseDropTwistMax = std::min(m_releaseDropTwistMax, std::max(maxHelmTwist, std::abs(m_pose.helmTwistRad) + 0.04F));
        } else {
            m_releaseDropOutMax = 0.0F;
            m_releaseDropTanMax = 0.0F;
            m_releaseDropTwistMax = 0.0F;
        }
        m_releaseDropTimer = std::max(0.0F, m_releaseDropTimer - dt);
    }
} // namespace SuitProtocol
