#include "Integration/FitInput.h"

#include <algorithm>
#include <cmath>

namespace SuitProtocol::Fit
{
    void InputQueue::Poll(const Input& input, bool ready) noexcept
    {
        m_live.orbit = input.orbit;
        m_live.zoom = std::clamp(input.zoom, 0.5F, 2.F);
        if (input.failedImage) m_live.failedImage = input.failedImage;
        if (!ready || !(input.command || input.dx || input.dy)) return;
        if (!input.command && m_count) {
            auto& last = m_edits[(m_first + m_count - 1) % m_edits.size()];
            if (!last.command) {
                last.dx += input.dx;
                last.dy += input.dy;
                return;
            }
        }
        if (m_count == m_edits.size()) return;
        m_edits[(m_first + m_count) % m_edits.size()] = { input.command, input.dx, input.dy };
        ++m_count;
    }

    Input InputQueue::Take() noexcept
    {
        Input input = m_live;
        m_live.failedImage = 0;
        if (m_count) {
            const auto& edit = m_edits[m_first];
            input.command = edit.command;
            input.dx = edit.dx;
            input.dy = edit.dy;
            m_first = (m_first + 1) % m_edits.size();
            --m_count;
        }
        return input;
    }

    bool PanelInput::Stick(bool right, float x, float y, bool canMove, Clock::time_point now)
    {
        constexpr float deadZone = 0.22F;
        const float length = std::hypot(x, y);
        const bool active = std::isfinite(length) && length > deadZone;
        if (active) m_gamepad = true;
        if (!right) return false;
        m_x = m_y = 0;
        if (active && canMove) {
            const float amount = (std::min(length, 1.F) - deadZone) / (1.F - deadZone);
            // Slow near the centre for fine placement. Full tilt crosses a third of the view per second.
            const float speed = amount * amount / (3.F * length);
            m_x = x * speed;
            m_y = y * speed;
            m_sample = now;
        }
        return canMove;
    }

    void PanelInput::Move(Input& input, bool canMove, Clock::time_point now)
    {
        const float dt = std::chrono::duration<float>(now - m_frame).count();
        m_frame = now;
        if (!canMove || now - m_sample > std::chrono::milliseconds(100)) {
            m_x = m_y = 0;
            return;
        }
        if (input.command || input.dx || input.dy) return;
        const float seconds = std::clamp(dt, 0.F, 0.05F);
        input.dx = m_x * seconds;
        input.dy = m_y * seconds;
    }
}
