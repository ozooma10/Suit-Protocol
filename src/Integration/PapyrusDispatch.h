#pragma once

#include <tuple>
#include <utility>

namespace SuitProtocol
{
    template <class... Args>
    bool DispatchStatic(const char* script, const char* function, Args&&... values)
    {
        auto* game = RE::GameVM::GetSingleton();
        auto* vm = game ? game->GetVM() : nullptr;
        return vm && vm->DispatchStaticCall(script, function,
            [packed = std::make_tuple(std::forward<Args>(values)...)](RE::BSScrapArray<RE::BSScript::Variable>& args) mutable {
                args.clear();
                args.resize(sizeof...(Args));
                RE::BSScrapArray<RE::BSScript::Variable>::size_type index{};
                std::apply([&](auto&... value) { (RE::BSScript::PackVariable(args[index++], value), ...); }, packed);
                return true;
            }, RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor>(), 0);
    }
}
