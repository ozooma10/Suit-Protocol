#include "Integration/HelmetGripRuntime.h"
#include "Core/GripMotion.h"
#include "Integration/OSFClipPose.h"
#include "Integration/HelmetModelSelection.h"
#include "RuntimeService.h"
#include <map>
#include <windows.h>
#include "Core/Types.h"

namespace SuitProtocol::Grip
{
namespace
{
constexpr char resource[] = "OSF/SuitProtocol/Animations/helmet_head_to_held.af";
const std::filesystem::path config = "Data/SFSE/Plugins/SuitProtocol";
Json library;
struct Entry
{
    std::vector<std::string> meshes;
    std::string ground, preset;
    Adjustment edit;
    std::optional<CarriedAlignment> alignment;
    bool female{};
};
std::vector<Entry> defaults, overrides;
// Game-thread writers publish a complete snapshot for animation worker callbacks.
using Bindings = std::map<unsigned, std::shared_ptr<const Motion>>;
std::atomic<std::shared_ptr<const Bindings>> bindings;
std::map<std::string, std::shared_ptr<const Motion>> cache;
bool ready = false;
struct StudioState
{
    unsigned form{};
    Entry selected;
    unsigned cell{};
    CarriedAlignment startingAlignment;
};
StudioState studio;
std::uint64_t fitRevision{};
std::optional<StudioState> nextRemoval;
std::string pathKey(std::string s)
{
    for (char &c : s)
    {
        if (c == '\\')
            c = '/';
        else if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    }
    if (s.starts_with("./"))
        s.erase(0, 2);
    if (s.starts_with("data/"))
        s.erase(0, 5);
    if (s.starts_with("meshes/"))
        s.erase(0, 7);
    return s;
}
bool validMeshPath(const std::string& p)
{
    return !p.empty() && p.size() <= 512 && p.front() != '/' && p.ends_with(".nif") &&
           p.find(':') == p.npos && p.find('\0') == p.npos && p.find("..") == p.npos;
}
std::vector<std::string> paths(std::vector<std::string> keys)
{
    for (auto &p : keys)
    {
        p = pathKey(std::move(p));
        if (!validMeshPath(p))
            throw std::runtime_error("invalid worn mesh path");
    }
    std::ranges::sort(keys);
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    return keys;
}
Entry parse(const Json &j)
{
    Entry e;
    e.meshes = paths(j.at("wornMeshes").get<std::vector<std::string>>());
    if (e.meshes.empty() || e.meshes.size() > 64)
        throw std::runtime_error("expected one or more worn meshes");
    e.ground = pathKey(j.value("ground", ""));
    e.preset = j.value("baseGrip", "constellation-v1");
    if (!library.at("presets").contains(e.preset))
        throw std::runtime_error("unknown baseGrip: " + e.preset);
    e.edit = ReadAdjustment(j);
    if (j.contains("carriedAlignment")) {
        if (!validMeshPath(e.ground) || IsSuitContainerModel(e.ground))
            throw std::runtime_error("Carried alignment requires an exact ground helmet mesh.");
        e.alignment = j.at("carriedAlignment").get<CarriedAlignment>();
    }
    return e;
}
std::vector<Entry> readProfiles(const std::filesystem::path& file)
{
    if (std::filesystem::file_size(file) > 1024 * 1024) throw std::runtime_error("profile too large");
    std::ifstream in(file);
    const auto document = Json::parse(in);
    if (document.at("schema") != 1) throw std::runtime_error("unsupported schema");
    std::vector<Entry> rows{parse(document)};
    if (document.contains("variants")) {
        const auto& variants = document.at("variants");
        if (!variants.is_array() || variants.size() > 32) throw std::runtime_error("invalid variants");
        for (const auto& row : variants) {
            if (row.at("schema") != 1 || row.contains("variants")) throw std::runtime_error("invalid variant profile");
            rows.push_back(parse(row));
        }
    }
    return rows;
}
void readOverrides()
{
    std::vector<Entry> entries;
    std::vector<std::filesystem::path> files;
    const auto directory = config / "HelmetGrips";
    if (std::filesystem::exists(directory))
        for (auto &f : std::filesystem::directory_iterator(directory))
            if (f.is_regular_file() && pathKey(f.path().extension().string()) == ".json")
                files.push_back(f.path());
    std::ranges::sort(files);
    for (const auto &f : files)
        try
        {
            auto rows = readProfiles(f);
            entries.insert(entries.end(), rows.begin(), rows.end());
        }
        catch (const std::exception &e)
        {
            REX::WARN("[HelmetGrip] skipping {}: {}", f.string(), e.what());
        }
    overrides = std::move(entries);
    ++fitRevision;
    REX::INFO("[HelmetGrip] loaded {} author profiles", overrides.size());
}
Entry identify(RE::TESObjectARMO *armor, bool female)
{
    Entry e;
    e.female = female;
    if (!armor)
        return e;
    for (const auto &addon : armor->modelArray)
        if (addon.armorAddon)
        {
            auto m = ResolveHelmetWornModel(addon.armorAddon, female);
            if (m && m->model.c_str() && *m->model.c_str())
                e.meshes.emplace_back(m->model.c_str());
        }
    e.meshes = paths(std::move(e.meshes));
    const char *ground = armor->worldModels[0].model.c_str();
    e.ground = pathKey(ground ? ground : "");
    return e;
}
Entry identify(RE::Actor* actor, RE::TESObjectARMO* armor)
{
    return actor && actor->GetNPC() ? identify(armor, actor->GetNPC()->IsFemale()) : Entry{};
}
const Entry *match(const std::vector<Entry> &entries, const Entry &item, bool strictGround)
{
    const Entry *best = nullptr;
    size_t score = 0;
    for (const auto &e : entries)
    {
        if (strictGround && !e.ground.empty() && e.ground != item.ground)
            continue;
        if (!std::ranges::includes(item.meshes, e.meshes))
            continue;
        size_t strength = e.meshes.size() * 2 + (!e.ground.empty() && e.ground == item.ground);
        if (strength >= score)
        {
            score = strength;
            best = &e;
        }
    }
    return best;
}
std::optional<CarriedAlignment> installedAlignment(const Entry& identity)
{
    for (auto it = overrides.rbegin(); it != overrides.rend(); ++it)
        if (it->alignment && it->ground == identity.ground && it->meshes == identity.meshes)
            return it->alignment;
    return {};
}
Entry resolve(Entry identity)
{
    auto e = match(overrides, identity, true);
    if (!e)
        e = match(defaults, identity, false);
    if (e)
    {
        identity.preset = e->preset;
        identity.edit = e->edit;
    }
    identity.alignment = installedAlignment(identity);
    return identity;
}
std::string gripKey(const Entry& row)
{
    return row.preset + (row.female ? "/female/" : "/male/") + WriteAdjustment(row.edit).dump();
}
std::shared_ptr<const Motion> preparedGrip(const Entry &row)
{
    auto key = gripKey(row);
    auto it = cache.find(key);
    if (it == cache.end())
    {
        auto motion = Prepare(library, row.preset, row.edit, row.female);
        if (cache.size() >= 96)
            cache.clear();
        it = cache.emplace(key, std::move(motion)).first;
    }
    return it->second;
}
void publish(unsigned actor, const Entry &row)
{
    const auto current = bindings.load();
    auto next = current ? std::make_shared<Bindings>(*current) : std::make_shared<Bindings>();
    (*next)[actor] = preparedGrip(row);
    bindings.store(std::move(next));
}
std::shared_ptr<const Motion> boundMotion(unsigned actor)
{
    const auto current = bindings.load();
    if (!current) return {};
    const auto it = current->find(actor);
    return it == current->end() ? nullptr : it->second;
}
void sample(unsigned actor, float seconds, float *const *slots, unsigned count) noexcept
{
    if (seconds < 0 || seconds > 87.f / 30)
        return;
    if (const auto motion = boundMotion(actor))
        motion->Apply(seconds, slots, count);
}
template <EquipClip Clip>
void sampleEquip(unsigned actor, float seconds, float *const *slots, unsigned count) noexcept
{
    if (const auto motion = boundMotion(actor))
        motion->ApplyEquip(Clip, seconds, slots, count);
}
Json profile(const Entry &e)
{
    Json j = WriteAdjustment(e.edit);
    j["schema"] = 1;
    j["baseGrip"] = e.preset;
    j["wornMeshes"] = e.meshes;
    if (!e.ground.empty())
        j["ground"] = e.ground;
    if (e.alignment) j["carriedAlignment"] = *e.alignment;
    return j;
}
std::string exportName(const Entry& e, const Entry* other = nullptr)
{
    uint64_t hash = 14695981039346656037ULL;
    auto append = [&](std::string_view bytes) {
        for (unsigned char c : bytes) {
            hash ^= c;
            hash *= 1099511628211ULL;
        }
    };
    auto appendModel = [&](const Entry& model) {
        for (const auto& mesh : model.meshes) { append(mesh); append("\n"); }
        append(model.ground);
    };
    appendModel(e);
    if (other) { append("\n"); appendModel(*other); }
    return std::format("90-studio-{:016x}.json", hash);
}
std::filesystem::path save(const Entry& e, const Entry& other)
{
    const auto logs = SFSE::log::log_directory();
    if (!logs) throw std::runtime_error("Starfield documents directory unavailable");
    const auto root = logs->parent_path() / "HelmetStudio/Exports/SFSE/Plugins/SuitProtocol/HelmetGrips";
    std::filesystem::create_directories(root);
    const bool distinct = !other.meshes.empty() && other.meshes != e.meshes;
    const bool currentFirst = !distinct || e.meshes < other.meshes;
    const auto file = root / (!distinct ? exportName(e) :
        currentFirst ? exportName(e, &other) : exportName(other, &e));
    Json document = profile(e);
    if (distinct) {
        // Each body variant keeps its own grip and ground transform. Prior exports
        // take precedence over the installed copy during an author's editing session.
        std::optional<Entry> sibling;
        auto collect = [&](const std::vector<Entry>& rows) {
            for (const auto& row : rows)
                if (row.meshes == other.meshes && row.ground == other.ground) sibling = row;
        };
        collect(overrides);
        for (const auto& path : {root / exportName(other), file})
            if (std::filesystem::exists(path)) collect(readProfiles(path));
        if (sibling) {
            auto secondary = profile(*sibling);
            if (!currentFirst) document.swap(secondary);
            document["variants"] = Json::array({std::move(secondary)});
        }
    }
    auto temp = file;
    temp += ".tmp";
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out << document.dump(2) << '\n';
    out.close();
    if (!out || !::MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("unable to export grip profile");
    return file;
}
Entry selectEntry(RE::Actor *actor, RE::TESObjectARMO *armor, bool removal)
{
    auto e = resolve(identify(actor, armor));
    if (removal && actor->formID == kPlayerFormID && nextRemoval)
    {
        const auto draft = std::exchange(nextRemoval, std::nullopt);
        auto *room = RE::TESForm::LookupByEditorID<RE::TESObjectCELL>(RE::BSFixedString("SPHelmetStudio"));
        if (room && actor->parentCell == room && armor && draft->form == armor->formID &&
            e.meshes == draft->selected.meshes && e.female == draft->selected.female)
            e = draft->selected;
    }
    return e;
}
} // namespace
std::uint64_t FitRevision(RE::Actor* actor)
{
    const bool draft = studio.form && actor && actor->formID == kPlayerFormID && actor->parentCell &&
                       actor->parentCell->formID == studio.cell;
    return fitRevision * 2 + draft;
}
std::optional<CarriedAlignment> CarriedFit(RE::Actor* actor, RE::TESObjectARMO* armor)
{
    if (!armor || !actor || (overrides.empty() && !studio.form)) return {};
    try {
        const auto identity = identify(actor, armor);
        if ((FitRevision(actor) & 1) && studio.form == armor->formID &&
            studio.selected.female == identity.female && studio.selected.meshes == identity.meshes && studio.selected.ground == identity.ground)
            return studio.selected.alignment;
        return installedAlignment(identity);
    } catch (const std::exception& e) {
        REX::WARN("[HelmetFit] model identification: {}", e.what());
        return {};
    }
}
void Clear(unsigned actor)
{
    const auto current = bindings.load();
    if (!current || !current->contains(actor)) return;
    auto next = std::make_shared<Bindings>(*current);
    next->erase(actor);
    bindings.store(std::move(next));
}
void ResetWorld()
{
    bindings.store(nullptr);
    studio = {};
    ++fitRevision;
    nextRemoval.reset();
}
bool Install()
{
    try
    {
        std::ifstream in(config / "grip-library.json");
        library = Json::parse(in);
        if (library.at("schema") != 1 || library.at("fps") != 30 || library.at("first") != 49)
            throw std::runtime_error("invalid grip library");
        defaults.clear();
        for (const auto &j : library.at("matches"))
            defaults.push_back(parse(j));
        readOverrides();
        auto module = ::GetModuleHandleW(L"OSF Animation.dll");
        auto fn = module
                      ? reinterpret_cast<OSF::API::RegisterClipPose>(::GetProcAddress(module, "OSF_RegisterClipPoseV1"))
                      : nullptr;
        auto names = library.at("output").get<std::array<std::string, 27>>();
        std::array<const char *, 27> pointers{};
        for (size_t i = 0; i < names.size(); ++i)
            pointers[i] = names[i].c_str();
        ready = fn && fn(resource, pointers.data(), 27, sample);
        if (ready && library.contains("equipReference"))
        {
            std::array<const char*, 7> equipBones{};
            std::copy_n(pointers.begin(), 6, equipBones.begin());
            equipBones.back() = pointers.back();
            const bool lin = fn("OSF/SuitProtocol/Animations/helmet_held_to_head.af",
                                equipBones.data(), 7, sampleEquip<EquipClip::Lin>);
            const bool heller = fn("OSF/SuitProtocol/Animations/helmet_held_to_head_heller.af",
                                   equipBones.data(), 7, sampleEquip<EquipClip::Heller>);
            REX::INFO("[HelmetGrip] equip playback Lin={} Heller={}", lin, heller);
        }
        REX::INFO("[HelmetGrip] shared playback {} ({} fitted profiles)", ready, defaults.size());
        return ready;
    }
    catch (const std::exception &e)
    {
        REX::WARN("[HelmetGrip] {}", e.what());
        return false;
    }
}
bool Select(RE::Actor *actor, RE::TESObjectARMO *armor, bool removal)
{
    if (!actor || !ready)
        return false;
    try
    {
        auto e = selectEntry(actor, armor, removal);
        if (!e.preset.empty())
        {
            publish(actor->formID, e);
            REX::INFO("[HelmetGrip] actor {:08X} using {}", actor->formID, e.preset);
            return true;
        }
    }
    catch (const std::exception &e)
    {
        REX::WARN("[HelmetGrip] selection: {}", e.what());
    }
    Clear(actor->formID);
    return false;
}
FirstPersonGrip FirstPersonMotion(RE::Actor* actor, RE::TESObjectARMO* armor, bool removal)
{
    if (!actor || actor->formID != kPlayerFormID || !library.contains("presets"))
        throw std::runtime_error("player grip library unavailable");
    auto entry = selectEntry(actor, armor, removal);
    // A separately fitted ground mesh can use the default hand preset.
    if (entry.preset.empty()) entry.preset = "constellation-v1";
    REX::INFO("[FirstPerson] player using grip {}", entry.preset);
    auto key = gripKey(entry);
    if (const auto it = cache.find(key); it != cache.end())
        return {std::move(key), [motion = it->second] { return motion; }};
    // The worker uses only copied profile data and the immutable installed library.
    return {std::move(key), [preset = std::move(entry.preset), edit = entry.edit, female = entry.female] {
        return Prepare(library, preset, edit, female);
    }};
}
// Called only from the studio's verified game-thread drain. A different item requires
// a fresh preview so an equip event cannot accidentally export the previous helmet.
extern "C" __declspec(dllexport) void SuitProtocol_StudioGripV1(const char *payload,
                                                                void (*reply)(const char *, void *),
                                                                void *context) noexcept
{
    if (!reply)
        return;
    try
    {
        if (!ready)
            throw std::runtime_error(
                "Shared grip playback is unavailable. Check the Suit Protocol and OSF Animation builds.");
        auto j = Json::parse(payload);
        auto op = j.at("op").get<std::string>();
        auto *a = RE::PlayerCharacter::GetSingleton();
        auto *room = RE::TESForm::LookupByEditorID<RE::TESObjectCELL>(RE::BSFixedString("SPHelmetStudio"));
        if (!a || !room || a->parentCell != room || room->GetFormID() != j.at("studio").get<unsigned>())
            throw std::runtime_error("Load Helmet Studio first.");
        auto* runtime = RuntimeService::Get().StudioPlayer();
        if (!runtime) throw std::runtime_error("Player runtime is unavailable.");
        if (op == "endEdit" || op == "clear")
        {
            if (op == "clear") {
                Clear(kPlayerFormID);
                nextRemoval.reset();
            }
            const bool hadDraft = studio.form != 0;
            studio = {};
            if (hadDraft) {
                ++fitRevision;
                runtime->RefreshStudioAlignment();
            }
            reply("{}", context);
            return;
        }
        auto *armor = RuntimeService::Get().StudioHelmet();
        if (!armor)
            throw std::runtime_error("Equip a helmet first.");
        auto identity = identify(a, armor);
        if (identity.meshes.empty())
            throw std::runtime_error("No third-person worn mesh on this helmet.");
        if (op == "begin" || op == "reload")
        {
            studio = {};
            ++fitRevision;
            if (op == "reload")
                readOverrides();
            auto e = resolve(std::move(identity));
            if (e.preset.empty())
                e.preset = "constellation-v1";
            publish(kPlayerFormID, e);
            const auto starting = CarriedAlignment::FromFit(runtime->StudioCurrentFit());
            studio = {armor->formID, std::move(e), room->formID, starting};
            runtime->RefreshStudioAlignment();
        }
        else if (studio.form != armor->formID || studio.selected.female != identity.female || studio.selected.meshes != identity.meshes ||
                 studio.selected.ground != identity.ground)
            throw std::runtime_error("Equipment changed. Start a fresh preview.");
        Json result;
        if (op == "set")
        {
            auto candidate = studio.selected;
            candidate.edit = ReadAdjustment(j.at("offsets"));
            const auto& offsets = j.at("offsets");
            if (offsets.contains("carriedAlignment")) {
                if (!runtime->StudioCanAlign()) throw std::runtime_error("This helmet cannot supply a carried model for Automatic mode.");
                candidate.alignment = offsets.at("carriedAlignment").get<CarriedAlignment>();
            } else candidate.alignment.reset();
            if (j.contains("baseGrip"))
                candidate.preset = j.at("baseGrip").get<std::string>();
            if (!library.at("presets").contains(candidate.preset))
                throw std::runtime_error("Unknown base grip.");
            publish(kPlayerFormID, candidate);
            const bool changed = candidate.alignment != studio.selected.alignment;
            studio.selected = std::move(candidate);
            if (changed) {
                ++fitRevision;
                runtime->RefreshStudioAlignment();
            }
        }
        else if (op == "play" || op == "carried")
        {
            if (op == "carried" && !runtime->VisualSealed())
                throw std::runtime_error("Re-equip the helmet first, then inspect it in hand.");
            nextRemoval = studio;
            RuntimeService::Get().QueueRequest(Request{.target = TargetFor(false), .kind = RequestKind::Manual});
        }
        else if (op == "seal" || op == "hip")
        {
            if (op == "hip" && !runtime->StudioHipAvailable())
                throw std::runtime_error("Enable Show helmet on hip in Suit Protocol settings.");
            RuntimeService::Get().QueueRequest(
                Request{.target = TargetFor(op == "seal"), .kind = RequestKind::Manual, .instant = true});
        }
        else if (op == "export")
            result["path"] = save(studio.selected, identify(armor, !a->GetNPC()->IsFemale())).string();
        else if (op != "begin" && op != "reload" && op != "state")
            throw std::runtime_error("Unknown studio action.");
        result["profile"] = profile(studio.selected);
        result["form"] = studio.form;
        if (op == "begin" || op == "reload" || op == "state")
        {
            result["presets"] = library.at("labels");
            result["startingAlignment"] = studio.startingAlignment;
            result["canAlign"] = runtime->StudioCanAlign();
            result["automaticFit"] = runtime->EquippedHelmetFitted();
        }
        result["name"] = armor->GetFullName() ? armor->GetFullName() : "Helmet";
        if (op == "export")
            REX::INFO("[HelmetGripStudio] exported {}", result.at("path").get<std::string>());
        reply(result.dump().c_str(), context);
    }
    catch (const std::exception &e)
    {
        Json error = {{"error", e.what()}};
        REX::WARN("[HelmetGripStudio] {}", e.what());
        reply(error.dump().c_str(), context);
    }
}
} // namespace SuitProtocol::Grip
