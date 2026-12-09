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
        constexpr std::array<BindBoneRelHips, 8> kHipRegionBindBones{ {
            { "C_Hips",
              { 0.0F, 0.0F, -1.0F, 0.0F, -1.0F, 0.0F, -1.0F, 0.0F, 0.0F },
              { 0.0F, 0.0F, 0.0F } },
            { "C_Spine",
              { 0.0F, 0.0F, -1.0F, 0.065006F, 0.997885F, 0.0F, 0.997885F, -0.065006F, 0.0F },
              { 0.0F, 0.0F, 0.006000F } },
            { "C_Spine1",
              { 0.0F, 0.0F, -1.0F, -0.044693F, 0.999001F, 0.0F, 0.999001F, 0.044693F, 0.0F },
              { 0.0F, 0.003363F, 0.057600F } },
            { "C_Spine2",
              { 0.0F, 0.0F, -1.0F, -0.024779F, 0.999693F, 0.0F, 0.999693F, 0.024779F, 0.0F },
              { 0.0F, 0.000673F, 0.117750F } },
            { "R_Thigh",
              { 0.072199F, 0.178424F, 0.981301F, -0.096918F, 0.980468F, -0.171142F, -0.992670F, -0.082749F, 0.088081F },
              { 0.115602F, 0.0F, -0.114007F } },
            { "L_Thigh",
              { -0.072197F, 0.178495F, -0.981288F, -0.096917F, 0.980456F, -0.171213F, -0.992670F, 0.082743F, 0.088085F },
              { -0.115603F, 0.0F, -0.114007F } },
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
    } // namespace

    SuitHipProfile MeasureSuitHipProfile(std::span<const std::string> wornSuitNifs,
                                         const Grip::MeshBytesLoader& loadResource)
    {
        SuitHipProfile result{};
        if (wornSuitNifs.empty() || !loadResource) return result;

        constexpr float kAzCenterRad = kBeltAzDeg * kDegToRad;
        const float uOutX = std::cos(kAzCenterRad);
        const float uOutY = std::sin(kAzCenterRad);
        const float kCosHalfWedge = std::cos(12.0F * kDegToRad);

        std::vector<float> beltR;
        std::vector<float> upperHipR;
        std::vector<float> lowerHipR;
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
                    if (az < -0.270F || az > 0.075F) continue;

                    const float rad = std::hypot(ax, ay);
                    if (rad < 0.06F || rad > 0.45F) continue;
                    const float dot = (ax * uOutX + ay * uOutY) / rad;
                    if (dot < kCosHalfWedge) continue;

                    if (az >= -0.005F) beltR.push_back(rad);
                    else if (az >= -0.140F) upperHipR.push_back(rad);
                    else lowerHipR.push_back(rad);
                }
            }
        }

        if (beltR.size() >= 12) {
            result.beltRadius = std::clamp(Percentile(beltR, 0.95), 0.115F, 0.285F);
            result.measured = true;
        }
        if (upperHipR.size() >= 12) {
            result.upperHipRadius = std::clamp(Percentile(upperHipR, 0.96), 0.115F, 0.300F);
            result.measured = true;
        } else if (result.measured) {
            result.upperHipRadius = result.beltRadius;
        }
        if (lowerHipR.size() >= 12) {
            result.lowerHipRadius = std::clamp(Percentile(lowerHipR, 0.96), 0.110F, 0.300F);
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
        out.beltRadius = std::clamp(base.beltRadius + extra, 0.115F, 0.300F);
        out.upperHipRadius = std::clamp(base.upperHipRadius + extra, 0.115F, 0.315F);
        out.lowerHipRadius = std::clamp(base.lowerHipRadius + extra, 0.110F, 0.315F);
        return out;
    }

    TetherTuning GetTetherPreset(std::size_t index) noexcept
    {
        // 9 curated, jitter-free presets arranged from restrained tactical (1-3),
        // to balanced weighty EVA (4-6), to lively/expressive (7-9).
        constexpr std::array<TetherTuning, kTetherPresetCount> kPresets{ {
            // 1: Tactical Tight — disciplined military rig, subtle lag on stops & hard turns
            { "Tactical Tight",     1.05F, 0.70F, 6.20F,  9.0F, 0.22F, 0.09F, 0.010F, 65.0F, 58.0F, 11.0F },
            // 2: Heavy Snug — dense ~2.5 kg ceramic shell, slow deliberate gravity swing
            { "Heavy Snug",         1.35F, 0.62F, 4.00F, 11.5F, 0.26F, 0.14F, 0.016F, 60.0F, 58.0F, 11.0F },
            // 3: Stride Subtle — calm turns/stops, clean smooth leg-stride rhythm while walking
            { "Stride Subtle",      1.30F, 0.56F, 4.90F, 13.0F, 0.32F, 0.22F, 0.020F, 55.0F, 58.0F, 11.0F },
            // 4: Balanced EVA (default) — grounded everyday weight, clear stride + crisp stop settle
            { "Balanced EVA",       1.85F, 0.48F, 4.80F, 15.5F, 0.34F, 0.24F, 0.022F, 50.0F, 58.0F, 11.0F },
            // 5: Weighty Pendulum — deeper slower mass swing (~1.5 weighty settle oscillations)
            { "Weighty Pendulum",   2.15F, 0.40F, 4.10F, 17.5F, 0.36F, 0.28F, 0.026F, 50.0F, 58.0F, 11.0F },
            // 6: Snappy Carabiner — quicker metal-ring response, brisk settle without lingering wobble
            { "Snappy Carabiner",   2.10F, 0.44F, 5.80F, 16.5F, 0.34F, 0.26F, 0.020F, 45.0F, 58.0F, 11.0F },
            // 7: Active Stride — vivid walk/jog/sprint leg-stride sway, calm when standing still
            { "Active Stride",      2.20F, 0.44F, 4.90F, 19.5F, 0.44F, 0.38F, 0.030F, 45.0F, 58.0F, 11.0F },
            // 8: Loose Tether — freer quickdraw hang with expressive ~2-swing settle & swivel
            { "Loose Tether",       2.55F, 0.34F, 4.30F, 22.0F, 0.40F, 0.34F, 0.032F, 42.0F, 58.0F, 11.0F },
            // 9: Cinematic Dynamic — boldest expressive swing (upper-bound A/B reference)
            { "Cinematic Dynamic",  3.00F, 0.30F, 4.70F, 25.0F, 0.46F, 0.42F, 0.036F, 40.0F, 58.0F, 11.0F },
        } };
        return kPresets[index < kTetherPresetCount ? index : kDefaultTetherPresetIndex];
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
        const float rBelt = std::clamp(suit.beltRadius, 0.115F, 0.300F);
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
        const float pivotStandoff = std::clamp(hipBulge * 0.30F, 0.0F, 0.010F);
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
        layout.loadedRestOutRad = std::clamp(baseStrapDeg * kDegToRad + bulgeAngle, 4.0F * kDegToRad, 34.0F * kDegToRad);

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
        m_hasPrevPos = false;
        m_hasPrevYaw = false;
    }

    void TetherPendulum::KickReleaseImpulse(const TetherTuning& tuning) noexcept
    {
        const float g = std::isfinite(tuning.motionGain) ? std::clamp(tuning.motionGain, 0.20F, 4.00F) : 1.85F;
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

        const float gain = std::isfinite(tuning.motionGain) ? std::clamp(tuning.motionGain, 0.20F, 4.00F) : 1.85F;
        const float damp = std::isfinite(tuning.damping) ? std::clamp(tuning.damping, 0.15F, 1.00F) : 0.48F;
        const float omega2 = std::isfinite(tuning.stiffness) ? std::clamp(tuning.stiffness, 2.50F, 10.0F) : 4.80F;
        const float maxDeg = std::isfinite(tuning.maxSwingDeg) ? std::clamp(tuning.maxSwingDeg, 4.0F, 36.0F) : 15.5F;
        const float thighGain = std::isfinite(tuning.thighPush) ? std::clamp(tuning.thighPush, 0.00F, 0.70F) : 0.34F;
        const float strideSway = std::isfinite(tuning.strideSway) ? std::clamp(tuning.strideSway, 0.00F, 0.70F) : 0.24F;
        const float speedTrail = std::isfinite(tuning.speedTrail) ? std::clamp(tuning.speedTrail, 0.00F, 0.06F) : 0.022F;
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

        // 5. Link 1 (belt webbing + carabiner) — taut, damped, inward-clamped at dynamicFloor.
        const float maxStrapOut = dynamicFloor + (loaded ? maxDeg : maxDeg * 0.65F) * kDegToRad;
        const float maxStrapTan = (loaded ? maxDeg * 0.78F : maxDeg * 0.50F) * kDegToRad;
        const float targetStrapOut = std::clamp(std::max(dynamicFloor + strideOutLift, gravOut), dynamicFloor, maxStrapOut);
        const float targetStrapTan = std::clamp(gravTan + trailTan * 0.55F + strideTanOffset * 0.50F, -maxStrapTan, maxStrapTan);

        const float omega1 = loaded ? (omega2 * 1.42F) : (omega2 * 2.00F);
        const float zeta1 = loaded ? std::clamp(damp + 0.10F, 0.22F, 1.0F) : std::clamp(damp + 0.20F, 0.30F, 1.0F);
        const float invLever1 = (loaded ? 1.55F : 2.10F) * gain;
        const float ddStrapOut = (omega1 * omega1) * (targetStrapOut - m_pose.strapOutRad)
                               - (2.0F * zeta1 * omega1) * m_strapOutVel
                               + effectiveOutForce * invLever1;
        const float ddStrapTan = (omega1 * omega1) * (targetStrapTan - m_pose.strapTanRad)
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
        } else if (m_pose.strapOutRad > maxStrapOut) {
            m_pose.strapOutRad = maxStrapOut;
            if (m_strapOutVel > 0.0F) m_strapOutVel = 0.0F;
        }
        if (m_pose.strapTanRad < -maxStrapTan) {
            m_pose.strapTanRad = -maxStrapTan;
            if (m_strapTanVel < 0.0F) m_strapTanVel = 0.0F;
        } else if (m_pose.strapTanRad > maxStrapTan) {
            m_pose.strapTanRad = maxStrapTan;
            if (m_strapTanVel > 0.0F) m_strapTanVel = 0.0F;
        }

        // 6. Link 2 (helmet hanging on carabiner cradle) — weighty secondary swing + subtle swivel.
        if (!loaded) {
            m_pose.helmOutRad = 0.0F;
            m_pose.helmTanRad = 0.0F;
            m_pose.helmTwistRad = 0.0F;
            m_helmOutVel = 0.0F;
            m_helmTanVel = 0.0F;
            m_helmTwistVel = 0.0F;
            return;
        }

        const float minHelmOut = -std::min(7.0F, maxDeg * 0.30F) * kDegToRad;
        const float maxHelmOut = (maxDeg * 0.85F) * kDegToRad;
        const float maxHelmTan = (maxDeg * 0.72F) * kDegToRad;
        const float maxHelmTwist = (maxDeg * 0.45F) * kDegToRad;

        const float targetHelmOut = std::clamp((gravOut - m_pose.strapOutRad) * 0.28F + strideOutLift * 0.65F, minHelmOut, maxHelmOut);
        const float targetHelmTan = std::clamp((gravTan - m_pose.strapTanRad) * 0.32F + trailTan * 0.70F + strideTanOffset * 0.65F, -maxHelmTan, maxHelmTan);

        const float zeta2 = damp;
        const float invLever2 = 1.45F * gain;

        const float ddHelmOut = (omega2 * omega2) * (targetHelmOut - m_pose.helmOutRad)
                              - (2.0F * zeta2 * omega2) * m_helmOutVel
                              + effectiveOutForce * invLever2;
        const float ddHelmTan = (omega2 * omega2) * (targetHelmTan - m_pose.helmTanRad)
                              - (2.0F * zeta2 * omega2) * m_helmTanVel
                              + effectiveTanForce * invLever2;

        const float omegaTwist = omega2 * 0.85F;
        const float zetaTwist = std::clamp(damp + 0.08F, 0.20F, 1.0F);
        const float ddTwist = -(omegaTwist * omegaTwist) * m_pose.helmTwistRad
                            - (2.0F * zetaTwist * omegaTwist) * m_helmTwistVel
                            - deadzone(smoothYawAcc, 0.65F) * 0.16F * gain
                            + effectiveTanForce * 0.32F * gain;

        m_helmOutVel += ddHelmOut * dt;
        m_helmTanVel += ddHelmTan * dt;
        m_helmTwistVel += ddTwist * dt;
        m_pose.helmOutRad += m_helmOutVel * dt;
        m_pose.helmTanRad += m_helmTanVel * dt;
        m_pose.helmTwistRad += m_helmTwistVel * dt;

        // Soft hip collision stop: absorb inward momentum calmly against the padded suit.
        const float combinedFloor = dynamicFloor - 0.030F;
        const float minAllowedHelmOut = std::max(minHelmOut, (combinedFloor - m_pose.strapOutRad) / 0.65F);
        if (m_pose.helmOutRad < minAllowedHelmOut) {
            m_pose.helmOutRad = minAllowedHelmOut;
            if (m_helmOutVel < 0.0F) m_helmOutVel = 0.0F;
        } else if (m_pose.helmOutRad > maxHelmOut) {
            m_pose.helmOutRad = maxHelmOut;
            if (m_helmOutVel > 0.0F) m_helmOutVel = 0.0F;
        }
        if (m_pose.helmTanRad < -maxHelmTan) {
            m_pose.helmTanRad = -maxHelmTan;
            if (m_helmTanVel < 0.0F) m_helmTanVel = 0.0F;
        } else if (m_pose.helmTanRad > maxHelmTan) {
            m_pose.helmTanRad = maxHelmTan;
            if (m_helmTanVel > 0.0F) m_helmTanVel = 0.0F;
        }
        if (m_pose.helmTwistRad < -maxHelmTwist) {
            m_pose.helmTwistRad = -maxHelmTwist;
            if (m_helmTwistVel < 0.0F) m_helmTwistVel = 0.0F;
        } else if (m_pose.helmTwistRad > maxHelmTwist) {
            m_pose.helmTwistRad = maxHelmTwist;
            if (m_helmTwistVel > 0.0F) m_helmTwistVel = 0.0F;
        }
    }
} // namespace SuitProtocol
