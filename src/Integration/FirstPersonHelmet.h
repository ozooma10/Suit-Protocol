#pragma once

namespace SuitProtocol
{
    class Protocol;

    // The VM plays the idle. The frame drain applies its cues and places the hip copy.
    namespace FirstPersonHelmet
    {
        void Register(RE::BSScript::IVirtualMachine* vm);
        bool Available(std::uint32_t helmet, bool equip);
        std::int32_t Start(bool equip);
        void Stop(std::int32_t handle);
        void Tick(Protocol& protocol);
        void Reset();
    }
}
