#include "Integration/PresentationPersistence.h"
#include "Integration/OSFPersistenceAPI.h"

#include <atomic>

namespace SuitProtocol::PresentationPersistence
{
    namespace
    {
        constexpr auto kClient = OSF_PERSISTENCE_FOURCC('S', 'U', 'I', 'T');
        constexpr auto kRecord = OSF_PERSISTENCE_FOURCC('H', 'E', 'L', 'M');
        // Packed state: load epoch in the high word, a pending-load flag, and
        // the six HelmetPresentation ownership bits.
        constexpr std::uint32_t kSnapshotMask = 0x3F;
        constexpr std::uint64_t kPending = 0x100;
        std::atomic<std::uint64_t> g_state{ kPending };

        std::uint32_t EpochOf(std::uint64_t state) { return static_cast<std::uint32_t>(state >> 32); }

        void Loaded(std::uint32_t bits)
        {
            auto previous = g_state.load(std::memory_order_acquire);
            while (!g_state.compare_exchange_weak(previous, ((previous & 0xFFFFFFFF00000000ULL) + (1ULL << 32)) | kPending | bits,
                std::memory_order_acq_rel)) {}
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
                const auto bits = static_cast<std::uint32_t>(g_state.load(std::memory_order_acquire)) & kSnapshotMask;
                return writer->OpenRecord(writer, kRecord, 1) && writer->WriteRecordData(writer, &bits, sizeof(bits));
            },
            .load = [](void*, OSFRecordReaderV1* reader) -> std::uint8_t {
                std::uint32_t type{}, version{}, length{}, bits{};
                while (reader->GetNextRecordInfo(reader, &type, &version, &length)) {
                    if (type != kRecord) continue;
                    if (version != 1 || length != sizeof(bits) || reader->ReadRecordData(reader, &bits, sizeof(bits)) != sizeof(bits) ||
                        (bits & ~kSnapshotMask) != 0) return 0;
                    Loaded(bits);
                }
                return 1;
            },
            .revert = [](void*) { Loaded(0); }
        };
        return api->RegisterClient(api, &client) != 0;
    }

    bool TakeLoaded(std::uint32_t& snapshot, std::uint32_t& epoch)
    {
        auto current = g_state.load(std::memory_order_acquire);
        while (current & kPending) {
            if (g_state.compare_exchange_weak(current, current & ~kPending, std::memory_order_acq_rel)) {
                snapshot = static_cast<std::uint32_t>(current) & kSnapshotMask;
                epoch = EpochOf(current);
                return true;
            }
        }
        epoch = EpochOf(current);
        return false;
    }

    bool Publish(std::uint32_t snapshot, std::uint32_t epoch)
    {
        auto current = g_state.load(std::memory_order_acquire);
        while (!(current & kPending) && EpochOf(current) == epoch) {
            if (g_state.compare_exchange_weak(current, (static_cast<std::uint64_t>(epoch) << 32) | snapshot, std::memory_order_acq_rel)) return true;
        }
        return false; // A load began after this frame's sample; do not overwrite it.
    }
}
