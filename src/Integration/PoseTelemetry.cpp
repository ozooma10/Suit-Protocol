#include "Integration/PoseTelemetry.h"

#if SUIT_PROTOCOL_DEV_TELEMETRY
#include "RE/B/BGSModelNode.h"
#include "RE/B/BSFadeNode.h"
#include "RE/B/BSInputEventReceiver.h"
#include "RE/B/BSInputEventUser.h"
#include "RE/C/Console.h"
#include "RE/M/Main.h"
#include "RE/P/PlayerCharacter.h"
#include "RE/U/UI.h"
#include "REL/THook.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <numbers>
#include <optional>
#include <thread>
#include <vector>
#endif

namespace SuitProtocol::Telemetry
{
#if SUIT_PROTOCOL_DEV_TELEMETRY
    namespace
    {
        using ModelNodeUpdate_t = std::uint64_t(RE::BGSModelNode*, void*, void*, void*);
        using PerformInputProcessing_t = void(RE::BSInputEventReceiver*, const RE::InputEvent*);

        std::optional<REL::THookVFT<ModelNodeUpdate_t>> g_modelNodeHook;
        std::optional<REL::THookVFT<PerformInputProcessing_t>> g_inputHook;

        // Verified 1.16.244 vtables and offsets (shared with OSF Animation & OSF Locomotion).
        constexpr REL::ID kBGSModelNodeVtbl{ 400534 };
        constexpr std::size_t kModelNodeUpdateSlot = 2;
        constexpr REL::ID kInputReceiverVtbl{ 475439 };
        constexpr std::size_t kInputProcessingSlot = 1;
        constexpr std::ptrdiff_t kUpdateDataFrameStampOffset = 0x44;
        constexpr std::ptrdiff_t kModelNodeOwnerHandleOffset = 0x88;

        // Dedicated non-conflicting dev hotkeys:
        //   F5=Quicksave, F6/F7/F8=OSF Locomotion, F9=Quickload, F12=Steam screenshot.
        constexpr std::int32_t kToggleRecordVk = 0x79; // F10
        constexpr std::int32_t kMarkerVk = 0x7A;       // F11

        constexpr std::size_t kInitialRowReserve = 8192;
        constexpr std::size_t kMaxRecordedRows = 36000; // ~10 min at 60 fps
        constexpr double kAutoSettleTailSeconds = 2.0;  // capture end crossfade + post-stow pendulum catch

        std::atomic_bool g_rawLayoutSupported{ false };
        std::atomic_bool g_recording{ false };
        std::atomic<const RE::BGSModelNode*> g_cachedPlayerModelNode{ nullptr };
        std::atomic<std::uint32_t> g_cachedPlayerOwnerHandle{ 0U };
        std::atomic<std::uint32_t> g_markerId{ 0U };

        struct BoneCache
        {
            const RE::BGSModelNode* modelNode{};
            const RE::BGSModelNode::Rig* rig{};
            const void* localData{};
            std::uint32_t nodeCount{};
            std::uint16_t rigBoneCount{};
            std::array<std::uint16_t, kTrackedBoneCount> indices{};

            void Clear() noexcept
            {
                modelNode = nullptr;
                rig = nullptr;
                localData = nullptr;
                nodeCount = 0;
                rigBoneCount = 0;
                indices.fill(UINT16_MAX);
            }
        };

        struct PrevState
        {
            bool valid{};
            std::uint64_t frameNs{};
            std::array<BoneSample, kTrackedBoneCount> bones{};
            MeshSample sceneProp{};
            MeshSample hipProxy{};
        };

        struct CaptureSession
        {
            std::mutex lock;
            BoneCache bones{};
            RuntimeSnapshot runtime{};
            std::string pendingCues;
            std::vector<TelemetryRow> rows;
            CaptureSummary summary{};
            std::uint64_t startNs{};
            PrevState prev{};
            AutoCaptureController autoCtrl{ .tailSeconds = kAutoSettleTailSeconds };
            CaptureMode captureMode{ CaptureMode::Idle };
            std::string captureTag;

            std::mutex noticeLock;
            std::optional<std::string> pendingHudNotice;
        };

        CaptureSession g_session;

        std::uint64_t NowNs() noexcept
        {
            return static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now().time_since_epoch())
                    .count());
        }

        void QueueHudNotice(std::string message)
        {
            std::scoped_lock l{ g_session.noticeLock };
            g_session.pendingHudNotice = std::move(message);
        }

        bool IsPrimaryVtable(REL::ID id) noexcept
        {
            const auto vtbl = REL::Relocation<std::uintptr_t>{ id }.address();
            if (!vtbl) return false;
            const auto* locator = *reinterpret_cast<const std::uint32_t* const*>(vtbl - sizeof(void*));
            return locator && locator[1] == 0;
        }

        RE::BGSModelNode* ResolvePlayerModelNode(RE::PlayerCharacter* player, RE::BSFadeNode** outRoot = nullptr) noexcept
        {
            if (outRoot) *outRoot = nullptr;
            if (!player) return nullptr;
            const auto loaded = player->loadedData.LockRead();
            if (!*loaded || !(*loaded)->data3D) return nullptr;
            auto* root = (*loaded)->data3D->GetAsFadeNode();
            if (!root) return nullptr;
            if (outRoot) *outRoot = root;
            return root->bgsModelNode.get();
        }

        void CachePlayerModelPointer(const RE::BGSModelNode* model) noexcept
        {
            if (model) {
                if (g_rawLayoutSupported.load(std::memory_order_relaxed)) {
                    const auto handle = *reinterpret_cast<const std::uint32_t*>(
                        reinterpret_cast<const std::byte*>(model) + kModelNodeOwnerHandleOffset);
                    if (handle != 0U) {
                        g_cachedPlayerOwnerHandle.store(handle, std::memory_order_relaxed);
                    }
                }
                g_cachedPlayerModelNode.store(model, std::memory_order_release);
            } else {
                g_cachedPlayerModelNode.store(nullptr, std::memory_order_release);
            }
        }

        void EnsureBonesBound(BoneCache& cache, const RE::BGSModelNode* model) noexcept
        {
            const auto* rig = model ? model->rig : nullptr;
            const void* localData = (rig && rig->local) ? rig->local->data : nullptr;
            if (cache.modelNode == model && cache.rig == rig && cache.localData == localData &&
                cache.nodeCount == model->nodes.size() && cache.rigBoneCount == model->rigBoneCount) {
                return;
            }
            cache.Clear();
            if (!model) return;
            cache.modelNode = model;
            cache.rig = rig;
            cache.localData = localData;
            cache.nodeCount = model->nodes.size();
            cache.rigBoneCount = model->rigBoneCount;

            for (const auto& entry : model->nodes) {
                if (!entry.node || entry.rigIndex >= model->rigBoneCount) continue;
                const char* name = entry.node->name.c_str();
                if (!name || !*name) continue;
                for (std::size_t i = 0; i < kTrackedBoneCount; ++i) {
                    if (cache.indices[i] == UINT16_MAX && _stricmp(name, kTrackedBoneNames[i]) == 0) {
                        cache.indices[i] = entry.rigIndex;
                        break;
                    }
                }
            }
            std::size_t boundCount = 0;
            for (auto idx : cache.indices) {
                if (idx != UINT16_MAX) ++boundCount;
            }
            REX::DEBUG("[PoseTelemetry] bound {}/{} tracked player bones (nodes={}, rigBones={})",
                boundCount, kTrackedBoneCount, cache.nodeCount, cache.rigBoneCount);
        }

        std::filesystem::path ResolveCaptureDirectory()
        {
            std::filesystem::path dir;
            if (const auto logs = SFSE::log::log_directory(); logs && !logs->empty()) {
                dir = *logs / "Suit Protocol";
            } else {
                dir = std::filesystem::current_path() / "Suit Protocol Telemetry";
            }
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            return dir;
        }

        std::filesystem::path MakeCapturePath(const std::filesystem::path& dir, bool isAuto, std::string_view tag)
        {
            const auto now = std::chrono::system_clock::now();
            const std::time_t tt = std::chrono::system_clock::to_time_t(now);
            std::tm localTm{};
            localtime_s(&localTm, &tt);
            char stamp[64];
            std::snprintf(stamp, sizeof(stamp), "%s_%04d%02d%02d_%02d%02d%02d",
                isAuto ? "pose_auto" : "pose",
                localTm.tm_year + 1900, localTm.tm_mon + 1, localTm.tm_mday,
                localTm.tm_hour, localTm.tm_min, localTm.tm_sec);
            std::string stem = stamp;
            if (isAuto && !tag.empty()) {
                stem.push_back('_');
                stem.append(tag);
            }
            std::error_code ec;
            auto candidate = dir / (stem + ".csv");
            if (!std::filesystem::exists(candidate, ec)) return candidate;
            for (int i = 1; i <= 99; ++i) {
                char suffix[16];
                std::snprintf(suffix, sizeof(suffix), "_%02d.csv", i);
                candidate = dir / (stem + suffix);
                if (!std::filesystem::exists(candidate, ec)) return candidate;
            }
            return candidate;
        }

        bool MenuOwnsInput() noexcept
        {
            if (const auto* main = RE::Main::GetSingleton(); main && main->isGameMenuPaused) {
                return true;
            }
            if (auto* ui = RE::UI::GetSingleton()) {
                static const auto* const consoleMenu = new RE::BSFixedString(RE::Console::MENU_NAME);
                static const auto* const mainMenu = new RE::BSFixedString("MainMenu");
                static const auto* const loadingMenu = new RE::BSFixedString("LoadingMenu");
                if (ui->IsMenuOpen(*consoleMenu) || ui->IsMenuOpen(*mainMenu) || ui->IsMenuOpen(*loadingMenu)) {
                    return true;
                }
            }
            return false;
        }

        void Hook_PerformInputProcessing(RE::BSInputEventReceiver* a_this, const RE::InputEvent* a_queueHead)
        {
            bool toggleRecord = false;
            bool bumpMarker = false;
            if (!MenuOwnsInput()) {
                for (const auto* event = a_queueHead; event; event = event->next) {
                    if (event->eventType != RE::InputEvent::EventType::kButton ||
                        event->deviceType != RE::InputEvent::DeviceType::kKeyboard) {
                        continue;
                    }
                    const auto* btn = static_cast<const RE::ButtonEvent*>(event);
                    if (btn->value <= 0.0F || btn->heldDownSecs != 0.0F) continue;
                    if (btn->idCode == kToggleRecordVk) {
                        toggleRecord = true;
                    } else if (btn->idCode == kMarkerVk && g_recording.load(std::memory_order_relaxed)) {
                        bumpMarker = true;
                    }
                }
            }

            // Strictly read-only: always forward the untouched input queue.
            (*g_inputHook)(a_this, a_queueHead);

            if (toggleRecord) {
                PoseTelemetry::Get().ToggleRecording();
            } else if (bumpMarker) {
                const auto id = g_markerId.fetch_add(1U, std::memory_order_relaxed) + 1U;
                PoseTelemetry::Get().NoteEvent("marker#" + std::to_string(id));
                REX::INFO("[PoseTelemetry] Marker #{}", id);
                QueueHudNotice("SUIT PROTOCOL: MARKER #" + std::to_string(id));
            }
        }

        std::uint64_t Hook_ModelNodeUpdate(
            RE::BGSModelNode* a_this, void* a_parentTransform, void* a_updateData, void* a_outputTransform)
        {
            // Zero overhead when not recording: single relaxed atomic branch.
            if (!g_recording.load(std::memory_order_relaxed) || !a_this) {
                return (*g_modelNodeHook)(a_this, a_parentTransform, a_updateData, a_outputTransform);
            }

            // Lock-free fast reject for all non-player skeletons game-wide.
            const auto* cachedModel = g_cachedPlayerModelNode.load(std::memory_order_acquire);
            bool maybePlayer = (a_this == cachedModel);
            bool matchedByOwnerHandle = false;
            if (!maybePlayer && g_rawLayoutSupported.load(std::memory_order_relaxed)) {
                const auto playerHandle = g_cachedPlayerOwnerHandle.load(std::memory_order_relaxed);
                if (playerHandle != 0U) {
                    const auto nodeHandle = *reinterpret_cast<const std::uint32_t*>(
                        reinterpret_cast<const std::byte*>(a_this) + kModelNodeOwnerHandleOffset);
                    if (nodeHandle == playerHandle) {
                        maybePlayer = true;
                        matchedByOwnerHandle = true;
                    }
                }
            }
            if (!maybePlayer) {
                return (*g_modelNodeHook)(a_this, a_parentTransform, a_updateData, a_outputTransform);
            }

            // Let OSF Locomotion, OSF Animation (with ClipPoseFilter & twist drivers), and Starfield's
            // native rig compose run FIRST so rig->local and rig->world hold the final rendered pose.
            const auto result = (*g_modelNodeHook)(a_this, a_parentTransform, a_updateData, a_outputTransform);

            if (!g_recording.load(std::memory_order_relaxed)) {
                return result;
            }
            if (const auto* main = RE::Main::GetSingleton(); main && (main->quitGame || main->resetGame || main->isGameMenuPaused)) {
                return result;
            }

            auto* player = RE::PlayerCharacter::GetSingleton();
            RE::BSFadeNode* rootNode = nullptr;
            auto* liveModel = ResolvePlayerModelNode(player, &rootNode);
            if (!player || !rootNode || liveModel != a_this) {
                return result;
            }
            if (matchedByOwnerHandle) {
                g_cachedPlayerModelNode.store(a_this, std::memory_order_release);
            }

            const auto* rig = a_this->rig;
            if (!rig || !rig->local || !rig->local->data || !rig->world || !rig->world->data) {
                return result;
            }
            static_assert(sizeof(RE::NiTransform) == 16 * sizeof(float));

            const auto actorRoot = a_parentTransform
                ? ReadNiTransform(reinterpret_cast<const float*>(a_parentTransform))
                : ReadNiTransform(reinterpret_cast<const float*>(&rootNode->world));
            if (!actorRoot) {
                return result;
            }

            const std::uint64_t nowNs = NowNs();
            std::uint32_t engineFrame = 0U;
            if (a_updateData && g_rawLayoutSupported.load(std::memory_order_relaxed)) {
                engineFrame = *reinterpret_cast<const std::uint32_t*>(
                    reinterpret_cast<const std::byte*>(a_updateData) + kUpdateDataFrameStampOffset);
            }

            const auto* localBuf = reinterpret_cast<const float*>(rig->local->data);
            const auto* worldBuf = reinterpret_cast<const float*>(rig->world->data);
            const std::uint16_t rigBoneCount = a_this->rigBoneCount;

            bool autoStop = false;
            {
                std::scoped_lock l{ g_session.lock };
                if (!g_recording.load(std::memory_order_relaxed)) {
                    return result;
                }
                EnsureBonesBound(g_session.bones, a_this);

                TelemetryRow row{};
                if (g_session.startNs == 0) g_session.startNs = nowNs;
                row.frame = static_cast<std::uint32_t>(g_session.rows.size());
                row.timeSec = static_cast<double>(nowNs - g_session.startNs) * 1e-9;
                if (g_session.prev.valid && nowNs >= g_session.prev.frameNs) {
                    row.dtMs = static_cast<float>(nowNs - g_session.prev.frameNs) * 1e-6F;
                }
                row.engineFrame = engineFrame;
                row.marker = g_markerId.load(std::memory_order_relaxed);

                const auto& snap = g_session.runtime;
                row.phase = snap.phase;
                row.carrier = snap.carrier;
                row.holding = snap.holding ? 1U : 0U;
                row.redirecting = snap.redirecting ? 1U : 0U;
                row.sceneHandle = snap.sceneHandle;
                row.nodeId = snap.nodeId;
                row.clipTimeSec = snap.clipTimeSec;
                row.clipFrame = snap.clipFrame;
                row.clipDurationSec = snap.clipDurationSec;
                row.clipSpeed = snap.clipSpeed;
                row.cues.swap(g_session.pendingCues);

                row.visualSealed = snap.visualSealed ? 1U : 0U;
                row.proxyLoc = snap.proxyLoc;
                row.tetherTrack = snap.tetherTrack;
                row.pickupBlend = snap.pickupBlend ? 1U : 0U;
                row.stowHandoff = snap.stowHandoff;
                row.camera1P = snap.camera1P ? 1U : 0U;

                row.tetherStrapOutDeg = snap.tetherStrapOutDeg;
                row.tetherStrapTanDeg = snap.tetherStrapTanDeg;
                row.tetherHelmOutDeg = snap.tetherHelmOutDeg;
                row.tetherHelmTanDeg = snap.tetherHelmTanDeg;
                row.tetherHelmTwistDeg = snap.tetherHelmTwistDeg;

                row.actorWorldPos = { player->data.location.x, player->data.location.y, player->data.location.z };
                row.actorYawDeg = player->data.angle.z * (180.0F / std::numbers::pi_v<float>);

                // Extract final rendered world & local transforms for every tracked bone.
                std::optional<Transform> hipsWorld;
                std::optional<Transform> carrierWorld;
                for (std::size_t i = 0; i < kTrackedBoneCount; ++i) {
                    const std::uint16_t idx = g_session.bones.indices[i];
                    if (idx >= rigBoneCount) continue;
                    const auto wXf = ReadNiTransform(worldBuf + static_cast<std::size_t>(idx) * 16);
                    const auto lXf = ReadNiTransform(localBuf + static_cast<std::size_t>(idx) * 16);
                    if (!wXf || !lXf) continue;

                    if (i == static_cast<std::size_t>(TrackedBone::Hips)) hipsWorld = *wXf;
                    else if (i == static_cast<std::size_t>(TrackedBone::RAnimObject1)) carrierWorld = *wXf;

                    const auto inActor = RelativeTo(*actorRoot, *wXf);
                    auto& dst = row.bones[i];
                    dst.valid = true;
                    dst.actorPos = inActor.pos;
                    dst.actorRot = MatrixToUnitQuat(inActor);
                    dst.localPos = lXf->pos;
                    dst.localRot = MatrixToUnitQuat(*lXf);

                    if (g_session.prev.valid && g_session.prev.bones[i].valid) {
                        const auto& p = g_session.prev.bones[i];
                        dst.dPosMm = Length(dst.actorPos - p.actorPos) * 1000.0F;
                        dst.dLocalRotDeg = QuatAngleDeg(p.localRot, dst.localRot);
                        dst.dActorRotDeg = QuatAngleDeg(p.actorRot, dst.actorRot);
                    }
                }

                // Derived right-arm elbow flexion, pole direction, and reach ratio.
                const auto& rSh = row.bones[static_cast<std::size_t>(TrackedBone::RBiceps)];
                const auto& rEl = row.bones[static_cast<std::size_t>(TrackedBone::RForearm)];
                const auto& rWr = row.bones[static_cast<std::size_t>(TrackedBone::RWrist)];
                if (rSh.valid && rEl.valid && rWr.valid) {
                    row.rightArm = ComputeArmMetrics(rSh.actorPos, rEl.actorPos, rWr.actorPos);
                }

                // Final rendered attached helmet meshes composed directly against fresh rig->world!
                if (snap.propVisible && carrierWorld) {
                    if (const auto propLoc = ReadNiTransform(snap.propLocal.data())) {
                        const auto propWorld = Compose(*carrierWorld, *propLoc);
                        const auto propActor = RelativeTo(*actorRoot, propWorld);
                        row.sceneProp.visible = true;
                        row.sceneProp.scale = snap.propScale;
                        row.sceneProp.actorPos = propActor.pos;
                        row.sceneProp.actorRot = MatrixToUnitQuat(propActor);
                        if (g_session.prev.valid && g_session.prev.sceneProp.visible) {
                            row.sceneProp.dPosMm = Length(row.sceneProp.actorPos - g_session.prev.sceneProp.actorPos) * 1000.0F;
                            row.sceneProp.dRotDeg = QuatAngleDeg(g_session.prev.sceneProp.actorRot, row.sceneProp.actorRot);
                        }
                    }
                }
                if (snap.proxyVisible && hipsWorld) {
                    if (const auto proxyLoc = ReadNiTransform(snap.proxyLocal.data())) {
                        const auto proxyWorld = Compose(*hipsWorld, *proxyLoc);
                        const auto proxyActor = RelativeTo(*actorRoot, proxyWorld);
                        row.hipProxy.visible = true;
                        row.hipProxy.scale = snap.proxyScale;
                        row.hipProxy.actorPos = proxyActor.pos;
                        row.hipProxy.actorRot = MatrixToUnitQuat(proxyActor);
                        if (g_session.prev.valid && g_session.prev.hipProxy.visible) {
                            row.hipProxy.dPosMm = Length(row.hipProxy.actorPos - g_session.prev.hipProxy.actorPos) * 1000.0F;
                            row.hipProxy.dRotDeg = QuatAngleDeg(g_session.prev.hipProxy.actorRot, row.hipProxy.actorRot);
                        }
                    }
                }
                if (row.sceneProp.visible && row.hipProxy.visible) {
                    row.propProxyGapMm = Length(row.sceneProp.actorPos - row.hipProxy.actorPos) * 1000.0F;
                    row.propProxyAngDeg = QuatAngleDeg(row.sceneProp.actorRot, row.hipProxy.actorRot);
                }
                if (snap.tetherVisible && hipsWorld) {
                    const auto tetherLoc = ReadNiTransform(snap.tetherLocal.data());
                    const auto pivotLoc = ReadNiTransform(snap.tetherPivotLocal.data());
                    if (tetherLoc && pivotLoc) {
                        const auto tetherWorld = Compose(*hipsWorld, *tetherLoc);
                        const auto pivotWorld = Compose(tetherWorld, *pivotLoc);
                        const auto cradleWorld = TransformPoint(pivotWorld, snap.tetherCradleInPivot);
                        row.tetherVisible = 1U;
                        row.tetherPivotActorPos = InversePoint(*actorRoot, pivotWorld.pos);
                        row.tetherCradleActorPos = InversePoint(*actorRoot, cradleWorld);
                    }
                }

                g_session.prev.valid = true;
                g_session.prev.frameNs = nowNs;
                g_session.prev.bones = row.bones;
                g_session.prev.sceneProp = row.sceneProp;
                g_session.prev.hipProxy = row.hipProxy;

                g_session.summary.Observe(row);
                g_session.rows.push_back(std::move(row));
                if (g_session.rows.size() >= kMaxRecordedRows) {
                    autoStop = true;
                }
            }

            if (autoStop) {
                PoseTelemetry::Get().StopAndFlush("max-row-cap");
            }
            return result;
        }
    } // namespace
#endif

    PoseTelemetry& PoseTelemetry::Get()
    {
        static PoseTelemetry instance;
        return instance;
    }

    void PoseTelemetry::SetRawLayoutSupport(bool supported) noexcept
    {
#if SUIT_PROTOCOL_DEV_TELEMETRY
        g_rawLayoutSupported.store(supported, std::memory_order_relaxed);
#else
        (void)supported;
#endif
    }

    bool PoseTelemetry::InstallComposeHook()
    {
#if SUIT_PROTOCOL_DEV_TELEMETRY
        if (g_modelNodeHook && g_modelNodeHook->GetEnabled()) return true;
        if (!IsPrimaryVtable(kBGSModelNodeVtbl)) {
            REX::WARN("[PoseTelemetry] AddressLib ID {} is not BGSModelNode primary vtable; pose capture disabled",
                kBGSModelNodeVtbl.id());
            return false;
        }
        g_modelNodeHook.emplace("[PoseTelemetry] BGSModelNode::Update", kBGSModelNodeVtbl, kModelNodeUpdateSlot, &Hook_ModelNodeUpdate);
        if (!g_modelNodeHook->Enable()) {
            REX::WARN("[PoseTelemetry] failed to enable BGSModelNode::Update hook");
            g_modelNodeHook.reset();
            return false;
        }
        REX::INFO("[PoseTelemetry] installed BGSModelNode::Update capture hook (auto-capture on transitions, F10 manual, F11 marker)");
        return true;
#else
        return false;
#endif
    }

    bool PoseTelemetry::InstallInputHook()
    {
#if SUIT_PROTOCOL_DEV_TELEMETRY
        if (g_inputHook && g_inputHook->GetEnabled()) return true;
        auto* ui = RE::UI::GetSingleton();
        if (!ui) {
            REX::WARN("[PoseTelemetry] RE::UI singleton unavailable; dev hotkeys disabled");
            return false;
        }
        auto* receiver = static_cast<RE::BSInputEventReceiver*>(ui);
        const auto liveVptr = *reinterpret_cast<const std::uintptr_t*>(receiver);
        const auto expectedVptr = REL::Relocation<std::uintptr_t>{ kInputReceiverVtbl }.address();
        if (!expectedVptr || liveVptr != expectedVptr) {
            REX::WARN("[PoseTelemetry] UI BSInputEventReceiver vptr mismatch ({:#x} != ID {} {:#x}); dev hotkeys disabled",
                liveVptr, kInputReceiverVtbl.id(), expectedVptr);
            return false;
        }
        g_inputHook.emplace("[PoseTelemetry] UI::PerformInputProcessing", kInputReceiverVtbl, kInputProcessingSlot,
            &Hook_PerformInputProcessing);
        if (!g_inputHook->Enable()) {
            REX::WARN("[PoseTelemetry] failed to enable UI::PerformInputProcessing hook");
            g_inputHook.reset();
            return false;
        }
        REX::INFO("[PoseTelemetry] installed dev hotkey observer (F10 record CSV, F11 marker)");
        return true;
#else
        return false;
#endif
    }

    bool PoseTelemetry::IsRecording() const noexcept
    {
#if SUIT_PROTOCOL_DEV_TELEMETRY
        return g_recording.load(std::memory_order_relaxed);
#else
        return false;
#endif
    }

    void PoseTelemetry::ToggleRecording()
    {
#if SUIT_PROTOCOL_DEV_TELEMETRY
        if (!g_modelNodeHook || !g_modelNodeHook->GetEnabled()) {
            REX::WARN("[PoseTelemetry] cannot start recording: compose hook unavailable");
            QueueHudNotice("SUIT PROTOCOL: POSE CAPTURE UNAVAILABLE");
            return;
        }
        if (g_recording.load(std::memory_order_relaxed)) {
            StopAndFlush("F10-toggle");
            return;
        }
        {
            std::scoped_lock l{ g_session.lock };
            g_session.rows.clear();
            g_session.rows.reserve(kInitialRowReserve);
            g_session.summary = {};
            g_session.startNs = 0;
            g_session.prev = {};
            g_session.bones.Clear();
            g_session.pendingCues.clear();
            g_session.captureTag.clear();
            g_session.captureMode = CaptureMode::Manual;
            g_session.autoCtrl.OnManualStarted();
        }
        g_markerId.store(0U, std::memory_order_relaxed);
        CachePlayerModelPointer(ResolvePlayerModelNode(RE::PlayerCharacter::GetSingleton()));
        g_recording.store(true, std::memory_order_release);
        REX::INFO("[PoseTelemetry] Manual recording STARTED (F10 stop & save CSV, F11 marker)");
        QueueHudNotice("SUIT PROTOCOL: POSE CAPTURE ON (F10 STOP, F11 MARK)");
#endif
    }

    void PoseTelemetry::UpdateAutoCapture(bool motionActive, bool paused, double nowSeconds)
    {
#if SUIT_PROTOCOL_DEV_TELEMETRY
        if (!g_modelNodeHook || !g_modelNodeHook->GetEnabled()) return;
        AutoCaptureAction action = AutoCaptureAction::None;
        {
            std::scoped_lock l{ g_session.lock };
            action = g_session.autoCtrl.Update(motionActive, paused, nowSeconds);
            if (action == AutoCaptureAction::StartAuto) {
                g_session.rows.clear();
                g_session.rows.reserve(kInitialRowReserve);
                g_session.summary = {};
                g_session.startNs = 0;
                g_session.prev = {};
                g_session.bones.Clear();
                g_session.pendingCues.clear();
                g_session.captureTag.clear();
                g_session.captureMode = CaptureMode::Auto;
            }
        }
        if (action == AutoCaptureAction::StartAuto) {
            g_markerId.store(0U, std::memory_order_relaxed);
            CachePlayerModelPointer(ResolvePlayerModelNode(RE::PlayerCharacter::GetSingleton()));
            g_recording.store(true, std::memory_order_release);
            REX::INFO("[PoseTelemetry] Auto-capture STARTED (auto-saves {:.1f}s after settle; F10 stops early)",
                kAutoSettleTailSeconds);
        } else if (action == AutoCaptureAction::FlushAuto) {
            StopAndFlush("auto-settled");
        }
#else
        (void)motionActive;
        (void)paused;
        (void)nowSeconds;
#endif
    }

    void PoseTelemetry::StopAndFlush(const char* reason)
    {
#if SUIT_PROTOCOL_DEV_TELEMETRY
        if (!g_recording.exchange(false, std::memory_order_acq_rel)) {
            std::scoped_lock l{ g_session.lock };
            g_session.captureMode = CaptureMode::Idle;
            g_session.autoCtrl.OnStopped();
            return;
        }
        std::vector<TelemetryRow> captured;
        CaptureSummary stats{};
        bool wasAuto = false;
        std::string tag;
        {
            std::scoped_lock l{ g_session.lock };
            captured.swap(g_session.rows);
            stats = g_session.summary;
            wasAuto = (g_session.captureMode == CaptureMode::Auto);
            tag = std::move(g_session.captureTag);
            g_session.captureTag.clear();
            g_session.captureMode = CaptureMode::Idle;
            g_session.autoCtrl.OnStopped();
            g_session.prev = {};
            g_session.pendingCues.clear();
        }
        if (captured.empty()) {
            REX::INFO("[PoseTelemetry] Recording stopped ({}): 0 frames captured", reason ? reason : "?");
            if (!wasAuto) {
                QueueHudNotice("SUIT PROTOCOL: CAPTURE STOPPED (0 FRAMES)");
            }
            return;
        }
        const auto path = MakeCapturePath(ResolveCaptureDirectory(), wasAuto, tag);
        const std::size_t frameCount = captured.size();
        const double durationSec = captured.back().timeSec;
        std::string reasonStr = reason ? reason : "?";
        QueueHudNotice((wasAuto ? "SUIT PROTOCOL: AUTO-SAVING " : "SUIT PROTOCOL: SAVING ") +
            std::to_string(frameCount) + " FRAMES");

        // Offload CSV formatting and disk flush off the game main thread so dev telemetry
        // never introduces 15-35 ms frame stutters when a transition settles.
        std::thread([rows = std::move(captured), stats = std::move(stats), path, reasonStr = std::move(reasonStr), frameCount, durationSec]() {
            try {
                std::ofstream out(path, std::ios::binary | std::ios::trunc);
                if (!out) {
                    REX::ERROR("[PoseTelemetry] failed to write CSV capture to '{}'", path.string());
                    return;
                }
                out << kCsvHeader;
                for (const auto& row : rows) {
                    out << FormatCsvRow(row);
                }
                out.flush();

                REX::INFO(
                    "[PoseTelemetry] SAVED ({}): {} frames ({:.2f}s) -> '{}' | "
                    "maxRElbow={:.1f}mm@f{} maxRWrist={:.1f}mm@f{} maxCarrier={:.1f}mm@f{} | "
                    "maxLocalRot={:.1f}deg({}@f{}) snaps>10deg={} | "
                    "maxProp={:.1f}mm@f{} maxProxy={:.1f}mm@f{} maxOverlapGap={:.1f}mm@f{}",
                    reasonStr,
                    frameCount, durationSec, path.string(),
                    stats.maxRElbowPosMm, stats.maxRElbowPosFrame,
                    stats.maxRWristPosMm, stats.maxRWristPosFrame,
                    stats.maxCarrierPosMm, stats.maxCarrierPosFrame,
                    stats.maxLocalRotDeg, stats.maxLocalRotBone, stats.maxLocalRotFrame, stats.snapEventsOver10Deg,
                    stats.maxPropPosMm, stats.maxPropPosFrame,
                    stats.maxProxyPosMm, stats.maxProxyPosFrame,
                    stats.maxHandoffGapMm, stats.maxHandoffGapFrame);
            } catch (const std::exception& e) {
                REX::ERROR("[PoseTelemetry] async CSV flush failed: {}", e.what());
            } catch (...) {}
        }).detach();
#else
        (void)reason;
#endif
    }

    void PoseTelemetry::PublishRuntimeState(const RuntimeSnapshot& snapshot, const RE::BGSModelNode* playerModel) noexcept
    {
#if SUIT_PROTOCOL_DEV_TELEMETRY
        if (!g_recording.load(std::memory_order_relaxed)) return;
        CachePlayerModelPointer(playerModel);
        std::scoped_lock l{ g_session.lock };
        if (g_session.captureTag.empty() && !snapshot.nodeId.empty()) {
            g_session.captureTag = SanitizeCaptureTag(snapshot.nodeId);
        }
        g_session.runtime = snapshot;
#else
        (void)snapshot;
        (void)playerModel;
#endif
    }

    void PoseTelemetry::NoteEvent(std::string_view label) noexcept
    {
#if SUIT_PROTOCOL_DEV_TELEMETRY
        if (!g_recording.load(std::memory_order_relaxed) || label.empty()) return;
        std::scoped_lock l{ g_session.lock };
        if (!g_session.pendingCues.empty()) g_session.pendingCues.push_back('|');
        g_session.pendingCues.append(label);
#else
        (void)label;
#endif
    }

    void PoseTelemetry::OnWorldReset(const char* reason)
    {
#if SUIT_PROTOCOL_DEV_TELEMETRY
        g_cachedPlayerModelNode.store(nullptr, std::memory_order_release);
        g_cachedPlayerOwnerHandle.store(0U, std::memory_order_relaxed);
        StopAndFlush(reason);
#else
        (void)reason;
#endif
    }

    std::optional<std::string> PoseTelemetry::TakeHudNotice()
    {
#if SUIT_PROTOCOL_DEV_TELEMETRY
        std::scoped_lock l{ g_session.noticeLock };
        return std::exchange(g_session.pendingHudNotice, std::nullopt);
#else
        return std::nullopt;
#endif
    }
} // namespace SuitProtocol::Telemetry
