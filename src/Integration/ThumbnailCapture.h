#pragma once
#include "Integration/PlayerPreviewAPI.h"
#include <algorithm>
#include <cmath>
#include <array>
#include <atomic>
#include <filesystem>
#include <memory>
#include <string>

namespace SuitProtocol::Thumbnail
{
    struct Crop { unsigned left, top, side; };

    inline Crop Region(unsigned width, unsigned height, unsigned slot,
        const OSFSettings::Preview::GridLayout& layout = {})
    {
        if (slot >= layout.columns*layout.rows) return {};
        const float scale = std::min(width / 1920.F, height / 1080.F);
        const float x = width*0.5F + (layout.CenterX(slot)-960.F)*scale;
        const float y = height*0.5F + (layout.CenterY(slot)-540.F)*scale;
        const auto side = unsigned(std::round(180.F*scale*layout.scale));
        if (side < 96 || side > 1024) return {};
        return {unsigned(std::round(x-side*0.5F)), unsigned(std::round(y-side*0.5F)), side};
    }

    struct Page
    {
        OSFSettings::Preview::GridLayout layout;
        std::array<std::string,12> files{};
        std::atomic_bool cancelled{};
        std::atomic_bool done{};
        int saved{};
        bool unavailable{};
        std::string error;
    };

    // Physical mod directory, outside the game's virtual Data mount when using MO2.
    const std::filesystem::path& OutputDirectory();
    void Capture(const std::shared_ptr<Page>& page);
}
