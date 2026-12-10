#pragma once

// Engine-free Starfield rig math, actor-local bone/mesh transform projection,
// frame-to-frame discontinuity tracking, and CSV formatting for Suit Protocol
// pose/mesh lifecycle telemetry captures.
//
// Starfield NiTransform layout (16 floats, 64 bytes):
//   [0..2]   rotation row 0 (pad [3])   -- column 0 of column-vector rotation R
//   [4..6]   rotation row 1 (pad [7])   -- column 1 of column-vector rotation R
//   [8..10]  rotation row 2 (pad [11])  -- column 2 of column-vector rotation R
//   [12..14] translation (x, y, z)
//   [15]     uniform scale
// Rotation acts on row vectors: v_out = v.x * row0 + v.y * row1 + v.z * row2.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>

namespace SuitProtocol::Telemetry
{
    struct Vec3
    {
        float x{};
        float y{};
        float z{};

        [[nodiscard]] bool IsFinite() const noexcept
        {
            return std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
        }
    };

    inline Vec3 operator+(const Vec3& a, const Vec3& b) noexcept { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
    inline Vec3 operator-(const Vec3& a, const Vec3& b) noexcept { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
    inline Vec3 operator*(const Vec3& a, float s) noexcept { return { a.x * s, a.y * s, a.z * s }; }

    [[nodiscard]] inline float Dot(const Vec3& a, const Vec3& b) noexcept
    {
        return a.x * b.x + a.y * b.y + a.z * b.z;
    }

    [[nodiscard]] inline float Length(const Vec3& v) noexcept
    {
        return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    }

    struct Quat
    {
        float x{};
        float y{};
        float z{};
        float w{ 1.0F };
    };

    struct Transform
    {
        Vec3 row0{ 1.0F, 0.0F, 0.0F };
        Vec3 row1{ 0.0F, 1.0F, 0.0F };
        Vec3 row2{ 0.0F, 0.0F, 1.0F };
        Vec3 pos{};
        float scale{ 1.0F };

        [[nodiscard]] bool IsValid() const noexcept
        {
            return row0.IsFinite() && row1.IsFinite() && row2.IsFinite() &&
                   pos.IsFinite() && std::isfinite(scale) && scale > 1e-6F;
        }
    };

    [[nodiscard]] inline std::optional<Transform> ReadNiTransform(const float* slot16) noexcept
    {
        if (!slot16) return std::nullopt;
        Transform t{
            .row0 = { slot16[0], slot16[1], slot16[2] },
            .row1 = { slot16[4], slot16[5], slot16[6] },
            .row2 = { slot16[8], slot16[9], slot16[10] },
            .pos = { slot16[12], slot16[13], slot16[14] },
            .scale = slot16[15],
        };
        return t.IsValid() ? std::optional<Transform>{ t } : std::nullopt;
    }

    [[nodiscard]] inline Vec3 RotateRowVec(const Transform& t, const Vec3& v) noexcept
    {
        return {
            v.x * t.row0.x + v.y * t.row1.x + v.z * t.row2.x,
            v.x * t.row0.y + v.y * t.row1.y + v.z * t.row2.y,
            v.x * t.row0.z + v.y * t.row1.z + v.z * t.row2.z,
        };
    }

    [[nodiscard]] inline Vec3 TransformPoint(const Transform& parent, const Vec3& local) noexcept
    {
        return parent.pos + RotateRowVec(parent, local) * parent.scale;
    }

    [[nodiscard]] inline Vec3 InversePoint(const Transform& parent, const Vec3& world) noexcept
    {
        const Vec3 d = world - parent.pos;
        const float invScale = parent.scale > 1e-6F ? (1.0F / parent.scale) : 1.0F;
        return {
            Dot(d, parent.row0) * invScale,
            Dot(d, parent.row1) * invScale,
            Dot(d, parent.row2) * invScale,
        };
    }

    [[nodiscard]] inline Transform Compose(const Transform& parent, const Transform& local) noexcept
    {
        return {
            .row0 = RotateRowVec(parent, local.row0),
            .row1 = RotateRowVec(parent, local.row1),
            .row2 = RotateRowVec(parent, local.row2),
            .pos = TransformPoint(parent, local.pos),
            .scale = parent.scale * local.scale,
        };
    }

    // Express `world` in `parent`'s local coordinate frame (assuming orthonormal rotation rows on parent).
    [[nodiscard]] inline Transform RelativeTo(const Transform& parent, const Transform& world) noexcept
    {
        auto invRot = [&](const Vec3& r) noexcept -> Vec3 {
            return { Dot(r, parent.row0), Dot(r, parent.row1), Dot(r, parent.row2) };
        };
        const float invScale = parent.scale > 1e-6F ? (1.0F / parent.scale) : 1.0F;
        return {
            .row0 = invRot(world.row0),
            .row1 = invRot(world.row1),
            .row2 = invRot(world.row2),
            .pos = InversePoint(parent, world.pos),
            .scale = world.scale * invScale,
        };
    }

    [[nodiscard]] inline Quat MatrixToUnitQuat(const Transform& t) noexcept
    {
        auto norm = [](Vec3 v) noexcept -> Vec3 {
            const float n = Length(v);
            if (!std::isfinite(n) || n < 1e-6F) return { 0.0F, 0.0F, 0.0F };
            return v * (1.0F / n);
        };
        const Vec3 c0 = norm(t.row0);
        const Vec3 c1 = norm(t.row1);
        const Vec3 c2 = norm(t.row2);
        const float m00 = c0.x, m10 = c0.y, m20 = c0.z;
        const float m01 = c1.x, m11 = c1.y, m21 = c1.z;
        const float m02 = c2.x, m12 = c2.y, m22 = c2.z;
        const float trace = m00 + m11 + m22;
        float x = 0.0F, y = 0.0F, z = 0.0F, w = 1.0F;
        if (trace > 0.0F) {
            const float s = std::sqrt(trace + 1.0F) * 2.0F;
            w = 0.25F * s;
            x = (m21 - m12) / s;
            y = (m02 - m20) / s;
            z = (m10 - m01) / s;
        } else if (m00 > m11 && m00 > m22) {
            const float s = std::sqrt(std::max(1e-12F, 1.0F + m00 - m11 - m22)) * 2.0F;
            w = (m21 - m12) / s;
            x = 0.25F * s;
            y = (m01 + m10) / s;
            z = (m02 + m20) / s;
        } else if (m11 > m22) {
            const float s = std::sqrt(std::max(1e-12F, 1.0F + m11 - m00 - m22)) * 2.0F;
            w = (m02 - m20) / s;
            x = (m01 + m10) / s;
            y = 0.25F * s;
            z = (m12 + m21) / s;
        } else {
            const float s = std::sqrt(std::max(1e-12F, 1.0F + m22 - m00 - m11)) * 2.0F;
            w = (m10 - m01) / s;
            x = (m02 + m20) / s;
            y = (m12 + m21) / s;
            z = 0.25F * s;
        }
        const float n = std::sqrt(x * x + y * y + z * z + w * w);
        if (!std::isfinite(n) || n < 1e-6F) return {};
        const float inv = 1.0F / n;
        return { x * inv, y * inv, z * inv, w * inv };
    }

    [[nodiscard]] inline float QuatAngleDeg(const Quat& a, const Quat& b) noexcept
    {
        const float d = std::clamp(std::abs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w), 0.0F, 1.0F);
        return 2.0F * std::acos(d) * (180.0F / std::numbers::pi_v<float>);
    }

    struct ArmMetrics
    {
        float elbowDeg{};
        float poleAzDeg{};
        float poleElDeg{};
        float reachRatio{};
        bool valid{};
    };

    // Compute elbow flexion angle, elbow pole azimuth/elevation in actor-root space
    // (+X right, +Y forward, +Z up), and arm reach ratio from final rendered joint positions.
    [[nodiscard]] inline ArmMetrics ComputeArmMetrics(const Vec3& shoulder, const Vec3& elbow, const Vec3& wrist) noexcept
    {
        ArmMetrics out{};
        const Vec3 u = shoulder - elbow;
        const Vec3 v = wrist - elbow;
        const float a = Length(u);
        const float b = Length(v);
        const Vec3 sw = wrist - shoulder;
        const float dist = Length(sw);
        if (!std::isfinite(a) || !std::isfinite(b) || !std::isfinite(dist) || a < 1e-4F || b < 1e-4F || dist < 1e-4F) {
            return out;
        }
        constexpr float kRadToDeg = 180.0F / std::numbers::pi_v<float>;
        const float cosE = std::clamp(Dot(u, v) / (a * b), -1.0F, 1.0F);
        out.elbowDeg = std::acos(cosE) * kRadToDeg;
        out.reachRatio = dist / (a + b);

        const Vec3 dir = sw * (1.0F / dist);
        const Vec3 se = elbow - shoulder;
        const Vec3 poleRaw = se - dir * Dot(se, dir);
        const float poleLen = Length(poleRaw);
        if (poleLen > 1e-5F) {
            const Vec3 p = poleRaw * (1.0F / poleLen);
            out.poleAzDeg = std::atan2(p.y, p.x) * kRadToDeg;
            out.poleElDeg = std::asin(std::clamp(p.z, -1.0F, 1.0F)) * kRadToDeg;
        }
        out.valid = true;
        return out;
    }

    // Tracked skeleton bones for lifecycle & arm/torso snap analysis.
    enum class TrackedBone : std::size_t
    {
        Hips = 0,
        Spine,
        Spine1,
        Spine2,
        Chest,
        Neck,
        Head,
        LClavicle,
        LBiceps,
        LForearm,
        LWrist,
        RClavicle,
        RBiceps,
        RForearm,
        RWrist,
        RWristTwist,
        RAnimObject1,
        Count
    };

    inline constexpr std::size_t kTrackedBoneCount = static_cast<std::size_t>(TrackedBone::Count);

    inline constexpr std::array<const char*, kTrackedBoneCount> kTrackedBoneNames{
        "C_Hips",
        "C_Spine",
        "C_Spine1",
        "C_Spine2",
        "C_Chest",
        "C_Neck",
        "C_Head",
        "L_Clavicle",
        "L_Biceps",
        "L_Forearm",
        "L_Wrist",
        "R_Clavicle",
        "R_Biceps",
        "R_Forearm",
        "R_Wrist",
        "R_Wrist_Twist",
        "R_AnimObject1"
    };

    struct BoneSample
    {
        bool valid{};
        Vec3 actorPos{};       // Final rendered position in actor-root local space (m)
        Quat actorRot{};       // Final rendered orientation in actor-root local space
        Vec3 localPos{};       // Post-stamp rig->local translation (m)
        Quat localRot{};       // Post-stamp rig->local rotation
        float dPosMm{};        // Frame-to-frame actor-root position step (mm)
        float dLocalRotDeg{};  // Frame-to-frame local rotation step (deg)
        float dActorRotDeg{};  // Frame-to-frame actor-root orientation step (deg)
    };

    struct MeshSample
    {
        bool visible{};
        float scale{};
        Vec3 actorPos{};
        Quat actorRot{};
        float dPosMm{};
        float dRotDeg{};
    };

    struct TelemetryRow
    {
        std::uint32_t frame{};
        double timeSec{};
        float dtMs{};
        std::uint32_t engineFrame{};
        std::uint32_t marker{};

        std::string phase;
        std::string carrier;
        std::uint8_t holding{};
        std::uint8_t redirecting{};
        std::int32_t sceneHandle{};
        std::string nodeId;
        float clipTimeSec{ -1.0F };
        float clipFrame{ -1.0F };
        float clipDurationSec{ -1.0F };
        float clipSpeed{};
        std::string cues;

        std::uint8_t visualSealed{};
        std::string proxyLoc;
        std::string tetherTrack;
        std::uint8_t pickupBlend{};
        std::string stowHandoff;
        std::uint8_t camera1P{};

        float tetherStrapOutDeg{};
        float tetherStrapTanDeg{};
        float tetherHelmOutDeg{};
        float tetherHelmTanDeg{};
        float tetherHelmTwistDeg{};

        Vec3 actorWorldPos{};
        float actorYawDeg{};

        std::array<BoneSample, kTrackedBoneCount> bones{};
        ArmMetrics rightArm{};

        MeshSample sceneProp{};
        MeshSample hipProxy{};
        std::uint8_t tetherVisible{};
        Vec3 tetherPivotActorPos{};
        Vec3 tetherCradleActorPos{};

        float propProxyGapMm{ -1.0F };
        float propProxyAngDeg{ -1.0F };
    };

    struct CaptureSummary
    {
        std::uint32_t frames{};
        float maxRElbowPosMm{};
        std::uint32_t maxRElbowPosFrame{};
        float maxRWristPosMm{};
        std::uint32_t maxRWristPosFrame{};
        float maxCarrierPosMm{};
        std::uint32_t maxCarrierPosFrame{};
        float maxLocalRotDeg{};
        std::uint32_t maxLocalRotFrame{};
        const char* maxLocalRotBone{ "-" };
        float maxPropPosMm{};
        std::uint32_t maxPropPosFrame{};
        float maxProxyPosMm{};
        std::uint32_t maxProxyPosFrame{};
        float maxHandoffGapMm{};
        std::uint32_t maxHandoffGapFrame{};
        std::uint32_t snapEventsOver10Deg{};

        void Observe(const TelemetryRow& row) noexcept
        {
            ++frames;
            if (row.frame == 0) return;

            const auto& rEl = row.bones[static_cast<std::size_t>(TrackedBone::RForearm)];
            const auto& rWr = row.bones[static_cast<std::size_t>(TrackedBone::RWrist)];
            const auto& ao = row.bones[static_cast<std::size_t>(TrackedBone::RAnimObject1)];
            if (rEl.valid && rEl.dPosMm > maxRElbowPosMm) {
                maxRElbowPosMm = rEl.dPosMm;
                maxRElbowPosFrame = row.frame;
            }
            if (rWr.valid && rWr.dPosMm > maxRWristPosMm) {
                maxRWristPosMm = rWr.dPosMm;
                maxRWristPosFrame = row.frame;
            }
            if (ao.valid && ao.dPosMm > maxCarrierPosMm) {
                maxCarrierPosMm = ao.dPosMm;
                maxCarrierPosFrame = row.frame;
            }

            float frameWorstRot = 0.0F;
            for (std::size_t i = 0; i < kTrackedBoneCount; ++i) {
                const auto& b = row.bones[i];
                if (!b.valid) continue;
                if (b.dLocalRotDeg > frameWorstRot) frameWorstRot = b.dLocalRotDeg;
                if (b.dLocalRotDeg > maxLocalRotDeg) {
                    maxLocalRotDeg = b.dLocalRotDeg;
                    maxLocalRotFrame = row.frame;
                    maxLocalRotBone = kTrackedBoneNames[i];
                }
            }
            if (frameWorstRot > 10.0F) ++snapEventsOver10Deg;

            if (row.sceneProp.visible && row.sceneProp.dPosMm > maxPropPosMm) {
                maxPropPosMm = row.sceneProp.dPosMm;
                maxPropPosFrame = row.frame;
            }
            if (row.hipProxy.visible && row.hipProxy.dPosMm > maxProxyPosMm) {
                maxProxyPosMm = row.hipProxy.dPosMm;
                maxProxyPosFrame = row.frame;
            }
            if (row.propProxyGapMm >= 0.0F && row.propProxyGapMm > maxHandoffGapMm) {
                maxHandoffGapMm = row.propProxyGapMm;
                maxHandoffGapFrame = row.frame;
            }
        }
    };

    inline std::string SanitizeCsvToken(std::string_view text)
    {
        std::string out;
        out.reserve(text.size());
        for (char c : text) {
            if (c == ',' || c == '\r' || c == '\n' || c == '"') out.push_back(';');
            else out.push_back(c);
        }
        return out;
    }

    inline constexpr const char* kCsvHeader =
        "frame,time_s,dt_ms,engine_frame,marker,"
        "phase,carrier,holding,redirecting,scene_handle,node_id,clip_time_s,clip_frame,clip_dur_s,clip_speed,cues,"
        "visual_sealed,proxy_loc,tether_track,pickup_blend,stow_handoff,camera_1p,"
        "tether_strap_out_deg,tether_strap_tan_deg,tether_helm_out_deg,tether_helm_tan_deg,tether_helm_twist_deg,"
        "actor_x,actor_y,actor_z,actor_yaw_deg,"
        // Spine / chest / head / left arm summary (actor-root pos + local/world rot jumps)
        "hips_ax,hips_ay,hips_az,hips_drot_deg,"
        "spine_drot_deg,spine1_drot_deg,spine2_drot_deg,"
        "chest_ax,chest_ay,chest_az,chest_dpos_mm,chest_dlrot_deg,chest_darot_deg,"
        "head_ax,head_ay,head_az,head_dlrot_deg,"
        "l_elbow_ax,l_elbow_ay,l_elbow_az,l_wrist_ax,l_wrist_ay,l_wrist_az,"
        "l_biceps_dlrot_deg,l_forearm_dlrot_deg,l_wrist_dlrot_deg,"
        // Full right arm + carrier chain (actor-root pos, local quat, local/world rot & pos jumps)
        "r_clav_ax,r_clav_ay,r_clav_az,r_clav_dlrot_deg,r_clav_darot_deg,"
        "r_biceps_ax,r_biceps_ay,r_biceps_az,r_biceps_lqx,r_biceps_lqy,r_biceps_lqz,r_biceps_lqw,r_biceps_dlrot_deg,r_biceps_darot_deg,"
        "r_elbow_ax,r_elbow_ay,r_elbow_az,r_elbow_dpos_mm,r_forearm_lqx,r_forearm_lqy,r_forearm_lqz,r_forearm_lqw,r_forearm_dlrot_deg,r_forearm_darot_deg,"
        "r_wrist_ax,r_wrist_ay,r_wrist_az,r_wrist_dpos_mm,r_wrist_lqx,r_wrist_lqy,r_wrist_lqz,r_wrist_lqw,r_wrist_dlrot_deg,r_wrist_darot_deg,"
        "r_wrist_twist_dlrot_deg,"
        "carrier_ax,carrier_ay,carrier_az,carrier_dpos_mm,carrier_ltx,carrier_lty,carrier_ltz,carrier_lqx,carrier_lqy,carrier_lqz,carrier_lqw,carrier_dlrot_deg,carrier_darot_deg,"
        // Derived right-arm geometry (directly exposes elbow pole / flexion / reach pops)
        "r_elbow_deg,r_pole_az_deg,r_pole_el_deg,r_reach_ratio,"
        // Rendered helmet meshes & carabiner in actor-root space
        "prop_vis,prop_scale,prop_ax,prop_ay,prop_az,prop_dpos_mm,prop_drot_deg,"
        "proxy_vis,proxy_scale,proxy_ax,proxy_ay,proxy_az,proxy_dpos_mm,proxy_drot_deg,"
        "prop_proxy_gap_mm,prop_proxy_ang_deg,"
        "tether_vis,tether_pivot_ax,tether_pivot_ay,tether_pivot_az,tether_cradle_ax,tether_cradle_ay,tether_cradle_az\n";

    inline std::string FormatCsvRow(const TelemetryRow& r)
    {
        const auto& b = [&](TrackedBone idx) noexcept -> const BoneSample& {
            return r.bones[static_cast<std::size_t>(idx)];
        };
        const auto& hips = b(TrackedBone::Hips);
        const auto& sp0 = b(TrackedBone::Spine);
        const auto& sp1 = b(TrackedBone::Spine1);
        const auto& sp2 = b(TrackedBone::Spine2);
        const auto& chest = b(TrackedBone::Chest);
        const auto& head = b(TrackedBone::Head);
        const auto& lBic = b(TrackedBone::LBiceps);
        const auto& lFor = b(TrackedBone::LForearm);
        const auto& lWr = b(TrackedBone::LWrist);
        const auto& rClav = b(TrackedBone::RClavicle);
        const auto& rBic = b(TrackedBone::RBiceps);
        const auto& rFor = b(TrackedBone::RForearm);
        const auto& rWr = b(TrackedBone::RWrist);
        const auto& rTw = b(TrackedBone::RWristTwist);
        const auto& ao = b(TrackedBone::RAnimObject1);

        const std::string phase = SanitizeCsvToken(r.phase);
        const std::string carrier = SanitizeCsvToken(r.carrier);
        const std::string nodeId = SanitizeCsvToken(r.nodeId);
        const std::string cues = SanitizeCsvToken(r.cues);
        const std::string proxyLoc = SanitizeCsvToken(r.proxyLoc);
        const std::string tetherTrack = SanitizeCsvToken(r.tetherTrack);
        const std::string stowHandoff = SanitizeCsvToken(r.stowHandoff);

        char buf[2560];
        const int n = std::snprintf(
            buf, sizeof(buf),
            "%u,%.6f,%.3f,%u,%u,"
            "%s,%s,%u,%u,%d,%s,%.5f,%.2f,%.4f,%.3f,%s,"
            "%u,%s,%s,%u,%s,%u,"
            "%.2f,%.2f,%.2f,%.2f,%.2f,"
            "%.4f,%.4f,%.4f,%.2f,"
            // spine/chest/head/left
            "%.5f,%.5f,%.5f,%.3f,"
            "%.3f,%.3f,%.3f,"
            "%.5f,%.5f,%.5f,%.2f,%.3f,%.3f,"
            "%.5f,%.5f,%.5f,%.3f,"
            "%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,"
            "%.3f,%.3f,%.3f,"
            // right arm + carrier
            "%.5f,%.5f,%.5f,%.3f,%.3f,"
            "%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.3f,%.3f,"
            "%.5f,%.5f,%.5f,%.2f,%.5f,%.5f,%.5f,%.5f,%.3f,%.3f,"
            "%.5f,%.5f,%.5f,%.2f,%.5f,%.5f,%.5f,%.5f,%.3f,%.3f,"
            "%.3f,"
            "%.5f,%.5f,%.5f,%.2f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.3f,%.3f,"
            // arm geometry
            "%.2f,%.2f,%.2f,%.4f,"
            // meshes
            "%u,%.4f,%.5f,%.5f,%.5f,%.2f,%.3f,"
            "%u,%.4f,%.5f,%.5f,%.5f,%.2f,%.3f,"
            "%.2f,%.2f,"
            "%u,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f\n",
            r.frame, r.timeSec, r.dtMs, r.engineFrame, r.marker,
            phase.c_str(), carrier.c_str(), static_cast<unsigned>(r.holding), static_cast<unsigned>(r.redirecting),
            r.sceneHandle, nodeId.c_str(), r.clipTimeSec, r.clipFrame, r.clipDurationSec, r.clipSpeed, cues.c_str(),
            static_cast<unsigned>(r.visualSealed), proxyLoc.c_str(), tetherTrack.c_str(),
            static_cast<unsigned>(r.pickupBlend), stowHandoff.c_str(), static_cast<unsigned>(r.camera1P),
            r.tetherStrapOutDeg, r.tetherStrapTanDeg, r.tetherHelmOutDeg, r.tetherHelmTanDeg, r.tetherHelmTwistDeg,
            r.actorWorldPos.x, r.actorWorldPos.y, r.actorWorldPos.z, r.actorYawDeg,
            // spine/chest/head/left
            hips.actorPos.x, hips.actorPos.y, hips.actorPos.z, hips.dLocalRotDeg,
            sp0.dLocalRotDeg, sp1.dLocalRotDeg, sp2.dLocalRotDeg,
            chest.actorPos.x, chest.actorPos.y, chest.actorPos.z, chest.dPosMm, chest.dLocalRotDeg, chest.dActorRotDeg,
            head.actorPos.x, head.actorPos.y, head.actorPos.z, head.dLocalRotDeg,
            lFor.actorPos.x, lFor.actorPos.y, lFor.actorPos.z, lWr.actorPos.x, lWr.actorPos.y, lWr.actorPos.z,
            lBic.dLocalRotDeg, lFor.dLocalRotDeg, lWr.dLocalRotDeg,
            // right arm + carrier
            rClav.actorPos.x, rClav.actorPos.y, rClav.actorPos.z, rClav.dLocalRotDeg, rClav.dActorRotDeg,
            rBic.actorPos.x, rBic.actorPos.y, rBic.actorPos.z,
            rBic.localRot.x, rBic.localRot.y, rBic.localRot.z, rBic.localRot.w, rBic.dLocalRotDeg, rBic.dActorRotDeg,
            rFor.actorPos.x, rFor.actorPos.y, rFor.actorPos.z, rFor.dPosMm,
            rFor.localRot.x, rFor.localRot.y, rFor.localRot.z, rFor.localRot.w, rFor.dLocalRotDeg, rFor.dActorRotDeg,
            rWr.actorPos.x, rWr.actorPos.y, rWr.actorPos.z, rWr.dPosMm,
            rWr.localRot.x, rWr.localRot.y, rWr.localRot.z, rWr.localRot.w, rWr.dLocalRotDeg, rWr.dActorRotDeg,
            rTw.dLocalRotDeg,
            ao.actorPos.x, ao.actorPos.y, ao.actorPos.z, ao.dPosMm,
            ao.localPos.x, ao.localPos.y, ao.localPos.z,
            ao.localRot.x, ao.localRot.y, ao.localRot.z, ao.localRot.w, ao.dLocalRotDeg, ao.dActorRotDeg,
            // arm geometry
            r.rightArm.elbowDeg, r.rightArm.poleAzDeg, r.rightArm.poleElDeg, r.rightArm.reachRatio,
            // meshes
            static_cast<unsigned>(r.sceneProp.visible), r.sceneProp.scale,
            r.sceneProp.actorPos.x, r.sceneProp.actorPos.y, r.sceneProp.actorPos.z, r.sceneProp.dPosMm, r.sceneProp.dRotDeg,
            static_cast<unsigned>(r.hipProxy.visible), r.hipProxy.scale,
            r.hipProxy.actorPos.x, r.hipProxy.actorPos.y, r.hipProxy.actorPos.z, r.hipProxy.dPosMm, r.hipProxy.dRotDeg,
            r.propProxyGapMm, r.propProxyAngDeg,
            static_cast<unsigned>(r.tetherVisible),
            r.tetherPivotActorPos.x, r.tetherPivotActorPos.y, r.tetherPivotActorPos.z,
            r.tetherCradleActorPos.x, r.tetherCradleActorPos.y, r.tetherCradleActorPos.z);
        if (n <= 0) return {};
        return std::string(buf, static_cast<std::size_t>(std::min<int>(n, static_cast<int>(sizeof(buf) - 1))));
    }

    enum class CaptureMode : std::uint8_t
    {
        Idle = 0,
        Manual,
        Auto
    };

    enum class AutoCaptureAction : std::uint8_t
    {
        None = 0,
        StartAuto,
        FlushAuto
    };

    struct AutoCaptureController
    {
        double tailSeconds{ 2.0 };
        CaptureMode mode{ CaptureMode::Idle };
        bool waitingTail{};
        double idleSinceSec{};

        void Reset() noexcept
        {
            mode = CaptureMode::Idle;
            waitingTail = false;
            idleSinceSec = 0.0;
        }

        void OnManualStarted() noexcept
        {
            mode = CaptureMode::Manual;
            waitingTail = false;
            idleSinceSec = 0.0;
        }

        void OnStopped() noexcept
        {
            Reset();
        }

        AutoCaptureAction Update(bool motionActive, bool paused, double nowSeconds) noexcept
        {
            if (mode == CaptureMode::Manual) {
                return AutoCaptureAction::None;
            }
            if (paused) {
                // Pause the settle countdown across menus/dialogue/photo mode so pausing
                // mid-transition never splits an active capture into two CSVs.
                if (mode == CaptureMode::Auto && waitingTail) {
                    idleSinceSec = nowSeconds;
                }
                return AutoCaptureAction::None;
            }
            if (motionActive) {
                waitingTail = false;
                idleSinceSec = 0.0;
                if (mode == CaptureMode::Idle) {
                    mode = CaptureMode::Auto;
                    return AutoCaptureAction::StartAuto;
                }
                return AutoCaptureAction::None;
            }
            if (mode != CaptureMode::Auto) {
                return AutoCaptureAction::None;
            }
            if (!waitingTail) {
                waitingTail = true;
                idleSinceSec = nowSeconds;
                return AutoCaptureAction::None;
            }
            if (nowSeconds - idleSinceSec >= tailSeconds) {
                Reset();
                return AutoCaptureAction::FlushAuto;
            }
            return AutoCaptureAction::None;
        }
    };

    inline std::string SanitizeCaptureTag(std::string_view nodeId)
    {
        if (nodeId.empty()) return {};
        constexpr std::string_view kPrefixes[]{
            "suitprotocol.route.helmet.",
            "suitprotocol.helmet.",
            "suitprotocol."
        };
        for (const auto prefix : kPrefixes) {
            if (nodeId.starts_with(prefix)) {
                nodeId.remove_prefix(prefix.size());
                break;
            }
        }
        std::string out;
        out.reserve(nodeId.size());
        for (const char ch : nodeId) {
            if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                (ch >= '0' && ch <= '9') || ch == '_' || ch == '-') {
                out.push_back(ch);
            } else if (ch == '.' || ch == '/' || ch == ':') {
                if (!out.empty() && out.back() != '_') out.push_back('_');
            }
            if (out.size() >= 48) break;
        }
        while (!out.empty() && out.back() == '_') out.pop_back();
        return out;
    }
} // namespace SuitProtocol::Telemetry
