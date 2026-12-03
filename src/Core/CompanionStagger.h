#pragma once

#include "Core/Types.h"

#include <random>
#include <utility>

namespace SuitProtocol
{
    // Separate matching automatic motions in the same cell. Each deadline is
    // fixed at the player's scene start, so a held pose cannot extend it.
    class CompanionStagger
    {
    public:
        void Observe(double now, std::uint32_t cell, const Status& player)
        {
            if (!player.active || !player.sceneHandle) { m_scene = 0; return; }
            if (player.sceneHandle == m_scene) return;
            m_scene = player.sceneHandle;
            if (IsAutomaticRequest(*player.active)) {
                m_cell = cell;
                m_target = player.active->target;
                m_until = now + 2.0;
            }
        }
        double Until(std::uint32_t cell, TargetState target) const
        {
            return cell && cell == m_cell && target == m_target ? m_until : 0.0;
        }
        void Reset() { *this = {}; }

    private:
        std::int32_t m_scene{};
        std::uint32_t m_cell{};
        TargetState m_target{ TargetState::Unsealed };
        double m_until{};
    };

    // One follower mirrors the latest manual command, after the player's motion
    // actually starts. Reversing the toggle replaces any outstanding delay.
    class ManualCompanionFollow
    {
    public:
        void Queue(Request request)
        {
            m_request = request;
            m_startAfter.reset();
        }

        std::optional<Request> TakeReady(double now, const Status& player, const Status& companion, bool canHide)
        {
            if (!m_request) return {};
            const auto target = m_request->target;
            if (player.manualOverride != target || player.desired != target ||
                (target == TargetState::Unsealed && !canHide) || companion.desired == target) {
                Reset();
                return {};
            }
            // Countermand a follower's pending or active motion immediately.
            // Otherwise wait while the player is blocked, then stagger the start.
            if (!companion.active && !companion.pending) {
                if (player.pending) return {};
                if (!m_request->instant) {
                    if (!m_startAfter) m_startAfter = now + std::uniform_real_distribution<double>{ 0.35, 0.9 }(m_random);
                    if (now < *m_startAfter) return {};
                }
            }
            return std::exchange(m_request, std::nullopt);
        }

        void Reset() { m_request.reset(); m_startAfter.reset(); }
        bool Pending() const { return m_request.has_value(); }

    private:
        std::optional<Request> m_request;
        std::optional<double> m_startAfter;
        std::minstd_rand m_random{ std::random_device{}() };
    };
}
