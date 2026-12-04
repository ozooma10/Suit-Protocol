#include "Integration/FirstPersonResources.h"
#include "Core/FirstPersonHandModel.h"
#include "Core/GripMotion.h"
#include "Integration/HelmetGripRuntime.h"
#include "RE/B/BSResourceNiBinaryStream.h"

namespace SuitProtocol::FirstPersonHelmet
{
namespace
{
namespace fs = std::filesystem;
const fs::path meshRoot = "Data/meshes";
const fs::path idleFolder = "actors/human/_1stperson/animations/suitprotocol";
const fs::path templateFolder = "Data/SFSE/Plugins/SuitProtocol";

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
    static std::unordered_map<std::string, fs::path> cache;
    auto gamePath = (fs::path("meshes") / ground).make_preferred().string();
    std::ranges::transform(gamePath, gamePath.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (auto it = cache.find(gamePath); it != cache.end())
        return it->second;
    RE::BSResourceNiBinaryStream source(gamePath);
    const auto size = source.Good() ? source.GetSize() : 0;
    if (!size || size > 32 * 1024 * 1024)
        throw std::runtime_error("could not read " + gamePath);
    std::vector<uint8_t> bytes(size);
    if (source.DoRead(bytes.data(), size) != size)
        throw std::runtime_error("incomplete " + gamePath);
    auto path =
        (fs::path("AnimObjects/SuitProtocol") / std::format("sp_hand_{:03}.nif", cache.size())).make_preferred();
    writeRegisteredFile(path, MakeHandModel(bytes));
    cache.emplace(gamePath, path);
    return path;
}

fs::path fittedIdle(bool equip, const Grip::FirstPersonGrip &grip)
{
    static std::array<std::unordered_map<std::string, fs::path>, 2> clips;
    auto &cache = clips[equip];
    if (auto it = cache.find(grip.key); it != cache.end())
        return it->second;
    const auto direction = equip ? "on" : "off";
    static std::array<std::optional<Grip::FirstPersonClipTemplate>, 2> templates;
    auto &clip = templates[equip];
    if (!clip)
        clip.emplace(templateFolder / std::format("first-person-{}.spg", direction));
    auto path = (idleFolder / std::format("sp_grip_{}_{:03}.af", direction, cache.size())).make_preferred();
    writeRegisteredFile(path, Grip::FitFirstPersonClip(*grip.motion, clip->reference, clip->animation, equip));
    cache.emplace(grip.key, path);
    return path;
}
} // namespace

void PrepareResources(bool equip, const Grip::FirstPersonGrip &grip, RE::TESObjectARMO &helmet)
{
    auto *prop = RE::TESForm::LookupByEditorID<RE::TESObjectANIO>(RE::BSFixedString("SPConstellationHandProp"));
    auto *idle = RE::TESForm::LookupByEditorID<RE::TESIdleForm>(
        RE::BSFixedString(equip ? "SPConstellationEquip1P" : "SPConstellationRemove1P"));
    if (!prop || !idle)
        throw std::runtime_error("first-person forms unavailable");
    const auto model = handModel(helmet.worldModels[0].model.c_str());
    const auto clip = fittedIdle(equip, grip);
    prop->model = RE::BSFixedString(model.string().c_str());
    idle->animFileName = RE::BSFixedString(clip.string().c_str());
    REX::INFO("[FirstPerson] equipped hand model={} grip clip={}", model.string(), clip.string());
}
} // namespace SuitProtocol::FirstPersonHelmet
