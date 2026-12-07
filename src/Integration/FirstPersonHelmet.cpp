#include "Integration/FirstPersonHelmet.h"
#include "Integration/PapyrusDispatch.h"
#include "Integration/HelmetAppearance.h"
#include "Integration/FirstPersonResources.h"
#include "Integration/GeometryModelFade.h"
#include "Integration/HelmetGripRuntime.h"
#include "Integration/OSFEngineAPI.h"
#include "Integration/StarfieldRuntime.h"
#include "Core/Protocol.h"
#include "Util/SceneGraph.h"
#include "RE/A/ActorUtils.h"

#include <expected>

namespace SuitProtocol::FirstPersonHelmet
{
    namespace
    {
        using Clock = std::chrono::steady_clock;
        using VM = RE::BSScript::IVirtualMachine;
        constexpr char kScript[] = "SPFirstPersonRemoval";
        constexpr float kFaceFadeSeconds = 0.30F;
        constexpr float kEquipSeatSeconds = 53.0F / 30.0F; // EquipFromHip's WaitForMark in SPFirstPersonRemoval.psc.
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
        Playback g_run;
        std::atomic_int g_currentHandle{};
        std::function<bool()> g_pendingResources; // Frame thread only.
        std::mutex g_lock;
        // OSF issues positive scene handles. Seed each process independently
        // so a saved Papyrus stack cannot resume a different run after restart.
        std::uint32_t g_serial = static_cast<std::uint32_t>(Clock::now().time_since_epoch().count());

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
            bool objectsCollected{};
        };
        HandVisual g_hand;
        GeometryModelFade g_handFade{ GeometryModelFade::Channel::MaterialAlpha };
        // Both sounds start with their idle. The removal track is the third-person foley cut to the
        // idle's joins (build_first_person_foley.py). The idle opens three frames after Lin's
        // third-person cue, so her contact peak lands 0.1 s after the seat.
        constexpr char kEquipSound[] = "event:QSTMQ10108LinPutOnHelmetOneshot";
        constexpr char kRemovalSound[] = "Sound/OSF/SuitProtocol/helmet_unequip_foley_1p.wav";
        std::uint64_t g_sound{}; // Frame thread only. Stays open after a finished motion so the tail rings out.

        void PlaySound(bool equip)
        {
            const auto* engine = OSF::API::RequestEngineAPI();
            if (!g_sound) g_sound = engine->CreateAudioChannel();
            const char* spec = equip ? kEquipSound : kRemovalSound;
            if (!g_sound || !engine->PlayAudioChannel(g_sound, spec)) REX::WARN("[FirstPerson] could not play '{}'", spec);
        }

        void StopSound()
        {
            if (!g_sound) return;
            // A world reset has already revoked the channel; closing it again is harmless.
            OSF::API::RequestEngineAPI()->CloseAudioChannel(g_sound);
            g_sound = 0;
        }

        RE::NiPointer<RE::NiAVObject> FirstPersonRoot()
        {
            auto* player = RE::PlayerCharacter::GetSingleton();
            if (!player || EngineMutationBlocked()) return {};
            return player->Get3D(true);
        }

        bool ReleaseHand(bool retiredWorld = false)
        {
            if (g_hand.model && !retiredWorld && !EngineMutationBlocked()) {
                g_handFade.Restore();
                auto* parent = g_hand.model->parent;
                std::string error;
                if (parent && !Util::DetachChild(parent, g_hand.model.get(), &error)) {
                    REX::WARN("[FirstPerson] could not release helmet {:08X}: {}", g_hand.armor->formID, error);
                    return false;
                }
                REX::INFO("[FirstPerson] released equipped helmet {:08X}", g_hand.armor->formID);
            } else {
                g_handFade.Discard();
            }
            g_hand = {};
            return true;
        }

        bool DrawHand()
        {
            std::string error;
            if (!g_hand.root || g_hand.root != FirstPersonRoot()) return false;
            auto* object = g_hand.carrier->GetObjectByName(g_hand.modelName);
            if (!object || object == g_hand.previous.get()) {
                REX::WARN("[FirstPerson] missing animation object '{}'", g_hand.modelName.c_str());
                return false;
            }
            if (object->parent != g_hand.carrier.get()) {
                REX::WARN("[FirstPerson] graph did not attach the equipped helmet to the wrist");
                return false;
            }
            g_hand.model = RE::NiPointer<RE::NiAVObject>{object};
            object->local = g_hand.alignment;
            if (!ApplyHelmetAppearance(object, g_hand.armor, g_hand.instance.get()) ||
                !Util::UpdateOwnedVisual(object, g_hand.root.get(), &error)) return false;
            g_hand.drawnAt = Clock::now();
            REX::INFO("[FirstPerson] drew equipped helmet {:08X} on R_AnimObject1", g_hand.armor->formID);
            return true;
        }

        void UpdateFaceFade(const Playback& sample)
        {
            const auto now = Clock::now();
            // Equip must be invisible by the scripted seat. Removal starts at
            // the actual draw, so a late VM pickup still gets the full fade.
            const float seconds = sample.equip ?
                kEquipSeatSeconds - std::chrono::duration<float>(now - sample.started).count() :
                std::chrono::duration<float>(now - g_hand.drawnAt).count();
            if (seconds >= kFaceFadeSeconds) {
                if (g_handFade.Active()) g_handFade.Restore();
                return;
            }
            if (!g_hand.objectsCollected) {
                Util::CollectObjects(g_hand.model.get(), g_hand.objects);
                std::erase_if(g_hand.objects, [](const auto& object) { return !object || !object->GetAsBSGeometry(); });
                g_hand.objectsCollected = true;
            }
            const float t = std::clamp(seconds / kFaceFadeSeconds, 0.0F, 1.0F);
            const float opacity = t * t * (3.0F - 2.0F * t);
            g_handFade.Apply(g_hand.objects, opacity);
        }

        int State(VM&, std::uint32_t, std::monostate, int handle)
        {
            std::scoped_lock guard(g_lock);
            if (!handle || handle != g_run.handle) return 0;
            return g_run.stopping ? 2 : 1;
        }

        float Elapsed(VM&, std::uint32_t, std::monostate, int handle)
        {
            std::scoped_lock guard(g_lock);
            if (!handle || handle != g_run.handle || g_run.stopping) return -1.0F;
            return std::chrono::duration<float>(Clock::now() - g_run.started).count();
        }

        void Report(VM&, std::uint32_t, std::monostate, int handle, int phase)
        {
            std::scoped_lock guard(g_lock);
            if (!handle || handle != g_run.handle) return;
            if (phase == -1 || (g_run.stopping && phase == Complete)) g_run.failed = true;
            else if (!g_run.stopping && phase == g_run.phase + 1 && phase <= Complete) g_run.phase = phase;
            else return;
            REX::INFO("[FirstPerson] handle={} VM phase={}", handle, phase);
        }

        bool Seated(RE::Actor* player)
        {
            static const auto* check = RE::Script::LocateScriptCommand("GetSitting");
            RE::ConditionCheckParams params{};
            params.actionRef.reset(player);
            float value{};
            return !check || !check->conditionFunction || !check->conditionFunction(params, nullptr, nullptr, value) || value != 0;
        }

        std::expected<void, std::string_view> StartPreparedIdle()
        {
            RE::Actor* player = RE::PlayerCharacter::GetSingleton();
            auto* idle = RE::TESForm::LookupByEditorID<RE::TESIdleForm>(RE::BSFixedString(
                g_run.equip ? "SPConstellationEquip1P" : "SPConstellationRemove1P"));
            static const RE::BSFixedString stopName("SPConstellationStop1P");
            auto* stop = RE::TESForm::LookupByEditorID<RE::TESIdleForm>(stopName);
            static const RE::BSFixedString firstPerson("bIsFirstPerson"), active("AnimObjActive");
            bool inView{}, busy{};
            // Walking and sneaking are allowed: the idle is Motion Driven and only poses the arms.
            if (!idle || !stop) return std::unexpected("first-person idle forms unavailable");
            if (!player || !player->currentProcess || !player->parentCell) return std::unexpected("player not ready");
            if (player->parentCell->formID != g_run.cell) return std::unexpected("player changed cell");
            if (g_hand.root != FirstPersonRoot()) return std::unexpected("first-person skeleton was replaced");
            if (!player->GetGraphVariableImplBool(firstPerson, inView) || !inView)
                return std::unexpected("animation graph is not in first person");
            if (!player->GetGraphVariableImplBool(active, busy) || busy)
                return std::unexpected("an animation object is still active (AnimObjActive)");
            if (Seated(player)) return std::unexpected("player is seated");
            // The frame's availability check covers weapon, furniture and menu state.
            const auto start = Clock::now();
            if (!RE::ActorUtils::PlayIdle(player, idle))
                return std::unexpected("player rejected the first-person idle");
            {
                std::scoped_lock guard(g_lock);
                g_run.started = start;
            }
            REX::INFO("[FirstPerson] started {} idle handle={}", g_run.equip ? "equip" : "removal", g_run.handle);
            if (!DispatchStatic(kScript, "TrackMotion", g_run.handle, g_run.equip, player, player->parentCell, stop)) {
                RE::ActorUtils::PlayIdle(player, stop);
                return std::unexpected("VM dispatch failed");
            }
            PlaySound(g_run.equip);
            return {};
        }

        void FailStart(std::string_view reason)
        {
            REX::WARN("[FirstPerson] could not start playback: {}", reason);
            g_pendingResources = {};
            std::scoped_lock guard(g_lock);
            g_run.failed = true;
        }

        void PollStart()
        {
            if (!g_pendingResources) return;
            try {
                if (!g_pendingResources()) return;
            } catch (const std::exception& e) { // Resource preparation reports I/O and form failures.
                return FailStart(e.what());
            }
            g_pendingResources = {};
            if (auto started = StartPreparedIdle(); !started) FailStart(started.error());
        }
    }

    void Register(VM* vm)
    {
        vm->BindNativeMethod(kScript, "PlaybackState", &State, true, false);
        vm->BindNativeMethod(kScript, "PlaybackElapsed", &Elapsed, true, false);
        vm->BindNativeMethod(kScript, "ReportPhase", &Report, true, false);
    }

    int CurrentHandle() { return g_currentHandle.load(std::memory_order_acquire); }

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
            std::scoped_lock guard(g_lock);
            if (g_run.handle) return 0;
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
            g_pendingResources = PrepareResources(equip, std::move(grip), *helmet);
        } catch (const std::exception& e) {
            REX::WARN("[FirstPerson] could not prepare helmet {:08X}: {}", helmet->formID, e.what());
            return 0;
        }
        g_hand.root = root;
        g_hand.carrier = RE::NiPointer<RE::NiNode>{ carrier };
        g_hand.armor = helmet;
        g_hand.instance = RE::BSTSmartPointer<RE::TBO_InstanceData>{instance};
        g_hand.modelName = "SuitProtocol_AnimatedHelmet";
        g_hand.alignment = alignment;
        g_hand.previous = RE::NiPointer<RE::NiAVObject>{carrier->GetObjectByName(g_hand.modelName)};
        const int handle = -static_cast<int>((++g_serial % 0x3fffffffU) + 1);
        {
            std::scoped_lock guard(g_lock);
            g_run = { .handle = handle, .equip = equip, .cell = player->parentCell->formID, .started = Clock::now() };
        }
        g_currentHandle.store(handle, std::memory_order_release);
        REX::INFO("[FirstPerson] requested {} helmet={:08X} model='{}' handle={}", equip ? "equip" : "removal",
            helmet->formID, helmet->worldModels[0].model.c_str(), handle);
        PollStart();  // A cached clip can start on the input frame.
        return handle;
    }

    void Stop(int handle)
    {
        {
            std::scoped_lock guard(g_lock);
            if (handle != g_run.handle || g_run.stopping) return;
            g_run.stopping = true;
            g_run.started = Clock::now();
            if (g_pendingResources) {
                g_pendingResources = {};
                g_run.failed = true; // No Papyrus stack has started.
            }
        }
        ReleaseHand();
    }

    void Reset()
    {
        {
            std::scoped_lock guard(g_lock);
            g_run = {};
            g_currentHandle.store(0, std::memory_order_release);
            g_pendingResources = {};
        }
        StopSound();
        // A load can retire the entire player rig. As with the hip copy,
        // only change topology if the skeleton still belongs to this world.
        ReleaseHand(g_hand.root && g_hand.root != FirstPersonRoot());
    }

    void Tick(Protocol& protocol)
    {
        PollStart();
        if (g_currentHandle.load(std::memory_order_acquire) == 0 && !g_hand.model) return;
        Playback sample;
        bool notifyTimeout = false;
        {
            std::scoped_lock guard(g_lock);
            if (!g_run.handle && !g_hand.model) return;
            const bool timedOut = Clock::now() - g_run.started > std::chrono::seconds(12);
            if (g_run.handle && timedOut && !g_run.stopping && !g_run.failed && g_run.phase != Complete) {
                REX::WARN("[FirstPerson] VM playback timed out");
                notifyTimeout = true;
                g_run.stopping = true;
                if (g_pendingResources) { g_pendingResources = {}; g_run.failed = true; }
                // Let the VM finish its prop cleanup before admitting another motion.
                g_run.started = Clock::now();
            }
            sample = g_run;
            g_run.applied = g_run.phase;
            if (g_run.failed || g_run.phase == Complete || (g_run.stopping && timedOut && !notifyTimeout)) {
                g_run = {};
                g_currentHandle.store(0, std::memory_order_release);
            }
        }
        if (sample.stopping || sample.failed) StopSound(); // A cancelled or interrupted motion falls silent.
        if (!sample.handle || sample.stopping) {
            ReleaseHand();
            if (notifyTimeout) protocol.OnSceneEnd(sample.handle, false);
            return;
        }
        if (!sample.failed && sample.applied == HelmetInHand && g_hand.root != FirstPersonRoot()) {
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
        if (!sample.failed && sample.phase == HelmetInHand && g_hand.model) UpdateFaceFade(sample);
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
