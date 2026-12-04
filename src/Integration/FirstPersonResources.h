#pragma once
namespace SuitProtocol::Grip
{
struct FirstPersonGrip;
}
namespace SuitProtocol::FirstPersonHelmet
{
void PrepareResources(bool equip, const Grip::FirstPersonGrip &grip, RE::TESObjectARMO &helmet);
}
