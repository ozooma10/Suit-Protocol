#include "Integration/HipFitStore.h"
#include "RE/T/TESDataHandler.h"
#include "RE/T/TESFile.h"

namespace SuitProtocol::HipFitStore
{
    namespace
    {
        // Read at installation, then accessed only by menu and gameplay ticks.
        HipFits fits;
        std::filesystem::path storage;

        std::string FormKey(std::uint32_t id)
        {
            const auto* data = RE::TESDataHandler::GetSingleton();
            const auto tier = id >> 24;
            if (!data || !id || tier == 0xFF) return {};
            const auto& files = data->compiledFileCollection;
            const auto& list = tier == 0xFE ? files.smallFiles : tier == 0xFD ? files.mediumFiles : files.files;
            const auto bits = tier == 0xFE ? 12 : tier == 0xFD ? 16 : 24;
            const auto index = bits == 24 ? tier : (id & 0xFFFFFF) >> bits;
            if (index >= list.size() || !list[index]) return {};
            const auto* file = list[index];
            if (file->compileIndex != tier || !file->fileName[0]) return {};
            std::string name(file->fileName);
            for (auto& c : name) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
            return std::format("{}|{:06X}", name, id & ((1u << bits) - 1));
        }
    }

    void Load()
    {
        try {
            if (const auto logs = SFSE::log::log_directory()) {
                const auto path = logs->parent_path() / "SuitProtocol" / "HipFits.json";
                fits = HipFits::Read(path);
                storage = path;
            }
        } catch (const std::exception& e) {
            // Leave a damaged or newer file untouched, including on the next save.
            storage.clear();
            REX::ERROR("[HipFit] Cannot read HipFits.json: {}", e.what());
        }
    }

    HipFitKey Identify(std::uint32_t suit, std::uint32_t helmet)
    {
        return { FormKey(suit), FormKey(helmet) };
    }

    HipFitSelection Resolve(const HipFitKey& key) { return fits.Resolve(key); }

    bool Save(const HipFitKey& key, FitScope scope, const HipFit* mm)
    {
        if (!key.Valid() || scope == FitScope::Automatic) return false;
        try {
            auto next = fits;
            if (mm) next.Set(key, scope, *mm);
            else next.Reset(key, scope);
            next.Write(storage);
            fits = std::move(next);
            REX::INFO("[HipFit] {} {} for {} / {}", mm ? "saved" : "reset",
                scope == FitScope::Pair ? "pair" : "suit", key.suit, key.helmet);
            return true;
        } catch (const std::exception& e) {
            REX::ERROR("[HipFit] Cannot save HipFits.json: {}", e.what());
            return false;
        }
    }

    std::array<float, 3> Placement(std::array<float, 3> globalCm, std::uint32_t suit, std::uint32_t helmet)
    {
        return fits.Empty() ? globalCm : AdjustedHipOffset(globalCm, Resolve(Identify(suit, helmet)).mm);
    }
}
