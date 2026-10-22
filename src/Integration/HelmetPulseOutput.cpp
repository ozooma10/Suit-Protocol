#include "Integration/HelmetPulseOutput.h"
#include "Util/ModuleImage.h"

namespace SuitProtocol
{
    namespace
    {
        // 1.16.244 only. Native factory, list removal and refcount contract:
        // OSF RE module rendering.helmet_pulse; no mirrored header assumptions.
        constexpr std::uintptr_t kList = 0x148, kLock = 0x158;
        struct Native
        {
            std::uintptr_t create{}, remove{}, manager{}, vtable{};
            bool ready{};
        };

        const Native& Resolve()
        {
            static const Native native = [] {
                const auto address = [](std::uint64_t id) { return REL::Relocation<std::uintptr_t>{ REL::ID(id) }.address(); };
                Native n{ address(62480), address(62514), address(883589), address(412788) };
                const auto base = Util::GetStarfieldBase();
                const auto prefix = [](std::uintptr_t fn, std::initializer_list<std::uint8_t> bytes) {
                    return Util::IsReadableRange(fn, bytes.size()) &&
                        std::equal(bytes.begin(), bytes.end(), reinterpret_cast<const std::uint8_t*>(fn));
                };
                n.ready = base && n.create == base + 0xADE0C0 && n.remove == base + 0xAE0430 &&
                    n.manager == base + 0x5E716F8 && n.vtable == base + 0x4B91CD0 &&
                    address(123819) == base + 0x22C8D10 && address(35630) == base + 0x2B6280 &&
                    prefix(n.create, { 0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x6C,0x24,0x18,0x56,0x57,0x41,0x54,0x41,0x56 }) &&
                    prefix(n.remove, { 0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0x02,0x48,0x85,0xC0 });
                REX::INFO("[HelmetPulse] native instance contract {}", n.ready ? "verified" : "REJECTED");
                return n;
            }();
            return native;
        }

        std::uintptr_t Manager()
        {
            const auto& n = Resolve();
            return n.ready ? *reinterpret_cast<const std::uintptr_t*>(n.manager) : 0;
        }

        RE::BSSpinLock& Lock(std::uintptr_t manager)
        {
            return *reinterpret_cast<RE::BSSpinLock*>(manager + kLock);
        }

        volatile long* RefCount(void* instance)
        {
            return reinterpret_cast<volatile long*>(static_cast<std::byte*>(instance) + 8);
        }

        void Release(void* instance)
        {
            if (InterlockedDecrement(RefCount(instance)) == 0) {
                const auto vtable = *reinterpret_cast<std::uintptr_t*>(instance);
                reinterpret_cast<void (*)(void*)>(*reinterpret_cast<std::uintptr_t*>(vtable + 8))(instance);
            }
        }
    }

    bool HelmetPulseOutput::Start(float strength)
    {
        Stop();
        const auto manager = Manager();
        auto* form = RE::TESForm::LookupByID(0x001EB726);
        if (!manager || !form || form->GetFormType() != RE::FormType::kIMAD) return false;
        // Keep the manager's reentrant spin lock through factory publication
        // and our retain, so another remover cannot free the returned pointer.
        RE::BSAutoLock lock{ Lock(manager) };
        using Create = void* (*)(RE::TESForm*, float, void*, const void*, float, float, std::uint32_t);
        auto* instance = reinterpret_cast<Create>(Resolve().create)(form, strength, nullptr, nullptr, 0.0F, 0.0F, 0);
        if (!instance) return false;
        InterlockedIncrement(RefCount(instance));
        m_instance = instance;
        REX::INFO("[HelmetPulse] start strength={:.3f}", strength);
        return true;
    }

    void HelmetPulseOutput::SetStrength(float strength)
    {
        if (!m_instance) return;
        const auto manager = Manager();
        if (!manager) { Stop(); return; }
        RE::BSAutoLock lock{ Lock(manager) };
        // This field belongs to our retained instance, not the vanilla form.
        *reinterpret_cast<float*>(static_cast<std::byte*>(m_instance) + 0x10) =
            std::clamp(strength, 0.0F, HelmetPulse::kMaximumStrength);
    }

    void HelmetPulseOutput::Stop()
    {
        auto* instance = std::exchange(m_instance, nullptr);
        if (!instance) return;
        if (const auto manager = Manager()) {
            RE::BSAutoLock lock{ Lock(manager) };
            // Native pointer-identity removal is harmless if world cleanup or
            // another owner already removed this instance from the manager.
            reinterpret_cast<void (*)(void*, void**)>(Resolve().remove)(reinterpret_cast<void*>(manager + kList), &instance);
        }
        Release(instance);
        REX::INFO("[HelmetPulse] stopped");
    }
}
