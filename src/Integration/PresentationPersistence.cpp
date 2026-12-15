#include "Integration/PresentationPersistence.h"
#include "Integration/ManualHelmetRecord.h"

#include <atomic>
#include <mutex>

namespace SuitProtocol::PresentationPersistence
{
    namespace
    {
        constexpr auto kClient = OSF_PERSISTENCE_FOURCC('S', 'U', 'I', 'T');
        constexpr auto kRecord = OSF_PERSISTENCE_FOURCC('H', 'E', 'L', 'M');
        constexpr auto kCompanion = OSF_PERSISTENCE_FOURCC('C', 'O', 'M', 'P');
        std::mutex g_lock;
        PresentationState g_state;
        std::atomic<ManualHelmet> g_manualHelmet{ ManualHelmet::Unset };
        std::atomic_bool g_hasLegacyPlayer{ false };
        std::atomic_bool g_hasLegacyCompanions{ false };

        void SyncFlagsLocked() noexcept
        {
            g_hasLegacyPlayer.store(g_state.HasPendingPlayer(), std::memory_order_release);
            g_hasLegacyCompanions.store(g_state.HasPendingCompanions(), std::memory_order_release);
        }

        void Loaded(PresentationState::Snapshot state, ManualHelmet helmet = ManualHelmet::Unset)
        {
            std::scoped_lock lock{ g_lock };
            g_state.Load(std::move(state));
            SetManualHelmet(helmet);
            SyncFlagsLocked();
        }

        std::uint8_t Save(void*, OSFRecordWriterV1* writer) noexcept try
        {
            PresentationState::Snapshot saved;
            { std::scoped_lock lock{ g_lock }; saved = g_state.Save(); }
            if (!ManualHelmetRecord::Write(writer, GetManualHelmet())) return 0;
            if (!writer->OpenRecord(writer, kRecord, 1) || !writer->WriteRecordData(writer, &saved.player, sizeof(saved.player))) return 0;
            for (const auto& [actor, state] : saved.companions) {
                const std::uint32_t companion[]{ actor, state.bits, state.automatic ? 1U : 0U };
                if (!writer->OpenRecord(writer, kCompanion, 3) || !writer->WriteRecordData(writer, companion, sizeof(companion))) return 0;
            }
            return 1;
        } catch (const std::exception& e) {
            REX::ERROR("[Persistence] could not save helmet presentation: {}", e.what());
            return 0;
        } catch (...) {
            REX::ERROR("[Persistence] could not save helmet presentation");
            return 0;
        }

        std::uint8_t Load(void*, OSFRecordReaderV1* reader) noexcept try
        {
            PresentationState::Snapshot saved;
            auto helmet = ManualHelmet::Unset;
            std::uint32_t type{}, version{}, length{};
            bool playerSeen{};
            while (reader->GetNextRecordInfo(reader, &type, &version, &length)) {
                if (type == ManualHelmetRecord::kType) {
                    if (!ManualHelmetRecord::Read(reader, version, length, helmet)) return 0;
                } else if (type == kRecord) {
                    if (playerSeen || version != 1 || length != sizeof(saved.player) ||
                        reader->ReadRecordData(reader, &saved.player, sizeof(saved.player)) != sizeof(saved.player) ||
                        (saved.player & ~PresentationState::kPlayerMask)) return 0;
                    playerSeen = true;
                } else if (type == kCompanion) {
                    std::uint32_t companion[3]{};
                    if (version != 3 || length != sizeof(companion) ||
                        reader->ReadRecordData(reader, companion, sizeof(companion)) != sizeof(companion) || companion[2] > 1 ||
                        !companion[0] || companion[0] == PresentationState::kPlayer ||
                        (companion[1] & ~PresentationState::kCompanionMask)) return 0;
                    if (companion[1] == 0U) continue;
                    std::uint32_t resolved{};
                    if (reader->ResolveFormID(reader, companion[0], &resolved) && resolved && resolved != PresentationState::kPlayer) {
                        if (!saved.companions.emplace(resolved, PresentationState::Companion{ companion[1], companion[2] != 0 }).second)
                            return 0;
                    }
                }
            }
            Loaded(std::move(saved), helmet);
            return 1;
        } catch (const std::exception& e) {
            REX::ERROR("[Persistence] could not load helmet presentation: {}", e.what());
            return 0;
        } catch (...) {
            REX::ERROR("[Persistence] could not load helmet presentation");
            return 0;
        }
    }

    bool Register()
    {
        const auto module = REX::W32::GetModuleHandleW(L"OSF Animation.dll");
        const auto request = module ? reinterpret_cast<OSF_RequestPersistenceAPI_t>(REX::W32::GetProcAddress(module, "OSF_RequestPersistenceAPI")) : nullptr;
        const auto* api = request ? request(OSF_PERSISTENCE_API_VERSION) : nullptr;
        if (!api || api->size < sizeof(OSFPersistenceAPI) || !api->IsReady(api)) return false;
        const OSFPersistenceClientV1 client{
            .size = sizeof(OSFPersistenceClientV1),
            .clientID = kClient,
            .clientName = "Suit Protocol",
            .save = Save,
            .load = Load,
            .revert = [](void*) { Loaded({}); }
        };
        return api->RegisterClient(api, &client) != 0;
    }

    ManualHelmet GetManualHelmet() noexcept
    {
        return g_manualHelmet.load(std::memory_order_relaxed);
    }

    void SetManualHelmet(ManualHelmet helmet) noexcept
    {
        g_manualHelmet.store(helmet, std::memory_order_relaxed);
    }

    bool HasLegacyPlayer() noexcept
    {
        return g_hasLegacyPlayer.load(std::memory_order_acquire);
    }

    bool HasLegacyCompanions() noexcept
    {
        return g_hasLegacyCompanions.load(std::memory_order_acquire);
    }

    bool TakeLegacyPlayer(std::uint32_t& bits, std::uint64_t& epoch)
    {
        if (!g_hasLegacyPlayer.load(std::memory_order_acquire)) return false;
        std::scoped_lock lock{ g_lock };
        return g_state.TakePendingPlayer(bits, epoch);
    }

    bool ClearLegacyPlayer(std::uint64_t epoch)
    {
        std::scoped_lock lock{ g_lock };
        const bool cleared = g_state.ClearPendingPlayer(epoch);
        SyncFlagsLocked();
        return cleared;
    }

    bool TakeLegacyCompanions(PresentationState::Companions& out, std::uint64_t& epoch)
    {
        if (!g_hasLegacyCompanions.load(std::memory_order_acquire)) return false;
        std::scoped_lock lock{ g_lock };
        return g_state.TakePendingCompanions(out, epoch);
    }

    bool ClearLegacyCompanion(std::uint32_t actor, std::uint64_t epoch)
    {
        std::scoped_lock lock{ g_lock };
        const bool cleared = g_state.ClearPendingCompanion(actor, epoch);
        SyncFlagsLocked();
        return cleared;
    }
}
