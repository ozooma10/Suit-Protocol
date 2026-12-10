#include "Core/BeltTether.h"
#include "Core/RuntimeHelmetFit.h"
#include "Core/StarfieldNif.h"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstring>
#include <numbers>
#include <optional>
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
        constexpr std::array<BindBoneRelHips, 14> kHipRegionBindBones{ {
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
            { "C_Waist",
              { 1.0F, 0.0F, 0.0F, 0.0F, 1.0F, 0.0F, 0.0F, 0.0F, 1.0F },
              { 0.0F, 0.0F, 0.006000F } },
        } };

        constexpr std::array<std::string_view, kBeltSkinBoneCount> kBeltSkinBoneNames{
            "C_Hips", "C_Spine", "C_Spine1", "C_Spine2", "C_Chest",
            "R_Butt", "L_Butt", "R_Thigh", "L_Thigh", "C_Waist"
        };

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

        std::optional<BeltSkinBone> MapBoneNameToBeltSkinBone(std::string_view name) noexcept
        {
            if (EqualNoCase(name, "C_Hips")) return BeltSkinBone::Hips;
            if (EqualNoCase(name, "C_Spine")) return BeltSkinBone::Spine;
            if (EqualNoCase(name, "C_Spine1")) return BeltSkinBone::Spine1;
            if (EqualNoCase(name, "C_Spine2")) return BeltSkinBone::Spine2;
            if (EqualNoCase(name, "C_Chest")) return BeltSkinBone::Chest;
            if (EqualNoCase(name, "R_Butt")) return BeltSkinBone::RButt;
            if (EqualNoCase(name, "L_Butt")) return BeltSkinBone::LButt;
            if (EqualNoCase(name, "R_Thigh") || EqualNoCase(name, "R_Thigh_Twist") || EqualNoCase(name, "R_Thigh_Twist1")) {
                return BeltSkinBone::RThigh;
            }
            if (EqualNoCase(name, "L_Thigh") || EqualNoCase(name, "L_Thigh_Twist") || EqualNoCase(name, "L_Thigh_Twist1")) {
                return BeltSkinBone::LThigh;
            }
            if (EqualNoCase(name, "C_Waist")) return BeltSkinBone::Waist;
            return std::nullopt;
        }

        constexpr std::array<float, 9> Mul3(const std::array<float, 9>& a, const std::array<float, 9>& b) noexcept
        {
            std::array<float, 9> out{};
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) {
                    out[r * 3 + c] = a[r * 3 + 0] * b[0 * 3 + c] + a[r * 3 + 1] * b[1 * 3 + c] + a[r * 3 + 2] * b[2 * 3 + c];
                }
            }
            return out;
        }

        constexpr std::array<float, 9> Transpose3(const std::array<float, 9>& m) noexcept
        {
            return { m[0], m[3], m[6], m[1], m[4], m[7], m[2], m[5], m[8] };
        }

        constexpr std::array<float, 3> MulVec3(const std::array<float, 9>& m, const std::array<float, 3>& v) noexcept
        {
            return {
                m[0] * v[0] + m[1] * v[1] + m[2] * v[2],
                m[3] * v[0] + m[4] * v[1] + m[5] * v[2],
                m[6] * v[0] + m[7] * v[1] + m[8] * v[2],
            };
        }

        struct BindBoneInHips
        {
            std::array<float, 9> rTransposed{};
            std::array<float, 3> t{};
            bool valid{};
        };

        // Compile-time O(1) bind-transform table indexed directly by BeltSkinBone:
        // eliminates per-frame string scanning and kHipsFromActor multiplication in EvaluateLiveBeltAnchorInHips.
        consteval std::array<BindBoneInHips, kBeltSkinBoneCount> MakeBeltSkinBindInHips() noexcept
        {
            std::array<BindBoneInHips, kBeltSkinBoneCount> table{};
            for (std::size_t i = 0; i < kBeltSkinBoneCount; ++i) {
                const auto target = kBeltSkinBoneNames[i];
                for (const auto& b : kHipRegionBindBones) {
                    if (b.name == target) {
                        const auto rB = Mul3(kHipsFromActor, b.r);
                        table[i] = { Transpose3(rB), MulVec3(kHipsFromActor, b.t), true };
                        break;
                    }
                }
            }
            return table;
        }

        constexpr std::array<BindBoneInHips, kBeltSkinBoneCount> kBeltSkinBindInHips = MakeBeltSkinBindInHips();

        float Dot3(const std::array<float, 3>& a, const std::array<float, 3>& b) noexcept
        {
            return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
        }

        std::array<float, 3> Cross3(const std::array<float, 3>& a, const std::array<float, 3>& b) noexcept
        {
            return {
                a[1] * b[2] - a[2] * b[1],
                a[2] * b[0] - a[0] * b[2],
                a[0] * b[1] - a[1] * b[0],
            };
        }

        std::optional<std::array<float, 3>> Normalize3(const std::array<float, 3>& v) noexcept
        {
            const float lenSq = Dot3(v, v);
            if (!std::isfinite(lenSq) || lenSq <= 1e-10F) return std::nullopt;
            const float inv = 1.0F / std::sqrt(lenSq);
            return std::array<float, 3>{ v[0] * inv, v[1] * inv, v[2] * inv };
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

        bool IsFinite9(const std::array<float, 9>& m) noexcept
        {
            for (float v : m) {
                if (!std::isfinite(v)) return false;
            }
            return true;
        }

        float HalfToFloat(std::uint16_t h) noexcept
        {
            const bool neg = (h & 0x8000U) != 0U;
            const std::uint32_t exp = (h >> 10U) & 0x1FU;
            const std::uint32_t mant = h & 0x03FFU;
            if (exp == 31U) return 0.0F; // Reject Inf/NaN fail-closed.
            float val = 0.0F;
            if (exp == 0U) {
                if (mant == 0U) return 0.0F;
                val = std::ldexp(static_cast<float>(mant), -24);
            } else {
                val = std::ldexp(static_cast<float>(1024U + mant), static_cast<int>(exp) - 25);
            }
            return neg ? -val : val;
        }

        std::array<float, kBeltSkinBoneCount> NormalizeSkinWeights(
            const std::array<float, kBeltSkinBoneCount>& raw,
            float minKeep = 0.005F) noexcept
        {
            std::array<float, kBeltSkinBoneCount> out{};
            float sum = 0.0F;
            for (std::size_t i = 0; i < kBeltSkinBoneCount; ++i) {
                if (std::isfinite(raw[i]) && raw[i] > 0.0F) {
                    out[i] = raw[i];
                    sum += raw[i];
                }
            }
            if (sum <= 1e-5F) {
                out[0] = 1.0F;
                return out;
            }
            float keptSum = 0.0F;
            for (std::size_t i = 0; i < kBeltSkinBoneCount; ++i) {
                out[i] /= sum;
                if (out[i] < minKeep) out[i] = 0.0F;
                else keptSum += out[i];
            }
            if (keptSum <= 1e-5F) {
                out.fill(0.0F);
                out[0] = 1.0F;
                return out;
            }
            for (float& w : out) w /= keptSum;
            return out;
        }

        struct RayTriHit
        {
            float t{};
            float u{};
            float v{};
        };

        // Horizontal outward Möller-Trumbore ray-triangle hit from (0, 0, zOrigin) along (dx, dy, 0).
        // Returns hit radius in [0.075, 0.360] m plus barycentric (u, v), or t == 0.0F on miss.
        RayTriHit HorizontalRayTriangleHit(const std::array<float, 3>& v0,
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
            if (std::abs(det) < 1e-8F) return {};
            const float invDet = 1.0F / det;

            const float sx = -v0[0], sy = -v0[1], sz = zOrigin - v0[2];
            const float u = (sx * hx + sy * hy + sz * hz) * invDet;
            if (u < -1e-4F || u > 1.0001F) return {};

            const float qx = sy * e1z - sz * e1y;
            const float qy = sz * e1x - sx * e1z;
            const float qz = sx * e1y - sy * e1x;
            const float v = (dx * qx + dy * qy) * invDet;
            if (v < -1e-4F || u + v > 1.0001F) return {};

            const float t = (e2x * qx + e2y * qy + e2z * qz) * invDet;
            if (!std::isfinite(t) || t < 0.075F || t > 0.360F) return {};
            const float cu = std::clamp(u, 0.0F, 1.0F);
            const float cv = std::clamp(v, 0.0F, 1.0F - cu);
            return { t, cu, cv };
        }

        // Build candidate Starfield chargen morph.dat paths for a worn spacesuit NIF path.
        // Matches Starfield's meshes/morphs/clothes/<suitdir>/<suitdir>_<sex>/chargen/<stem>/morph.dat
        // layout (including _01/_02 variant dirs, short stems, and single-mesh chargen/morph.dat).
        std::vector<std::string> BuildMorphDatCandidates(std::string_view nifRel)
        {
            std::string norm;
            norm.reserve(nifRel.size());
            for (char ch : nifRel) {
                norm.push_back(ch == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
            }
            if (norm.starts_with("meshes/")) norm.erase(0, 7);
            if (!norm.ends_with(".nif") || norm.size() <= 4) return {};
            norm.resize(norm.size() - 4);

            std::vector<std::string_view> segs;
            std::size_t pos = 0;
            while (pos < norm.size()) {
                const auto slash = norm.find('/', pos);
                if (slash == std::string::npos) {
                    segs.push_back(std::string_view{ norm }.substr(pos));
                    break;
                }
                if (slash > pos) segs.push_back(std::string_view{ norm }.substr(pos, slash - pos));
                pos = slash + 1;
            }
            if (segs.size() < 2) return {};

            const std::string stem{ segs.back() };
            std::string parent;
            for (std::size_t i = 0; i + 1 < segs.size(); ++i) {
                if (i > 0) parent.push_back('/');
                parent += segs[i];
            }

            std::vector<std::string> cands;
            auto pushUnique = [&](std::string path) {
                if (std::ranges::find(cands, path) == cands.end()) cands.push_back(std::move(path));
            };

            if (segs.size() < 3) {
                pushUnique("meshes/morphs/" + parent + "/" + stem + "/chargen/morph.dat");
                return cands;
            }

            const std::string suitDir{ segs[segs.size() - 2] };
            std::string sex;
            if (stem.ends_with("_f")) sex = "_f";
            else if (stem.ends_with("_m")) sex = "_m";

            std::vector<std::string> sexDirs;
            auto addSexDir = [&](std::string dir) {
                if (std::ranges::find(sexDirs, dir) == sexDirs.end()) sexDirs.push_back(std::move(dir));
            };
            if (!sex.empty()) addSexDir(suitDir + sex);
            else {
                addSexDir(suitDir + "_m");
                addSexDir(suitDir + "_f");
            }

            // Strip trailing numeric suffix like _01 / _02 from suitDir.
            std::string baseDir = suitDir;
            if (const auto us = suitDir.rfind('_'); us != std::string::npos && us + 1 < suitDir.size()) {
                bool allDigits = true;
                for (std::size_t i = us + 1; i < suitDir.size(); ++i) {
                    if (!std::isdigit(static_cast<unsigned char>(suitDir[i]))) {
                        allDigits = false;
                        break;
                    }
                }
                if (allDigits) baseDir = suitDir.substr(0, us);
            }
            if (baseDir != suitDir) {
                if (!sex.empty()) addSexDir(baseDir + sex);
                else {
                    addSexDir(baseDir + "_m");
                    addSexDir(baseDir + "_f");
                }
            }

            std::vector<std::string> stems;
            auto addStem = [&](std::string s) {
                if (!s.empty() && std::ranges::find(stems, s) == stems.end()) stems.push_back(std::move(s));
            };
            addStem(stem);
            if (stem.starts_with(suitDir + "_")) addStem(stem.substr(suitDir.size() + 1));
            if (baseDir != suitDir && stem.starts_with(baseDir + "_")) addStem(stem.substr(baseDir.size() + 1));
            if (stem.starts_with("spacesuit_")) addStem(stem.substr(10));
            if (const auto us = stem.find('_'); us != std::string::npos && us + 1 < stem.size()) {
                addStem(stem.substr(us + 1));
            }

            for (const auto& sd : sexDirs) {
                for (const auto& st : stems) {
                    pushUnique("meshes/morphs/" + parent + "/" + sd + "/chargen/" + st + "/morph.dat");
                }
                pushUnique("meshes/morphs/" + parent + "/" + sd + "/chargen/morph.dat");
            }
            return cands;
        }

        struct SuitBoneSlot
        {
            bool isArm{};
            bool hasBind{};
            std::optional<BeltSkinBone> skinBone{};
            std::array<float, 9> r{};
            std::array<float, 3> t{};
        };

        // Probe Starfield MDAT morph.dat for a spacesuit part that contributed belt vertices,
        // transforming mesh-local binary16 morph deltas through each vertex's skin rotation into
        // actor-root radial displacements for Overweight, Thin, and Strong.
        void TryMeasurePartBeltMorphs(std::string_view nifRel,
                                      std::uint32_t vertCount,
                                      const std::vector<SuitBoneSlot>& slots,
                                      std::span<const std::uint8_t> rawWeights,
                                      std::uint32_t weightsPerVertex,
                                      const std::vector<std::array<float, 3>>& skinnedPos,
                                      std::vector<std::uint32_t>& beltVertIndices,
                                      const Grip::MeshBytesLoader& loadResource,
                                      std::vector<float>& heavySamples,
                                      std::vector<float>& muscularSamples,
                                      std::vector<float>& thinSamples)
        {
            if (beltVertIndices.empty() || !loadResource) return;
            std::ranges::sort(beltVertIndices);
            beltVertIndices.erase(std::unique(beltVertIndices.begin(), beltVertIndices.end()), beltVertIndices.end());

            const auto candidates = BuildMorphDatCandidates(nifRel);
            for (const auto& cand : candidates) {
                const auto bytes = loadResource(cand);
                if (bytes.size() < 24 || std::memcmp(bytes.data(), "MDAT", 4) != 0) continue;

                std::size_t off = 4;
                auto readU32 = [&](std::uint32_t& dst) noexcept -> bool {
                    if (off + 4 > bytes.size()) return false;
                    std::memcpy(&dst, bytes.data() + off, 4);
                    off += 4;
                    return true;
                };

                std::uint32_t nAxis = 0, nVerts = 0, nShapes = 0;
                if (!readU32(nAxis) || !readU32(nVerts) || !readU32(nShapes)) continue;
                if (nAxis != 3U || nVerts != vertCount || nShapes == 0U || nShapes > 128U) continue;

                int idxHeavy = -1, idxThin = -1, idxMuscular = -1;
                bool namesOk = true;
                for (std::uint32_t s = 0; s < nShapes; ++s) {
                    std::uint32_t len = 0;
                    if (!readU32(len) || len > 256U || off + len > bytes.size()) {
                        namesOk = false;
                        break;
                    }
                    const std::string_view name{ reinterpret_cast<const char*>(bytes.data() + off), len };
                    off += len;
                    if (EqualNoCase(name, "Overweight") || EqualNoCase(name, "Heavy") || EqualNoCase(name, "Fat")) {
                        idxHeavy = static_cast<int>(s);
                    } else if (EqualNoCase(name, "Thin")) {
                        idxThin = static_cast<int>(s);
                    } else if (EqualNoCase(name, "Strong") || EqualNoCase(name, "Muscular")) {
                        idxMuscular = static_cast<int>(s);
                    }
                }
                if (!namesOk || (idxHeavy < 0 && idxThin < 0 && idxMuscular < 0)) continue;

                std::uint32_t numOffsets = 0, numVKeys = 0;
                if (!readU32(numOffsets) || !readU32(numVKeys) || numVKeys != nVerts) continue;
                const std::uint64_t offBytes = static_cast<std::uint64_t>(numOffsets) * 16ULL;
                const std::uint64_t vkBytes = static_cast<std::uint64_t>(numVKeys) * 20ULL;
                if (offBytes + vkBytes > bytes.size() - off) continue;

                const std::size_t offBase = off;
                const std::size_t vkBase = off + static_cast<std::size_t>(offBytes);
                const auto* wPtr = rawWeights.data();

                auto sampleShape = [&](std::uint32_t vOffsetIdx,
                                       const std::array<std::uint32_t, 4>& mask,
                                       int shapeIdx,
                                       const std::array<float, 9>& rVert,
                                       float ux,
                                       float uy,
                                       std::vector<float>& dst) {
                    if (shapeIdx < 0) return;
                    const int word = shapeIdx >> 5;
                    const int bit = shapeIdx & 31;
                    if ((mask[word] & (1U << bit)) == 0U) {
                        dst.push_back(0.0F);
                        return;
                    }
                    std::uint32_t rank = 0;
                    for (int w = 0; w < word; ++w) rank += static_cast<std::uint32_t>(std::popcount(mask[w]));
                    if (bit > 0) rank += static_cast<std::uint32_t>(std::popcount(mask[word] & ((1U << bit) - 1U)));
                    const std::uint64_t slot = static_cast<std::uint64_t>(vOffsetIdx) + rank;
                    if (slot >= numOffsets) return;

                    std::uint16_t rawHalf[3]{};
                    std::memcpy(rawHalf, bytes.data() + offBase + static_cast<std::size_t>(slot) * 16U, 6);
                    const std::array<float, 3> deltaMesh{
                        HalfToFloat(rawHalf[0]),
                        HalfToFloat(rawHalf[1]),
                        HalfToFloat(rawHalf[2]),
                    };
                    const auto deltaActor = MulVec3(rVert, deltaMesh);
                    const float dr = deltaActor[0] * ux + deltaActor[1] * uy;
                    if (std::isfinite(dr) && std::abs(dr) < 0.12F) dst.push_back(dr);
                };

                for (std::uint32_t vi : beltVertIndices) {
                    if (vi >= vertCount) continue;
                    const auto& pos = skinnedPos[vi];
                    const float rad = std::hypot(pos[0], pos[1]);
                    if (rad < 0.05F) continue;
                    const float ux = pos[0] / rad;
                    const float uy = pos[1] / rad;

                    std::array<float, 9> rVert{};
                    std::uint32_t hipW = 0;
                    const std::size_t base = static_cast<std::size_t>(vi) * weightsPerVertex * 4U;
                    for (std::uint32_t k = 0; k < weightsPerVertex; ++k) {
                        std::uint16_t pair[2]{};
                        std::memcpy(pair, wPtr + base + static_cast<std::size_t>(k) * 4U, 4);
                        const std::uint16_t bi = pair[0];
                        const std::uint16_t wt = pair[1];
                        if (wt == 0 || bi >= slots.size() || !slots[bi].hasBind) continue;
                        const float wf = static_cast<float>(wt);
                        for (std::size_t m = 0; m < 9; ++m) rVert[m] += slots[bi].r[m] * wf;
                        hipW += wt;
                    }
                    if (hipW == 0) continue;
                    const float invW = 1.0F / static_cast<float>(hipW);
                    for (float& m : rVert) m *= invW;

                    std::uint32_t vOffsetIdx = 0;
                    std::array<std::uint32_t, 4> mask{};
                    const std::size_t vkPos = vkBase + static_cast<std::size_t>(vi) * 20U;
                    std::memcpy(&vOffsetIdx, bytes.data() + vkPos, 4);
                    std::memcpy(mask.data(), bytes.data() + vkPos + 4, 16);

                    sampleShape(vOffsetIdx, mask, idxHeavy, rVert, ux, uy, heavySamples);
                    sampleShape(vOffsetIdx, mask, idxMuscular, rVert, ux, uy, muscularSamples);
                    sampleShape(vOffsetIdx, mask, idxThin, rVert, ux, uy, thinSamples);
                }
                return;
            }
        }
    } // namespace

    std::string_view BeltSkinBoneName(BeltSkinBone bone) noexcept
    {
        const auto idx = static_cast<std::size_t>(bone);
        return idx < kBeltSkinBoneCount ? kBeltSkinBoneNames[idx] : std::string_view{};
    }

    bool IsHipRegionBoneName(std::string_view boneName) noexcept
    {
        return FindBindBone(boneName) != nullptr;
    }

    bool IsLikelyNonWaistSuitMesh(std::string_view normalizedNifPath) noexcept
    {
        if (normalizedNifPath.empty()) return true;
        // Inspect only the filename stem (after the last '/' or '\\') so folder names like
        // "clothes/nightwatch_suit/torso_m.nif" are never falsely skipped.
        const auto slash = normalizedNifPath.find_last_of("/\\");
        const std::string_view stem = slash == std::string_view::npos
            ? normalizedNifPath
            : normalizedNifPath.substr(slash + 1);
        constexpr std::array<std::string_view, 21> kSkipTokens{
            "_1st", "1stperson", "sleeve", "glove", "chronowatch", "_watch",
            "_patch", "patch_", "skillpatch", "decal", "badge", "_collar", "collard",
            "visor", "helmet", "backpack", "jetpack", "boostpack",
            "flightcap", "insignia", "facelight"
        };
        for (const auto tok : kSkipTokens) {
            if (ContainsNoCase(stem, tok)) return true;
        }
        return false;
    }

    std::vector<std::string> BuildSuitMorphDatCandidates(std::string_view nifRel)
    {
        return BuildMorphDatCandidates(nifRel);
    }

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
        std::array<std::array<float, 3>, kBeltRayCount> beltRayNormal{};
        std::array<bool, kBeltRayCount> beltRayHasNormal{};
        std::array<std::array<float, kBeltSkinBoneCount>, kBeltRayCount> beltRaySkinW{};

        std::vector<float> beltFallbackR;
        std::array<float, kBeltSkinBoneCount> beltFallbackSkinSum{};
        std::vector<float> upperHipFallbackR;
        std::vector<float> lowerHipFallbackR;
        std::vector<float> heavyMorphSamples;
        std::vector<float> muscularMorphSamples;
        std::vector<float> thinMorphSamples;
        std::vector<std::array<float, 3>> skinnedPos;
        std::vector<std::int32_t> vertBeltSkinIdx;
        std::vector<std::array<float, kBeltSkinBoneCount>> beltSkinPool;
        std::vector<std::uint8_t> vertValid;
        std::vector<std::uint32_t> partBeltVerts;
        std::uint32_t remainingVerts = Grip::Detail::kMaxFitVertices;

        for (const auto& nifRel : wornSuitNifs) {
            if (nifRel.empty()) continue;
            const std::string query = nifRel.starts_with("meshes/") ? nifRel : ("meshes/" + nifRel);
            const auto nifBytes = loadResource(query);
            if (nifBytes.empty()) continue;

            const auto parts = Grip::ParseWornNifGeometry(nifBytes);
            for (const auto& part : parts) {
                if (part.lod0MeshPath.empty() || part.bones.empty()) continue;

                std::vector<SuitBoneSlot> slots(part.bones.size());
                bool anyHipBone = false;
                for (std::size_t b = 0; b < part.bones.size(); ++b) {
                    const auto& bone = part.bones[b];
                    slots[b].isArm = IsArmBoneName(bone.boneName);
                    slots[b].skinBone = MapBoneNameToBeltSkinBone(bone.boneName);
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
                vertBeltSkinIdx.assign(header->count, -1);
                beltSkinPool.clear();
                vertValid.assign(header->count, 0U);
                partBeltVerts.clear();

                // Lazily decode normalized BeltSkinBone weights only for vertices near the belt band
                // (~1% of mesh verts), avoiding a ~1.3 MB per-part dense allocation on dense suits.
                auto computeVertSkin = [&](std::uint32_t vi) -> std::array<float, kBeltSkinBoneCount> {
                    std::array<float, kBeltSkinBoneCount> vSkin{};
                    std::uint32_t hipW = 0;
                    const std::size_t base = static_cast<std::size_t>(vi) * header->weightsPerVertex * 4U;
                    for (std::uint32_t k = 0; k < header->weightsPerVertex; ++k) {
                        std::uint16_t pair[2]{};
                        std::memcpy(pair, wPtr + base + static_cast<std::size_t>(k) * 4U, 4);
                        const std::uint16_t bi = pair[0];
                        const std::uint16_t wt = pair[1];
                        if (wt == 0 || bi >= slots.size() || !slots[bi].hasBind) continue;
                        hipW += wt;
                        if (slots[bi].skinBone) {
                            vSkin[static_cast<std::size_t>(*slots[bi].skinBone)] += static_cast<float>(wt);
                        }
                    }
                    if (hipW > 0) {
                        const float invW = 1.0F / static_cast<float>(hipW);
                        for (float& w : vSkin) w *= invW;
                    }
                    return vSkin;
                };
                auto getOrComputeVertSkin = [&](std::uint32_t vi) -> const std::array<float, kBeltSkinBoneCount>& {
                    std::int32_t idx = vertBeltSkinIdx[vi];
                    if (idx < 0) {
                        idx = static_cast<std::int32_t>(beltSkinPool.size());
                        beltSkinPool.push_back(computeVertSkin(vi));
                        vertBeltSkinIdx[vi] = idx;
                    }
                    return beltSkinPool[static_cast<std::size_t>(idx)];
                };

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
                        if (dot >= kCosNarrowWedge) {
                            beltFallbackR.push_back(rad);
                            const auto& vSkin = getOrComputeVertSkin(i);
                            for (std::size_t b = 0; b < kBeltSkinBoneCount; ++b) beltFallbackSkinSum[b] += vSkin[b];
                            partBeltVerts.push_back(i);
                        }
                    } else if (dot >= kCosHipWedge) {
                        if (az >= -0.140F && az < -0.005F) upperHipFallbackR.push_back(rad);
                        else if (az < -0.140F) lowerHipFallbackR.push_back(rad);
                    }
                }

                // Cast horizontal outward rays against valid hip/waist triangles using 3-band Z culling
                // (skipping dead Z gaps between belt, upper-hip, and lower-hip ray banks).
                bool partHitBeltRay = false;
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
                    const bool inBeltBand = zMax >= 0.024F && zMin <= 0.038F;
                    const bool inUpperBand = zMax >= -0.115F && zMin <= -0.025F;
                    const bool inLowerBand = zMax >= -0.235F && zMin <= -0.155F;
                    if (!inBeltBand && !inUpperBand && !inLowerBand) continue;

                    const float xMax = std::max({ v0[0], v1[0], v2[0] });
                    const float yMin = std::min({ v0[1], v1[1], v2[1] });
                    if (xMax < 0.02F || yMin > 0.02F) continue;

                    if (inBeltBand) {
                        for (std::size_t ri = 0; ri < kBeltRayCount; ++ri) {
                            const auto& ray = rays[ri];
                            if (ray.z < zMin || ray.z > zMax) continue;
                            const auto hit = HorizontalRayTriangleHit(v0, v1, v2, ray.z, ray.dx, ray.dy);
                            if (hit.t > maxRayHit[ri]) {
                                maxRayHit[ri] = hit.t;
                                partHitBeltRay = true;
                                const float w0 = 1.0F - hit.u - hit.v;
                                const auto sw0 = getOrComputeVertSkin(tri[0]);
                                const auto sw1 = getOrComputeVertSkin(tri[1]);
                                const auto sw2 = getOrComputeVertSkin(tri[2]);
                                for (std::size_t b = 0; b < kBeltSkinBoneCount; ++b) {
                                    beltRaySkinW[ri][b] = w0 * sw0[b] + hit.u * sw1[b] + hit.v * sw2[b];
                                }
                                const std::array<float, 3> e1{ v1[0] - v0[0], v1[1] - v0[1], v1[2] - v0[2] };
                                const std::array<float, 3> e2{ v2[0] - v0[0], v2[1] - v0[1], v2[2] - v0[2] };
                                if (auto n = Normalize3(Cross3(e1, e2))) {
                                    if ((*n)[0] * ray.dx + (*n)[1] * ray.dy < 0.0F) {
                                        (*n)[0] = -(*n)[0];
                                        (*n)[1] = -(*n)[1];
                                        (*n)[2] = -(*n)[2];
                                    }
                                    beltRayNormal[ri] = *n;
                                    beltRayHasNormal[ri] = true;
                                } else {
                                    beltRayHasNormal[ri] = false;
                                }
                                partBeltVerts.push_back(tri[0]);
                                partBeltVerts.push_back(tri[1]);
                                partBeltVerts.push_back(tri[2]);
                            }
                        }
                    }
                    if (inUpperBand) {
                        for (std::size_t ri = kBeltRayCount; ri < kBeltRayCount + kUpperHipRayCount; ++ri) {
                            const auto& ray = rays[ri];
                            if (ray.z < zMin || ray.z > zMax) continue;
                            const auto hit = HorizontalRayTriangleHit(v0, v1, v2, ray.z, ray.dx, ray.dy);
                            if (hit.t > maxRayHit[ri]) maxRayHit[ri] = hit.t;
                        }
                    }
                    if (inLowerBand) {
                        for (std::size_t ri = kBeltRayCount + kUpperHipRayCount; ri < kTotalRays; ++ri) {
                            const auto& ray = rays[ri];
                            if (ray.z < zMin || ray.z > zMax) continue;
                            const auto hit = HorizontalRayTriangleHit(v0, v1, v2, ray.z, ray.dx, ray.dy);
                            if (hit.t > maxRayHit[ri]) maxRayHit[ri] = hit.t;
                        }
                    }
                }

                const bool alreadyHaveMorphs = heavyMorphSamples.size() >= 8 ||
                    muscularMorphSamples.size() >= 8 || thinMorphSamples.size() >= 8;
                if (!partBeltVerts.empty() && (partHitBeltRay || !alreadyHaveMorphs)) {
                    TryMeasurePartBeltMorphs(nifRel, header->count, slots, rawWeights, header->weightsPerVertex,
                        skinnedPos, partBeltVerts, loadResource, heavyMorphSamples, muscularMorphSamples, thinMorphSamples);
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
            // 40th percentile rejects single-column protruding belt loops (e.g. Constellation at -59 deg)
            // while also rejecting recessed seam gaps on 1-4 rays.
            result.beltRadius = std::clamp(Percentile(beltHits, 0.40), 0.085F, 0.285F);
            result.measured = true;

            // Average outward belt surface normal across rays hitting the main belt face
            // (skipping edge-on side cheeks of belt loops where dot(n, rayDir) < 0.70).
            std::array<float, 3> nSum{};
            int nCount = 0;
            std::array<float, kBeltSkinBoneCount> nearSkinSum{};
            int nearSkinCount = 0;
            std::array<float, kBeltSkinBoneCount> allSkinSum{};
            int allSkinCount = 0;
            for (std::size_t ri = 0; ri < kBeltRayCount; ++ri) {
                if (maxRayHit[ri] <= 0.0F) continue;
                const bool nearBelt = std::abs(maxRayHit[ri] - result.beltRadius) <= 0.012F;
                for (std::size_t b = 0; b < kBeltSkinBoneCount; ++b) {
                    allSkinSum[b] += beltRaySkinW[ri][b];
                    if (nearBelt) nearSkinSum[b] += beltRaySkinW[ri][b];
                }
                ++allSkinCount;
                if (nearBelt) ++nearSkinCount;

                if (beltRayHasNormal[ri]) {
                    const auto& n = beltRayNormal[ri];
                    const float facing = n[0] * rays[ri].dx + n[1] * rays[ri].dy;
                    if (facing >= 0.70F) {
                        nSum[0] += n[0];
                        nSum[1] += n[1];
                        nSum[2] += n[2];
                        ++nCount;
                    }
                }
            }
            if (nCount >= 3) {
                if (const auto nAvg = Normalize3(nSum)) {
                    const float rawAz = std::atan2((*nAvg)[1], (*nAvg)[0]);
                    const float rawPitch = std::asin(std::clamp((*nAvg)[2], -0.99F, 0.99F));
                    if (std::isfinite(rawAz)) {
                        result.beltNormalAzRad = std::clamp(rawAz, -73.0F * kDegToRad, -43.0F * kDegToRad);
                    }
                    if (std::isfinite(rawPitch)) {
                        result.beltNormalPitchRad = std::clamp(rawPitch, -18.0F * kDegToRad, 18.0F * kDegToRad);
                    }
                }
            }
            if (nearSkinCount >= 2) result.beltSkinWeights = NormalizeSkinWeights(nearSkinSum);
            else if (allSkinCount >= 1) result.beltSkinWeights = NormalizeSkinWeights(allSkinSum);
        } else if (beltFallbackR.size() >= 6) {
            result.beltRadius = std::clamp(Percentile(beltFallbackR, 0.45), 0.085F, 0.285F);
            result.beltSkinWeights = NormalizeSkinWeights(beltFallbackSkinSum);
            result.measured = true;
        }

        if (heavyMorphSamples.size() >= 4 || muscularMorphSamples.size() >= 4 || thinMorphSamples.size() >= 4) {
            result.morphHeavyDelta = heavyMorphSamples.size() >= 4
                ? std::clamp(Percentile(heavyMorphSamples, 0.50), -0.025F, 0.065F)
                : 0.0F;
            result.morphMuscularDelta = muscularMorphSamples.size() >= 4
                ? std::clamp(Percentile(muscularMorphSamples, 0.50), -0.020F, 0.040F)
                : 0.0F;
            result.morphThinDelta = thinMorphSamples.size() >= 4
                ? std::clamp(Percentile(thinMorphSamples, 0.50), -0.025F, 0.025F)
                : 0.0F;
            result.morphMeasured = true;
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
        const float extra = base.morphMeasured
            ? std::clamp(heavy * base.morphHeavyDelta + muscular * base.morphMuscularDelta + thin * base.morphThinDelta,
                         -0.025F, 0.065F)
            : std::clamp(0.016F * heavy + 0.004F * muscular - 0.005F * thin, -0.006F, 0.022F);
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
        const std::array<float, 3> uPosOut{ std::cos(azRad), std::sin(azRad), 0.0F };

        // Align the belt clip's seating orientation to the measured outward belt surface normal
        // (elliptical waists typically face -60..-73 deg at the -55 deg station) while keeping the
        // anchor position stationed at azimuth -55 deg, radius (rBelt - kBeltEmbed).
        const float normAz = std::isfinite(suit.beltNormalAzRad)
            ? std::clamp(suit.beltNormalAzRad, -73.0F * kDegToRad, -43.0F * kDegToRad)
            : azRad;
        const float normPitch = std::isfinite(suit.beltNormalPitchRad)
            ? std::clamp(suit.beltNormalPitchRad * 0.55F, -5.0F * kDegToRad, 4.0F * kDegToRad)
            : 0.0F;
        const float cp = std::cos(normPitch), sp = std::sin(normPitch);
        const float ca = std::cos(normAz), sa = std::sin(normAz);
        const std::array<float, 3> uOut{ cp * ca, cp * sa, sp };
        // Horizontal tangent along belt = normalize(worldUp x uOut) = (-sin(normAz), cos(normAz), 0).
        const std::array<float, 3> uTan{ -sa, ca, 0.0F };
        // uUp = uOut x uTan -> exact orthonormal right-handed basis [uOut, uTan, uUp] (det = +1).
        const std::array<float, 3> uUp = Cross3(uOut, uTan);

        // Anchor basis in actor-root coordinates: columns = [uOut, uTan, uUp] (det = +1).
        const std::array<float, 9> rAnchorInActor{
            uOut[0], uTan[0], uUp[0],
            uOut[1], uTan[1], uUp[1],
            uOut[2], uTan[2], uUp[2],
        };
        const float rBelt = std::clamp(suit.beltRadius, 0.085F, 0.300F);
        const std::array<float, 3> tAnchorInActor{
            (rBelt - kBeltEmbed) * uPosOut[0],
            (rBelt - kBeltEmbed) * uPosOut[1],
            kBeltHeightAboveHips,
        };

        layout.anchorInHips.rotation = Mul3(kHipsFromActor, rAnchorInActor);
        layout.anchorInHips.translation = MulVec3(kHipsFromActor, tAnchorInActor);
        layout.anchorInHips.scale = 1.0F;
        layout.beltSkinWeights = NormalizeSkinWeights(suit.beltSkinWeights, 0.001F);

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

    ModelPlacement EvaluateLiveBeltAnchorInHips(
        const BeltTetherLayout& layout,
        const std::array<BeltSkinBoneWorld, kBeltSkinBoneCount>& liveBonesWorld) noexcept
    {
        bool hasNonHips = false;
        for (std::size_t i = 1; i < kBeltSkinBoneCount; ++i) {
            if (std::isfinite(layout.beltSkinWeights[i]) && layout.beltSkinWeights[i] > 1e-4F) {
                hasNonHips = true;
                break;
            }
        }
        if (!hasNonHips) return layout.anchorInHips;

        const auto& hips = liveBonesWorld[static_cast<std::size_t>(BeltSkinBone::Hips)];
        if (!hips.valid || !IsFinite9(hips.world.rotation) || !IsFinite3(hips.world.translation) ||
            !std::isfinite(hips.world.scale) || hips.world.scale <= 1e-3F || hips.world.scale >= 10.0F) {
            return layout.anchorInHips;
        }

        const auto invRH = Transpose3(hips.world.rotation);
        const float invSH = 1.0F / hips.world.scale;

        std::array<float, 9> accA{};
        std::array<float, 3> accC{};
        float hipsWeight = 0.0F;
        float totalWeight = 0.0F;

        for (std::size_t i = 0; i < kBeltSkinBoneCount; ++i) {
            const float w = layout.beltSkinWeights[i];
            if (!std::isfinite(w) || w <= 1e-5F) continue;
            if (i == static_cast<std::size_t>(BeltSkinBone::Hips)) {
                hipsWeight += w;
                continue;
            }
            const auto& bw = liveBonesWorld[i];
            const auto& bind = kBeltSkinBindInHips[i];
            if (!bw.valid || !bind.valid || !IsFinite9(bw.world.rotation) || !IsFinite3(bw.world.translation) ||
                !std::isfinite(bw.world.scale) || bw.world.scale <= 1e-3F || bw.world.scale >= 10.0F) {
                // Gracefully fold missing optional bones (e.g. female-only C_Waist on male rigs) onto C_Hips.
                hipsWeight += w;
                continue;
            }

            // Live transform of bone b expressed in C_Hips local space: L_b = W_hips^-1 * W_b.
            const float sL = bw.world.scale * invSH;
            const auto rL = Mul3(invRH, bw.world.rotation);
            const std::array<float, 3> dWorld{
                bw.world.translation[0] - hips.world.translation[0],
                bw.world.translation[1] - hips.world.translation[1],
                bw.world.translation[2] - hips.world.translation[2],
            };
            auto tL = MulVec3(invRH, dWorld);
            tL[0] *= invSH;
            tL[1] *= invSH;
            tL[2] *= invSH;

            // LBS bone delta in C_Hips local space: D_b(p) = (sL * rL * rB^T) * p + (tL - A_b * tB).
            auto aB = Mul3(rL, bind.rTransposed);
            for (float& m : aB) m *= sL;
            const auto atB = MulVec3(aB, bind.t);
            const std::array<float, 3> cB{
                tL[0] - atB[0],
                tL[1] - atB[1],
                tL[2] - atB[2],
            };
            for (std::size_t m = 0; m < 9; ++m) accA[m] += w * aB[m];
            for (std::size_t m = 0; m < 3; ++m) accC[m] += w * cB[m];
            totalWeight += w;
        }

        accA[0] += hipsWeight;
        accA[4] += hipsWeight;
        accA[8] += hipsWeight;
        totalWeight += hipsWeight;
        if (!std::isfinite(totalWeight) || totalWeight <= 1e-4F) return layout.anchorInHips;

        const float invTotal = 1.0F / totalWeight;
        for (float& m : accA) m *= invTotal;
        for (float& v : accC) v *= invTotal;
        if (!IsFinite9(accA) || !IsFinite3(accC)) return layout.anchorInHips;

        const auto& p0 = layout.anchorInHips.translation;
        const auto ap0 = MulVec3(accA, p0);
        const std::array<float, 3> pLive{ ap0[0] + accC[0], ap0[1] + accC[1], ap0[2] + accC[2] };
        if (!IsFinite3(pLive)) return layout.anchorInHips;

        const float dx = pLive[0] - p0[0];
        const float dy = pLive[1] - p0[1];
        const float dz = pLive[2] - p0[2];
        if (dx * dx + dy * dy + dz * dz > 0.35F * 0.35F) return layout.anchorInHips;

        const auto& r0 = layout.anchorInHips.rotation;
        const std::array<float, 3> uOut{ r0[0], r0[3], r0[6] };
        const std::array<float, 3> uTan{ r0[1], r0[4], r0[7] };
        const std::array<float, 3> uUp{ r0[2], r0[5], r0[8] };

        const auto vOut = MulVec3(accA, uOut);
        const auto vTan = MulVec3(accA, uTan);
        const auto vUp = MulVec3(accA, uUp);

        const auto eUp = Normalize3(vUp);
        if (!eUp) return layout.anchorInHips;
        // Surface normal of the deformed belt patch transforms as cofactor (A*uTan) x (A*uUp),
        // keeping SP_BeltClip tangent to the skinned suit mesh even under spine/hips shear.
        auto rawOut = Cross3(vTan, *eUp);
        if (Dot3(rawOut, vOut) < 0.0F) {
            rawOut[0] = -rawOut[0];
            rawOut[1] = -rawOut[1];
            rawOut[2] = -rawOut[2];
        }
        const auto eOut = Normalize3(rawOut);
        if (!eOut) return layout.anchorInHips;
        const auto eTan = Cross3(*eUp, *eOut);

        ModelPlacement out{};
        out.rotation = {
            (*eOut)[0], eTan[0], (*eUp)[0],
            (*eOut)[1], eTan[1], (*eUp)[1],
            (*eOut)[2], eTan[2], (*eUp)[2],
        };
        out.translation = pLive;
        out.scale = layout.anchorInHips.scale;
        return out;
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

    ModelPlacement BuildCarabinerGatePlacement(const std::array<float, 3>& hingeOrigin,
                                               float openRad,
                                               float scale) noexcept
    {
        ModelPlacement gate{};
        gate.translation = IsFinite3(hingeOrigin) ? hingeOrigin : std::array<float, 3>{};
        const float safeOpen = std::isfinite(openRad) ? std::clamp(openRad, 0.0F, 0.70F) : 0.0F;
        // The carabiner lies in the X-Z plane of TetherPivot with the gate extending upward (+Z)
        // from its lower hinge on the +X side. RotY(-openRad) deflects the gate tip inward (-X)
        // toward the carabiner spine.
        gate.rotation = RotY(-safeOpen);
        gate.scale = (std::isfinite(scale) && scale > 1e-4F) ? scale : 1.0F;
        return gate;
    }

    void CarabinerGateSpring::Reset() noexcept
    {
        m_angleRad = 0.0F;
        m_velRad = 0.0F;
        m_pushElapsed = 0.0F;
        m_pushStartRad = 0.0F;
        m_pushTargetRad = kDefaultPeakRad;
        m_pushing = false;
        m_active = false;
    }

    void CarabinerGateSpring::Trigger(float peakRad) noexcept
    {
        const float safePeak = std::isfinite(peakRad) ? std::clamp(peakRad, 0.05F, 0.65F) : kDefaultPeakRad;
        m_pushStartRad = m_angleRad;
        m_pushTargetRad = std::max(safePeak, m_angleRad);
        m_pushElapsed = 0.0F;
        m_velRad = 0.0F;
        m_pushing = true;
        m_active = true;
    }

    void CarabinerGateSpring::Step(float dt) noexcept
    {
        if (!m_active || !std::isfinite(dt) || dt <= 1e-5F) return;
        float remaining = std::clamp(dt, 0.0005F, 0.050F);
        constexpr float kMaxSubstep = 0.004F;
        constexpr float kSnapOmega = 36.0F; // crisp steel coil spring (~44 ms snap-shut, readable at 60 FPS)
        constexpr float kSnapZeta = 0.18F;
        constexpr float kNoseRestitution = 0.34F;
        constexpr float kSettleSpeedThreshold = 1.20F;

        while (remaining > 1e-6F && m_active) {
            const float subDt = std::min(remaining, kMaxSubstep);
            remaining -= subDt;

            if (m_pushing) {
                m_pushElapsed += subDt;
                const float u = std::clamp(m_pushElapsed / kPushDurationSec, 0.0F, 1.0F);
                const float s = u * u * (3.0F - 2.0F * u);
                m_angleRad = std::lerp(m_pushStartRad, m_pushTargetRad, s);
                m_velRad = 0.0F;
                if (m_pushElapsed >= kPushDurationSec) {
                    m_angleRad = m_pushTargetRad;
                    m_velRad = 0.0F;
                    m_pushing = false;
                }
                continue;
            }

            const float dd = -(kSnapOmega * kSnapOmega) * m_angleRad - (2.0F * kSnapZeta * kSnapOmega) * m_velRad;
            m_velRad += dd * subDt;
            m_angleRad += m_velRad * subDt;

            // Solid forged carabiner nose stop at 0.0 rad: gate rebounds slightly inward instead of
            // passing outward through the nose, then snaps cleanly shut.
            if (m_angleRad <= 0.0F) {
                m_angleRad = 0.0F;
                if (m_velRad < -kSettleSpeedThreshold) {
                    m_velRad = -m_velRad * kNoseRestitution;
                } else {
                    m_velRad = 0.0F;
                    m_active = false;
                }
            } else if (m_angleRad > 0.65F) {
                m_angleRad = 0.65F;
                if (m_velRad > 0.0F) m_velRad = 0.0F;
            }
        }
    }

    void ApplySkyWindToEnvironment(TetherEnvironment& env,
                                   float rawWindSpeed,
                                   float windDirectionRad,
                                   float rawWindTurbulence) noexcept
    {
        if (!std::isfinite(rawWindSpeed) || rawWindSpeed <= 1e-4F || !std::isfinite(windDirectionRad)) {
            env.windWorldAccel = { 0.0F, 0.0F, 0.0F };
            env.windTurbulence = 0.0F;
            return;
        }
        // Smooth conservative saturation so unknown engine speed units can never destabilize
        // the pendulum: ~0.76 m/s^2 at 0.2, ~1.8 m/s^2 at 0.5, ~3.1 m/s^2 at 1.0, capped at 4.5 m/s^2.
        constexpr float kMaxWindAccel = 4.5F;
        const float accelMag = kMaxWindAccel * std::tanh(rawWindSpeed * 0.85F);
        env.windWorldAccel = {
            accelMag * std::cos(windDirectionRad),
            accelMag * std::sin(windDirectionRad),
            0.0F,
        };
        env.windTurbulence = std::isfinite(rawWindTurbulence) ? std::clamp(rawWindTurbulence, 0.0F, 1.0F) : 0.0F;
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
        m_simTime = 0.0;
        m_lastHipImpactSpeed = 0.0F;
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
        m_lastHipImpactSpeed = 0.0F;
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
        m_lastHipImpactSpeed = 0.0F;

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
        m_lastHipImpactSpeed = 0.0F;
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
                              float thighForward,
                              const TetherEnvironment& env) noexcept
    {
        m_lastHipImpactSpeed = 0.0F;
        const float safeMinOut = std::isfinite(minOutRad) ? std::clamp(minOutRad, 0.0F, 0.85F) : 0.08726646F;
        const float safeThigh = std::isfinite(thighRearward) ? std::clamp(thighRearward, 0.0F, 0.75F) : 0.0F;
        const float safeThighFwd = std::isfinite(thighForward) ? std::clamp(thighForward, -0.75F, 0.75F) : 0.0F;
        if (!std::isfinite(dt) || dt <= 1e-5F || !IsFinite3(pivotWorldPos)) {
            m_pose.strapOutRad = std::max(m_pose.strapOutRad, safeMinOut);
            return;
        }
        dt = std::clamp(dt, 0.001F, 0.050F);
        m_simTime += static_cast<double>(dt);

        const float gain = std::isfinite(tuning.motionGain) ? std::clamp(tuning.motionGain, 0.20F, 4.00F) : 2.15F;
        const float damp = std::isfinite(tuning.damping) ? std::clamp(tuning.damping, 0.15F, 1.00F) : 0.40F;
        const float omega2 = std::isfinite(tuning.stiffness) ? std::clamp(tuning.stiffness, 2.50F, 10.0F) : 4.10F;
        const float maxDeg = std::isfinite(tuning.maxSwingDeg) ? std::clamp(tuning.maxSwingDeg, 4.0F, 36.0F) : 17.5F;
        const float thighGain = std::isfinite(tuning.thighPush) ? std::clamp(tuning.thighPush, 0.00F, 0.70F) : 0.36F;
        const float strideSway = std::isfinite(tuning.strideSway) ? std::clamp(tuning.strideSway, 0.00F, 0.70F) : 0.28F;
        const float speedTrail = std::isfinite(tuning.speedTrail) ? std::clamp(tuning.speedTrail, 0.00F, 0.06F) : 0.026F;
        const float tauFastV = (std::isfinite(tuning.filterMs) ? std::clamp(tuning.filterMs, 20.0F, 140.0F) : 50.0F) * 0.001F;
        const float tauSlowV = tauFastV * 3.0F;

        // Ambient gravity regime (1.0g reduces identically to the baseline 1g physics):
        //   High-G (> 1.0g): sqrt(g) stiffer frequency, tauter hang & envelope, slightly crisper settle
        //   Low-G (0.03g..0.85g): sqrt(g) slower languid swings, wider inertial arc/trail, gentle settle
        //   Zero-G (< 0.03g): gravity restoring torque vanishes -> weightless off-hip float in all 5 DOFs
        const float gRaw = std::isfinite(env.gravityG) ? std::clamp(env.gravityG, 0.0F, 3.0F) : 1.0F;
        float zeroGBlend = 0.0F;
        if (gRaw < 0.03F) {
            const float u = std::clamp((0.03F - gRaw) / 0.03F, 0.0F, 1.0F);
            zeroGBlend = u * u * (3.0F - 2.0F * u);
        }
        const float gravWeight = 1.0F - zeroGBlend;
        const float gEffective = std::max(gRaw, 0.03F);
        const float gravFreqScale = std::sqrt(gEffective);
        float gravDampScale = 1.0F;
        if (gRaw > 1.0F) {
            gravDampScale = 1.0F + 0.08F * (gRaw - 1.0F);
        } else if (gRaw < 1.0F) {
            gravDampScale = std::lerp(0.84F, 1.0F, gravFreqScale);
        }
        float envScale = 1.0F;
        if (gRaw > 1.0F) {
            envScale = 1.0F / (1.0F + 0.14F * (gRaw - 1.0F));
        } else if (gRaw < 1.0F) {
            envScale = 1.0F + 0.65F * (1.0F - gravFreqScale);
        }
        float trailGravScale = 1.0F;
        if (gRaw > 1.0F) {
            trailGravScale = 1.0F / gravFreqScale;
        } else if (gRaw < 1.0F) {
            trailGravScale = std::min(1.85F, 1.0F / gravFreqScale);
        }
        trailGravScale *= gravWeight;
        const float strideLiftScale = (gRaw > 1.0F ? (1.0F / gravFreqScale) : 1.0F) * gravWeight;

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

        // 4. Project gravity, inertial forces, and exterior weather wind into the belt anchor basis.
        const float gOut = -uOut[2];
        const float gTan = -uTan[2];
        const float gDown = std::max(0.25F, uUp[2]);
        const float gravOut = std::atan2(gOut, gDown) * gravWeight;
        const float gravTan = std::atan2(gTan, gDown) * gravWeight;

        auto deadzone = [](float v, float dz) noexcept {
            const float av = std::abs(v);
            return av <= dz ? 0.0F : std::copysign(av - dz, v);
        };
        const float accOut = deadzone(smoothAcc[0] * uOut[0] + smoothAcc[1] * uOut[1] + smoothAcc[2] * uOut[2], 0.25F);
        const float accTan = deadzone(smoothAcc[0] * uTan[0] + smoothAcc[1] * uTan[1] + smoothAcc[2] * uTan[2], 0.25F);
        const float accUp = deadzone(smoothAcc[0] * uUp[0] + smoothAcc[1] * uUp[1] + smoothAcc[2] * uUp[2], 0.35F);

        // Exterior weather wind projection + smooth deterministic gust/flutter modulation.
        // Zero wind produces exact 0.0F across all channels.
        float windOutForce1 = 0.0F;
        float windTanForce1 = 0.0F;
        float windOutForce2 = 0.0F;
        float windTanForce2 = 0.0F;
        float windTwistAcc = 0.0F;
        if (IsFinite3(env.windWorldAccel)) {
            const float rawWindMag = std::sqrt(env.windWorldAccel[0] * env.windWorldAccel[0] +
                                               env.windWorldAccel[1] * env.windWorldAccel[1] +
                                               env.windWorldAccel[2] * env.windWorldAccel[2]);
            if (std::isfinite(rawWindMag) && rawWindMag > 1e-4F) {
                constexpr float kMaxInputWindAccel = 12.0F;
                const float clampScale = rawWindMag > kMaxInputWindAccel ? (kMaxInputWindAccel / rawWindMag) : 1.0F;
                const float wx = env.windWorldAccel[0] * clampScale;
                const float wy = env.windWorldAccel[1] * clampScale;
                const float wz = env.windWorldAccel[2] * clampScale;
                const float windMag = rawWindMag * clampScale;
                const float turb = std::isfinite(env.windTurbulence) ? std::clamp(env.windTurbulence, 0.0F, 1.0F) : 0.0F;

                // Wind pushes the hanging gear in the direction of the wind vector (+wOut / +wTan).
                const float wOut = wx * uOut[0] + wy * uOut[1] + wz * uOut[2];
                const float wTan = wx * uTan[0] + wy * uTan[1] + wz * uTan[2];
                const float t = static_cast<float>(m_simTime);
                const float gustMain = 1.0F + (0.28F + 0.55F * turb) *
                    (0.62F * std::sin(2.15F * t) + 0.38F * std::sin(5.07F * t + 1.10F));

                if (loaded) {
                    const float eddyOut = (0.10F + 0.30F * turb) * windMag * std::sin(4.10F * t + 0.60F);
                    const float eddyTan = (0.14F + 0.34F * turb) * windMag * std::sin(3.65F * t + 1.75F);
                    const float crossLift = 0.16F * std::abs(wTan);
                    windOutForce1 = (wOut + crossLift) * 0.32F * gustMain + eddyOut * 0.28F;
                    windTanForce1 = wTan * 0.34F * gustMain + eddyTan * 0.30F;
                    windOutForce2 = (wOut + crossLift) * 0.46F * gustMain + eddyOut * 0.42F;
                    windTanForce2 = wTan * 0.48F * gustMain + eddyTan * 0.46F;
                    windTwistAcc = (0.32F * wTan * gustMain +
                                    (0.18F + 0.38F * turb) * windMag * std::sin(3.35F * t + 2.10F)) *
                                   (0.48F * gain);
                } else {
                    // Empty webbing + carabiner has higher drag-to-mass ratio: livelier high-frequency flutter.
                    const float flutterOut = (0.24F + 0.56F * turb) * windMag *
                        (0.60F * std::sin(7.90F * t + 0.40F) + 0.40F * std::sin(12.70F * t + 1.90F));
                    const float flutterTan = (0.28F + 0.62F * turb) * windMag *
                        (0.65F * std::sin(6.80F * t + 1.30F) + 0.35F * std::sin(11.30F * t + 0.20F));
                    const float crossLift = 0.24F * std::abs(wTan);
                    windOutForce1 = (wOut + crossLift) * 0.78F * gustMain + flutterOut * 0.72F;
                    windTanForce1 = wTan * 0.82F * gustMain + flutterTan * 0.78F;
                }
            }
        }

        // Subtle rearward trail lean + footstep-synchronized stride sway while walking/jogging/sprinting.
        const float speedTan = std::clamp(m_fastVel[0] * uTan[0] + m_fastVel[1] * uTan[1] + m_fastVel[2] * uTan[2], -7.0F, 7.0F);
        const float horizSpeed = std::hypot(m_fastVel[0], m_fastVel[1]);
        const float strideWeight = std::clamp((horizSpeed - 0.15F) / 1.2F, 0.0F, 1.0F);
        const float trailTan = -speedTan * speedTrail * trailGravScale;
        const float strideTanOffset = -m_filteredThighFwd * strideSway * strideWeight * gravWeight;
        const float strideOutLift = std::abs(thighFwdVel) * strideSway * 0.14F * strideWeight * strideLiftScale;

        const float aCentrifugal = m_fastYawVel * m_fastYawVel * 0.18F;
        const float aTurnTan = deadzone(smoothYawAcc, 0.55F) * 0.18F;
        const float effectiveOutForce = (aCentrifugal - accOut) + accUp * 0.16F;
        const float effectiveTanForce = -(accTan + aTurnTan) - thighFwdVel * strideSway * 1.4F * strideWeight * gravWeight;

        // Subtle deterministic zero-G micro-drift so the floating helmet stays organically alive
        // even when the actor hovers stationary in zero-G (strictly 0.0F whenever gravity >= 0.03g).
        float zeroGDriftStrapOut = 0.0F;
        float zeroGDriftStrapTan = 0.0F;
        float zeroGDriftHelmOut = 0.0F;
        float zeroGDriftHelmTan = 0.0F;
        float zeroGDriftTwist = 0.0F;
        if (zeroGBlend > 0.0F) {
            const float t = static_cast<float>(m_simTime);
            zeroGDriftStrapOut = zeroGBlend * 0.025F * std::sin(0.83F * t + 0.40F);
            zeroGDriftStrapTan = zeroGBlend * 0.045F * (0.65F * std::sin(0.71F * t + 1.10F) + 0.35F * std::sin(1.37F * t));
            zeroGDriftHelmOut = zeroGBlend * 0.035F * std::sin(0.61F * t + 2.00F);
            zeroGDriftHelmTan = zeroGBlend * 0.045F * (0.60F * std::sin(0.53F * t + 0.70F) + 0.40F * std::sin(1.19F * t + 1.80F));
            zeroGDriftTwist = zeroGBlend * 0.050F * std::sin(0.47F * t + 2.60F);
        }

        // Soft strap-length cushion near the outer zero-G angular envelope (exact 0.0F at >= 0.03g).
        auto softOuterStop = [](float val, float hi, float span, float blend) noexcept -> float {
            if (blend <= 0.0F || span <= 0.05F) return 0.0F;
            const float margin = std::min(0.18F, span * 0.22F);
            if (val > hi - margin) return -blend * 14.0F * (val - (hi - margin));
            return 0.0F;
        };
        auto softSymmetricStop = [](float val, float lim, float blend) noexcept -> float {
            if (blend <= 0.0F || lim <= 0.05F) return 0.0F;
            const float margin = std::min(0.16F, lim * 0.22F);
            if (val > lim - margin) return -blend * 14.0F * (val - (lim - margin));
            if (val < -(lim - margin)) return blend * 14.0F * (-(lim - margin) - val);
            return 0.0F;
        };

        // 5. Link 1 (belt webbing + carabiner) — taut, damped, inward-clamped at dynamicFloor,
        // with gravity-scaled compound-pendulum drop & weightless zero-G drift.
        const float gravMaxStrapOut = dynamicFloor + (loaded ? maxDeg : maxDeg * 0.65F) * envScale * kDegToRad;
        const float gravMaxStrapTan = (loaded ? maxDeg * 0.78F : maxDeg * 0.50F) * envScale * kDegToRad;
        const float zeroGMaxStrapOut = std::clamp(dynamicFloor + (loaded ? 55.0F : 38.0F) * kDegToRad,
                                                  dynamicFloor + 0.35F, 1.25F);
        const float zeroGMaxStrapTan = (loaded ? 42.0F : 32.0F) * kDegToRad;
        const float maxStrapOut = std::lerp(gravMaxStrapOut, zeroGMaxStrapOut, zeroGBlend);
        const float maxStrapTan = std::lerp(gravMaxStrapTan, zeroGMaxStrapTan, zeroGBlend);

        const bool strapDropping = m_releaseDropTimer > 0.0F ||
            m_releaseDropStrapOutMax > maxStrapOut + 0.03F ||
            m_releaseDropStrapTanMax > maxStrapTan + 0.03F;
        const float dropBlend = strapDropping
            ? (m_releaseDropTimer > 0.0F ? std::clamp(m_releaseDropTimer / 0.18F, 0.0F, 1.0F) : 1.0F)
            : 0.0F;
        const float effMaxStrapOut = std::max(maxStrapOut, m_releaseDropStrapOutMax);
        const float effMaxStrapTan = std::max(maxStrapTan, m_releaseDropStrapTanMax);

        const float gravTargetStrapOut = std::clamp(std::max(dynamicFloor + strideOutLift, gravOut), dynamicFloor, maxStrapOut);
        const float zeroGTargetStrapOut = std::clamp(dynamicFloor + (loaded ? 0.38F : 0.24F), dynamicFloor, maxStrapOut);
        const float targetStrapOut = std::lerp(gravTargetStrapOut, zeroGTargetStrapOut, zeroGBlend);
        const float targetStrapTan = std::clamp(gravTan + trailTan * 0.55F + strideTanOffset * 0.50F, -maxStrapTan, maxStrapTan);

        const float baseOmega1 = (loaded ? (omega2 * 1.42F) : (omega2 * 2.00F)) * gravFreqScale;
        const float baseZeta1 = std::clamp((loaded ? (damp + 0.10F) : (damp + 0.20F)) * gravDampScale,
                                           loaded ? 0.20F : 0.26F, 1.0F);
        // True gravity-scaled compound-pendulum drop frequencies (at 1g, L_eff ~ 0.23 m -> ~6.5 rad/s)
        // with sin(theta) gravitational torque so large release angles match local planetary gravity.
        const float dropOmega1 = (loaded ? 6.70F : 11.50F) * gravFreqScale;
        const float dropZeta1 = std::clamp((loaded ? 0.58F : 0.52F) * gravDampScale, 0.24F, 1.0F);
        const float gravOmega1 = std::lerp(baseOmega1, dropOmega1, dropBlend);
        const float gravZeta1 = std::lerp(baseZeta1, dropZeta1, dropBlend);
        const float omega1 = std::lerp(gravOmega1, loaded ? 0.55F : 0.90F, zeroGBlend);
        const float zeta1 = std::lerp(gravZeta1, loaded ? 0.34F : 0.42F, zeroGBlend);
        const float invLever1 = (loaded ? 1.55F : 2.10F) * gain;

        // Precompute Link 2 envelope/frequencies when loaded so substep count covers both links.
        float minHelmOut = 0.0F;
        float maxHelmOut = 0.0F;
        float maxHelmTan = 0.0F;
        float maxHelmTwist = 0.0F;
        bool dropping = false;
        float helmDropBlend = 0.0F;
        float effMaxHelmOut = 0.0F;
        float effMaxHelmTan = 0.0F;
        float effMaxHelmTwist = 0.0F;
        float effOmega2 = 0.0F;
        float omegaTwist = 0.0F;
        float zetaTwist = 0.0F;
        const float invLever2 = 1.45F * gain;

        if (loaded) {
            minHelmOut = -std::min(7.0F, maxDeg * 0.30F) * kDegToRad;
            const float gravMaxHelmOut = (maxDeg * 0.85F) * envScale * kDegToRad;
            const float gravMaxHelmTan = (maxDeg * 0.72F) * envScale * kDegToRad;
            const float gravMaxHelmTwist = (maxDeg * 0.45F) * envScale * kDegToRad;
            maxHelmOut = std::lerp(gravMaxHelmOut, 55.0F * kDegToRad, zeroGBlend);
            maxHelmTan = std::lerp(gravMaxHelmTan, 38.0F * kDegToRad, zeroGBlend);
            maxHelmTwist = std::lerp(gravMaxHelmTwist, 40.0F * kDegToRad, zeroGBlend);

            dropping = strapDropping ||
                m_releaseDropOutMax > maxHelmOut + 0.03F ||
                m_releaseDropTanMax > maxHelmTan + 0.03F ||
                m_releaseDropTwistMax > maxHelmTwist + 0.03F;
            helmDropBlend = dropping
                ? (m_releaseDropTimer > 0.0F ? std::clamp(m_releaseDropTimer / 0.18F, 0.0F, 1.0F) : 1.0F)
                : 0.0F;
            effMaxHelmOut = std::max(maxHelmOut, m_releaseDropOutMax);
            effMaxHelmTan = std::max(maxHelmTan, m_releaseDropTanMax);
            effMaxHelmTwist = std::max(maxHelmTwist, m_releaseDropTwistMax);

            const float gravOmega2 = std::lerp(omega2, 6.40F, helmDropBlend) * gravFreqScale;
            effOmega2 = std::lerp(gravOmega2, 0.42F, zeroGBlend);

            const float gravOmegaTwist = std::lerp(omega2 * 0.85F, 6.70F, helmDropBlend) * gravFreqScale;
            const float gravZetaTwist = std::clamp(
                std::lerp(std::clamp(damp + 0.08F, 0.20F, 1.0F), 0.58F, helmDropBlend) * gravDampScale,
                0.20F, 1.0F);
            omegaTwist = std::lerp(gravOmegaTwist, 0.35F, zeroGBlend);
            zetaTwist = std::lerp(gravZetaTwist, 0.28F, zeroGBlend);
        }

        // Substep automatically at high-G or low framerates while preserving exact 1-step integration at 1g/60Hz.
        const float maxOmega = loaded ? std::max({ omega1, effOmega2, omegaTwist }) : omega1;
        const int substeps = std::clamp(static_cast<int>(std::ceil((maxOmega * dt) / 0.25F)), 1, 6);
        const float subDt = dt / static_cast<float>(substeps);
        const float zeroGBounce = 0.16F * zeroGBlend;

        for (int stepIdx = 0; stepIdx < substeps; ++stepIdx) {
            const float ddStrapOut = (omega1 * omega1) * std::sin(targetStrapOut - m_pose.strapOutRad)
                                   - (2.0F * zeta1 * omega1) * m_strapOutVel
                                   + (effectiveOutForce + windOutForce1) * invLever1
                                   + zeroGDriftStrapOut
                                   + softOuterStop(m_pose.strapOutRad, effMaxStrapOut, effMaxStrapOut - dynamicFloor, zeroGBlend);
            const float ddStrapTan = (omega1 * omega1) * std::sin(targetStrapTan - m_pose.strapTanRad)
                                   - (2.0F * zeta1 * omega1) * m_strapTanVel
                                   + (effectiveTanForce + windTanForce1) * invLever1
                                   + zeroGDriftStrapTan
                                   + softSymmetricStop(m_pose.strapTanRad, effMaxStrapTan, zeroGBlend);

            m_strapOutVel += ddStrapOut * subDt;
            m_strapTanVel += ddStrapTan * subDt;
            m_pose.strapOutRad += m_strapOutVel * subDt;
            m_pose.strapTanRad += m_strapTanVel * subDt;

            // Soft padded contact stop against the spacesuit (no ping-pong bounce in gravity; gentle float rebound in zero-G).
            if (m_pose.strapOutRad < dynamicFloor) {
                m_pose.strapOutRad = dynamicFloor;
                if (m_strapOutVel < 0.0F) {
                    if (loaded) m_lastHipImpactSpeed = std::max(m_lastHipImpactSpeed, -m_strapOutVel);
                    m_strapOutVel = -m_strapOutVel * zeroGBounce;
                }
            } else if (m_pose.strapOutRad > effMaxStrapOut) {
                m_pose.strapOutRad = effMaxStrapOut;
                if (m_strapOutVel > 0.0F) m_strapOutVel = -m_strapOutVel * zeroGBounce;
            }
            if (m_pose.strapTanRad < -effMaxStrapTan) {
                m_pose.strapTanRad = -effMaxStrapTan;
                if (m_strapTanVel < 0.0F) m_strapTanVel = -m_strapTanVel * zeroGBounce;
            } else if (m_pose.strapTanRad > effMaxStrapTan) {
                m_pose.strapTanRad = effMaxStrapTan;
                if (m_strapTanVel > 0.0F) m_strapTanVel = -m_strapTanVel * zeroGBounce;
            }

            if (!loaded) continue;

            // 6. Link 2 (helmet hanging on carabiner cradle) — weighty secondary swing + subtle swivel.
            const float gravTargetHelmOut = std::clamp(
                (gravOut - m_pose.strapOutRad * gravWeight) * 0.28F + strideOutLift * 0.65F,
                minHelmOut, maxHelmOut);
            const float zeroGTargetHelmOut = std::clamp(0.46F, minHelmOut, maxHelmOut);
            const float targetHelmOut = std::lerp(gravTargetHelmOut, zeroGTargetHelmOut, zeroGBlend);
            const float targetHelmTan = std::clamp(
                (gravTan - m_pose.strapTanRad * gravWeight) * 0.32F + trailTan * 0.70F + strideTanOffset * 0.65F,
                -maxHelmTan, maxHelmTan);

            const bool fallingDown = m_pose.helmOutRad > 0.05F && m_helmOutVel < 0.0F;
            const float dropZeta2 = fallingDown ? 0.46F : 0.68F;
            const float gravZeta2 = std::clamp(std::lerp(damp, dropZeta2, helmDropBlend) * gravDampScale, 0.15F, 1.0F);
            const float zeta2 = std::lerp(gravZeta2, 0.30F, zeroGBlend);

            const float ddHelmOut = (effOmega2 * effOmega2) * std::sin(targetHelmOut - m_pose.helmOutRad)
                                  - (2.0F * zeta2 * effOmega2) * m_helmOutVel
                                  + (effectiveOutForce + windOutForce2) * invLever2
                                  + zeroGDriftHelmOut
                                  + softOuterStop(m_pose.helmOutRad, effMaxHelmOut, effMaxHelmOut - minHelmOut, zeroGBlend);
            const float ddHelmTan = (effOmega2 * effOmega2) * std::sin(targetHelmTan - m_pose.helmTanRad)
                                  - (2.0F * zeta2 * effOmega2) * m_helmTanVel
                                  + (effectiveTanForce + windTanForce2) * invLever2
                                  - (0.12F * helmDropBlend * ddStrapTan)
                                  + zeroGDriftHelmTan
                                  + softSymmetricStop(m_pose.helmTanRad, effMaxHelmTan, zeroGBlend);
            const float ddTwist = -(omegaTwist * omegaTwist) * std::sin(m_pose.helmTwistRad)
                                - (2.0F * zetaTwist * omegaTwist) * m_helmTwistVel
                                - deadzone(smoothYawAcc, 0.65F) * 0.16F * gain
                                + effectiveTanForce * 0.32F * gain
                                + windTwistAcc
                                + zeroGDriftTwist
                                + softSymmetricStop(m_pose.helmTwistRad, effMaxHelmTwist, zeroGBlend);

            m_helmOutVel += ddHelmOut * subDt;
            m_helmTanVel += ddHelmTan * subDt;
            m_helmTwistVel += ddTwist * subDt;
            m_pose.helmOutRad += m_helmOutVel * subDt;
            m_pose.helmTanRad += m_helmTanVel * subDt;
            m_pose.helmTwistRad += m_helmTwistVel * subDt;

            // Soft hip collision stop: absorb inward momentum gently against the padded suit.
            const float combinedFloor = dynamicFloor - 0.030F;
            const float minAllowedHelmOut = std::max(minHelmOut, (combinedFloor - m_pose.strapOutRad) / 0.65F);
            if (m_pose.helmOutRad < minAllowedHelmOut) {
                m_pose.helmOutRad = minAllowedHelmOut;
                if (m_helmOutVel < 0.0F) {
                    m_lastHipImpactSpeed = std::max(m_lastHipImpactSpeed, -m_helmOutVel);
                    m_helmOutVel = dropping ? (-m_helmOutVel * 0.10F) : (-m_helmOutVel * zeroGBounce);
                }
            } else if (m_pose.helmOutRad > effMaxHelmOut) {
                m_pose.helmOutRad = effMaxHelmOut;
                if (m_helmOutVel > 0.0F) m_helmOutVel = -m_helmOutVel * zeroGBounce;
            }
            if (m_pose.helmTanRad < -effMaxHelmTan) {
                m_pose.helmTanRad = -effMaxHelmTan;
                if (m_helmTanVel < 0.0F) m_helmTanVel = -m_helmTanVel * zeroGBounce;
            } else if (m_pose.helmTanRad > effMaxHelmTan) {
                m_pose.helmTanRad = effMaxHelmTan;
                if (m_helmTanVel > 0.0F) m_helmTanVel = -m_helmTanVel * zeroGBounce;
            }
            if (m_pose.helmTwistRad < -effMaxHelmTwist) {
                m_pose.helmTwistRad = -effMaxHelmTwist;
                if (m_helmTwistVel < 0.0F) m_helmTwistVel = -m_helmTwistVel * zeroGBounce;
            } else if (m_pose.helmTwistRad > effMaxHelmTwist) {
                m_pose.helmTwistRad = effMaxHelmTwist;
                if (m_helmTwistVel > 0.0F) m_helmTwistVel = -m_helmTwistVel * zeroGBounce;
            }
        }

        if (strapDropping) {
            m_releaseDropStrapOutMax = std::min(m_releaseDropStrapOutMax, std::max(maxStrapOut, m_pose.strapOutRad + 0.04F));
            m_releaseDropStrapTanMax = std::min(m_releaseDropStrapTanMax, std::max(maxStrapTan, std::abs(m_pose.strapTanRad) + 0.04F));
        } else {
            m_releaseDropStrapOutMax = 0.0F;
            m_releaseDropStrapTanMax = 0.0F;
        }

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
