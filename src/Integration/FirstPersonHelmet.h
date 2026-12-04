#pragma once

#ifdef SUIT_PROTOCOL_TEST_HOOKS
namespace SuitProtocol
{
    class Protocol;

    // Private Constellation prototype. The VM plays the player idle; only the
    // frame drain may commit a protocol cue or place the persistent hip copy.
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
#endif
