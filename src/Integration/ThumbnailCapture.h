#pragma once
#include <array>
#include <atomic>
#include <filesystem>
#include <memory>
#include <string>

namespace SuitProtocol::Thumbnail
{
    struct Page
    {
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
