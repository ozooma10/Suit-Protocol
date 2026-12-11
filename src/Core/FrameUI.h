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
        bool menuPaused{};
        bool photoModeOpen{};
        bool dialogueOpen{};
    };

    struct FrameUISample
    {
        bool loading{};
        bool fading{};
        bool blockingMenu{};
        bool photoModeMenu{};
        bool pauseMenu{};
        bool photoCamera{};
        bool dialogueMenu{};
        bool hasUIPauseCount{};
        std::uint32_t uiPauseRequestCount{};
        bool mainGameMenuPaused{};
    };

    // Main::isGameMenuPaused is recomputed at the top of Main's update (99406)
    // before UI::UpdateMenus drains MenuOpenCloseEvent and UI::pauseRequestCount.
    // On the frame PauseMenu or PhotoModeMenu closes (including the PauseMenu ->
    // PhotoModeMenu async LoadMovie handoff), mainGameMenuPaused stays true for
    // one stale tick after pauseMenu/photoModeMenu have already cleared. Reading
    // UI::pauseRequestCount directly stays synchronized with MenuOpenCloseEvent.
    [[nodiscard]] constexpr FrameUIState ClassifyFrameUI(const FrameUISample& sample) noexcept
    {
        if (sample.loading) return { .loading = true };
        if (sample.fading) return { .fading = true };
        const bool photoOrPause = !sample.blockingMenu &&
            (sample.photoCamera || sample.photoModeMenu || sample.pauseMenu);
        const bool gameMenuPaused = sample.hasUIPauseCount
            ? (sample.uiPauseRequestCount > 0U)
            : sample.mainGameMenuPaused;
        return {
            .menuPaused = !photoOrPause && (gameMenuPaused || sample.blockingMenu),
            .photoModeOpen = photoOrPause,
            .dialogueOpen = sample.dialogueMenu
        };
    }
}
