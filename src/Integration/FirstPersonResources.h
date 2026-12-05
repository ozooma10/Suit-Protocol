#pragma once
#include <functional>
namespace SuitProtocol::Grip
{
    struct FirstPersonGrip;
}
namespace SuitProtocol::FirstPersonHelmet
{
    bool HasModelSlot(const RE::TESObjectARMO& helmet);
    // Completion runs on the frame thread. It binds the forms only after the worker has closed the clip.
    std::function<bool()> PrepareResources(bool equip, Grip::FirstPersonGrip grip, RE::TESObjectARMO& helmet);
}
