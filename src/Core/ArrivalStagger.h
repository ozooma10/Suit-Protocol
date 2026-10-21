#pragma once

#include "Core/Types.h"

namespace SuitProtocol
{
    // A shared arrival can start both removals in the same frame. Let the
    // companion begin shortly after the player's automatic removal starts.
    // Never wait for the whole scene, or couple actors in different cells.
    class ArrivalStagger
    {
    public:
        void Observe(double now, std::uint32_t cell, const Status& player)
        {
            if (!player.active || !player.sceneHandle) { m_scene = 0; return; }
            if (player.sceneHandle == m_scene) return;
            m_scene = player.sceneHandle;
            if (player.active->target == TargetState::Unsealed && IsAutomaticRequest(*player.active)) {
                m_cell = cell;
                m_until = now + 0.8;
            }
        }
        double Until(std::uint32_t cell) const { return cell && cell == m_cell ? m_until : 0.0; }
        void Reset() { *this = {}; }

    private:
        std::int32_t m_scene{};
        std::uint32_t m_cell{};
        double m_until{};
    };
}
