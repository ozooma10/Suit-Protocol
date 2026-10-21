#include "Integration/PresentationPersistence.h"
#include "Integration/OSFPersistenceAPI.h"
#include "Core/PresentationState.h"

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

        void Loaded(PresentationState::Snapshot state)
        {
            std::scoped_lock lock{ g_lock };
            g_state.Load(state);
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
            .save = [](void*, OSFRecordWriterV1* writer) -> std::uint8_t {
                PresentationState::Snapshot saved;
                { std::scoped_lock lock{ g_lock }; saved = g_state.Save(); }
                // Keep the existing player record byte-compatible.
                if (!writer->OpenRecord(writer, kRecord, 1) || !writer->WriteRecordData(writer, &saved.player, sizeof(saved.player))) return 0;
                if (!saved.companionForm) return 1;
                const std::uint32_t companion[]{ saved.companionForm, saved.companion, saved.companionAutomatic ? 1U : 0U };
                return writer->OpenRecord(writer, kCompanion, 3) && writer->WriteRecordData(writer, companion, sizeof(companion));
            },
            .load = [](void*, OSFRecordReaderV1* reader) -> std::uint8_t {
                PresentationState::Snapshot saved;
                std::uint32_t type{}, version{}, length{};
                bool playerSeen{}, companionSeen{};
                while (reader->GetNextRecordInfo(reader, &type, &version, &length)) {
                    if (type == kRecord) {
                        if (playerSeen || version != 1 || length != sizeof(saved.player) ||
                            reader->ReadRecordData(reader, &saved.player, sizeof(saved.player)) != sizeof(saved.player) ||
                            (saved.player & ~PresentationState::kPlayerMask)) return 0;
                        playerSeen = true;
                    } else if (type == kCompanion) {
                        std::uint32_t companion[3]{};
                        const auto bytes = version == 3 ? sizeof(companion) : 2 * sizeof(std::uint32_t);
                        if (companionSeen || version < 1 || version > 3 || length != bytes ||
                            reader->ReadRecordData(reader, companion, length) != length || companion[2] > 1 ||
                            !companion[0] || companion[0] == PresentationState::kPlayer ||
                            (companion[1] & ~(version == 1 ? PresentationState::kPlayerMask : PresentationState::kCompanionMask))) return 0;
                        companionSeen = true;
                        std::uint32_t resolved{};
                        if (reader->ResolveFormID(reader, companion[0], &resolved) && resolved && resolved != PresentationState::kPlayer) {
                            saved.companionForm = resolved;
                            saved.companion = companion[1];
                            saved.companionAutomatic = companion[2] != 0;
                        }
                    }
                }
                Loaded(saved);
                return 1;
            },
            .revert = [](void*) { Loaded({}); }
        };
        return api->RegisterClient(api, &client) != 0;
    }

    bool TakeLoaded(std::uint32_t actor, std::uint32_t& snapshot, std::uint64_t& epoch)
    {
        std::scoped_lock lock{ g_lock };
        return g_state.TakeLoaded(actor, snapshot, epoch);
    }

    bool Publish(std::uint32_t actor, std::uint32_t snapshot, std::uint64_t epoch)
    {
        std::scoped_lock lock{ g_lock };
        return g_state.Publish(actor, snapshot, epoch);
    }

    std::uint32_t Companion()
    {
        std::scoped_lock lock{ g_lock };
        return g_state.Save().companionForm;
    }

    bool CompanionAutomatic()
    {
        std::scoped_lock lock{ g_lock };
        return g_state.Save().companionAutomatic;
    }

    bool BindCompanion(std::uint32_t actor, bool automatic)
    {
        std::scoped_lock lock{ g_lock };
        return g_state.BindCompanion(actor, automatic);
    }

    bool ClearCompanion(std::uint32_t actor, std::uint64_t epoch)
    {
        std::scoped_lock lock{ g_lock };
        return g_state.ClearCompanion(actor, epoch);
    }
}
