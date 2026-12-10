#include "Core/FirstPersonJuice.h"
#include "Core/HelmetScenes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace SuitProtocol::FirstPerson
{
    namespace
    {
        enum class MotionFamily : std::uint8_t
        {
            Equip,
            Remove
        };

        struct NodeTimelineSpec
        {
            const char* id{};
            MotionFamily family{ MotionFamily::Equip };
            bool firstPerson{};
            float liftStartFrame{}; // 3P frame corresponding 1:1 to 1P frame 0
            float commitFrame{};    // Frame of suitprotocol.transition.commit
            float fadeFrame{ -1.0F }; // Frame of hair.fade_out (3P) or helmet.fade_out (1P)
        };

        constexpr std::array<NodeTimelineSpec, 16> kNodeSpecs{ {
            { HelmetScenes::Equip1P,                   MotionFamily::Equip,  true,   0.0F, 53.0F, 44.0F },
            { HelmetScenes::Seal,                      MotionFamily::Equip,  false, 35.0F, 88.0F, 79.0F },
            { HelmetScenes::SealTucked,                MotionFamily::Equip,  false, 30.0F, 83.0F, 74.0F },
            { HelmetScenes::SealHeller,                MotionFamily::Equip,  false, 29.0F, 82.0F, 73.0F },
            { HelmetScenes::SealHellerTucked,          MotionFamily::Equip,  false, 24.0F, 77.0F, 68.0F },
            { HelmetScenes::SealFromHold,              MotionFamily::Equip,  false, 18.0F, 71.0F, 62.0F },
            { HelmetScenes::SealFromHoldHeller,        MotionFamily::Equip,  false, 20.0F, 73.0F, 64.0F },
            { HelmetScenes::Remove1P,                  MotionFamily::Remove, true,   0.0F, 21.0F, -1.0F },
            { HelmetScenes::Unseal,                    MotionFamily::Remove, false, 42.0F, 63.0F, -1.0F },
            { HelmetScenes::UnsealHold,                MotionFamily::Remove, false, 42.0F, 63.0F, -1.0F },
            { HelmetScenes::UnsealTucked,              MotionFamily::Remove, false, 42.0F, 63.0F, -1.0F },
            { HelmetScenes::UnsealHoldTucked,          MotionFamily::Remove, false, 42.0F, 63.0F, -1.0F },
            { HelmetScenes::UnsealConstellation,       MotionFamily::Remove, false, 42.0F, 63.0F, -1.0F },
            { HelmetScenes::UnsealHoldConstellation,   MotionFamily::Remove, false, 42.0F, 63.0F, -1.0F },
            { HelmetScenes::AbortToStowed,             MotionFamily::Remove, false, 42.0F, 63.0F, -1.0F },
            { HelmetScenes::AbortToStowedTucked,       MotionFamily::Remove, false, 42.0F, 63.0F, -1.0F },
        } };

        const NodeTimelineSpec* FindNodeSpec(std::string_view nodeId) noexcept
        {
            if (nodeId.empty()) return nullptr;
            for (const auto& spec : kNodeSpecs) {
                if (spec.id && nodeId == spec.id) return &spec;
            }
            return nullptr;
        }
    } // namespace

    float SmootherStep(float t) noexcept
    {
        if (!std::isfinite(t)) return 0.0F;
        const float u = std::clamp(t, 0.0F, 1.0F);
        return u * u * u * (u * (6.0F * u - 15.0F) + 10.0F);
    }

    float EvaluateBrowSweepFadeIn(float t) noexcept
    {
        if (!std::isfinite(t) || t <= 0.0F) return 0.0F;
        if (t >= 1.0F) return 1.0F;
        // Exponent 1.35 holds alpha below ~3% across the first 25% of the ramp while
        // the helmet rim clears the 1P near-clip plane, then sweeps cleanly to opaque.
        return SmootherStep(std::pow(t, 1.35F));
    }

    float EvaluateBrowSweepFadeOut(float t) noexcept
    {
        if (!std::isfinite(t) || t <= 0.0F) return 1.0F;
        if (t >= 1.0F) return 0.0F;
        // Exact geometric complement of FadeIn relative to distance from the eye line:
        // drops swiftly through the brow sweep so alpha is < 3% before the near-clip plane.
        return EvaluateBrowSweepFadeIn(1.0F - t);
    }

    float EvaluateBrowSweepAlpha(float t, bool fadeIn, float fromAlpha) noexcept
    {
        const float from = std::isfinite(fromAlpha) ? std::clamp(fromAlpha, 0.0F, 1.0F) : (fadeIn ? 0.0F : 1.0F);
        if (fadeIn) {
            const float s = EvaluateBrowSweepFadeIn(t);
            return std::clamp(from + (1.0F - from) * s, 0.0F, 1.0F);
        }
        const float s = 1.0F - EvaluateBrowSweepFadeOut(t);
        return std::clamp(from * (1.0F - s), 0.0F, 1.0F);
    }

    bool IsFirstPersonNode(std::string_view nodeId) noexcept
    {
        return nodeId == HelmetScenes::Equip1P || nodeId == HelmetScenes::Remove1P;
    }

    bool SupportsPerspectiveHandoffNode(std::string_view nodeId) noexcept
    {
        return FindNodeSpec(nodeId) != nullptr;
    }

    std::optional<PerspectiveHandoffPlan> PlanPerspectiveHandoff(const PerspectiveHandoffRequest& request) noexcept
    {
        if (!std::isfinite(request.currentTimeSec) || request.currentTimeSec < 0.0F) {
            return std::nullopt;
        }
        const auto* src = FindNodeSpec(request.currentNode);
        if (!src || src->firstPerson == request.toFirstPerson) {
            return std::nullopt;
        }

        const float currentFrame = request.currentTimeSec * kFps;

        // Post-commit removal handoff: helmet is already off the head and carried in hand
        // while lowering to the hip (1P F21..F112 or 3P F63..F105). Target a frame just
        // before the destination's osf.prop.attach so OSF reparents the live prop cleanly
        // across skeletons while hide_head/commit remain idempotent.
        if (request.committed) {
            if (src->family != MotionFamily::Remove) {
                return std::nullopt;
            }
            if (!request.toFirstPerson) {
                if (currentFrame < src->commitFrame - 0.5F || currentFrame >= 112.0F) {
                    return std::nullopt;
                }
                const float progress = std::clamp((currentFrame - 21.0F) / (114.0F - 21.0F), 0.0F, 1.0F);
                PerspectiveHandoffPlan plan{};
                plan.normalizedProgress = progress;
                plan.remainingToCommitSec = 0.0F;
                plan.toFirstPerson = false;
                if (currentFrame >= 75.0F && request.explicitTargetNode.empty()) {
                    plan.targetNode = HelmetScenes::HoldStow(request.beltClip);
                    plan.targetFrame = 0.0F;
                    plan.startTimeSec = 0.0F;
                    plan.blendInSec = 0.18F;
                    return plan;
                }
                const char* targetId = HelmetScenes::Remove(request.manualRequest, request.beltClip);
                if (!request.explicitTargetNode.empty()) {
                    const auto* explicitSpec = FindNodeSpec(request.explicitTargetNode);
                    if (!explicitSpec || explicitSpec->family != MotionFamily::Remove || explicitSpec->firstPerson) {
                        return std::nullopt;
                    }
                    targetId = explicitSpec->id;
                }
                plan.targetNode = targetId;
                plan.targetFrame = 62.5F;
                plan.startTimeSec = 62.5F / kFps;
                plan.blendInSec = 0.20F;
                return plan;
            }
            if (currentFrame < src->commitFrame - 0.5F || currentFrame >= 105.0F) {
                return std::nullopt;
            }
            PerspectiveHandoffPlan plan{};
            plan.targetNode = HelmetScenes::Remove1P;
            plan.targetFrame = 20.5F;
            plan.startTimeSec = 20.5F / kFps;
            plan.blendInSec = 0.16F;
            plan.normalizedProgress = std::clamp((currentFrame - 63.0F) / (142.0F - 63.0F), 0.0F, 1.0F);
            plan.remainingToCommitSec = 0.0F;
            plan.toFirstPerson = true;
            return plan;
        }

        if (currentFrame >= src->commitFrame) {
            return std::nullopt;
        }

        const char* targetId = nullptr;
        if (!request.explicitTargetNode.empty()) {
            const auto* explicitSpec = FindNodeSpec(request.explicitTargetNode);
            if (!explicitSpec || explicitSpec->family != src->family ||
                explicitSpec->firstPerson != request.toFirstPerson) {
                return std::nullopt;
            }
            targetId = explicitSpec->id;
        } else if (request.toFirstPerson) {
            targetId = (src->family == MotionFamily::Equip) ? HelmetScenes::Equip1P : HelmetScenes::Remove1P;
        } else if (src->family == MotionFamily::Equip) {
            // In 1P equip the helmet is already in hand from F0; held_to_head matches
            // its exact 53-frame lift-to-seat timeline and carries "enter" prop migration.
            targetId = HelmetScenes::Equip(request.equipStyle, /*fromHold=*/true, request.beltClip);
        } else {
            targetId = HelmetScenes::Remove(request.manualRequest, request.beltClip);
        }

        const auto* dst = FindNodeSpec(targetId);
        if (!dst || dst->family != src->family || dst->firstPerson != request.toFirstPerson) {
            return std::nullopt;
        }

        const float srcSpan = std::max(1.0F, src->commitFrame - src->liftStartFrame);
        const float dstSpan = std::max(1.0F, dst->commitFrame - dst->liftStartFrame);
        const float progress = std::clamp((currentFrame - src->liftStartFrame) / srcSpan, 0.0F, 1.0F);
        const float maxSafeFrame = std::max(0.0F, dst->commitFrame - 1.0F);
        const float mappedFrame = std::clamp(dst->liftStartFrame + progress * dstSpan, 0.0F, maxSafeFrame);

        PerspectiveHandoffPlan plan{};
        plan.targetNode = dst->id;
        plan.targetFrame = mappedFrame;
        plan.startTimeSec = mappedFrame / kFps;
        plan.blendInSec = request.toFirstPerson ? 0.12F : 0.16F;
        plan.normalizedProgress = progress;
        plan.remainingToCommitSec = std::max(0.03F, (dst->commitFrame - mappedFrame) / kFps);
        plan.toFirstPerson = request.toFirstPerson;
        plan.missedHairFadeOut = !request.toFirstPerson && dst->fadeFrame >= 0.0F && mappedFrame > dst->fadeFrame;
        plan.missedFirstPersonFadeOut = request.toFirstPerson && dst->fadeFrame >= 0.0F && mappedFrame > dst->fadeFrame;
        return plan;
    }
} // namespace SuitProtocol::FirstPerson
