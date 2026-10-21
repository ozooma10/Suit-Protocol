#pragma once

#include "Core/Types.h"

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
}
