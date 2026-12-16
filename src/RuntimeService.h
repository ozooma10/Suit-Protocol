#pragma once

#include "Core/AirlockCycle.h"
#include "Core/AutoPolicy.h"
#include "Core/FavoriteHelmetPolicy.h"
#include "Core/FollowerDiscovery.h"
#include "Core/FrameUI.h"
#include "Core/HelmetStateReport.h"
#include "Core/LiveSettings.h"
#include "Core/LoadDoorSeal.h"
#include "Core/ManualWeaponHolster.h"
#include "Core/PlayerActivityTracker.h"
#include "Core/Protocol.h"
#include "Integration/CompanionSession.h"
#include "Integration/FollowerRoster.h"
#include "Integration/StarfieldRuntime.h"

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <variant>
#include <vector>

namespace SuitProtocol
{
    class ActorFrame;

    // Owns the protocol and runs it once per engine frame. Producers on any
    // thread enqueue commands; all engine work happens in Tick.
    class RuntimeService final :
        public RE::BSTEventSink<RE::TESLoadGameEvent>,
        public RE::BSTEventSink<RE::TESEquipEvent>,
        public RE::BSTEventSink<RE::TESActorActivatedRefEvent>
    {
    public:
        RE::TESObjectARMO* StudioHelmet() const
        {
            if (!m_runtime) return nullptr;
            m_runtime->InvalidateEquippedHelmet();
            return RE::TESForm::LookupByID<RE::TESObjectARMO>(m_runtime->EquippedHelmetForm());
        }
        StarfieldRuntime* StudioPlayer() const { return m_runtime.get(); }

        // The editor owns its doll, but shares equipment and fit caches with the frame drain.
        // Never let an open editor carry a draft across a world change.
        template <class Update>
        bool WithPreviewPlayer(std::uint64_t& epoch, Update update)
        {
            std::scoped_lock lock{ m_protocolLock };
            const auto current = m_commandEpoch.load(std::memory_order_acquire);
            if (!m_runtime || !m_worldOpen.load(std::memory_order_acquire) || EngineMutationBlocked() ||
                m_worldResetPending.load(std::memory_order_acquire) || (epoch && epoch != current)) return false;
            epoch = current;
            return update(*m_runtime);
        }

        enum class Action : std::uint8_t
        {
            Toggle,
            FavoriteToggle,
            HelmetHold,
            HelmetDiagnostics,
            ProtocolDiagnostics,
            PerfDiagnostics,
            CompanionDiagnostics
        };

        enum class CompanionAction : std::uint8_t { Bind, Request, Release };

        static RuntimeService& Get();

        bool Initialize();
        void Tick();
        // Called only from an OSF Animation world-scoped frame callback.
        std::pair<bool, std::string> RecoverCompanionVisibility();

        void QueueRequest(Request request) { Enqueue(std::move(request)); }
        void QueueAction(Action action) { Enqueue(action); }
        bool QueueFavoriteToggle(std::uint32_t formID);
        FavoriteHelmetSnapshot FavoriteHelmetState() const noexcept
        { return UnpackFavoriteHelmetSnapshot(m_favoriteHelmetState.load(std::memory_order_acquire)); }
        std::uint64_t BeginFavoriteEquip(std::uint32_t formID);
        void CancelFavoriteEquip(std::uint64_t token);
        void QueueReconcile() { Enqueue(ReconcileCommand{ ReconcileOrigin::Forced }); }
        void QueueApplySettings(LiveSettings settings);
        void QueueCompanion(CompanionAction action, std::uint32_t actor, bool sealed = true);
        void QueueFollowerReport(std::int32_t token, FollowerSnapshot members)
        { Enqueue(FollowerReport{ token, std::move(members) }); }
        bool IsFollowerWatchCurrent(std::int32_t token) const
        { return token == m_followerWatchToken.load(std::memory_order_acquire); }
        void QueueFollowerWatch(std::int32_t token, bool ready, std::vector<std::uint32_t> actors)
        { if (token > 0 && IsFollowerWatchCurrent(token)) Enqueue(FollowerWatchReport{ token, ready, std::move(actors) }); }
        // Last published state for the player or a handled follower. Safe from any thread.
        HelmetStateReport HelmetState(std::uint32_t actorID) const;

        RE::BSEventNotifyControl ProcessEvent(const RE::TESLoadGameEvent&, RE::BSTEventSource<RE::TESLoadGameEvent>*) override;
        RE::BSEventNotifyControl ProcessEvent(const RE::TESEquipEvent& event, RE::BSTEventSource<RE::TESEquipEvent>*) override;
        RE::BSEventNotifyControl ProcessEvent(const RE::TESActorActivatedRefEvent& event, RE::BSTEventSource<RE::TESActorActivatedRefEvent>*) override;

    private:
        enum class ReconcileOrigin : std::uint8_t { Forced, Load, FavoriteEquip };
        struct ApplySettingsCommand { LiveSettings settings; };
        struct EquipmentCommand { std::uint32_t actorID; std::uint32_t formID; bool equipped; };
        struct FavoriteToggleCommand { std::uint32_t formID; };
        struct CompanionCommand { CompanionAction action; std::uint32_t actorID; bool sealed; };
        struct FollowerReport { std::int32_t token; FollowerSnapshot members; };
        struct FollowerWatchReport { std::int32_t token; bool ready; std::vector<std::uint32_t> actors; };
        struct ActivationCommand { std::uint32_t formID; };
        struct ReconcileCommand { ReconcileOrigin origin; };
        using Command = std::variant<Request, ApplySettingsCommand, EquipmentCommand, ActivationCommand,
            ReconcileCommand, CompanionCommand, FollowerReport, FollowerWatchReport, Action, FavoriteToggleCommand>;
        struct CommandEnvelope
        {
            Command command;
            std::uint64_t epoch{};
        };

        RuntimeService();
        bool InitializeOnFrame();
        bool Enqueue(Command command);

        void TrackLifecycle(bool loading);
        void ReleaseRetiredWorldRefsLocked(bool discardPlayer);
        void ResetWorld(bool retiredWorld = false);
        struct CommandContext { FrameUIState ui; bool loading; bool fading; bool animationAvailable; double nowSeconds; };
        static bool CanWaitForWorld(const Command& command);
        void SuspendWorldCommands();
        static bool AcceptCommand(const Command& command, bool current);
        bool DrainCommands(const FrameUIState& ui, bool loading, bool animationAvailable, std::uint64_t epoch, double nowSeconds);
        bool SubmitRequest(const Request& value, const CommandContext& context, bool fromWeaponHolster = false);
        void Handle(const Request& value, const CommandContext& context);
        void Handle(EquipmentCommand& value, const CommandContext& context);
        void Handle(FavoriteToggleCommand& value, const CommandContext& context);
        void Handle(CompanionCommand& value, const CommandContext& context);
        void Handle(FollowerReport& value, const CommandContext& context);
        void Handle(FollowerWatchReport& value, const CommandContext& context);
        void Handle(ActivationCommand& value, const CommandContext& context);
        void Handle(ApplySettingsCommand& value, const CommandContext& context);
        void Handle(ReconcileCommand& value, const CommandContext& context);
        void Handle(Action value, const CommandContext& context, std::uint32_t favoriteForm = 0);
        void HandleEquipmentChange(const EquipmentCommand& command, const CommandContext& context);
        void HandleActivation(const ActivationCommand& command, bool fading, double nowSeconds);
        void PollAirlock(double nowSeconds);
        void PollLoadDoor(std::uint32_t cell, bool fading, double nowSeconds);
        std::vector<std::uint32_t> CompanionIDs() const;
        void HandleCompanion(const CompanionCommand& command);
        void BindCompanion(std::uint32_t actor, bool automatic = false);
        void MigrateLegacyCompanions();
        void PollFollower(double nowSeconds);
        void ResetFollowerWatch();
        void ObserveFollowers(FollowerSnapshot members, double now);
        void RefreshFollowingActors(double now);
        void RefreshEquipmentActors();
        void TickCompanion(double nowSeconds, const FrameUIState& ui, bool loading, bool animationAvailable,
            const Status& player);
        void SampleCompanionProximity(std::vector<FollowerProximity>& out) const;
        void ExecuteReconciliation(ReconcileOrigin origin, bool animationAvailable = false, bool fading = false);
        void PublishFavoriteHelmetState(bool ready) noexcept;
        bool HasPendingFavoriteEquip(std::uint32_t formID, double nowSeconds);
        bool ConsumeFavoriteEquip(std::uint32_t formID, double nowSeconds);
        void ResetPendingFavoriteEquip();
        void LogBusy(BusyReason busy, bool wantsChange);

        static void OnSceneEvent(const OSF::API::OSFSceneEvent* event, void* context);
        void LogProtocolDiagnostics();
        void PublishPlayerTelemetry();
        void PublishHelmetStates(const Status& player);

        bool m_tickInstalled{};
        bool m_initialized{};
        bool m_initFailed{};
        std::uint64_t m_engineEventToken{};
        std::uint64_t m_sceneEventToken{};

        // Producer side.
        std::mutex m_commandLock;
        bool m_worldCommandsOpen{}; // Protected by m_commandLock.
        std::vector<CommandEnvelope> m_commands;
        std::atomic_bool m_worldOpen{};
        std::atomic_bool m_hasCommands{};
        std::atomic<std::uint64_t> m_commandEpoch{ 1 };
        std::atomic_bool m_worldResetPending{};
        std::atomic_bool m_hasEquipmentActors{};
        std::atomic<std::shared_ptr<const std::vector<std::uint32_t>>> m_equipmentActors;
        std::atomic<std::uint64_t> m_favoriteHelmetState{};
        std::mutex m_favoriteEquipLock;
        PendingFavoriteEquip m_pendingFavoriteEquip; // Protected by m_favoriteEquipLock.
        // Written once per frame, read by Papyrus. Never held across an engine call.
        mutable std::mutex m_helmetStateLock;
        std::vector<std::pair<std::uint32_t, HelmetStateReport>> m_helmetStates; // Protected by m_helmetStateLock.
        std::vector<std::pair<std::uint32_t, HelmetStateReport>> m_helmetStateScratch; // Frame-drain side.
        std::vector<CommandEnvelope> m_drainScratch; // Frame-drain side scratch buffer; swapped with m_commands to avoid per-drain heap allocs.

        // Frame-drain side. Recursive: scene callbacks re-enter during scene start/stop.
        mutable std::recursive_mutex m_protocolLock;
        LiveSettings m_settings;
        HelmetVariation m_variation;
        std::unique_ptr<StarfieldRuntime> m_runtime;
        std::unique_ptr<Protocol> m_protocol;
        AutoPolicy m_autoPolicy;
        std::map<std::uint32_t, std::unique_ptr<CompanionSession>> m_companions;
        std::vector<DetachedActorVisuals> m_detachedCompanionVisuals;
        std::set<std::uint32_t> m_followingActors;
        std::set<std::uint32_t> m_suppressedCompanions;
        FollowerDiscovery m_followers;
        FollowerWatch m_followerWatch;
        std::atomic<std::int32_t> m_followerWatchToken{};
        bool m_nativeFollowers{};
        double m_nextNativeFollowerAt{};
        CompanionStagger m_companionStagger;
        std::vector<FollowerProximity> m_proximityScratch;
        std::vector<std::pair<std::uint32_t, std::size_t>> m_manualRanksScratch;
        std::optional<Request> m_frameManualCommand;
        double m_nextCompanionBindAt{};
        PlayerActivityTracker m_activity;
        AirlockCycle m_airlock;
        LoadDoorSeal m_loadDoor;
        ManualWeaponHolster m_weaponHolster;
        PlaceTracker m_place;
        bool m_lastPlayerSuitShown{ true };
        bool m_needsReconcile{ true };
        bool m_excluded{}; // Helmet presentation exclusion as of the last reconciliation.
        bool m_wasLoading{};
        MenuPauseClock m_doorPause;
        bool m_protocolDiagnosticsFollowup{};
        bool m_perfResetPending{};
        BusyReason m_loggedBusy{ BusyReason::None };
    };
}
