#pragma once
#include "Integration/FitPanel.h"
#include <algorithm>
#include <cmath>
#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <stop_token>
#include <string>

namespace SuitProtocol::Thumbnail
{
    struct Crop { unsigned left, top, side; };

    inline Crop Region(unsigned width, unsigned height, unsigned slot,
        const Fit::GridLayout& layout = {})
    {
        if (slot >= layout.columns*layout.rows) return {};
        const float scale = std::min(width / 1920.F, height / 1080.F);
        const float x = width*0.5F + (layout.CenterX(slot)-960.F)*scale;
        const float y = height*0.5F + (layout.CenterY(slot)-540.F)*scale;
        const auto side = unsigned(std::round(180.F*scale*layout.scale));
        if (side < 96 || side > 1024) return {};
        return {unsigned(std::round(x-side*0.5F)), unsigned(std::round(y-side*0.5F)), side};
    }

    struct Settle
    {
        using Clock = std::chrono::steady_clock;
        Clock::time_point start{};
        unsigned frames{};

        // Give streamed textures time to settle even on slower machines.
        // Only ordinary browsing needs the longer pause to debounce paging.
        bool Ready(Clock::time_point now, bool rebuilding)
        {
            if (!frames) start = now;
            ++frames;
            return frames >= 12 && now - start >= std::chrono::milliseconds(rebuilding ? 250 : 500);
        }
    };

    struct Page
    {
        Fit::GridLayout layout;
        std::array<std::string,12> files{};
        bool refresh{};
        std::stop_source cancellation;
        bool Cancelled() const noexcept { return cancellation.stop_requested(); }
        std::atomic_bool done{};
        int saved{};
        bool unavailable{};
        std::string error;
    };

    enum class CacheState { Pending, Miss, Hit };
    using CacheCheck = std::atomic<CacheState>;
    std::shared_ptr<CacheCheck> CheckCache(std::string url);

    struct CaptureDevice;
    void Capture(const std::shared_ptr<Page>& page, std::shared_ptr<CaptureDevice>& device);
}
