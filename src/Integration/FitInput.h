#pragma once
#include "Integration/FitPanel.h"
#include <array>
#include <cstddef>
#include <chrono>

namespace SuitProtocol::Fit
{
    struct MenuApparel
    {
        std::byte pad00[0x580];
        std::uint32_t visible;
        std::uint32_t requested;

        bool Request(std::uint32_t mask)
        {
            requested = mask;
            return visible == requested;
        }
    };
    static_assert(offsetof(MenuApparel, visible) == 0x580 && offsetof(MenuApparel, requested) == 0x584);

    struct Result
    {
        bool ready{}, failed{};
        bool changed{}, busy{};
        bool gamepad{}, marker{};
        float markerX{ -1 }, markerY{ -1 };
        Panel panel{};
    };

    // The movie may poll several times between menu ticks. Keep ordered edits
    // separate from the current camera and the pending image failure.
    class InputQueue
    {
    public:
        void Poll(const Input& input, bool ready) noexcept;
        Input Take() noexcept;
        bool Busy() const noexcept { return m_count != 0; }

    private:
        struct Edit { int command; float dx, dy; };
        std::array<Edit, 64> m_edits{};
        std::size_t m_first{}, m_count{};
        Input m_live{};
    };

    // The right stick uses the same viewport-relative units as a mouse drag.
    class PanelInput
    {
    public:
        using Clock = std::chrono::steady_clock;
        bool Gamepad() const { return m_gamepad; }
        void SelectDevice(bool gamepad)
        {
            m_gamepad = gamepad;
            if (!gamepad) m_x = m_y = 0;
        }
        void MouseMove(int dx, int dy) { if (dx || dy) SelectDevice(false); }
        void Button(bool pad, float value, float held) { if (value > 0.15F && held <= 0) SelectDevice(pad); }
        bool Stick(bool right, float x, float y, bool canMove, Clock::time_point now);
        void Move(Input& input, bool canMove, Clock::time_point now);

    private:
        bool m_gamepad{};
        float m_x{}, m_y{};
        Clock::time_point m_sample{}, m_frame{};
    };

    inline bool SkeletonReady(unsigned load, bool hips, unsigned& frames)
    {
        if (!hips || (load != 1 && load != 2)) frames = 0;
        else ++frames;
        return frames >= 12;
    }
}
