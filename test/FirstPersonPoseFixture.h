#pragma once

#include "Core/GripMotion.h"
#include <cmath>

namespace SuitProtocol::Grip::Test
{
    inline std::array<float, 16> IdentityAt(float x, float y, float z)
    {
        std::array<float, 16> m{};
        m[0] = m[5] = m[10] = m[15] = 1.0F;
        m[12] = x;
        m[13] = y;
        m[14] = z;
        return m;
    }
    // Synthetic reachable two-arm 1P hierarchy in C_Chest space:
    // L/R clavicles, upper arms (27 cm), forearms (25 cm), wrists, 20 fingers, and carried shell ~32 cm ahead.
    inline auto MakeFirstPersonPose(double t)
    {
        std::array<std::array<float, 16>, kFirstPersonBones> mats{};
        mats[0] = IdentityAt(-0.15F, 0.0F, 0.0F);
        mats[1] = IdentityAt(0.15F, 0.0F, 0.0F);
        // Left arm chain (bent elbow so shoulder->wrist ~ 0.34 m < 0.52 m reach)
        mats[2] = IdentityAt(-0.04F, 0.0F, 0.0F);
        mats[3] = IdentityAt(0.0F, 0.20F, -0.18F);
        mats[4] = IdentityAt(0.0F, 0.14F, 0.21F);
        // Right arm chain
        mats[5] = IdentityAt(0.04F, 0.0F, 0.0F);
        mats[6] = IdentityAt(0.0F, 0.20F, -0.18F);
        mats[7] = IdentityAt(0.0F, 0.14F, 0.21F);
        // 20 fingers
        for (size_t j = 8; j < 28; ++j) mats[j] = IdentityAt(0.0F, 0.03F, 0.0F);
        // R_AnimObject1 (carried helmet moves smoothly along reachable arc in front of chest)
        mats[28] = IdentityAt(-0.19F, float(-0.02 + 0.03 * std::sin(t)), float(0.03 * std::cos(t)));
        return mats;
    }
}
