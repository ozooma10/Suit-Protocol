#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace SuitProtocol::Grip::Detail
{
    using ByteView = std::span<const std::uint8_t>;
    // Bound synchronous decoding across an entire ground model or worn-model search.
    inline constexpr std::uint32_t kMaxFitVertices = 2'000'000;

    inline bool IsFinite3(const std::array<float, 3>& v) noexcept
    {
        return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
    }

    inline bool IsNiNodeType(std::string_view type) noexcept
    {
        return type == "NiNode" || type == "BSFadeNode" || type == "BSMultiBoundNode" || type == "BSOrderedNode";
    }

    struct NifRigidTransform
    {
        std::array<float, 9> r{ 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        std::array<float, 3> t{};
        float s{ 1.0F };
    };

    inline bool IsValidTransform(const NifRigidTransform& xf) noexcept
    {
        if (!IsFinite3(xf.t) || !std::isfinite(xf.s) || xf.s <= 0.0F || xf.s > 1000.0F) return false;
        for (float v : xf.r)
            if (!std::isfinite(v)) return false;
        return true;
    }

    struct BinaryReader
    {
        ByteView rest;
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

        ByteView Take(std::size_t n) noexcept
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

        std::string_view SizedView32(std::uint32_t maxLen = 4096) noexcept
        {
            const auto len = Get<std::uint32_t>();
            if (!ok || len > maxLen) {
                ok = false;
                return {};
            }
            auto part = Take(len);
            if (!ok) return {};
            return { reinterpret_cast<const char*>(part.data()), part.size() };
        }
    };

    struct NifContainer
    {
        std::vector<std::string_view> types;
        std::vector<std::uint16_t> typeIds;
        std::vector<std::string_view> strings;
        std::vector<ByteView> blocks;
        std::vector<std::uint32_t> roots;

        std::string_view BlockType(std::uint32_t id) const noexcept
        {
            return id < typeIds.size() ? types[typeIds[id]] : std::string_view{};
        }
    };

    struct QuantizedMeshHeader
    {
        ByteView rawVerts;
        std::uint32_t count{};
        std::uint32_t weightsPerVertex{};
        float scale{};
        BinaryReader afterVerts;
        ByteView rawIndices{};
        std::uint32_t indexCount{};
    };

    std::string NormalizeMeshResource(std::string_view raw);

    // Parse Starfield NIF container (v20.2.0.7, bsVersion 170..180) into block slices.
    std::optional<NifContainer> ParseNifContainer(ByteView nif, bool readStrings, bool readRoots);

    // Parse the common NiAVObject header (name, extraData refs, controller, flags, T/R/S, collision).
    // When outExtras is non-null, captures extraData block references; when outTransform is non-null,
    // reads and validates the local rigid transform (otherwise skips those bytes).
    bool ReadAVObjectHeader(BinaryReader& in,
                            NifRigidTransform* outTransform,
                            std::vector<std::int32_t>* outExtras = nullptr,
                            std::uint32_t* outFlags = nullptr);

    // Parse the optional LOD0 external .mesh reference at the tail of a BSGeometry block.
    void ReadLod0ExternalMesh(BinaryReader& in, std::uint32_t& outVertices, std::string& outMeshPath);

    // Parse Starfield .mesh (v1/v2) header through its quantized int16 vertex position buffer.
    std::optional<QuantizedMeshHeader> ParseMeshHeader(ByteView mesh) noexcept;

    // Returns true when a valid Starfield .mesh (v1/v2) header declares vertex skin weights.
    bool MeshHasSkinWeights(ByteView mesh) noexcept;
} // namespace SuitProtocol::Grip::Detail
