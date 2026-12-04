#include "Integration/FirstPersonResources.h"
#include "Core/FirstPersonHandModel.h"
#include "Core/GripMotion.h"
#include "Integration/HelmetGripRuntime.h"
#include "RE/B/BSResourceNiBinaryStream.h"
#include <future>

namespace SuitProtocol::FirstPersonHelmet
{
namespace
{
namespace fs = std::filesystem;
const fs::path meshRoot = "Data/meshes";
const fs::path idleFolder = "actors/human/_1stperson/animations/suitprotocol";
const fs::path templateFolder = "Data/SFSE/Plugins/SuitProtocol";

constexpr size_t slotCount = 256; // packaging/stage_first_person.py
std::unordered_map<std::string, fs::path> handModels;

std::string modelKey(const char* ground)
{
    if (!ground || !*ground) return {};
    auto key = (fs::path("meshes") / ground).make_preferred().string();
    std::ranges::transform(key, key.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return key;
}

// Starfield indexes loose resources at startup. Each path is supplied by the
// installer and assigned only once per game process because the graph caches it.
void writeRegisteredFile(const fs::path &relative, std::span<const uint8_t> data)
{
    const auto path = meshRoot / relative;
    if (!fs::is_regular_file(path))
        throw std::runtime_error("first-person resource slot unavailable: " + relative.string());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(data.data()), data.size());
    out.close();
    if (!out)
        throw std::runtime_error("could not write " + path.string());
}

fs::path handModel(const char *ground)
{
    if (!ground || !*ground)
        throw std::runtime_error("no ground model for the equipped helmet");
    auto gamePath = modelKey(ground);
    if (auto it = handModels.find(gamePath); it != handModels.end())
        return it->second;
    RE::BSResourceNiBinaryStream source(gamePath);
    const auto size = source.Good() ? source.GetSize() : 0;
    if (!size || size > 32 * 1024 * 1024)
        throw std::runtime_error("could not read " + gamePath);
    std::vector<uint8_t> bytes(size);
    if (source.DoRead(bytes.data(), size) != size)
        throw std::runtime_error("incomplete " + gamePath);
    auto path =
        (fs::path("AnimObjects/SuitProtocol") / std::format("sp_hand_{:03}.nif", handModels.size())).make_preferred();
    writeRegisteredFile(path, MakeHandModel(bytes));
    handModels.emplace(gamePath, path);
    return path;
}

struct Clip
{
    fs::path path;
    std::shared_future<bool> prepared;
};

const Grip::FirstPersonClipTemplate& clipTemplate(bool equip)
{
    if (equip) {
        static const Grip::FirstPersonClipTemplate on(templateFolder / "first-person-on.spg");
        return on;
    }
    static const Grip::FirstPersonClipTemplate off(templateFolder / "first-person-off.spg");
    return off;
}

fs::path stockIdle(bool equip)
{
    return (idleFolder / (equip ? "sp_constellation_on_1p.af" : "sp_constellation_off_1p.af")).make_preferred();
}

Clip fittedIdle(bool equip, Grip::FirstPersonGrip grip)
{
    static std::array<std::unordered_map<std::string, Clip>, 2> clips;
    auto& cache = clips[equip];
    if (auto it = cache.find(grip.key); it != cache.end()) return it->second;
    if (cache.size() >= slotCount) return {stockIdle(equip), {}};
    auto path = (idleFolder / std::format("sp_grip_{}_{:03}.af", equip ? "on" : "off", cache.size())).make_preferred();
    // Keep the future in the cache even if playback is cancelled. The worker owns no engine objects.
    auto job = std::async(std::launch::async, [equip, path, prepare = std::move(grip.prepare)] {
        try {
            const auto& clip = clipTemplate(equip);
            writeRegisteredFile(path, Grip::FitFirstPersonClip(*prepare(), clip.reference, clip.animation, equip));
            return true;
        } catch (const std::exception& e) {
            REX::WARN("[FirstPerson] using the stock idle for {}: {}", path.string(), e.what());
            return false;
        }
    }).share();
    return cache.emplace(std::move(grip.key), Clip{path, std::move(job)}).first->second;
}
} // namespace

bool HasModelSlot(const RE::TESObjectARMO& helmet)
{
    return handModels.size() < slotCount || handModels.contains(modelKey(helmet.worldModels[0].model.c_str()));
}

std::function<bool()> PrepareResources(bool equip, Grip::FirstPersonGrip grip, RE::TESObjectARMO &helmet)
{
    const auto model = handModel(helmet.worldModels[0].model.c_str());
    return [equip, model, clip = fittedIdle(equip, std::move(grip))] {
        if (clip.prepared.valid() && clip.prepared.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return false;
        const auto path = clip.prepared.valid() && !clip.prepared.get() ? stockIdle(equip) : clip.path;
        auto* prop = RE::TESForm::LookupByEditorID<RE::TESObjectANIO>(RE::BSFixedString("SPConstellationHandProp"));
        auto* idle = RE::TESForm::LookupByEditorID<RE::TESIdleForm>(
            RE::BSFixedString(equip ? "SPConstellationEquip1P" : "SPConstellationRemove1P"));
        if (!prop || !idle) throw std::runtime_error("first-person forms unavailable");
        prop->model = RE::BSFixedString(model.string().c_str());
        idle->animFileName = RE::BSFixedString(path.string().c_str());
        REX::INFO("[FirstPerson] equipped hand model={} grip clip={}", model.string(), path.string());
        return true;
    };
}
} // namespace SuitProtocol::FirstPersonHelmet
