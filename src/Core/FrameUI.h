#pragma once

#include <cstdint>

namespace SuitProtocol
{
    // UI and pause menus sampled once per engine tick and shared across the
    // player and all active companions.
    struct FrameUIState
    {
        bool loading{};
        bool fading{};
        bool blockingMenu{};
        bool pauseFrozen{};
        bool photoMode{};
        bool dialogueOpen{};
    };

    struct FrameUISample
    {
        bool loading{};
        bool fading{};
        bool blockingMenu{};
        bool photoModeMenu{};
        bool photoCamera{};
        bool dialogueMenu{};
        bool hasUIPauseCount{};
        std::uint32_t uiPauseRequestCount{};
        bool mainGameMenuPaused{};
    };

    // Policy: cancel only on genuinely conflicting menus (blockingMenu), and freeze
    // by default on Photo Mode and all other pausing menus (PauseMenu, DataMenu,
    // SkillsMenu, StarMap, etc.).
    //
    // Main::isGameMenuPaused is recomputed at the top of Main's update (99406)
    // before UI::UpdateMenus drains MenuOpenCloseEvent and UI::pauseRequestCount.
    // Reading UI::pauseRequestCount directly stays synchronized with menu open/close
    // so the 1-frame stale mainGameMenuPaused on menu close never causes a spurious
    // pause or cancel (including the PauseMenu -> PhotoModeMenu async handoff).
    [[nodiscard]] constexpr FrameUIState ClassifyFrameUI(const FrameUISample& sample) noexcept
    {
        if (sample.loading) return { .loading = true };
        if (sample.fading) return { .fading = true };
        const bool gameMenuPaused = sample.hasUIPauseCount
            ? (sample.uiPauseRequestCount > 0U)
            : sample.mainGameMenuPaused;
        const bool photoMode = !sample.blockingMenu && (sample.photoCamera || sample.photoModeMenu);
        const bool pauseFrozen = !sample.blockingMenu && (photoMode || gameMenuPaused);
        return {
            .blockingMenu = sample.blockingMenu,
            .pauseFrozen = pauseFrozen,
            .photoMode = photoMode,
            .dialogueOpen = sample.dialogueMenu
        };
    }
}
