#pragma once

namespace SuitProtocol::Papyrus
{
    bool InstallBindHook();
    bool BindHookInstalled();
    void Register(RE::BSScript::IVirtualMachine* vm);
    bool Register();
    bool RegisterIfNeeded();
}

