#pragma once

#include <cstdint>
#include <optional>

namespace SuitProtocol
{
    // UI and pause menus sampled once per engine tick and shared across the
    // player and all active companions.
    struct FrameUIState
    {
        bool loading{};
        bool fading{};
        bool blockingMenu{};
        bool simulationPaused{};
        bool pauseFrozen{};
        bool photoMode{};
        bool dialogueOpen{};
    };

    // Account for each paused interval before consuming this frame's commands.
    // A door armed during a pause must only inherit the remaining pause time.
    class MenuPauseClock
    {
    public:
        double Update(double now, bool paused)
        {
            const double elapsed = now - m_previous.value_or(now);
            if (paused) m_previous = now;
            else m_previous.reset();
            return elapsed > 0.0 ? elapsed : 0.0;
        }

    private:
        std::optional<double> m_previous;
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
        const bool photoMode = sample.photoCamera || sample.photoModeMenu;
        const bool paused = photoMode || gameMenuPaused;
        return {
            .blockingMenu = sample.blockingMenu,
            .simulationPaused = paused,
            .pauseFrozen = !sample.blockingMenu && paused,
            .photoMode = !sample.blockingMenu && photoMode,
            .dialogueOpen = sample.dialogueMenu
        };
    }
}
