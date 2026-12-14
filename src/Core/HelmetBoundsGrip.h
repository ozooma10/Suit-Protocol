#pragma once

#include "Core/GripMotion.h"
#include "Core/HelmetModelFits.h"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace SuitProtocol::Grip
{
    struct GroundGeometryPart
    {
        // Accumulated local-to-root transform inside the ground NIF.
        // Row-major column-vector rotation; translation in metres.
        std::array<float, 9> rotation{ 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        std::array<float, 3> translation{};
        float scale{ 1.0F };

        bool hasBounds{};
        std::array<float, 3> boundCenter{};
        std::array<float, 3> boundHalfExtents{};

        bool hasSkin{};
        std::uint32_t lod0Vertices{};
        std::string lod0MeshPath; // Normalized "geometries/<dir>/<hash>.mesh" when external.
    };

    struct HelmetProfile
    {
        // All coordinates in metres in R_AnimObject1 (Constellation ground) space.
        double leftPalmX{};
        double rightPalmX{};
        double leftTipX{};
        double rightTipX{};
        std::array<double, 3> center{};
        double halfWidthX{};
        double halfDepthY{};
        double halfHeightZ{};
        bool fromMesh{};
        bool hasTipBand{};
        double waistCradleZ{};
        bool hasWaistCradle{};
        double waistBackZ{};
        bool hasWaistBack{};
        bool hasWideBrim{};
        double brimLeftX{};
        double brimRightX{};
        double brimSideZ{};
        bool hasShiftedZ{};
        double hipBodyProj{};
        bool hasHipBodyProj{};
        // Chin-collar rim hook point in R_AnimObject1 (Constellation ground) space (metres),
        // sampled in the bottom 2.5 cm collar band at azimuth +115 deg (Candidate B chin-collar hang).
        std::array<double, 3> collarHookPoint{};
        std::array<double, 3> collarRimOut{ -0.42261826, 0.90630779, 0.0 };
        double collarOuterRadius{};
        bool hasCollarHook{};
        // Inward travel of the right wrist in the underarm hold, in metres.
        float waistInset{};
    };

    struct WaistHoldPose
    {
        // Local adjustment in R_AnimObject1 (Constellation ground) space:
        // pitch around helmet +X through pivot (metres), followed by translation (metres).
        float pitchRad{};
        std::array<float, 3> pivot{};
        std::array<float, 3> translation{};
    };

    using MeshBytesLoader = std::function<std::vector<std::uint8_t>(const std::string&)>;

    // Parse Starfield NIF (v20.2.0.7, bsVersion 170..180) and return every BSGeometry
    // block with its root-space transform, AABB, and optional LOD0 .mesh resource path.
    std::vector<GroundGeometryPart> ParseGroundNifGeometry(std::span<const std::uint8_t> nif);

    // Unpack quantized int16 vertex positions (metres) from a Starfield .mesh resource.
    std::vector<std::array<float, 3>> ReadMeshVertices(std::span<const std::uint8_t> mesh);

    // Returns true when any ground BSGeometry carries a NIF skin reference or
    // references an external LOD0 .mesh with vertex skin weights (weightsPerVertex > 0).
    // Rigidly attaching such a ground model to an actor skeleton causes undefined
    // skinning behavior in Starfield's renderer.
    bool HasSkinnedGroundGeometry(std::span<const GroundGeometryPart> parts,
                                  const MeshBytesLoader& loadMesh);

    // Load and transform LOD0 .mesh vertices into NIF root space for each geometry part.
    // Returns empty when any part is skinned, reporting that via outHasSkinnedGeometry.
    std::vector<std::vector<std::array<float, 3>>> LoadGroundPartVertices(
        std::span<const GroundGeometryPart> parts,
        const MeshBytesLoader& loadMesh,
        bool* outHasSkinnedGeometry = nullptr);

    // Fast AABB-only bounds profile from already-parsed NIF geometry parts (no .mesh I/O).
    std::optional<HelmetProfile> MeasureBoundsFromParts(std::span<const GroundGeometryPart> parts,
                                                        const HelmetModelFit* fit) noexcept;

    // Measure a helmet's side and crown profile from cached NIF-root-space part vertices,
    // falling back to AABB bounds when mesh extraction cannot supply a valid palm band.
    std::optional<HelmetProfile> MeasureHelmetProfileFromVertices(
        std::span<const GroundGeometryPart> parts,
        std::span<const std::vector<std::array<float, 3>>> partVertices,
        const HelmetModelFit* fit);

    // Measure a helmet's side and crown profile from already-parsed NIF geometry parts,
    // streaming external .mesh vertices via loadMesh when available or falling back to AABBs.
    std::optional<HelmetProfile> MeasureHelmetProfileFromParts(std::span<const GroundGeometryPart> parts,
                                                               const HelmetModelFit* fit,
                                                               const MeshBytesLoader& loadMesh = {});

    // Convenience overload that parses nif and measures its profile in one call.
    std::optional<HelmetProfile> MeasureHelmetProfile(std::span<const std::uint8_t> nif,
                                                      const HelmetModelFit* fit,
                                                      const MeshBytesLoader& loadMesh = {});

    // Convert a measured helmet profile into a parametric Adjustment on top of
    // the constellation-v1 base grip.
    Adjustment EstimateParametricAdjustment(const HelmetProfile& profile) noexcept;

    // Estimate a translation-only centering correction for an unfitted ground NIF
    // whose raw centroid differs noticeably from Constellation's reference shell.
    std::optional<HelmetModelFit> EstimateAutoCenterFit(const HelmetProfile& rawGroundProfile) noexcept;

    // Estimate a rear-right outward nudge in C_Hips local coordinates (metres) so
    // wider/deeper helmets clear the resting right glove and thigh when stowed.
    std::optional<std::array<float, 3>> EstimateHipClearanceOffset(const HelmetProfile& profile) noexcept;

    // Estimate a local rigid pose in R_AnimObject1 (Constellation ground) space
    // to tuck short or backward-pitched helmets naturally into the cupped waist
    // hand and forearm without altering head-contact alignment.
    std::optional<WaistHoldPose> EstimateWaistHoldPose(const HelmetProfile& profile) noexcept;

    // Right-multiply a column-major 4x4 R_AnimObject1 local transform by a weighted
    // waist-hold pose (pitch around pivot + translation). Ignores non-finite input.
    void ApplyWaistHoldCarrierPose(float* shellMatrix, const WaistHoldPose& pose, float weight) noexcept;
} // namespace SuitProtocol::Grip
