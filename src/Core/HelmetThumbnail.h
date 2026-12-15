#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <span>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

namespace SuitProtocol::Thumbnail
{
    inline constexpr unsigned Size = 160;
    inline constexpr std::string_view Directory = "textures/SuitProtocol/HipThumbnails/";

    inline std::string Filename(std::string_view formKey, std::string_view model, bool instance)
    {
        // A form and ground model cannot identify an instance's material swaps.
        // Keep those thumbnails live, including when an old "-owned" DDS exists.
        if (instance || formKey.empty() || model.empty()) return {};
        // Hash bytes, never let a plugin or model name contribute path components.
        std::uint64_t hash = 14695981039346656037ull;
        for (auto field : {formKey, model}) {
            for (unsigned char c : field) {
                if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
                hash = (hash ^ (c == '\\' ? '/' : c)) * 1099511628211ull;
            }
            hash *= 1099511628211ull;
        }
        return std::format("v1-{:016x}.dds", hash);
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
        // One open through the virtual filesystem for both length and header.
        std::ifstream stream(path, std::ios::binary | std::ios::ate);
        if (!stream || stream.tellg() != std::streamoff(Bytes)) return false;
        std::array<std::uint32_t,32> header{};
        return stream.seekg(0).read(reinterpret_cast<char*>(header.data()),sizeof(header))
            && header == Header;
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
        // Cache readers can briefly block replacement on Windows. Retry only
        // the atomic rename on the capture worker, leaving the old tile intact.
        for (unsigned retry = 0; stream; ++retry) {
            std::filesystem::rename(temporary, path, ec);
            if (!ec) return true;
            if (retry == 4 || (ec != std::errc::permission_denied && ec != std::errc::no_lock_available)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(2u << retry));
        }
        std::filesystem::remove(temporary,ec);
        return false;
    }
}
