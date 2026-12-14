#pragma once

#include <atomic>
#include <cstdint>

namespace SuitProtocol::AstroNAV
{
    // The runtime publishes only a revision and a display decision. GFx values
    // belong to their movie, never to the gameplay thread.
    class HelmetSignal
    {
    public:
        static bool Hidden(std::uint32_t value) noexcept { return (value & 1u) != 0; }
        std::uint32_t Read() const noexcept { return m_value.load(std::memory_order_relaxed); }

        void Publish(bool equipped, bool sealed, bool force) noexcept
        {
            SetHidden(!equipped || !sealed, force);
        }

        void Reset() noexcept { SetHidden(false, true); }

    private:
        void SetHidden(bool hide, bool force) noexcept
        {
            const auto previous = Read();
            if (force || Hidden(previous) != hide) {
                m_value.store(((previous + 2u) & ~1u) | std::uint32_t(hide), std::memory_order_relaxed);
            }
        }

        std::atomic_uint32_t m_value{};
    };

    struct MovieState
    {
        bool subscribed{};
        bool forwarding{};

        bool NeedsRefresh(std::uint32_t signal) const noexcept
        {
            return (subscribed || HelmetSignal::Hidden(signal)) && (signal != m_pending || m_retryAt != 0.0);
        }

        // Wait for the existing watch to become ready. A different request
        // (especially a reseal) always bypasses the retry delay.
        bool BeginRefresh(std::uint32_t signal, double now) noexcept
        {
            if (signal == m_pending && now < m_retryAt) return false;
            m_pending = signal;
            m_retryAt = now + 0.5;
            return true;
        }

        void Refreshed(bool first) noexcept
        {
            // VisorManager builds asynchronously after loading its INI.
            // Replay once if the movie opened with the helmet already off.
            if (!first || !HelmetSignal::Hidden(m_pending)) m_retryAt = 0.0;
        }

        // A nested dispatch visits our high-priority listener too. Consume
        // the original event only when the replacement reached the movie.
        template <class Dispatch>
        bool Replace(std::uint32_t signal, double protection, Dispatch dispatch)
        {
            if (forwarding || !HelmetSignal::Hidden(signal) || !(protection > 0.0)) return false;
            forwarding = true;
            struct Reset
            {
                bool& flag;
                ~Reset() { flag = false; }
            } reset{ forwarding };
            return dispatch();
        }

    private:
        std::uint32_t m_pending{};
        double m_retryAt{};
    };
}
