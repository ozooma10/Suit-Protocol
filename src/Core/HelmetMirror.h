#pragma once

#include "Core/GripMotion.h"
#include <array>
#include <utility>

namespace SuitProtocol::Grip::Mirror
{
    // The grip library's output order is the prefix. Both sides of a pose
    // are sampled before OSF applies the scene's upperBody or leftArm mask.
    inline constexpr std::array Joints{
        "L_Biceps", "L_Forearm", "L_Wrist", "R_Biceps", "R_Forearm", "R_Wrist",
        "L_Thumb", "L_Thumb1", "L_Index", "L_Index1", "L_Middle", "L_Middle1", "L_Ring", "L_Ring1", "L_Pinky", "L_Pinky1",
        "R_Thumb", "R_Thumb1", "R_Index", "R_Index1", "R_Middle", "R_Middle1", "R_Ring", "R_Ring1", "R_Pinky", "R_Pinky1",
        "R_AnimObject1", "C_Neck", "C_Head",
        "C_Spine", "C_Spine1", "C_Spine2", "C_Chest", "C_Neck1", "C_Neck_Twist",
        "L_AnimObject1", "L_Clavicle", "R_Clavicle",
        "L_Cup", "R_Cup", "L_Thumb2", "R_Thumb2", "L_Index2", "R_Index2", "L_Middle2", "R_Middle2",
        "L_Ring2", "R_Ring2", "L_Pinky2", "R_Pinky2", "L_Arm", "R_Arm",
        "L_Biceps_Twist", "R_Biceps_Twist", "L_Biceps_Twist1", "R_Biceps_Twist1",
        "L_Wrist_Twist", "R_Wrist_Twist", "L_Wrist_Twist1", "R_Wrist_Twist1", "L_Wrist_Twist2", "R_Wrist_Twist2"
    };
    static_assert(Joints.size() <= 64); // OSF_RegisterClipPoseV1
    inline constexpr unsigned Neck = kOutputBones, Head = Neck + 1, Spine = Head + 1;
    inline constexpr unsigned LeftCarrier = Spine + 6, Clavicles = LeftCarrier + 1;

    // The original one-handed IK operates on the authored right arm. Mirror
    // only after that solve, including the glove, fitted shell and hip glance.
    inline std::array<float*, kTetherArmBones> CarrySlots(float* const* slots) noexcept
    {
        return { slots[3], slots[4], slots[5], slots[kShellBone] };
    }

    inline void Apply(float* const* slots, unsigned count) noexcept
    {
        if (!slots || count < Joints.size()) return;
        // Absolute local matrices, column-major. Reflect the parent's row
        // (including translation) and the child's column. This preserves scale
        // and handedness, and the inner reflections cancel along each chain.
        constexpr unsigned X = 0, Y = 1, Z = 2;
        const auto reflect = [](float* m, unsigned parent, unsigned child) {
            if (!m) return;
            for (unsigned i = 0; i < 4; ++i) m[4*i + parent] *= -1.F;
            for (unsigned i = 0; i < 3; ++i) m[4*child + i] *= -1.F;
        };
        const auto pair = [&](unsigned a, unsigned b, unsigned parent, unsigned child) {
            if (!slots[a] || !slots[b]) return;
            for (unsigned i = 0; i < 16; ++i) std::swap(slots[a][i], slots[b][i]);
            reflect(slots[a], parent, child);
            reflect(slots[b], parent, child);
        };
        // Human rig lateral axes are COM X, torso Z and arm Y. The helmet
        // is authored in model space, with X lateral just as on the belt.
        for (unsigned i = Neck; i < LeftCarrier; ++i) reflect(slots[i], i == Spine ? X : Z, Z);
        pair(Clavicles, Clavicles + 1, Z, Y);
        for (unsigned i = 0; i < 3; ++i) pair(i, i + 3, Y, Y);
        for (unsigned i = 6; i < 16; ++i) pair(i, i + 10, Y, Y);
        for (unsigned i = Clavicles + 2; i < Joints.size(); i += 2) pair(i, i + 1, Y, Y);
        pair(kShellBone, LeftCarrier, Y, X);
    }
}
