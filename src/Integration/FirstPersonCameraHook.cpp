#include "Integration/FirstPersonCameraHook.h"
#include "Profiling/Profile.h"

#include "RE/M/Main.h"
#include "RE/N/NiQuaternion.h"
#include "RE/P/PlayerCamera.h"
#include "REL/FHookStore.h"
#include "REL/ID.h"
#include "REL/THook.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace SuitProtocol::FirstPersonCameraHook
{
    namespace
    {
        // Verified Starfield 1.16.244 FirstPersonState vtable & GetRotation slot 13 (+0x68).
        constexpr REL::ID kFirstPersonStateVtbl = RE::VTABLE::FirstPersonState[0]; // ID 459617 (RVA 0x4D04360)
        constexpr std::size_t kGetRotationSlot = 13;
        constexpr REL::ID kFirstPersonGetRotation{ 113322 }; // RVA 0x1E84A20

        using FirstPersonGetRotation_t = void(void*, RE::NiQuaternion*);

        std::atomic_bool g_rawLayoutSupported{ false };
        std::atomic_bool g_installed{ false };
        std::atomic_bool g_installFailed{ false };
        std::atomic_bool g_impulseActive{ false };

        struct SeqlockImpulse
        {
            std::atomic<std::uint32_t> seq{ 0 };
            FirstPerson::CameraImpulseOutput value{};
        };
        SeqlockImpulse g_impulse{};

        std::optional<REL::THookVFT<FirstPersonGetRotation_t>>& GetRotationHookSlot()
        {
            (void)REL::FHookStore::GetSingleton();
            static std::optional<REL::THookVFT<FirstPersonGetRotation_t>> hook;
            return hook;
        }

        // Safe optional AddressLib lookup (never terminates on an absent ID).
        std::uint64_t FindMappedOffset(std::uint64_t id,
                                       std::span<const std::uint32_t> dense,
                                       std::span<const REL::IDDB::MAPPING> sorted) noexcept
        {
            if (!id) return 0;
            if (!dense.empty()) return id < dense.size() ? dense[static_cast<std::size_t>(id)] : 0;
            const auto it = std::ranges::lower_bound(sorted, id, {}, &REL::IDDB::MAPPING::id);
            return it != sorted.end() && it->id == id ? it->offset : 0;
        }

        struct AddressTableView : REL::IDDB
        {
            template <class T>
            static std::span<const T> Read(const REL::IDDB& db) noexcept
            {
                using Accessor = std::span<T> (REL::IDDB::*)() const noexcept;
                const auto view = static_cast<Accessor>(&AddressTableView::get_id2offset<T>);
                return (db.*view)();
            }
        };

        std::uintptr_t MappedAddress(REL::ID id, const REX::FModuleSection& section, std::size_t bytes = 1) noexcept
        {
            const auto* db = REL::IDDB::GetSingleton();
            if (!db) return 0;
            const auto offset = FindMappedOffset(
                id.id(),
                AddressTableView::Read<std::uint32_t>(*db),
                AddressTableView::Read<REL::IDDB::MAPPING>(*db));
            const auto start = static_cast<std::uint64_t>(section.GetOffset());
            if (!offset || offset < start || offset - start >= section.GetSize() ||
                bytes > section.GetSize() - (offset - start)) {
                return 0;
            }
            return section.GetAddress() + (offset - start);
        }

        bool TryReadImpulse(FirstPerson::CameraImpulseOutput& out) noexcept
        {
            for (int attempt = 0; attempt < 4; ++attempt) {
                const auto s1 = g_impulse.seq.load(std::memory_order_acquire);
                if (s1 & 1U) continue;
                const auto copy = g_impulse.value;
                std::atomic_thread_fence(std::memory_order_acquire);
                const auto s2 = g_impulse.seq.load(std::memory_order_relaxed);
                if (s1 == s2) {
                    out = copy;
                    return true;
                }
            }
            return false;
        }

        void Hook_FirstPersonGetRotation(void* a_this, RE::NiQuaternion* a_outQuat)
        {
            (*GetRotationHookSlot())(a_this, a_outQuat);

            SP_PROFILE_SCOPE("Camera.FirstPersonGetRotation");
            if (!a_outQuat || !g_impulseActive.load(std::memory_order_acquire)) {
                SP_PROFILE_COUNTER("Camera.FastPathSkip", 1);
                return;
            }
            if (const auto* main = RE::Main::GetSingleton();
                !main || main->quitGame || main->resetGame || main->isGameMenuPaused) {
                return;
            }
            const auto* camera = RE::PlayerCamera::GetSingleton();
            if (!camera || !camera->IsInFirstPerson() ||
                a_this != camera->cameraStates[RE::CameraState::kFirstPerson]) {
                return;
            }

            FirstPerson::CameraImpulseOutput impulse{};
            if (!TryReadImpulse(impulse) || impulse.IsNeutral()) {
                return;
            }

            const float w = a_outQuat->w;
            const float x = a_outQuat->x;
            const float y = a_outQuat->y;
            const float z = a_outQuat->z;
            const float n2 = w * w + x * x + y * y + z * z;
            if (!std::isfinite(n2) || n2 <= 1e-4F) {
                return;
            }

            SP_PROFILE_COUNTER("Camera.ImpulseApplied", 1);
            const auto composed = FirstPerson::ComposeCameraImpulseQuat({ w, x, y, z }, impulse);
            if (std::isfinite(composed.w) && std::isfinite(composed.x) &&
                std::isfinite(composed.y) && std::isfinite(composed.z)) {
                a_outQuat->w = composed.w;
                a_outQuat->x = composed.x;
                a_outQuat->y = composed.y;
                a_outQuat->z = composed.z;
            }
        }
    } // namespace

    void SetRawLayoutSupport(bool supported) noexcept
    {
        g_rawLayoutSupported.store(supported, std::memory_order_release);
    }

    bool Installed() noexcept
    {
        return g_installed.load(std::memory_order_acquire);
    }

    bool Install()
    {
        if (g_installed.load(std::memory_order_acquire)) return true;
        if (g_installFailed.load(std::memory_order_acquire)) return false;

        if (!g_rawLayoutSupported.load(std::memory_order_acquire)) {
            g_installFailed.store(true, std::memory_order_release);
            REX::WARN("[FirstPersonCamera] unverified Starfield version; 1P camera micro-impulse disabled");
            return false;
        }

        auto* camera = RE::PlayerCamera::GetSingleton();
        void* state = camera ? camera->cameraStates[RE::CameraState::kFirstPerson] : nullptr;
        if (!state) {
            REX::DEBUG("[FirstPersonCamera] FirstPersonState not yet instantiated; deferring GetRotation hook");
            return false;
        }

        const auto& exe = REX::FModule::GetExecutingModule();
        const auto expectedVtbl = MappedAddress(
            kFirstPersonStateVtbl,
            exe.GetSection(".rdata"),
            (kGetRotationSlot + 1) * sizeof(std::uintptr_t));
        const auto expectedGetRot = MappedAddress(
            kFirstPersonGetRotation,
            exe.GetSection(".text"),
            16);
        if (!expectedVtbl || !expectedGetRot) {
            g_installFailed.store(true, std::memory_order_release);
            REX::WARN("[FirstPersonCamera] AddressLib IDs ({}, {}) did not resolve to expected sections; 1P micro-impulse disabled",
                kFirstPersonStateVtbl.id(), kFirstPersonGetRotation.id());
            return false;
        }

        const auto liveVptr = *reinterpret_cast<const std::uintptr_t*>(state);
        if (liveVptr != expectedVtbl) {
            g_installFailed.store(true, std::memory_order_release);
            REX::WARN("[FirstPersonCamera] FirstPersonState vptr {:#x} != AddressLib ID {} ({:#x}); refusing GetRotation hook",
                liveVptr, kFirstPersonStateVtbl.id(), expectedVtbl);
            return false;
        }

        const auto liveSlot = reinterpret_cast<const std::uintptr_t*>(expectedVtbl)[kGetRotationSlot];
        if (liveSlot != expectedGetRot) {
            g_installFailed.store(true, std::memory_order_release);
            REX::WARN("[FirstPersonCamera] FirstPersonState::GetRotation slot {} ({:#x}) != AddressLib ID {} ({:#x}); refusing hook",
                kGetRotationSlot, liveSlot, kFirstPersonGetRotation.id(), expectedGetRot);
            return false;
        }

        auto& hook = GetRotationHookSlot();
        hook.emplace("[FirstPersonCamera] FirstPersonState::GetRotation",
            kFirstPersonStateVtbl, kGetRotationSlot, &Hook_FirstPersonGetRotation);
        if (!hook->Enable()) {
            hook.reset();
            g_installFailed.store(true, std::memory_order_release);
            REX::WARN("[FirstPersonCamera] failed to enable FirstPersonState::GetRotation vfunc hook");
            return false;
        }

        g_installed.store(true, std::memory_order_release);
        REX::INFO("[FirstPersonCamera] installed FirstPersonState::GetRotation micro-impulse hook (vtable ID {}, slot {} ID {})",
            kFirstPersonStateVtbl.id(), kGetRotationSlot, kFirstPersonGetRotation.id());
        return true;
    }

    void PublishImpulse(const FirstPerson::CameraImpulseOutput& impulse) noexcept
    {
        const bool active = !impulse.IsNeutral();
        const auto next = active ? impulse : FirstPerson::CameraImpulseOutput{};
        const auto s = g_impulse.seq.load(std::memory_order_relaxed);
        g_impulse.seq.store(s + 1U, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        g_impulse.value = next;
        g_impulse.seq.store(s + 2U, std::memory_order_release);
        g_impulseActive.store(active, std::memory_order_release);
    }

    void Clear() noexcept
    {
        PublishImpulse({});
    }
} // namespace SuitProtocol::FirstPersonCameraHook
