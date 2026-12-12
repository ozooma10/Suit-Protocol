#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <span>
#include <string_view>
#include <vector>

namespace SuitProtocol::Thumbnail
{
    inline constexpr unsigned Size = 160;
    inline constexpr std::string_view Directory = "textures/SuitProtocol/HipThumbnails/";

    inline std::string Filename(std::string_view formKey, std::string_view model, bool instance)
    {
        if (formKey.empty() || model.empty()) return {};
        // Hash bytes, never let a plugin or model name contribute path components.
        std::uint64_t hash = 14695981039346656037ull;
        for (auto field : {formKey, model}) {
            for (unsigned char c : field) {
                if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
                hash = (hash ^ (c == '\\' ? '/' : c)) * 1099511628211ull;
            }
            hash *= 1099511628211ull;
        }
        return std::format("v1-{:016x}{}.dds", hash, instance ? "-owned" : "");
    }

    // Legacy DDS with straight alpha. The menu reads a DX10 header as BC7.
    inline constexpr std::array<std::uint32_t,32> Header{
        0x20534444,124,0x100F,Size,Size,4*Size,0,0,
        0,0,0,0,0,0,0,0,0,0,0,
        32,0x41,0,32,0xFF,0xFF00,0xFF0000,0xFF000000,0x1000,0,0,0,0
    };
    inline constexpr auto Bytes = sizeof(Header) + Size*Size*4;

    inline bool Valid(const std::filesystem::path& path)
    {
        std::error_code ec;
        if (std::filesystem::file_size(path,ec) != Bytes || ec) return false;
        std::array<std::uint32_t,32> header{};
        return std::ifstream(path,std::ios::binary).read(reinterpret_cast<char*>(header.data()),sizeof(header))
            && header == Header;
    }

    struct Crop { unsigned left, top, side; };

    // PlayerViewPicker uses a centred 1920x1080 stage. Stay inside its
    // 188-unit aperture, clear of the frame, selection diamond and caption.
    inline Crop Region(unsigned width, unsigned height, unsigned slot)
    {
        if (slot >= 12) return {};
        const float scale = std::min(width / 1920.F, height / 1080.F);
        const float x = width*0.5F + (328.5F + 421.F*(slot%4) - 960.F)*scale;
        const float y = height*0.5F + (278.F + 249.F*(slot/4) - 540.F)*scale;
        const auto side = unsigned(std::round(180.F*scale));
        if (side < 96 || side > 1024) return {};
        return {unsigned(std::round(x-side*0.5F)), unsigned(std::round(y-side*0.5F)), side};
    }

    // Reject empty, obscured and misaligned cells before publishing anything.
    // The four corners and most of the rim must show the dark preview stage.
    inline std::vector<std::uint32_t> Pixels(std::span<const std::uint8_t> bgra, unsigned pitch, unsigned side)
    {
        if (side < 96 || side > 1024 || pitch < 4*side || bgra.size() < std::size_t(pitch)*side) return {};
        const auto at = [&](unsigned x, unsigned y) { return bgra.data() + y*pitch + x*4; };
        const auto* base = at(2,2);
        if (base[0] > 80 || base[1] > 80 || base[2] > 80) return {};
        const auto difference = [&](const std::uint8_t* p) {
            return std::max({std::abs(p[0]-base[0]),std::abs(p[1]-base[1]),std::abs(p[2]-base[2])});
        };
        if (difference(at(side-3,2)) > 12 || difference(at(2,side-3)) > 12 ||
            difference(at(side-3,side-3)) > 12) return {};
        unsigned interior{}, highlights{}, rim{};
        std::vector<std::uint32_t> result(Size*Size);
        for (unsigned y = 0; y < Size; ++y) {
            for (unsigned x = 0; x < Size; ++x) {
                const auto* p = at((2*x+1)*side/(2*Size),(2*y+1)*side/(2*Size));
                const auto edge = std::min({x,y,Size-x-1,Size-y-1});
                const int diff = difference(p);
                if (edge < 2 && diff > 16) ++rim;
                if (edge > 32 && diff > 12) ++interior;
                if (diff > 45) ++highlights;
                // The UI composites DDS colours slightly differently than the
                // live stage. Let the stage itself show through matching pixels.
                const auto alpha = std::min({255u,edge*32,unsigned(std::max(diff-1,0))*48});
                result[y*Size+x] = p[2] | (p[1]<<8) | (p[0]<<16) | (alpha<<24);
            }
        }
        if (interior < 600 || highlights < 80 || rim > 80) return {};
        return result;
    }

    inline bool Save(const std::filesystem::path& path, std::span<const std::uint32_t> pixels)
    {
        if (pixels.size() != Size*Size) return false;
        std::error_code ec;
        auto temporary = path;
        temporary += ".tmp";
        std::ofstream stream(temporary,std::ios::binary | std::ios::trunc);
        if (!stream) return false;
        stream.write(reinterpret_cast<const char*>(Header.data()),sizeof(Header));
        stream.write(reinterpret_cast<const char*>(pixels.data()),pixels.size_bytes());
        stream.close();
        if (stream) std::filesystem::rename(temporary,path,ec);
        if (stream && !ec) return true;
        std::filesystem::remove(temporary,ec);
        return false;
    }
}
