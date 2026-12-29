#include "Core/StarfieldNif.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace SuitProtocol::Grip::Detail
{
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
        // A model can retain a factory directory on an unused geometry part.
        // Only named factories refer to external mesh resources.
        const auto filename = std::string_view(path).substr(path.find_last_of('/') + 1);
        if (filename.empty() || filename == ".mesh" || filename == ".") return {};
        if (!path.ends_with(".mesh")) path += ".mesh";
        return path;
    }

    std::optional<NifContainer> ParseNifContainer(ByteView nif, bool readStrings, bool readRoots)
    {
        BinaryReader in{ nif };
        constexpr std::string_view kMagic = "Gamebryo File Format, Version 20.2.0.7\n";
        auto sig = in.Take(kMagic.size());
        if (!in.ok || !std::equal(sig.begin(), sig.end(), kMagic.begin())) return std::nullopt;
        if (in.Get<std::uint32_t>() != 0x14020007U || in.Get<std::uint8_t>() != 1 || in.Get<std::uint32_t>() != 12)
            return std::nullopt;
        const auto blockCount = in.Get<std::uint32_t>();
        const auto bsVer = in.Get<std::uint32_t>();
        if (!in.ok || !blockCount || blockCount > 65535 || bsVer < 170 || bsVer > 180) return std::nullopt;

        if (!in.Skip(in.Get<std::uint8_t>())) return std::nullopt;
        if (!in.Skip(4)) return std::nullopt;
        if (!in.Skip(in.Get<std::uint8_t>())) return std::nullopt;
        if (!in.Skip(in.Get<std::uint8_t>())) return std::nullopt;

        const auto typeCount = in.Get<std::uint16_t>();
        if (!in.ok || !typeCount || typeCount > 4096) return std::nullopt;

        NifContainer out{};
        out.types.reserve(typeCount);
        for (std::uint16_t i = 0; i < typeCount; ++i) {
            out.types.push_back(in.SizedView32());
            if (!in.ok) return std::nullopt;
        }

        out.typeIds.resize(blockCount);
        for (std::uint32_t i = 0; i < blockCount; ++i) {
            out.typeIds[i] = in.Get<std::uint16_t>();
            if (!in.ok || out.typeIds[i] >= typeCount) return std::nullopt;
        }

        std::vector<std::uint32_t> sizes(blockCount);
        for (std::uint32_t i = 0; i < blockCount; ++i) sizes[i] = in.Get<std::uint32_t>();
        if (!in.ok) return std::nullopt;

        const auto stringCount = in.Get<std::uint32_t>();
        (void)in.Get<std::uint32_t>(); // maxStringLength
        if (!in.ok || stringCount > 100000) return std::nullopt;
        if (readStrings) out.strings.reserve(stringCount);
        for (std::uint32_t i = 0; i < stringCount; ++i) {
            const auto len = in.Get<std::uint32_t>();
            if (!in.ok || len > 65536) return std::nullopt;
            if (readStrings) {
                const auto bytes = in.Take(len);
                if (!in.ok) return std::nullopt;
                out.strings.emplace_back(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            } else if (!in.Skip(len)) {
                return std::nullopt;
            }
        }

        const auto groupCount = in.Get<std::uint32_t>();
        if (!in.ok || groupCount > 1024 || !in.Skip(std::size_t(groupCount) * 4)) return std::nullopt;

        out.blocks.reserve(blockCount);
        for (std::uint32_t i = 0; i < blockCount; ++i) {
            out.blocks.push_back(in.Take(sizes[i]));
            if (!in.ok) return std::nullopt;
        }

        if (readRoots) {
            const auto rootCount = in.Get<std::uint32_t>();
            if (!in.ok || rootCount > 64) return std::nullopt;
            out.roots.resize(rootCount);
            for (std::uint32_t i = 0; i < rootCount; ++i) out.roots[i] = in.Get<std::uint32_t>();
            if (!in.ok) return std::nullopt;
        }

        return out;
    }

    bool ReadAVObjectHeader(BinaryReader& in,
                            NifRigidTransform* outTransform,
                            std::vector<std::int32_t>* outExtras,
                            std::uint32_t* outFlags)
    {
        (void)in.Get<std::uint32_t>(); // name index
        const auto extraCount = in.Get<std::uint32_t>();
        if (!in.ok || extraCount > 1024) return false;
        if (outExtras) {
            outExtras->resize(extraCount);
            for (std::uint32_t i = 0; i < extraCount; ++i) (*outExtras)[i] = in.Get<std::int32_t>();
            if (!in.ok) return false;
        } else if (!in.Skip(std::size_t(extraCount) * 4)) {
            return false;
        }
        (void)in.Get<std::int32_t>(); // controller
        const auto flags = in.Get<std::uint32_t>();
        if (outFlags) *outFlags = flags;
        if (outTransform) {
            for (float& v : outTransform->t) v = in.Get<float>();
            for (float& v : outTransform->r) v = in.Get<float>();
            outTransform->s = in.Get<float>();
            (void)in.Get<std::int32_t>(); // collision
            return in.ok && IsValidTransform(*outTransform) && outTransform->s <= 100.0F;
        }
        // Skip T (12), R (36), S (4), collision (4).
        return in.Skip(12 + 36 + 4 + 4);
    }

    void ReadLod0ExternalMesh(BinaryReader& in, std::uint32_t& outVertices, std::string& outMeshPath)
    {
        if (in.rest.empty()) return;
        const auto hasMesh = in.Get<std::uint8_t>();
        if (!in.ok || hasMesh != 1) return;
        (void)in.Get<std::uint32_t>(); // numIndices
        const auto numVerts = in.Get<std::uint32_t>();
        const auto meshFlags = in.Get<std::uint32_t>();
        // External meshes use bit 6. Embedded BSGeometry can also have
        // this bit set, so the caller must check the object's flags first.
        if (in.ok && (meshFlags & 0x40U) != 0) {
            const auto meshStr = in.SizedView32();
            if (in.ok) {
                outVertices = numVerts;
                outMeshPath = NormalizeMeshResource(meshStr);
            }
        }
    }

    std::optional<QuantizedMeshHeader> ParseMeshHeader(ByteView mesh) noexcept
    {
        BinaryReader in{ mesh };
        const auto version = in.Get<std::uint32_t>();
        const auto numIndices = in.Get<std::uint32_t>();
        if (!in.ok || (version != 1U && version != 2U)) return std::nullopt;
        const auto indexBytes = std::uint64_t(numIndices) * 2ULL;
        if (indexBytes > in.rest.size()) return std::nullopt;
        const auto rawIndices = in.Take(static_cast<std::size_t>(indexBytes));
        if (!in.ok) return std::nullopt;

        const auto maxBorder = in.Get<float>();
        const auto weightsPerVertex = in.Get<std::uint32_t>();
        const auto numVerts = in.Get<std::uint32_t>();
        if (!in.ok || !std::isfinite(maxBorder) || maxBorder <= 0.0F || maxBorder > 100.0F ||
            numVerts == 0 || numVerts > kMaxFitVertices)
            return std::nullopt;
        const auto vertBytes = std::uint64_t(numVerts) * 6ULL;
        if (vertBytes > in.rest.size()) return std::nullopt;

        const auto rawVerts = in.Take(static_cast<std::size_t>(vertBytes));
        return QuantizedMeshHeader{ rawVerts, numVerts, weightsPerVertex, maxBorder / 32767.0F, in, rawIndices, numIndices };
    }

    bool MeshHasSkinWeights(ByteView mesh) noexcept
    {
        BinaryReader in{ mesh };
        const auto version = in.Get<std::uint32_t>();
        const auto numIndices = in.Get<std::uint32_t>();
        if (!in.ok || (version != 1U && version != 2U)) return false;
        const auto indexBytes = std::uint64_t(numIndices) * 2ULL;
        if (indexBytes > in.rest.size() || !in.Skip(static_cast<std::size_t>(indexBytes))) return false;

        const auto maxBorder = in.Get<float>();
        const auto weightsPerVertex = in.Get<std::uint32_t>();
        const auto numVerts = in.Get<std::uint32_t>();
        return in.ok && std::isfinite(maxBorder) && maxBorder > 0.0F && maxBorder <= 100.0F &&
               numVerts > 0 && weightsPerVertex > 0;
    }
} // namespace SuitProtocol::Grip::Detail
