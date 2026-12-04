#include "Integration/FirstPersonHelmet.h"
#include "Integration/PapyrusDispatch.h"
#include "Integration/HelmetAppearance.h"
#include "Integration/FirstPersonResources.h"
#include "Integration/HelmetGripRuntime.h"
#include "Integration/StarfieldRuntime.h"
#include "Core/Protocol.h"
#include "Util/SceneGraph.h"
#include "Util/VerifiedNative.h"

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
        std::atomic_int currentHandle{};
        std::function<bool()> pendingResources; // Frame thread only.
        std::mutex lock;
        // OSF issues positive scene handles. Seed each process independently
        // so a saved Papyrus stack cannot resume a different run after restart.
        std::uint32_t serial = static_cast<std::uint32_t>(Clock::now().time_since_epoch().count());

        // These references belong to the game thread. Papyrus only publishes phases.
        struct HandVisual
        {
            RE::NiPointer<RE::NiAVObject> root;
            RE::NiPointer<RE::NiNode> carrier;
            RE::NiPointer<RE::NiAVObject> model;
            RE::TESObjectARMO* armor{};
            RE::BSTSmartPointer<RE::TBO_InstanceData> instance;
            RE::BSFixedString modelName;
            RE::NiTransform alignment;
            RE::NiPointer<RE::NiAVObject> previous;
        };
        HandVisual hand;

        RE::NiPointer<RE::NiAVObject> FirstPersonRoot()
        {
            auto* player = RE::PlayerCharacter::GetSingleton();
            if (!player || EngineMutationBlocked()) return {};
            // PlayerCharacter's Get3D(bool) returns an owning NiPointer through
            // the hidden return parameter. true selects the first-person rig.
            static const auto getter = (*reinterpret_cast<const std::uintptr_t* const*>(player))[0xAB];
            static const bool supported = Util::VerifiedNative("player first-person Get3D", getter, 0x1A3EBE0,
                { 0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xDA,0x45,0x84,0xC0,0x74,0x22 });
            RE::NiPointer<RE::NiAVObject> root;
            if (supported) {
                using Get3D = RE::NiPointer<RE::NiAVObject>* (*)(RE::PlayerCharacter*, RE::NiPointer<RE::NiAVObject>*, bool);
                reinterpret_cast<Get3D>(getter)(player, &root, true);
            }
            return root;
        }

        bool ReleaseHand()
        {
            if (hand.model && !EngineMutationBlocked()) {
                auto* parent = OSF::RE::GetParent(hand.model.get());
                std::string error;
                if (parent && !OSF::RE::DetachChild(parent, hand.model.get(), &error)) {
                    REX::WARN("[FirstPerson] could not release helmet {:08X}: {}", hand.armor->formID, error);
                    return false;
                }
                REX::INFO("[FirstPerson] released equipped helmet {:08X}", hand.armor->formID);
            }
            hand = {};
            return true;
        }

        bool DrawHand()
        {
            std::string error;
            if (!hand.root || hand.root != FirstPersonRoot()) return false;
            auto* object = hand.carrier->GetObjectByName(hand.modelName);
            if (!object || object == hand.previous.get()) {
                REX::WARN("[FirstPerson] missing animation object '{}'", hand.modelName.c_str());
                return false;
            }
            if (OSF::RE::GetParent(object) != hand.carrier.get()) {
                REX::WARN("[FirstPerson] graph did not attach the equipped helmet to the wrist");
                return false;
            }
            hand.model = RE::NiPointer<RE::NiAVObject>{object};
            object->local = hand.alignment;
            if (!ApplyHelmetAppearance(object, hand.armor, hand.instance.get()) ||
                !OSF::RE::UpdateOwnedVisual(object, hand.root.get(), &error)) return false;
            REX::INFO("[FirstPerson] drew equipped helmet {:08X} on R_AnimObject1", hand.armor->formID);
            return true;
        }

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

    int CurrentHandle() { return currentHandle.load(std::memory_order_acquire); }

    bool Available(bool equip)
    {
        auto* camera = RE::PlayerCamera::GetSingleton();
        static const RE::BSFixedString removeIdle("SPConstellationRemove1P");
        static const RE::BSFixedString equipIdle("SPConstellationEquip1P");
        return camera && camera->IsInFirstPerson() &&
            RE::TESForm::LookupByEditorID(equip ? equipIdle : removeIdle);
    }

    int Start(bool equip, RE::TESObjectARMO* helmet, RE::TBO_InstanceData* instance, const RE::NiTransform& alignment)
    {
        {
            std::scoped_lock guard(lock);
            if (run.handle) return 0;
        }
        if (!helmet || !ReleaseHand()) return 0;
        auto root = FirstPersonRoot();
        static const RE::BSFixedString carrierName("R_AnimObject1");
        auto* object = root ? root->GetObjectByName(carrierName) : nullptr;
        auto* carrier = object ? object->GetAsNiNode() : nullptr;
        if (!carrier) return 0;
        try {
            auto grip = Grip::FirstPersonMotion(RE::PlayerCharacter::GetSingleton(), helmet, !equip);
            pendingResources = PrepareResources(equip, std::move(grip), *helmet);
        } catch (const std::exception& e) {
            REX::WARN("[FirstPerson] could not prepare helmet {:08X}: {}", helmet->formID, e.what());
            return 0;
        }
        hand.root = root;
        hand.carrier = RE::NiPointer<RE::NiNode>{ carrier };
        hand.armor = helmet;
        hand.instance = RE::BSTSmartPointer<RE::TBO_InstanceData>{instance};
        hand.modelName = "SuitProtocol_AnimatedHelmet";
        hand.alignment = alignment;
        hand.previous = RE::NiPointer<RE::NiAVObject>{carrier->GetObjectByName(hand.modelName)};
        const int handle = -static_cast<int>((++serial % 0x3fffffffU) + 1);
        {
            std::scoped_lock guard(lock);
            run = { .handle = handle, .equip = equip, .started = Clock::now() };
        }
        currentHandle.store(handle, std::memory_order_release);
        REX::INFO("[FirstPerson] requested {} helmet={:08X} model='{}' handle={}", equip ? "equip" : "removal",
            helmet->formID, helmet->worldModels[0].model.c_str(), handle);
        return handle;
    }

    void Stop(int handle)
    {
        {
            std::scoped_lock guard(lock);
            if (handle != run.handle || run.stopping) return;
            run.stopping = true;
            run.started = Clock::now();
            if (pendingResources) {
                pendingResources = {};
                run.failed = true; // No Papyrus stack has started.
            }
        }
        ReleaseHand();
    }

    void Reset()
    {
        {
            std::scoped_lock guard(lock);
            run = {};
            currentHandle.store(0, std::memory_order_release);
            pendingResources = {};
        }
        // A load can retire the entire player rig. As with the hip copy,
        // only change topology if the skeleton still belongs to this world.
        if (hand.root && hand.root == FirstPersonRoot()) ReleaseHand();
        else hand = {};
    }

    void Tick(Protocol& protocol)
    {
        if (pendingResources) {
            try {
                if (pendingResources()) {
                    pendingResources = {};
                    if (!DispatchStatic(script, run.equip ? "Equip" : "Play", run.handle))
                        throw std::runtime_error("VM dispatch failed");
                }
            } catch (const std::exception& e) {
                REX::WARN("[FirstPerson] could not start playback: {}", e.what());
                pendingResources = {};
                std::scoped_lock guard(lock);
                run.failed = true;
            }
        }
        Playback sample;
        bool notifyTimeout = false;
        {
            std::scoped_lock guard(lock);
            if (!run.handle && !hand.model) return;
            const bool timedOut = Clock::now() - run.started > std::chrono::seconds(12);
            if (run.handle && timedOut && !run.stopping && !run.failed && run.phase != Complete) {
                REX::WARN("[FirstPerson] VM playback timed out");
                notifyTimeout = true;
                run.stopping = true;
                if (pendingResources) { pendingResources = {}; run.failed = true; }
                // Let the VM finish its prop cleanup before admitting another motion.
                run.started = Clock::now();
            }
            sample = run;
            run.applied = run.phase;
            if (run.failed || run.phase == Complete || (run.stopping && timedOut && !notifyTimeout)) {
                run = {};
                currentHandle.store(0, std::memory_order_release);
            }
        }
        if (!sample.handle || sample.stopping) {
            ReleaseHand();
            if (notifyTimeout) protocol.OnSceneEnd(sample.handle, false);
            return;
        }
        if (!sample.failed && sample.applied == HelmetInHand && hand.root != FirstPersonRoot()) {
            Stop(sample.handle);
            protocol.OnSceneEnd(sample.handle, false);
            return;
        }
        if (!sample.failed && sample.applied < HelmetInHand && sample.phase >= HelmetInHand) {
            if (!DrawHand()) {
                Stop(sample.handle);
                protocol.OnSceneEnd(sample.handle, false);
                return;
            }
            protocol.OnCue(sample.handle, sample.equip ? "suitprotocol.stow.suspend" : "suitprotocol.transition.commit");
        }
        if (!sample.failed && sample.applied < HandoffComplete && sample.phase >= HandoffComplete) {
            ReleaseHand();
            protocol.OnCue(sample.handle, sample.equip ? "suitprotocol.transition.commit" : "suitprotocol.stow.resume");
        }
        if (sample.failed || sample.phase == Complete) {
            ReleaseHand();
            protocol.OnSceneEnd(sample.handle, !sample.failed);
        }
    }
}
