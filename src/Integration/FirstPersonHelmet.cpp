#include "Integration/FirstPersonHelmet.h"
#include "Integration/PapyrusDispatch.h"
#include "Integration/HelmetAppearance.h"
#include "Integration/FirstPersonResources.h"
#include "Integration/GeometryModelFade.h"
#include "Integration/HelmetGripRuntime.h"
#include "Integration/StarfieldRuntime.h"
#include "Core/Protocol.h"
#include "Util/SceneGraph.h"
#include "Util/VerifiedNative.h"
#include "RE/A/ActorUtils.h"

namespace SuitProtocol::FirstPersonHelmet
{
    namespace
    {
        using Clock = std::chrono::steady_clock;
        using VM = RE::BSScript::IVirtualMachine;
        constexpr char script[] = "SPFirstPersonRemoval";
        constexpr float faceFadeSeconds = 0.30F;
        constexpr float equipSeatSeconds = 53.0F / 30.0F; // EquipFromHip's WaitForMark in SPFirstPersonRemoval.psc.
        enum Phase { Waiting, Playing, HelmetInHand, HandoffComplete, Complete };
        struct Playback
        {
            int handle{};
            int phase{};
            int applied{};
            bool equip{};
            bool stopping{};
            bool failed{};
            std::uint32_t cell{};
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
            Clock::time_point drawnAt;
            std::vector<RE::NiPointer<RE::NiAVObject>> objects;
        };
        HandVisual hand;
        GeometryModelFade handFade{ GeometryModelFade::Channel::MaterialAlpha };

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

        bool ReleaseHand(bool retiredWorld = false)
        {
            if (hand.model && !retiredWorld && !EngineMutationBlocked()) {
                handFade.Restore();
                auto* parent = OSF::RE::GetParent(hand.model.get());
                std::string error;
                if (parent && !OSF::RE::DetachChild(parent, hand.model.get(), &error)) {
                    REX::WARN("[FirstPerson] could not release helmet {:08X}: {}", hand.armor->formID, error);
                    return false;
                }
                REX::INFO("[FirstPerson] released equipped helmet {:08X}", hand.armor->formID);
            } else {
                handFade.Discard();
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
            hand.drawnAt = Clock::now();
            REX::INFO("[FirstPerson] drew equipped helmet {:08X} on R_AnimObject1", hand.armor->formID);
            return true;
        }

        void UpdateFaceFade(const Playback& sample)
        {
            const auto now = Clock::now();
            // Equip must be invisible by the scripted seat. Removal starts at
            // the actual draw, so a late VM pickup still gets the full fade.
            const float seconds = sample.equip ?
                equipSeatSeconds - std::chrono::duration<float>(now - sample.started).count() :
                std::chrono::duration<float>(now - hand.drawnAt).count();
            if (seconds >= faceFadeSeconds) {
                if (handFade.Active()) handFade.Restore();
                return;
            }
            if (hand.objects.empty() && !OSF::RE::CollectObjects(hand.model.get(), hand.objects)) return;
            const float t = std::clamp(seconds / faceFadeSeconds, 0.0F, 1.0F);
            const float opacity = t * t * (3.0F - 2.0F * t);
            for (const auto& object : hand.objects) handFade.Apply(object, opacity);
        }

        int State(VM&, std::uint32_t, std::monostate, int handle)
        {
            std::scoped_lock guard(lock);
            if (!handle || handle != run.handle) return 0;
            return run.stopping ? 2 : 1;
        }

        float Elapsed(VM&, std::uint32_t, std::monostate, int handle)
        {
            std::scoped_lock guard(lock);
            if (!handle || handle != run.handle || run.stopping) return -1.0F;
            return std::chrono::duration<float>(Clock::now() - run.started).count();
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

        bool Standing(RE::Actor* player)
        {
            static const std::array checks{ RE::Script::LocateScriptCommand("IsSneaking"),
                RE::Script::LocateScriptCommand("GetSitting") };
            RE::ConditionCheckParams params{};
            params.actionRef.reset(player);
            for (const auto* check : checks) {
                float value{};
                if (!check || !check->conditionFunction || !check->conditionFunction(params, nullptr, nullptr, value) || value != 0)
                    return false;
            }
            return true;
        }

        void StartPreparedIdle()
        {
            RE::Actor* player = RE::PlayerCharacter::GetSingleton();
            auto* idle = RE::TESForm::LookupByEditorID<RE::TESIdleForm>(RE::BSFixedString(
                run.equip ? "SPConstellationEquip1P" : "SPConstellationRemove1P"));
            static const RE::BSFixedString stopName("SPConstellationStop1P");
            auto* stop = RE::TESForm::LookupByEditorID<RE::TESIdleForm>(stopName);
            static const RE::BSFixedString firstPerson("bIsFirstPerson"), active("AnimObjActive"), speed("Speed");
            bool inView{}, busy{};
            float movement{};
            if (!idle || !stop || !player || !player->currentProcess || !player->parentCell ||
                player->parentCell->formID != run.cell || hand.root != FirstPersonRoot() ||
                !player->GetGraphVariableImplBool(firstPerson, inView) || !inView ||
                !player->GetGraphVariableImplBool(active, busy) || busy || !Standing(player) ||
                !player->GetGraphVariableImplFloat(speed, movement) || !(movement < 0.05F))
                throw std::runtime_error("first-person idle prerequisites failed");
            // The frame's availability check covers weapon, furniture and menu state.
            const auto start = Clock::now();
            if (!RE::ActorUtils::PlayIdle(player, idle))
                throw std::runtime_error("player rejected the first-person idle");
            {
                std::scoped_lock guard(lock);
                run.started = start;
            }
            REX::INFO("[FirstPerson] started {} idle handle={}", run.equip ? "equip" : "removal", run.handle);
            if (!DispatchStatic(script, "TrackMotion", run.handle, run.equip, player, player->parentCell, stop)) {
                RE::ActorUtils::PlayIdle(player, stop);
                throw std::runtime_error("VM dispatch failed");
            }
        }

        void PollStart()
        {
            if (!pendingResources) return;
            try {
                if (!pendingResources()) return;
                pendingResources = {};
                StartPreparedIdle();
            } catch (const std::exception& e) {
                REX::WARN("[FirstPerson] could not start playback: {}", e.what());
                pendingResources = {};
                std::scoped_lock guard(lock);
                run.failed = true;
            }
        }
    }

    void Register(VM* vm)
    {
        vm->BindNativeMethod(script, "PlaybackState", &State, true, false);
        vm->BindNativeMethod(script, "PlaybackElapsed", &Elapsed, true, false);
        vm->BindNativeMethod(script, "ReportPhase", &Report, true, false);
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
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!helmet || !player || !player->parentCell || !ReleaseHand()) return 0;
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
            run = { .handle = handle, .equip = equip, .cell = player->parentCell->formID, .started = Clock::now() };
        }
        currentHandle.store(handle, std::memory_order_release);
        REX::INFO("[FirstPerson] requested {} helmet={:08X} model='{}' handle={}", equip ? "equip" : "removal",
            helmet->formID, helmet->worldModels[0].model.c_str(), handle);
        PollStart();  // A cached clip can start on the input frame.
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
        ReleaseHand(hand.root && hand.root != FirstPersonRoot());
    }

    void Tick(Protocol& protocol)
    {
        PollStart();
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
        if (!sample.failed && sample.phase == HelmetInHand && hand.model) UpdateFaceFade(sample);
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
