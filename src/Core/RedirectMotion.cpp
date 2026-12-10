#include "Core/RedirectMotion.h"
#include "Core/HelmetScenes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>

namespace SuitProtocol
{
    namespace
    {
        constexpr float kFps = 30.0F;

        struct FrameKnot
        {
            float src{};
            float dst{};
        };

        float SamplePiecewise(std::span<const FrameKnot> knots, float x) noexcept
        {
            if (knots.empty()) return 0.0F;
            if (!std::isfinite(x) || x <= knots.front().src) return knots.front().dst;
            if (x >= knots.back().src) return knots.back().dst;
            for (std::size_t i = 0; i + 1 < knots.size(); ++i) {
                const auto& a = knots[i];
                const auto& b = knots[i + 1];
                if (x <= b.src) {
                    const float span = b.src - a.src;
                    const float t = span > 1e-5F ? std::clamp((x - a.src) / span, 0.0F, 1.0F) : 0.0F;
                    return a.dst + (b.dst - a.dst) * t;
                }
            }
            return knots.back().dst;
        }

        float AdaptiveBlendSec(float baseSec,
                               float estimatedGapMm,
                               float maxSec,
                               float framesBeforeGate,
                               float speed) noexcept
        {
            const float gapMeters = std::max(0.0F, estimatedGapMm) * 0.001F;
            float blend = std::clamp(baseSec + gapMeters * 0.40F, baseSec, maxSec);
            if (framesBeforeGate >= 4.0F) {
                const float gateSec = framesBeforeGate / (kFps * std::max(speed, 0.5F));
                blend = std::max(0.12F, std::min(blend, gateSec * 0.78F));
            }
            return blend;
        }

        float CommitFrameForEquipNode(std::string_view node) noexcept
        {
            if (node == HelmetScenes::Seal) return 88.0F;
            if (node == HelmetScenes::SealTucked) return 83.0F;
            if (node == HelmetScenes::SealHeller) return 82.0F;
            if (node == HelmetScenes::SealHellerTucked) return 77.0F;
            if (node == HelmetScenes::SealFromHold) return 71.0F;
            if (node == HelmetScenes::SealFromHoldHeller) return 73.0F;
            if (node == HelmetScenes::Equip1P) return 53.0F;
            return 88.0F;
        }

        // Trajectory-matched lookup tables calibrated directly against the decoded FK and live-engine
        // Starfield rig poses for all 14 shipped .af clips. Every curve is monotone and stays strictly
        // inside each destination node's safe cue/handoff frame window.

        // 1. LowerToStow: Pickup (hold / hold.tucked) -> abort_to_stowed*/segment-2 (held_to_stow*.af)
        constexpr std::array<FrameKnot, 9> kPickupClippedToStow{ {
            { 11.0F, 14.0F }, { 19.0F, 14.0F }, { 21.0F, 13.8F }, { 23.0F, 13.0F },
            { 25.0F, 11.5F }, { 27.0F,  9.0F }, { 29.0F,  5.5F }, { 31.0F,  1.5F },
            { 33.0F,  0.0F }
        } };
        constexpr std::array<FrameKnot, 6> kPickupTuckedToStow{ {
            { 15.0F, 12.5F }, { 17.0F, 12.0F }, { 19.0F, 10.0F }, { 21.0F, 6.0F },
            { 23.0F,  1.5F }, { 24.0F,  0.0F }
        } };

        // 2. LowerToStow: Lin continuous equip (stowed_to_head / stowed_to_head.tucked)
        constexpr std::array<FrameKnot, 6> kLinClippedToStow{ {
            { 11.0F, 14.0F }, { 19.0F, 14.0F }, { 21.0F, 13.0F }, { 23.0F, 11.0F },
            { 25.0F,  7.5F }, { 27.5F,  2.5F }
        } };
        constexpr std::array<FrameKnot, 6> kLinClippedToLower{ {
            { 27.5F, 138.0F }, { 31.0F, 131.0F }, { 35.0F, 125.5F }, { 37.0F, 122.0F },
            { 40.0F, 111.0F }, { 78.0F,  73.0F }
        } };
        constexpr std::array<FrameKnot, 6> kLinClippedLowerGapMm{ {
            { 27.5F, 140.0F }, { 31.0F, 155.0F }, { 35.0F, 65.0F }, { 37.0F, 20.0F },
            { 40.0F,  15.0F }, { 78.0F,  15.0F }
        } };

        constexpr std::array<FrameKnot, 4> kLinTuckedToStow{ {
            { 15.0F, 11.0F }, { 18.0F, 8.0F }, { 21.0F, 3.5F }, { 23.5F, 0.5F }
        } };
        constexpr std::array<FrameKnot, 6> kLinTuckedToLower{ {
            { 23.5F, 138.0F }, { 27.0F, 131.0F }, { 30.0F, 125.0F }, { 33.0F, 122.0F },
            { 36.0F, 110.0F }, { 73.0F,  73.0F }
        } };
        constexpr std::array<FrameKnot, 5> kLinTuckedLowerGapMm{ {
            { 23.5F, 190.0F }, { 27.0F, 170.0F }, { 30.0F, 110.0F }, { 36.0F, 15.0F },
            { 73.0F,  15.0F }
        } };

        // 3. LowerToStow: Heller continuous equip (stowed_to_head.heller / .tucked)
        // Heller holds the helmet in front of the face up to F72 (F67 tucked), matching
        // head_to_held F109..F100 directly rather than pushing backward through the forehead.
        constexpr std::array<FrameKnot, 6> kHellerClippedToStow{ {
            { 11.0F, 14.0F }, { 19.0F, 14.0F }, { 21.0F, 12.6F }, { 23.0F, 11.0F },
            { 25.0F,  8.0F }, { 27.5F,  4.0F }
        } };
        constexpr std::array<FrameKnot, 9> kHellerClippedToLower{ {
            { 27.5F, 139.0F }, { 32.0F, 133.5F }, { 36.0F, 125.5F }, { 40.0F, 109.0F },
            { 44.0F, 106.5F }, { 52.0F, 103.5F }, { 60.0F, 102.0F }, { 68.0F, 100.5F },
            { 72.0F, 100.0F }
        } };
        constexpr std::array<FrameKnot, 4> kHellerTuckedToStow{ {
            { 15.0F, 11.0F }, { 18.0F, 8.0F }, { 21.0F, 3.5F }, { 22.5F, 1.5F }
        } };
        constexpr std::array<FrameKnot, 9> kHellerTuckedToLower{ {
            { 22.5F, 139.0F }, { 27.0F, 133.5F }, { 31.0F, 125.5F }, { 35.0F, 109.0F },
            { 39.0F, 106.5F }, { 47.0F, 103.5F }, { 55.0F, 102.0F }, { 63.0F, 100.5F },
            { 67.0F, 100.0F }
        } };

        // 4. LowerToStow: held_to_head.heller (F0..F63) -> abort_to_stowed
        constexpr std::array<FrameKnot, 7> kHeldHellerToLower{ {
            {  0.0F, 123.0F }, { 24.0F, 123.0F }, { 30.0F, 113.0F }, { 36.0F, 106.0F },
            { 44.0F, 103.5F }, { 54.0F, 101.5F }, { 63.0F, 100.0F }
        } };

        // 5. RaiseFromHand: head_to_held chest->waist tail (F122..F140) -> stowed_to_head (F38..F26)
        constexpr std::array<FrameKnot, 6> kLowerTailToSeal{ {
            { 122.0F, 38.0F }, { 124.0F, 36.8F }, { 127.0F, 35.5F }, { 130.0F, 33.0F },
            { 135.0F, 28.0F }, { 140.0F, 26.0F }
        } };
        constexpr std::array<FrameKnot, 5> kLowerTailGapMm{ {
            { 122.0F, 15.0F }, { 127.0F, 45.0F }, { 130.0F, 100.0F }, { 135.0F, 150.0F },
            { 140.0F, 110.0F }
        } };

        // 6. RaiseFromHand: stowing (held_to_stow*.af F0..F15) -> stowed_to_head*.af (post-unclip/attach)
        constexpr std::array<FrameKnot, 5> kStowClippedToSeal{ {
            {  0.0F, 26.0F }, { 5.0F, 25.5F }, { 8.0F, 24.5F }, { 11.0F, 23.0F },
            { 15.0F, 22.0F }
        } };
        constexpr std::array<FrameKnot, 4> kStowTuckedToSeal{ {
            { 0.0F, 21.5F }, { 4.0F, 18.0F }, { 7.0F, 16.0F }, { 15.0F, 16.0F }
        } };

        // 7. RaiseFromHand: promoting active pickup (hold / hold.tucked) -> stowed_to_head*
        constexpr std::array<FrameKnot, 4> kPickupClippedPostUnclipToSeal{ {
            { 20.5F, 22.0F }, { 25.0F, 24.0F }, { 29.0F, 27.0F }, { 33.0F, 28.0F }
        } };
        constexpr std::array<FrameKnot, 4> kPickupTuckedToSeal{ {
            { 15.0F, 16.0F }, { 21.0F, 16.0F }, { 22.0F, 18.0F }, { 24.0F, 21.0F }
        } };

        // 8. FastRemoveFromHead: post-commit settle tail (frame - commitFrame) -> head_to_held F0..F56
        constexpr std::array<FrameKnot, 8> kLinTailToRemove{ {
            {  0.0F, 56.0F }, {  6.0F, 56.0F }, { 18.0F, 45.0F }, { 24.0F, 40.0F },
            { 54.0F, 40.0F }, { 66.0F, 27.0F }, { 78.0F, 15.0F }, { 84.0F,  0.0F }
        } };
        constexpr std::array<FrameKnot, 5> kHellerTailToRemove{ {
            {  0.0F, 52.0F }, { 36.0F, 48.0F }, { 42.0F, 27.0F }, { 54.0F, 16.0F },
            { 60.0F,  0.0F }
        } };
        constexpr std::array<FrameKnot, 4> kEquip1PTailToRemove{ {
            { 53.0F, 16.0F }, { 61.0F, 12.0F }, { 69.0F, 4.0F }, { 77.0F, 0.0F }
        } };

        // 9. 1P RaiseFromHand estimated gap for adaptive blendIn across F21..F113
        constexpr std::array<FrameKnot, 7> kRemove1PRaiseGapMm{ {
            { 21.0F, 205.0F }, { 29.0F, 30.0F }, { 33.0F, 5.0F }, { 74.0F, 5.0F },
            { 85.0F, 100.0F }, { 93.0F, 420.0F }, { 105.0F, 575.0F }
        } };
    }

    bool IsLoweringNode(std::string_view node) noexcept
    {
        return node == HelmetScenes::Unseal ||
            node == HelmetScenes::UnsealHold ||
            node == HelmetScenes::UnsealConstellation ||
            node == HelmetScenes::UnsealHoldConstellation ||
            node == HelmetScenes::AbortToStowed ||
            node == HelmetScenes::UnsealTucked ||
            node == HelmetScenes::UnsealHoldTucked ||
            node == HelmetScenes::AbortToStowedTucked;
    }

    bool IsPickupNode(std::string_view node) noexcept
    {
        return node == HelmetScenes::Hold ||
            node == HelmetScenes::HoldTucked;
    }

    bool IsStowingNode(std::string_view node) noexcept
    {
        return node == HelmetScenes::AbortToStowedStow ||
            node == HelmetScenes::AbortToStowedTuckedStow ||
            node == HelmetScenes::HoldStowRoute ||
            node == HelmetScenes::HoldTuckedStowRoute ||
            node == "suitprotocol.route.helmet.head_to_stowed/segment-3" ||
            node == "suitprotocol.route.helmet.head_to_held/segment-3" ||
            node == "suitprotocol.route.helmet.head_to_stowed.constellation/segment-3" ||
            node == "suitprotocol.route.helmet.head_to_held.constellation/segment-3" ||
            node == "suitprotocol.route.helmet.head_to_stowed.tucked/segment-3" ||
            node == "suitprotocol.route.helmet.head_to_held.tucked/segment-3";
    }

    bool IsHellerNode(std::string_view node) noexcept
    {
        return node.find(".heller") != std::string_view::npos;
    }

    bool IsTuckedNode(std::string_view node) noexcept
    {
        return node.find(".tucked") != std::string_view::npos;
    }

    RedirectMotionPlan PlanRedirectMotion(const RedirectMotionInput& input) noexcept
    {
        RedirectMotionPlan plan{};
        const float f = (std::isfinite(input.currentFrame) && input.currentFrame > 0.0F) ? input.currentFrame : 0.0F;
        const bool beltClip = input.beltClip;
        const auto node = input.activeNode;

        switch (input.kind) {
        case RedirectKind::LowerToStow:
            if (input.firstPerson) {
                plan.targetNode = HelmetScenes::Remove1P;
                plan.targetFrame = std::clamp(74.0F - f, 30.0F, 74.0F);
                plan.speed = 1.05F;
                plan.estimatedGapMm = 5.0F;
                plan.blendInSec = 0.22F;
                plan.armFirstPersonStowAudio = true;
                plan.recoverFirstPersonFade = true;
                return plan;
            }
            if (IsPickupNode(node)) {
                const bool tuckedPickup = IsTuckedNode(node);
                plan.targetNode = HelmetScenes::AbortStow(beltClip);
                plan.targetFrame = tuckedPickup
                    ? SamplePiecewise(kPickupTuckedToStow, f)
                    : SamplePiecewise(kPickupClippedToStow, f);
                const bool atHip = plan.targetFrame >= 13.0F;
                plan.speed = atHip ? 0.90F : 1.05F;
                plan.estimatedGapMm = tuckedPickup ? 50.0F : 95.0F;
                plan.blendInSec = atHip ? 0.14F
                    : AdaptiveBlendSec(0.16F, plan.estimatedGapMm, 0.22F, 16.0F - plan.targetFrame, plan.speed);
                return plan;
            }
            if (node == HelmetScenes::Seal) {
                if (f < 27.5F) {
                    plan.targetNode = HelmetScenes::AbortStow(beltClip);
                    plan.targetFrame = SamplePiecewise(kLinClippedToStow, f);
                    const bool atHip = plan.targetFrame >= 13.0F;
                    plan.speed = atHip ? 0.90F : 1.05F;
                    plan.estimatedGapMm = f < 21.0F ? 85.0F : 35.0F;
                    plan.blendInSec = atHip ? 0.14F
                        : AdaptiveBlendSec(0.16F, plan.estimatedGapMm, 0.22F, 16.0F - plan.targetFrame, plan.speed);
                } else {
                    plan.targetNode = HelmetScenes::Abort(beltClip);
                    plan.targetFrame = SamplePiecewise(kLinClippedToLower, f);
                    plan.speed = 1.05F;
                    plan.estimatedGapMm = SamplePiecewise(kLinClippedLowerGapMm, f);
                    plan.blendInSec = AdaptiveBlendSec(0.22F, plan.estimatedGapMm, 0.30F, 0.0F, plan.speed);
                }
                return plan;
            }
            if (node == HelmetScenes::SealTucked) {
                if (f < 23.5F) {
                    plan.targetNode = HelmetScenes::AbortStow(beltClip);
                    plan.targetFrame = SamplePiecewise(kLinTuckedToStow, f);
                    plan.speed = 1.00F;
                    plan.estimatedGapMm = 140.0F;
                    plan.blendInSec = AdaptiveBlendSec(0.18F, plan.estimatedGapMm, 0.24F, 16.0F - plan.targetFrame, plan.speed);
                } else {
                    plan.targetNode = HelmetScenes::Abort(beltClip);
                    plan.targetFrame = SamplePiecewise(kLinTuckedToLower, f);
                    plan.speed = 1.05F;
                    plan.estimatedGapMm = SamplePiecewise(kLinTuckedLowerGapMm, f);
                    plan.blendInSec = AdaptiveBlendSec(0.22F, plan.estimatedGapMm, 0.32F, 0.0F, plan.speed);
                }
                return plan;
            }
            if (node == HelmetScenes::SealHeller) {
                if (f < 27.5F) {
                    plan.targetNode = HelmetScenes::AbortStow(beltClip);
                    plan.targetFrame = SamplePiecewise(kHellerClippedToStow, f);
                    const bool atHip = plan.targetFrame >= 13.0F;
                    plan.speed = atHip ? 0.90F : 1.05F;
                    plan.estimatedGapMm = f < 21.0F ? 85.0F : 60.0F;
                    plan.blendInSec = atHip ? 0.14F
                        : AdaptiveBlendSec(0.16F, plan.estimatedGapMm, 0.22F, 16.0F - plan.targetFrame, plan.speed);
                } else {
                    plan.targetNode = HelmetScenes::Abort(beltClip);
                    plan.targetFrame = SamplePiecewise(kHellerClippedToLower, f);
                    plan.speed = 1.05F;
                    plan.estimatedGapMm = 140.0F;
                    plan.blendInSec = AdaptiveBlendSec(0.28F, plan.estimatedGapMm, 0.34F, 0.0F, plan.speed);
                }
                return plan;
            }
            if (node == HelmetScenes::SealHellerTucked) {
                if (f < 22.5F) {
                    plan.targetNode = HelmetScenes::AbortStow(beltClip);
                    plan.targetFrame = SamplePiecewise(kHellerTuckedToStow, f);
                    plan.speed = 1.00F;
                    plan.estimatedGapMm = 130.0F;
                    plan.blendInSec = AdaptiveBlendSec(0.18F, plan.estimatedGapMm, 0.24F, 16.0F - plan.targetFrame, plan.speed);
                } else {
                    plan.targetNode = HelmetScenes::Abort(beltClip);
                    plan.targetFrame = SamplePiecewise(kHellerTuckedToLower, f);
                    plan.speed = 1.05F;
                    plan.estimatedGapMm = 140.0F;
                    plan.blendInSec = AdaptiveBlendSec(0.28F, plan.estimatedGapMm, 0.34F, 0.0F, plan.speed);
                }
                return plan;
            }
            if (node == HelmetScenes::SealFromHold) {
                plan.targetNode = HelmetScenes::Abort(beltClip);
                plan.targetFrame = std::clamp(134.0F - f, 73.0F, 122.0F);
                plan.speed = 1.05F;
                plan.estimatedGapMm = 5.0F;
                plan.blendInSec = 0.22F;
                return plan;
            }
            if (node == HelmetScenes::SealFromHoldHeller) {
                plan.targetNode = HelmetScenes::Abort(beltClip);
                plan.targetFrame = SamplePiecewise(kHeldHellerToLower, f);
                plan.speed = 1.05F;
                plan.estimatedGapMm = 130.0F;
                plan.blendInSec = AdaptiveBlendSec(0.28F, plan.estimatedGapMm, 0.34F, 0.0F, plan.speed);
                return plan;
            }
            // Fallback for any unexpected 3P equip node.
            plan.targetNode = HelmetScenes::Abort(beltClip);
            plan.targetFrame = std::clamp(134.0F - f, 73.0F, 122.0F);
            plan.speed = 1.05F;
            plan.estimatedGapMm = 80.0F;
            plan.blendInSec = 0.26F;
            return plan;

        case RedirectKind::FastRemoveFromHead:
            if (input.firstPerson) {
                plan.targetNode = HelmetScenes::Remove1P;
                plan.targetFrame = SamplePiecewise(kEquip1PTailToRemove, f);
                plan.speed = f < 105.0F ? 1.10F : 1.00F;
                plan.estimatedGapMm = f >= 120.0F ? 320.0F : 35.0F;
                plan.blendInSec = AdaptiveBlendSec(0.18F, plan.estimatedGapMm, 0.28F, 21.0F - plan.targetFrame, plan.speed);
                return plan;
            }
            {
                const float tail = std::max(0.0F, f - CommitFrameForEquipNode(node));
                const bool heller = IsHellerNode(node);
                plan.targetNode = HelmetScenes::Remove(input.manualRequest, beltClip);
                plan.targetFrame = heller
                    ? SamplePiecewise(kHellerTailToRemove, tail)
                    : SamplePiecewise(kLinTailToRemove, tail);
                plan.speed = 1.05F;
                plan.estimatedGapMm = heller ? 120.0F : 20.0F;
                plan.blendInSec = AdaptiveBlendSec(heller ? 0.24F : 0.20F, plan.estimatedGapMm, 0.30F,
                    63.0F - plan.targetFrame, plan.speed);
                if (plan.targetFrame > 0.0F && plan.targetFrame <= 45.0F) {
                    plan.audioCue = RedirectAudioCue::FirstPersonRemove;
                    plan.armThirdPersonHoldAudioCut = true;
                }
                return plan;
            }

        case RedirectKind::RaiseFromHand:
            if (input.firstPerson) {
                plan.targetNode = HelmetScenes::Equip1P;
                plan.targetFrame = std::clamp(74.0F - f, 0.0F, 43.0F);
                plan.speed = input.urgent ? 1.20F : 1.05F;
                plan.estimatedGapMm = SamplePiecewise(kRemove1PRaiseGapMm, f);
                plan.blendInSec = AdaptiveBlendSec(0.22F, plan.estimatedGapMm, 0.38F,
                    53.0F - plan.targetFrame, plan.speed);
                plan.recoverFirstPersonFade = true;
                if (plan.targetFrame > 0.0F) {
                    const float remSec = (53.0F - plan.targetFrame) / (kFps * plan.speed);
                    if (remSec >= 1.35F) plan.audioCue = RedirectAudioCue::FirstPersonEquip;
                    else if (remSec >= 0.70F) plan.audioCue = RedirectAudioCue::HellerEquip;
                }
                return plan;
            }
            if (IsLoweringNode(node)) {
                plan.speed = input.urgent ? 1.20F : 1.05F;
                plan.commitVariationChoice = true;
                plan.committedStyle = HelmetEquip::Lin;
                if (f <= 122.0F) {
                    plan.targetNode = HelmetScenes::SealFromHold;
                    plan.targetFrame = std::clamp(134.0F - f, 12.0F, 61.0F);
                    plan.estimatedGapMm = f < 73.0F ? (73.0F - f) * 14.0F : 10.0F;
                    plan.blendInSec = AdaptiveBlendSec(0.22F, plan.estimatedGapMm, 0.28F,
                        71.0F - plan.targetFrame, plan.speed);
                    if (plan.targetFrame > 15.0F) {
                        const float remSec = (71.0F - plan.targetFrame) / (kFps * plan.speed);
                        if (remSec >= 0.75F) plan.audioCue = RedirectAudioCue::HellerEquip;
                    }
                } else {
                    // Chest-to-waist tail (F122..F140): enter stowed_to_head at F38..F26
                    // (strictly past F21 unclip/tether cues, matching waist-to-chest arc).
                    plan.targetNode = HelmetScenes::Seal;
                    plan.targetFrame = SamplePiecewise(kLowerTailToSeal, f);
                    plan.estimatedGapMm = SamplePiecewise(kLowerTailGapMm, f);
                    plan.blendInSec = AdaptiveBlendSec(0.22F, plan.estimatedGapMm, 0.30F,
                        88.0F - plan.targetFrame, plan.speed);
                    if (plan.targetFrame > 32.0F) {
                        plan.audioCue = RedirectAudioCue::HellerEquip;
                    }
                }
                return plan;
            }
            if (IsStowingNode(node)) {
                const bool tuckedStow = IsTuckedNode(node);
                plan.speed = input.urgent ? 1.20F : 1.05F;
                plan.commitVariationChoice = true;
                plan.committedStyle = HelmetEquip::Lin;
                if (tuckedStow) {
                    plan.targetNode = HelmetScenes::SealTucked;
                    plan.targetFrame = SamplePiecewise(kStowTuckedToSeal, f);
                    plan.estimatedGapMm = 120.0F;
                    plan.blendInSec = AdaptiveBlendSec(0.22F, plan.estimatedGapMm, 0.28F,
                        83.0F - plan.targetFrame, plan.speed);
                } else {
                    plan.targetNode = HelmetScenes::Seal;
                    plan.targetFrame = SamplePiecewise(kStowClippedToSeal, f);
                    plan.estimatedGapMm = 50.0F;
                    plan.blendInSec = AdaptiveBlendSec(0.20F, plan.estimatedGapMm, 0.26F,
                        88.0F - plan.targetFrame, plan.speed);
                }
                return plan;
            }
            if (IsPickupNode(node)) {
                const bool tuckedPickup = IsTuckedNode(node);
                plan.speed = input.urgent ? 1.20F : 1.05F;
                plan.commitVariationChoice = true;
                plan.committedStyle = input.chosenStyle;
                plan.targetNode = HelmetScenes::Equip(input.chosenStyle, false, !tuckedPickup);
                if (tuckedPickup) {
                    plan.targetFrame = SamplePiecewise(kPickupTuckedToSeal, f);
                    plan.estimatedGapMm = 90.0F;
                    plan.blendInSec = AdaptiveBlendSec(0.20F, plan.estimatedGapMm, 0.26F, 0.0F, plan.speed);
                } else if (f < 20.5F) {
                    plan.targetFrame = std::clamp(f, 12.0F, 20.5F);
                    plan.estimatedGapMm = 25.0F;
                    plan.blendInSec = 0.16F;
                } else {
                    plan.targetFrame = SamplePiecewise(kPickupClippedPostUnclipToSeal, f);
                    plan.estimatedGapMm = 55.0F;
                    plan.blendInSec = AdaptiveBlendSec(0.18F, plan.estimatedGapMm, 0.24F, 0.0F, plan.speed);
                }
                return plan;
            }
            // Stationary waist hold (hold/segment-2, head_to_held/segment-2, head_to_stowed/segment-2):
            // Enter stowed_to_head* at F26 (waist-height sweep, ~46-79 mm away instead of 575 mm at chest).
            // F26 is strictly past F21 tether.unclip so no belt-clip cues fire even in tucked mode.
            plan.targetNode = input.chosenStyle == HelmetEquip::Heller
                ? HelmetScenes::SealHeller
                : HelmetScenes::Seal;
            plan.targetFrame = 26.0F;
            plan.speed = input.urgent ? 1.20F : 1.05F;
            plan.estimatedGapMm = input.chosenStyle == HelmetEquip::Heller ? 80.0F : 46.0F;
            plan.blendInSec = AdaptiveBlendSec(0.22F, plan.estimatedGapMm, 0.28F, 0.0F, plan.speed);
            plan.commitVariationChoice = true;
            plan.committedStyle = input.chosenStyle;
            return plan;

        case RedirectKind::QuickPickupFromHip:
            if (input.firstPerson) {
                plan.targetNode = HelmetScenes::Equip1P;
                plan.targetFrame = 0.0F;
                plan.blendInSec = 0.20F;
                plan.speed = input.urgent ? 1.20F : 1.08F;
                return plan;
            }
            plan.targetNode = HelmetScenes::Equip(input.chosenStyle, input.handPropAlive, beltClip);
            plan.targetFrame = 0.0F;
            plan.blendInSec = 0.20F;
            plan.speed = input.urgent ? 1.20F : 1.10F;
            plan.commitVariationChoice = true;
            plan.committedStyle = input.chosenStyle;
            return plan;
        }
        return plan;
    }
}
