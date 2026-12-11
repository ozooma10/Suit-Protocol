#pragma once
#include <cstdint>

namespace SuitProtocol
{
    // OSF Animation kSceneEnd reports termination in event.cause
    // (completed=0, cancelled=1, interrupted=2); event.result is unused on kSceneEnd.
    [[nodiscard]] constexpr bool IsSceneEndCompleted(std::int32_t cause) noexcept
    {
        return cause == 0;
    }

    // A start may synchronously emit cues before its returned handle is known.
    // Only that actor's current scene can be admitted during this interval.
    class SceneOwnership
    {
    public:
        void BeginStart() { m_handle = 0; m_starting = true; }
        void EndStart(std::int32_t handle)
        {
            // A synchronous scene end can already have reset this owner.
            if (m_starting) m_handle = handle;
            m_starting = false;
        }
        void Reset() { m_starting = false; m_handle = 0; }
        bool Owns(std::int32_t handle) const { return handle != 0 && handle == m_handle; }
        bool Active() const { return m_starting || m_handle != 0; }
        bool Accepts(std::int32_t handle, bool actorMatches, auto&& sceneForActor) const
        {
            return handle != 0 && actorMatches &&
                (handle == m_handle || (m_starting && handle == sceneForActor()));
        }
    private:
        bool m_starting{};
        std::int32_t m_handle{};
    };
}
