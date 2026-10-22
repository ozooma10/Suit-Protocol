#ifdef SUIT_PROTOCOL_TEST_HOOKS
#include "RuntimeService.h"
#include "Core/DiagnosticNames.h"
#include "Integration/CockpitExit.h"
#include "Util/VerifiedNative.h"
#include "Util/CellReferences.h"

namespace SuitProtocol
{
    void RuntimeService::Handle(CockpitTestCommand& value, const CommandContext&)
    {
        const auto destination = m_runtime->ProbeCockpitDestination();
        REX::INFO("[CockpitTest] marker={:08X} destination={:08X} environment={}", destination.door, destination.cell,
            EnumName(destination.environment, kEnvironmentNames));
        CockpitExit::TestAction(value.action);
    }

    void RuntimeService::Handle(FollowerDelayTestCommand& value, const CommandContext& context)
    {
        if (value.seconds >= 0 && value.seconds <= 20) {
            m_testHooks.followerUnavailableUntil = value.seconds ? context.nowSeconds + value.seconds : 0;
            if (value.seconds) m_followers.Reset();
            REX::INFO("[CompanionTest] follower unavailable for {:.3f}s", value.seconds);
        }
    }

    void RuntimeService::Handle(CleanupDelayTestCommand& value, const CommandContext& context)
    {
        if (m_companion && value.seconds >= 0 && value.seconds <= 20) {
            m_companion->TestDelayCleanup(context.nowSeconds + value.seconds);
            REX::INFO("[CompanionTest] cleanup completion delayed for {:.3f}s", value.seconds);
        }
    }

    void RuntimeService::Handle(DepartureRaceTestCommand& value, const CommandContext& context)
    {
        if (value.action >= 0 && value.action <= 3) {
            m_testHooks.departureRace = value.action;
            m_testHooks.failedScene = 0;
            m_testHooks.departureRaceUntil = context.nowSeconds + 20.0;
            m_testHooks.departureRaceCell = m_evidence.Identity().cellFormID;
            REX::INFO("[DepartureRaceTest] armed action={} cell={:08X}", value.action, m_testHooks.departureRaceCell);
        }
    }

    void RuntimeService::Handle(ApproachTestCommand& value, const CommandContext& context)
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        const auto finite = [](const RE::NiPoint3& p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); };
        if (player && player->parentCell && !m_testHooks.approach &&
            finite(value.start) && finite(value.end) && value.seconds >= 1 && value.seconds <= 10 &&
            (value.start - player->data.location).Length() <= 2.0F && (value.end - value.start).Length() <= 10.0F) {
            m_testHooks.approach = ApproachTestPath{ value, player->parentCell->formID, context.nowSeconds };
            REX::INFO("[ApproachTest] start cell={:08X} duration={:.3f}s", player->parentCell->formID, value.seconds);
        } else REX::WARN("[ApproachTest] rejected invalid, distant, or overlapping path");
    }

    void RuntimeService::TickDepartureRaceTest(double now, bool loading)
    {
        if (!m_testHooks.departureRace) return;
        if (loading || now >= m_testHooks.departureRaceUntil || m_testHooks.departureRaceCell != m_evidence.Identity().cellFormID) {
            REX::INFO("[DepartureRaceTest] expired or left source cell");
            m_testHooks.departureRace = 0;
            return;
        }
        const auto status = m_protocol->GetStatus();
        if (m_testHooks.departureRace != 2 || !status.active || status.committed || !status.sceneHandle ||
            status.active->reason != RequestReason::AnticipatedExposure || !m_anticipatingDeparture ||
            m_environmentClass != EnvironmentClass::Breathable || m_runtime->SceneSpeed(status.sceneHandle) < 0.0F) return;
        auto* scenes = OSF::API::RequestSceneAPI();
        if (!scenes) return;
        m_testHooks.departureRace = 0;
        m_testHooks.approach.reset(); // End the fixture motion so it cannot earn another approach.
        m_departure.Reset();
        UpdateDeparture(now);
        m_testHooks.failedScene = status.sceneHandle;
        REX::INFO("[DepartureRaceTest] withdraw then stop uncommitted scene={} visual={}", status.sceneHandle, m_runtime->VisualSealed());
        // Cancel externally: our normal StopTransition deliberately retires
        // ownership because its caller already settled the protocol itself.
        REX::INFO("[DepartureRaceTest] external stop accepted={}", scenes->StopScene(status.sceneHandle));
    }

    void RuntimeService::TickApproachTest(double now, bool loading)
    {
        if (!m_testHooks.approach) return;
        auto* player = RE::PlayerCharacter::GetSingleton();
        const auto& test = *m_testHooks.approach;
        const auto elapsed = now - test.startAt;
        bool has3D = false;
        if (player) {
            const auto loaded = player->loadedData.LockRead();
            has3D = *loaded && (*loaded)->data3D;
        }
        // This controls only a short trajectory in an already positioned private
        // fixture. Loading, another cell or a stalled clock cancels it outright.
        if (loading || !player || !has3D || !player->parentCell ||
            player->parentCell->formID != test.cell || elapsed < 0 || elapsed > test.path.seconds + 0.5) {
            REX::WARN("[ApproachTest] cancelled by world or timing boundary");
            m_testHooks.approach.reset();
            return;
        }
        const float fraction = std::min(1.0F, static_cast<float>(elapsed / test.path.seconds));
        player->SetPosition(test.path.start + (test.path.end - test.path.start) * fraction, true);
        if (fraction >= 1.0F) {
            REX::INFO("[ApproachTest] done cell={:08X} xyz={:.4f},{:.4f},{:.4f}", test.cell,
                player->data.location.x, player->data.location.y, player->data.location.z);
            m_testHooks.approach.reset();
        }
    }

    void RuntimeServiceTestHooks::FilterFollower(std::uint32_t& actor, FollowerState& state, double now)
    {
        if (followerUnavailableUntil) {
            if (now < followerUnavailableUntil) {
                actor = 0;
                state = FollowerState::Unavailable;
            } else {
                followerUnavailableUntil = 0;
                REX::INFO("[CompanionTest] natural follower reports resumed");
            }
        }
    }

    bool RuntimeServiceTestHooks::SceneSucceeded(std::int32_t handle, int result)
    {
        bool succeeded = result == 0;
        if (handle == failedScene) {
            failedScene = 0;
            // OSF treats explicit cancellation as a successful end.
            // Keep its real callback/ownership, inject only failure.
            succeeded = false;
            REX::INFO("[DepartureRaceTest] real scene end handle={} providerResult={} injectedFailure=true", handle, result);
        }
        return succeeded;
    }

    bool RuntimeService::InjectDepartureRace(DepartureReport& value, double nowSeconds)
    {
        const bool race = (m_testHooks.departureRace == 1 || m_testHooks.departureRace == 3) &&
            nowSeconds < m_testHooks.departureRaceUntil && value.cell == m_testHooks.departureRaceCell &&
            m_departure.Active(nowSeconds);
        if (race) {
            const auto action = std::exchange(m_testHooks.departureRace, 0);
            // Keep the real refresh token. Inject only the failed
            // ray result and, for action 1, its activation ordering.
            if (action == 1) HandleActivation({ value.door }, nowSeconds);
            value.accessible = false;
            REX::INFO("[DepartureRaceTest] denied refresh action={} token={} door={:08X}", action, value.token, value.door);
        }
        return race;
    }

    void RuntimeService::QueueCockpitTest(int action)
    { Enqueue(CockpitTestCommand{ action }); }

    void RuntimeService::QueueFollowerDelayTest(float seconds)
    { Enqueue(FollowerDelayTestCommand{ seconds }); }

    void RuntimeService::QueueCleanupDelayTest(float seconds)
    { Enqueue(CleanupDelayTestCommand{ seconds }); }

    void RuntimeService::QueueDepartureRaceTest(int action)
    { Enqueue(DepartureRaceTestCommand{ action }); }

    void RuntimeService::QueueApproachTest(float x0, float y0, float x1, float y1, float z, float seconds)
    { Enqueue(ApproachTestCommand{ { x0, y0, z }, { x1, y1, z }, seconds }); }

    void CockpitExit::TestAction(int action)
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player || !player->parentCell) return;
        if (action == 0) {
            Util::ForEachLoadedCellReference(player->parentCell, [](const RE::NiPointer<RE::TESObjectREFR>& ref) {
                const auto base = ref->GetBaseObject();
                if (base && base->Is(RE::FormType::kFURN)) REX::INFO("[CockpitTest] furniture={:08X} base={:08X} '{}' pos={},{},{}",
                    ref->formID, base->formID, base->GetFormEditorID(), ref->data.location.x, ref->data.location.y, ref->data.location.z);
                if (base && base->Is(RE::FormType::kDOOR)) REX::INFO("[ShipTest] door={:08X} base={:08X} '{}' pos={},{},{}",
                    ref->formID, base->formID, base->GetFormEditorID(), ref->data.location.x, ref->data.location.y, ref->data.location.z);
                return RE::BSContainer::ForEachResult::kContinue;
            });
        } else if (action == 1 && RE::UI::GetSingleton()->IsMenuOpen("TakeoffMenu")) {
            if (auto* source = Source()) {
                REX::INFO("[CockpitTest] dispatching ExitShip through native event source");
                source->Notify(RE::TakeoffMenu_ExitShip{});
            }
        } else if (action == 2 && RE::UI::GetSingleton()->IsMenuOpen("TakeoffMenu")) {
            // TakeoffMenu_CloseMenu (Get Up): separate source and consumer,
            // RVA 16758B0 hides the menu and requests the chair exit.
            struct CloseMenu {};
            using Getter = RE::BSTEventSource<CloseMenu>* (*)();
            const REL::Relocation<Getter> getter{ REL::ID(93872) };
            static const bool supported = Util::VerifiedNative("cockpit close source getter", getter.address(), 0x1678C50);
            if (!supported) return;
            auto* source = getter();
            if (reinterpret_cast<std::uintptr_t>(source) != REL::Offset(0x62216E8).address() ||
                !Util::IsReadableRange(reinterpret_cast<std::uintptr_t>(source), sizeof(std::uintptr_t)) ||
                *reinterpret_cast<std::uintptr_t*>(source) != REL::Offset(0x4C919B0).address()) return;
            REX::INFO("[CockpitTest] dispatching Get Up through native CloseMenu source");
            source->Notify(CloseMenu{});
        }
    }

    namespace
    {
        using VM = RE::BSScript::IVirtualMachine;
        void CockpitTest(VM&, std::uint32_t, std::monostate, std::int32_t action)
        { RuntimeService::Get().QueueCockpitTest(action); }
        void FollowerDelayTest(VM&, std::uint32_t, std::monostate, float seconds)
        { RuntimeService::Get().QueueFollowerDelayTest(seconds); }
        void CleanupDelayTest(VM&, std::uint32_t, std::monostate, float seconds)
        { RuntimeService::Get().QueueCleanupDelayTest(seconds); }
        void DepartureRaceTest(VM&, std::uint32_t, std::monostate, std::int32_t action)
        { RuntimeService::Get().QueueDepartureRaceTest(action); }
        void ApproachTest(VM&, std::uint32_t, std::monostate, float x0, float y0, float x1, float y1, float z, float seconds)
        { RuntimeService::Get().QueueApproachTest(x0, y0, x1, y1, z, seconds); }
    }

    void RegisterTestHooks(RE::BSScript::IVirtualMachine* vm)
    {
        vm->BindNativeMethod("SuitProtocolCockpitTest", "Dispatch", &CockpitTest, false, false);
        vm->BindNativeMethod("SuitProtocolCockpitTest", "DelayFollowerReports", &FollowerDelayTest, false, false);
        vm->BindNativeMethod("SuitProtocolCockpitTest", "DelayCleanup", &CleanupDelayTest, false, false);
        vm->BindNativeMethod("SuitProtocolCockpitTest", "Path", &ApproachTest, false, false);
        vm->BindNativeMethod("SuitProtocolCockpitTest", "DepartureRace", &DepartureRaceTest, false, false);
    }
}
#endif
