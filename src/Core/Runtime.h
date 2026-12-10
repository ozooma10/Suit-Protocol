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
        virtual std::int32_t StartTransition(const Request& request) = 0;
        virtual std::int32_t StartHelmetHold() = 0;
        virtual bool AdvanceHelmetHold(std::int32_t handle) = 0;
        virtual void StopTransition(std::int32_t handle) = 0;
        // Seamless in-session node replacement keeping the live hand prop and blending
        // directly from the displayed pose. Returns false when unavailable or refused.
        virtual bool RedirectTransition(std::int32_t /*handle*/, const RedirectPlan& /*plan*/) { return false; }
        // Seamless in-session 1P <-> 3P perspective switch on an active transition
        // (pre-commit equip/remove, or post-commit removal while carrying in hand).
        // Returns true when ReplaceNode was accepted in-place; false falls back safely.
        virtual bool SwitchPerspective(std::int32_t /*handle*/, bool /*toFirstPerson*/, const Request& /*activeRequest*/,
            bool /*committed*/ = false) { return false; }
        // True while an in-session RedirectTransition is still preparing in OSF.
        virtual bool RedirectPending(std::int32_t /*handle*/) const { return false; }
        // Stops owned transition audio on clean cancel so aborted sounds do not ring out.
        virtual void StopTransitionAudio() {}
        // Operate only on this actor's exact owned scene; -1 means unavailable.
        virtual float SceneSpeed(std::int32_t handle) const = 0;
        virtual bool SetSceneSpeed(std::int32_t handle, float speed) = 0;
        // Suppresses or restores OSF auto-advance on an owned scene (for SmartCarryDwell).
        virtual bool SetSceneAutoAdvance(std::int32_t /*handle*/, bool /*enabled*/) { return false; }
        // Smoothly advances a post-unseal held dwell into its hip-stow segment.
        virtual bool AdvanceUnsealHold(std::int32_t /*handle*/) { return false; }

        virtual void SetStowedHelmetVisible(bool visible) = 0;
        virtual void BeginStowedHelmetHandoff() = 0;

        // Headlamp & interior visor light continuity hooks (default no-ops).
        virtual void OnUnsealStarted() {}
        virtual void OnUnsealAbortedStayedSealed() {}
        virtual void OnSealSettled() {}
        virtual void OnSealFinished() {}

        // Triggered once when an unseal detaches the helmet from the head collar.
        virtual void OnHelmetDetachedFromHead() {}

        virtual void Notify(std::string_view message) = 0;
    };
}
