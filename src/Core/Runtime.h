#pragma once

#include "Core/Types.h"

#include <cstdint>
#include <string_view>

namespace SuitProtocol
{
    class IRuntime
    {
    public:
        virtual ~IRuntime() = default;

        virtual bool HelmetPresentationExcluded() const = 0;
        virtual bool VisualSealed() const = 0;
        virtual void SetVisualSealed(bool sealed) = 0;
        // Render-only scalp-hair opacity, eased to target over seconds.
        virtual void SetHairFade(float target, float seconds) = 0;

        virtual std::int32_t CurrentActorScene() = 0;
        // A pending animated transition can briefly wait for its first visible
        // prop/hand placement. Instant state changes skip this hook.
        virtual bool TransitionAppearanceReady(const Request&) { return true; }
        virtual std::int32_t StartTransition(const Request& request) = 0;
        virtual std::int32_t StartHelmetHold() = 0;
        virtual void StopTransition(std::int32_t handle) = 0;
        // Operate only on this actor's exact owned scene; -1 means unavailable.
        virtual float SceneSpeed(std::int32_t handle) const = 0;
        virtual bool SetSceneSpeed(std::int32_t handle, float speed) = 0;

        virtual void SetStowedHelmetVisible(bool visible) = 0;
        virtual void BeginStowedHelmetHandoff() = 0;

        virtual void Notify(std::string_view message) = 0;
    };
}
