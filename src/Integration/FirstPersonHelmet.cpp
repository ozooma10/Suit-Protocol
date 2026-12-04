#ifdef SUIT_PROTOCOL_TEST_HOOKS
#include "Integration/FirstPersonHelmet.h"
#include "Integration/PapyrusDispatch.h"
#include "Core/Protocol.h"

namespace SuitProtocol::FirstPersonHelmet
{
    namespace
    {
        using Clock = std::chrono::steady_clock;
        using VM = RE::BSScript::IVirtualMachine;
        constexpr char script[] = "SPFirstPersonRemoval";
        enum Phase { Waiting, Playing, HelmetInHand, HandoffComplete, Complete };
        struct Playback
        {
            int handle{};
            int phase{};
            int applied{};
            bool equip{};
            bool stopping{};
            bool failed{};
            Clock::time_point started;
        };
        Playback run;
        std::mutex lock;
        // OSF issues positive scene handles. Seed each process independently
        // so a saved Papyrus stack cannot resume a different run after restart.
        std::uint32_t serial = static_cast<std::uint32_t>(Clock::now().time_since_epoch().count());

        int State(VM&, std::uint32_t, std::monostate, int handle)
        {
            std::scoped_lock guard(lock);
            if (!handle || handle != run.handle) return 0;
            return run.stopping ? 2 : 1;
        }

        void Report(VM&, std::uint32_t, std::monostate, int handle, int phase)
        {
            std::scoped_lock guard(lock);
            if (!handle || handle != run.handle) return;
            if (phase == -1 || (run.stopping && phase == Complete)) run.failed = true;
            else if (!run.stopping && phase == run.phase + 1 && phase <= Complete) run.phase = phase;
            else return;
            REX::INFO("[FirstPerson] handle={} VM phase={}", handle, phase);
        }
    }

    void Register(VM* vm)
    {
        vm->BindNativeMethod(script, "PlaybackState", &State, false, false);
        vm->BindNativeMethod(script, "ReportPhase", &Report, false, false);
    }

    bool Available(std::uint32_t helmet, bool equip)
    {
        auto* camera = RE::PlayerCamera::GetSingleton();
        static const RE::BSFixedString removeIdle("SPConstellationRemove1P");
        static const RE::BSFixedString equipIdle("SPConstellationEquip1P");
        return helmet == 0x001E2B17 && camera && camera->IsInFirstPerson() &&
            RE::TESForm::LookupByEditorID(equip ? equipIdle : removeIdle);
    }

    int Start(bool equip)
    {
        int handle;
        {
            std::scoped_lock guard(lock);
            if (run.handle) return 0;
            handle = -static_cast<int>((++serial % 0x3fffffffU) + 1);
            run = { .handle = handle, .equip = equip, .started = Clock::now() };
        }
        if (!DispatchStatic(script, equip ? "Equip" : "Play", handle)) {
            Reset();
            return 0;
        }
        REX::INFO("[FirstPerson] requested Constellation {} handle={}", equip ? "equip" : "removal", handle);
        return handle;
    }

    void Stop(int handle)
    {
        std::scoped_lock guard(lock);
        if (handle == run.handle && !run.stopping) {
            run.stopping = true;
            run.started = Clock::now();
        }
    }

    void Reset()
    {
        std::scoped_lock guard(lock);
        run = {};
    }

    void Tick(Protocol& protocol)
    {
        Playback sample;
        bool notifyTimeout = false;
        {
            std::scoped_lock guard(lock);
            if (!run.handle) return;
            const bool timedOut = Clock::now() - run.started > std::chrono::seconds(12);
            if (timedOut && !run.stopping && !run.failed && run.phase != Complete) {
                REX::WARN("[FirstPerson] VM playback timed out");
                notifyTimeout = true;
                run.stopping = true;
                // Let the VM finish its prop cleanup before admitting another motion.
                run.started = Clock::now();
            }
            sample = run;
            run.applied = run.phase;
            if (run.failed || run.phase == Complete || (run.stopping && timedOut && !notifyTimeout)) run = {};
        }
        if (sample.stopping) {
            if (notifyTimeout) protocol.OnSceneEnd(sample.handle, false);
            return;
        }
        if (sample.applied < HelmetInHand && sample.phase >= HelmetInHand)
            protocol.OnCue(sample.handle, sample.equip ? "suitprotocol.stow.suspend" : "suitprotocol.transition.commit");
        if (sample.applied < HandoffComplete && sample.phase >= HandoffComplete)
            protocol.OnCue(sample.handle, sample.equip ? "suitprotocol.transition.commit" : "suitprotocol.stow.resume");
        if (sample.failed || sample.phase == Complete) protocol.OnSceneEnd(sample.handle, !sample.failed);
    }
}
#endif
