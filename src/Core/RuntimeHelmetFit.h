#pragma once

#include "Core/HelmetBoundsGrip.h"
#include "Core/HelmetModelFits.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace SuitProtocol::Grip
{
    struct WornBoneSkin
    {
        std::string boneName;
        // Row-major column-vector rotation and translation from BSSkin::BoneData (metres).
        std::array<float, 9> rotation{ 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        std::array<float, 3> translation{};
        float scale{ 1.0F };
    };

    struct WornGeometryPart
    {
        std::uint32_t lod0Vertices{};
        std::string lod0MeshPath; // Normalized "geometries/<dir>/<hash>.mesh" when external.
        std::vector<WornBoneSkin> bones;
        std::string shape;
        std::optional<std::uint32_t> embeddedHeadVertices;
    };

    // Mixed shapes can contain both a faceplate and a flexible neck seal.
    // Each non-head bone gets a private fixed pose relative to the prop.
    inline constexpr std::size_t kMaxFixedAnchors = 32;
    struct FixedBone
    {
        std::uint32_t index;
        ModelPlacement placement;
    };
    struct HeadPiece
    {
        std::string shape;
        std::uint32_t boneCount;
        std::vector<FixedBone> fixed;
    };
    std::vector<HeadPiece> RigidHeadPieces(std::span<const WornGeometryPart> parts, const MeshBytesLoader& load);
    ModelPlacement HeadInPropSpace() noexcept;

    struct RuntimeFitResult
    {
        HelmetModelFit fit;
        std::string matchedWorn;
        bool exact{};
        float residualMm{};     // Max vertex error (exact) or forward p95 error (ICP).
        float reverseCoverage{}; // Fraction [0, 1] of ground vertices matched (1.0 for exact).
        std::uint32_t rigidVertices{};
    };

    using GroundPartVertices = std::vector<std::vector<std::array<float, 3>>>;
    using GeometricHelmetFitJob = std::move_only_function<std::optional<RuntimeFitResult>()>;

    // Parse a skinned Starfield NIF (v20.2.0.7, bsVersion 170..180) and return every
    // BSGeometry block carrying BSSkin::Instance / BSSkin::BoneData bone transforms.
    // The fit and belt readers request external mesh paths only. Shell selection
    // can also measure head weights directly from inline vertex buffers.
    std::vector<WornGeometryPart> ParseWornNifGeometry(std::span<const std::uint8_t> nif, bool includeEmbedded = false);

    // Parse quantized positions (metres) and rigid C_Head vertex mask (weight >= 0.999)
    // from a Starfield .mesh resource for a single bone index.
    struct SkinnedMeshData
    {
        std::vector<std::array<float, 3>> vertices;
        std::vector<std::uint8_t> rigidMask;
        std::uint32_t rigidCount{};
    };

    std::optional<SkinnedMeshData> ReadSkinnedMeshBone(std::span<const std::uint8_t> mesh,
                                                       std::uint16_t boneIndex);

    // Solve the rigid correction D = inv(H_constellation) * H_helmet using already-decoded
    // NIF-root-space ground part vertices (avoiding redundant ground .mesh I/O).
    std::optional<RuntimeFitResult> SolveRuntimeHelmetFitFromVertices(
        std::span<const std::vector<std::array<float, 3>>> groundPartVertices,
        std::span<const std::string> wornNifPaths,
        const MeshBytesLoader& loadResource);

    // Resolve resources and try indexed correspondence on the calling thread.
    // A nonempty job owns the decoded worn candidates and shares immutable
    // ground vertices. It can run on a worker after the VFS loader is gone.
    std::optional<RuntimeFitResult> PrepareRuntimeHelmetFit(
        std::shared_ptr<const GroundPartVertices> ground,
        std::span<const std::string> wornPaths,
        const MeshBytesLoader& loadResource,
        GeometricHelmetFitJob& geometric);

    // Solve the rigid correction D = inv(H_constellation) * H_helmet aligning a helmet's
    // ground NIF onto its worn C_Head-skinned NIF directly from VFS bytes.
    // Tries exact vertex-correspondence Kabsch first, then multi-start KD-tree ICP.
    std::optional<RuntimeFitResult> SolveRuntimeHelmetFit(
        std::span<const GroundGeometryPart> groundParts,
        std::span<const std::string> wornNifPaths,
        const MeshBytesLoader& loadResource);
} // namespace SuitProtocol::Grip
