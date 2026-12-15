#include "Integration/HelmetGripRuntime.h"
#include "Core/EquippedArmorSelection.h"
#include "Core/GripMotion.h"
#include "Core/HelmetMirror.h"
#include "Core/HelmetBoundsGrip.h"
#include "Core/ProceduralPoseJuice.h"
#include "Core/RuntimeHelmetFit.h"
#include "Core/DeferredHelmetFit.h"
#include "Core/DeferredSuitHipMeasure.h"
#include "Core/ModelPath.h"
#include "Integration/OSFClipPose.h"
#include "Integration/HelmetModelSelection.h"
#include "Integration/PluginPaths.h"
#include "Profiling/Profile.h"
#include "RE/B/BSResourceNiBinaryStream.h"
#include "RuntimeService.h"
#include "Util/FrameProfiler.h"
#include <atomic>
#include <bit>
#include <numbers>
#include <unordered_map>
#include <unordered_set>
#include "Core/Types.h"

namespace SuitProtocol::Grip
{
    namespace
    {
        constexpr char kGripResource[] = "OSF/SuitProtocol/Animations/helmet_head_to_held.af";
        CompiledLibrary g_library;
        Json g_presetLabels;
        struct Entry
        {
            std::vector<std::string> meshes;
            std::string ground, preset;
            Adjustment edit;
            std::optional<CarriedAlignment> alignment;
            bool female{};
        };
        std::vector<Entry> g_defaults, g_overrides;
        constexpr unsigned kStowedToHeadBones = Mirror::Head + 1;

        // Game-thread writers publish a complete snapshot for animation worker callbacks.
        struct ActorBinding
        {
            unsigned actor{};
            std::shared_ptr<const Motion> motion;
            WaistHoldPose waistHoldPose{};
            bool hasWaistHoldPose{};
            float waistInset{};
            std::array<float, 3> tetherReachDelta{};
            bool hasTetherReachDelta{};
            bool leftHand{};
        };
        using Bindings = std::vector<ActorBinding>;
        std::atomic<std::shared_ptr<const Bindings>> g_bindings;
        std::atomic_bool g_hasBindings{ false };
        std::unordered_map<std::string, std::shared_ptr<const Motion>> g_motionCache;
        // Derived profiles and runtime fits depend only on immutable VFS assets, so they persist
        // across loads. Raw decoded NIF-root-space vertex clouds are kept in a tiny LRU solely to
        // bridge back-to-back fit/profile/Studio queries without holding megabytes of mesh buffers.
        struct CachedGroundAsset
        {
            std::string ground;
            std::vector<GroundGeometryPart> parts;
            std::shared_ptr<const GroundPartVertices> partVertices;
        };
        constexpr std::size_t kMaxGroundAssets = 4;
        std::vector<CachedGroundAsset> g_groundCache;
        std::unordered_set<std::string> g_missingGrounds;
        std::unordered_map<std::string, bool> g_groundSkinnedCache;
        std::unordered_set<std::string> g_loggedSkinnedGrounds;
        std::unordered_map<std::string, std::optional<HelmetProfile>> g_profileCache;
        std::unordered_map<std::string, SuitHipProfile> g_suitHipCache;
        std::unordered_map<std::string, std::optional<HelmetModelFit>> g_runtimeFitCache;
        // SFSE plugins are process-lifetime. Keep the future alive through DLL
        // shutdown so the Windows loader lock is never held while joining it.
        DeferredHelmetFit& FitWorker()
        {
            static auto* worker = new DeferredHelmetFit;
            return *worker;
        }
        DeferredSuitHipMeasure& SuitHipWorker()
        {
            static auto* worker = new DeferredSuitHipMeasure;
            return *worker;
        }
        std::uint64_t g_completedFits{};
        std::uint64_t g_completedSuitMeasures{};
        std::unordered_set<std::string> g_loggedAutoSized;
        bool g_ready = false;
        bool g_leftReady = false;
        struct StudioState
        {
            unsigned form{};
            Entry selected;
            unsigned cell{};
            CarriedAlignment startingAlignment;
        };
        StudioState g_studio;
        std::uint64_t g_fitRevision{};
        std::optional<StudioState> g_nextRemoval;
        bool IsValidMeshPath(const std::string& p)
        {
            return !p.empty() && p.size() <= 512 && p.front() != '/' && p.ends_with(".nif") && p.find(':') == p.npos &&
                   p.find('\0') == p.npos && p.find("..") == p.npos;
        }
        std::vector<std::string> NormalizePaths(std::vector<std::string> keys)
        {
            for (auto& p : keys) {
                p = NormalizeModelPath(p);
                if (!IsValidMeshPath(p)) throw std::runtime_error("invalid worn mesh path");
            }
            std::ranges::sort(keys);
            keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
            return keys;
        }
        Entry ParseEntry(const Json& j)
        {
            Entry e;
            e.meshes = NormalizePaths(j.at("wornMeshes").get<std::vector<std::string>>());
            if (e.meshes.empty() || e.meshes.size() > 64) throw std::runtime_error("expected one or more worn meshes");
            e.ground = NormalizeModelPath(j.value("ground", ""));
            e.preset = j.value("baseGrip", "constellation-v1");
            if (!g_library.HasPreset(e.preset)) throw std::runtime_error("unknown baseGrip: " + e.preset);
            e.edit = ReadAdjustment(j);
            if (j.contains("carriedAlignment")) {
                if (!IsValidMeshPath(e.ground) || IsSuitContainerModel(e.ground))
                    throw std::runtime_error("Carried alignment requires an exact ground helmet mesh.");
                e.alignment = j.at("carriedAlignment").get<CarriedAlignment>();
            }
            return e;
        }
        std::vector<Entry> ReadProfiles(const std::filesystem::path& file)
        {
            if (std::filesystem::file_size(file) > 1024 * 1024) throw std::runtime_error("profile too large");
            std::ifstream in(file);
            const auto document = Json::parse(in);
            if (document.at("schema") != 1) throw std::runtime_error("unsupported schema");
            std::vector<Entry> rows{ ParseEntry(document) };
            if (document.contains("variants")) {
                const auto& variants = document.at("variants");
                if (!variants.is_array() || variants.size() > 32) throw std::runtime_error("invalid variants");
                for (const auto& row : variants) {
                    if (row.at("schema") != 1 || row.contains("variants")) throw std::runtime_error("invalid variant profile");
                    rows.push_back(ParseEntry(row));
                }
            }
            return rows;
        }
        void ReadOverrides()
        {
            std::vector<Entry> entries;
            std::vector<std::filesystem::path> files;
            const auto directory = PluginPaths::HelmetGrips();
            if (std::filesystem::exists(directory))
                for (auto& f : std::filesystem::directory_iterator(directory))
                    if (f.is_regular_file() && NormalizeModelPath(f.path().extension().string()) == ".json") files.push_back(f.path());
            std::ranges::sort(files);
            for (const auto& f : files) try {
                    auto rows = ReadProfiles(f);
                    entries.insert(entries.end(), rows.begin(), rows.end());
                } catch (const std::exception& e) {
                    REX::WARN("[HelmetGrip] skipping {}: {}", f.string(), e.what());
                }
            g_overrides = std::move(entries);
            ++g_fitRevision;
            if (!g_overrides.empty()) REX::INFO("[HelmetGrip] loaded {} author profiles", g_overrides.size());
            else REX::DEBUG("[HelmetGrip] loaded 0 author profiles");
        }
        Entry Identify(RE::TESObjectARMO* armor, bool female)
        {
            Entry e;
            e.female = female;
            if (!armor) return e;
            for (const auto& addon : armor->modelArray)
                if (addon.armorAddon) {
                    auto m = ResolveHelmetWornModel(addon.armorAddon, female);
                    if (m && m->model.c_str() && *m->model.c_str()) e.meshes.emplace_back(m->model.c_str());
                }
            e.meshes = NormalizePaths(std::move(e.meshes));
            const char* ground = armor->worldModels[0].model.c_str();
            e.ground = NormalizeModelPath(ground ? ground : "");
            return e;
        }
        Entry Identify(RE::Actor* actor, RE::TESObjectARMO* armor)
        {
            return actor && actor->GetNPC() ? Identify(armor, actor->GetNPC()->IsFemale()) : Entry{};
        }
        const Entry* Match(const std::vector<Entry>& entries, const Entry& item, bool strictGround)
        {
            const Entry* best = nullptr;
            size_t score = 0;
            for (const auto& e : entries) {
                if (strictGround && !e.ground.empty() && e.ground != item.ground) continue;
                if (!std::ranges::includes(item.meshes, e.meshes)) continue;
                size_t strength = e.meshes.size() * 2 + (!e.ground.empty() && e.ground == item.ground);
                if (strength >= score) {
                    score = strength;
                    best = &e;
                }
            }
            return best;
        }
        std::optional<CarriedAlignment> InstalledAlignment(const Entry& identity)
        {
            for (auto it = g_overrides.rbegin(); it != g_overrides.rend(); ++it)
                if (it->alignment && it->ground == identity.ground && it->meshes == identity.meshes) return it->alignment;
            return {};
        }
        std::vector<std::uint8_t> ReadResourceBytes(std::string_view relative)
        {
            if (relative.empty()) return {};
            std::string preferred;
            preferred.reserve(relative.size());
            for (char c : relative) preferred.push_back(c == '/' ? '\\' : c);
            RE::BSResourceNiBinaryStream stream(preferred);
            const auto size = stream.Good() ? stream.GetSize() : 0;
            if (!size || size > 32 * 1024 * 1024) return {};
            std::vector<std::uint8_t> bytes(size);
            if (stream.DoRead(bytes.data(), size) != size) return {};
            return bytes;
        }
        std::string ParametricCacheKey(const std::string& ground, const HelmetModelFit* fit)
        {
            std::string key = ground;
            if (fit) {
                key.push_back('|');
                auto appendFloat = [&](float v) {
                    if (v == 0.0F) v = 0.0F;
                    const auto bits = std::bit_cast<std::uint32_t>(v);
                    key.append(reinterpret_cast<const char*>(&bits), sizeof(bits));
                };
                for (float v : fit->rotation) appendFloat(v);
                for (float v : fit->translation) appendFloat(v);
            }
            return key;
        }
        const CachedGroundAsset* CachedGround(const std::string& ground, GroundCheck check = GroundCheck::Fit)
        {
            if (!IsValidMeshPath(ground) || IsSuitContainerModel(ground)) return nullptr;
            if (const auto it = g_groundSkinnedCache.find(ground); it != g_groundSkinnedCache.end() && it->second) return nullptr;
            if (const auto it = std::ranges::find(g_groundCache, ground, &CachedGroundAsset::ground); it != g_groundCache.end()) {
                if (it != g_groundCache.begin()) std::rotate(g_groundCache.begin(), it, it + 1);
                return &g_groundCache.front();
            }
            if (g_missingGrounds.contains(ground)) return nullptr;
            SP_PROFILE_SCOPE("Fit.GroundGeometryLoad");
            FrameProfiler::Scope scope{ PerfZone::GroundGeometryLoad };
            CachedGroundAsset asset{};
            asset.ground = ground;
            const auto nif = ReadResourceBytes("meshes/" + ground);
            bool skinned = false;
            if (!nif.empty()) {
                asset.parts = ParseGroundNifGeometry(nif);
                if (!asset.parts.empty()) {
                    const auto load = [](const std::string& path) { return ReadResourceBytes(path); };
                    // Thumbnails need the same rigid-model guard, but decoding
                    // vertices for the whole grid would evict gameplay fits.
                    if (check == GroundCheck::Thumbnail) skinned = HasSkinnedGroundGeometry(asset.parts, load);
                    else asset.partVertices = std::make_shared<const GroundPartVertices>(
                        LoadGroundPartVertices(asset.parts, load, &skinned));
                }
            }
            if (asset.parts.empty()) {
                if (g_missingGrounds.size() >= 256) g_missingGrounds.clear();
                g_missingGrounds.insert(ground);
                return nullptr;
            }
            if (g_groundSkinnedCache.size() >= 256) g_groundSkinnedCache.clear();
            g_groundSkinnedCache[ground] = skinned;
            if (skinned) {
                if (g_loggedSkinnedGrounds.size() >= 256) g_loggedSkinnedGrounds.clear();
                if (g_loggedSkinnedGrounds.insert(ground).second) {
                    REX::WARN("[Proxy] ground model '{}' contains skinned geometry; disabling stowed/carried proxy and falling back to instant visibility",
                        ground);
                }
                return nullptr;
            }
            if (check == GroundCheck::Thumbnail) return nullptr;
            if (g_groundCache.size() >= kMaxGroundAssets) g_groundCache.pop_back();
            g_groundCache.insert(g_groundCache.begin(), std::move(asset));
            return &g_groundCache.front();
        }
        const HelmetProfile* CachedHelmetProfile(const std::string& ground, const HelmetModelFit* fit)
        {
            if (!IsValidMeshPath(ground) || IsSuitContainerModel(ground)) return nullptr;
            const auto key = ParametricCacheKey(ground, fit);
            if (const auto it = g_profileCache.find(key); it != g_profileCache.end())
                return it->second ? &*it->second : nullptr;
            std::optional<HelmetProfile> result;
            if (const auto* asset = CachedGround(ground)) {
                SP_PROFILE_SCOPE("Fit.HelmetProfile");
                result = MeasureHelmetProfileFromVertices(asset->parts, *asset->partVertices, fit);
            }
            if (g_profileCache.size() >= 256) g_profileCache.clear();
            const auto [it, _] = g_profileCache.emplace(key, std::move(result));
            return it->second ? &*it->second : nullptr;
        }
        std::optional<Adjustment> EstimateFromGroundModel(const std::string& ground, const HelmetModelFit* fit)
        {
            const auto* profile = CachedHelmetProfile(ground, fit);
            if (!profile) return {};
            auto result = EstimateParametricAdjustment(*profile);
            const auto key = ParametricCacheKey(ground, fit);
            if (g_loggedAutoSized.size() >= 256) g_loggedAutoSized.clear();
            if (g_loggedAutoSized.insert(key).second) {
                REX::INFO("[HelmetGrip] auto-sized '{}' ({}{}) L_x={:+.1f}mm R_x={:+.1f}mm -> L_in={:+.1f}mm R_in={:+.1f}mm",
                    ground, profile->fromMesh ? "mesh" : "aabb", profile->hasWideBrim ? ",brim" : "",
                    profile->leftPalmX * 1000.0, profile->rightPalmX * 1000.0,
                    result.hands[0][2], result.hands[1][2]);
            }
            return result;
        }
        Entry Resolve(Entry identity, RE::TESObjectARMO* armor = nullptr, const HelmetModelFit* fit = nullptr, bool allowParametric = false)
        {
            auto e = Match(g_overrides, identity, true);
            if (!e) e = Match(g_defaults, identity, false);
            // If a distinct female worn mesh (_f.nif) has no dedicated profile yet,
            // fall back to the armor's male preset while retaining female clearance.
            if (!e && identity.female && armor) {
                const auto male = Identify(armor, false);
                if (!male.meshes.empty() && male.meshes != identity.meshes) {
                    e = Match(g_overrides, male, true);
                    if (!e) e = Match(g_defaults, male, false);
                }
            }
            if (e) {
                identity.preset = e->preset;
                identity.edit = e->edit;
            } else if (allowParametric && g_library.HasPreset("constellation-v1")) {
                identity.preset = "constellation-v1";
                if (auto estimated = EstimateFromGroundModel(identity.ground, fit)) identity.edit = *estimated;
            }
            identity.alignment = InstalledAlignment(identity);
            return identity;
        }
        std::string GripKey(const Entry& row)
        {
            std::string key = row.preset;
            key += row.female ? "/f" : "/m";
            if (row.edit.wideBrim) key += "/b";
            bool anyEdit = row.edit.liftClearanceMm[0] != 0.0 || row.edit.liftClearanceMm[1] != 0.0;
            for (size_t s = 0; !anyEdit && s < 2; ++s)
                for (double v : row.edit.hands[s])
                    if (v != 0.0) {
                        anyEdit = true;
                        break;
                    }
            if (anyEdit) {
                const auto appendVal = [&](double v) {
                    if (v == 0.0) v = 0.0;
                    const auto bits = std::bit_cast<std::uint64_t>(v);
                    key.append(reinterpret_cast<const char*>(&bits), sizeof(bits));
                };
                key.push_back(':');
                for (double v : row.edit.liftClearanceMm) appendVal(v);
                for (const auto& hand : row.edit.hands)
                    for (double v : hand) appendVal(v);
            }
            return key;
        }
        std::shared_ptr<const Motion> PreparedGrip(const Entry& row)
        {
            auto key = GripKey(row);
            auto it = g_motionCache.find(key);
            if (it == g_motionCache.end()) {
                SP_PROFILE_SCOPE("Fit.GripPrepare");
                FrameProfiler::Scope scope{ PerfZone::GripPrepare };
                auto motion = g_library.Prepare(row.preset, row.edit, row.female);
                if (g_motionCache.size() >= 96) g_motionCache.clear();
                it = g_motionCache.emplace(std::move(key), std::move(motion)).first;
            }
            return it->second;
        }
        bool SameWaistHold(const ActorBinding& binding, const std::optional<WaistHoldPose>& pose) noexcept
        {
            if (binding.hasWaistHoldPose != pose.has_value()) return false;
            if (!binding.hasWaistHoldPose) return true;
            return binding.waistHoldPose.pitchRad == pose->pitchRad &&
                   binding.waistHoldPose.pivot == pose->pivot &&
                   binding.waistHoldPose.translation == pose->translation;
        }
        bool HasReachDelta(const std::array<float, 3>& delta) noexcept
        {
            return (delta[0] * delta[0] + delta[1] * delta[1] + delta[2] * delta[2]) > 1e-10F;
        }
        void Publish(unsigned actor,
                     const Entry& row,
                     const HelmetModelFit* fit = nullptr,
                     const std::array<float, 3>& tetherReachDelta = {}, bool leftHand = false)
        {
            SP_PROFILE_SCOPE("Fit.PublishBinding");
            const auto current = g_bindings.load();
            auto motion = row.preset.empty() ? nullptr : PreparedGrip(row);
            const auto* profile = CachedHelmetProfile(row.ground, fit);
            const auto waist = (row.edit.wideBrim || !profile) ? std::nullopt : EstimateWaistHoldPose(*profile);
            const float inset = (row.edit.wideBrim || !profile) ? 0.0F : profile->waistInset;
            const bool hasReach = HasReachDelta(tetherReachDelta);
            if (current) {
                if (const auto existing = std::ranges::find(*current, actor, &ActorBinding::actor);
                    existing != current->end() && existing->motion == motion && SameWaistHold(*existing, waist) &&
                    existing->waistInset == inset && existing->hasTetherReachDelta == hasReach &&
                    existing->tetherReachDelta == tetherReachDelta && existing->leftHand == leftHand) {
                    return;
                }
            }
            auto next = current ? std::make_shared<Bindings>(*current) : std::make_shared<Bindings>();
            if (waist) {
                REX::DEBUG("[HelmetGrip] actor {:08X} waist-hold tuck '{}' pitch={:+.1f}deg T=({:+.1f}, {:+.1f}, {:+.1f}) mm",
                    actor, row.ground, waist->pitchRad * (180.0F / std::numbers::pi_v<float>),
                    waist->translation[0] * 1000.0F, waist->translation[1] * 1000.0F, waist->translation[2] * 1000.0F);
            }
            if (hasReach) {
                REX::DEBUG("[HelmetGrip] actor {:08X} tether reach delta ({:+.1f}, {:+.1f}, {:+.1f}) mm",
                    actor, tetherReachDelta[0] * 1000.0F, tetherReachDelta[1] * 1000.0F, tetherReachDelta[2] * 1000.0F);
            }
            ActorBinding updated{
                actor,
                std::move(motion),
                waist.value_or(WaistHoldPose{}),
                waist.has_value(),
                inset,
                tetherReachDelta,
                hasReach,
                leftHand,
            };
            auto found = std::ranges::find(*next, actor, &ActorBinding::actor);
            if (found != next->end()) *found = std::move(updated);
            else next->push_back(std::move(updated));
            g_bindings.store(std::move(next));
            g_hasBindings.store(true, std::memory_order_release);
        }
        template <class Fn>
        void WithBoundActor(unsigned actor, Fn&& fn) noexcept
        {
            if (!g_hasBindings.load(std::memory_order_acquire)) return;
            const auto current = g_bindings.load();
            if (!current) return;
            for (const auto& entry : *current) {
                if (entry.actor == actor) {
                    fn(entry);
                    return;
                }
            }
        }
        template <class Fn>
        void ThirdPersonPose(unsigned actor, float* const* slots, unsigned count, Fn&& fit) noexcept
        {
            WithBoundActor(actor, [&](const ActorBinding& b) {
                fit(b);
                if (b.leftHand) Mirror::Apply(slots, count);
            });
        }
        float SmoothWeight(float x) noexcept
        {
            const float t = std::clamp(x, 0.0F, 1.0F);
            return t * t * (3.0F - 2.0F * t);
        }
        void SampleGrip(unsigned actor, float seconds, float* const* slots, unsigned count) noexcept
        {
            SP_PROFILE_SCOPE("Anim.SampleGrip");
            if (seconds < 0.0F || !std::isfinite(seconds) || !slots || count < kOutputBones) return;
            const float frame = seconds * static_cast<float>(kLibraryFps);
            const bool inGrip = seconds <= float(kGripLastFrame) / kLibraryFps;
            const float waistW = SmoothWeight((frame - 120.0F) / 18.0F);
            ThirdPersonPose(actor, slots, count, [&](const ActorBinding& b) {
                if (inGrip && b.motion) {
                    SP_PROFILE_SCOPE("Anim.MotionApply");
                    b.motion->Apply(seconds, slots, static_cast<unsigned>(kOutputBones));
                }
                if (waistW > 0.0F && b.hasWaistHoldPose && slots[kShellBone]) {
                    SP_PROFILE_SCOPE("Anim.WaistHoldPose");
                    ApplyWaistHoldCarrierPose(slots[kShellBone], b.waistHoldPose, waistW);
                }
            });
        }
        // Only the hold and the matching ends of the stow clips share this arm pose.
        // Fade the inset over the five frames nearest the hold, before the arm sweeps
        // past the hip. Solve once so the hand and helmet stay together throughout.
        void ApplyCarryPose(const ActorBinding& b, float* const* slots, float waistW,
                            float framesFromHold, float reachW = 0.0F) noexcept
        {
            const float inset = slots[3] ? b.waistInset * SmoothWeight(1.0F - framesFromHold / 5.0F) : 0.0F;
            if (inset > 0.0F || (reachW > 0.0F && b.hasTetherReachDelta)) {
                const auto& d = b.tetherReachDelta;
                (void)ApplyTetherReachShift(slots, 3, { d[0] * reachW - inset, d[1] * reachW, d[2] * reachW }, 1.0F);
            }
            if (waistW > 0.0F && b.hasWaistHoldPose && slots[3])
                ApplyWaistHoldCarrierPose(slots[3], b.waistHoldPose, waistW);
        }
        void SampleWaistHold(unsigned actor, float seconds, float* const* slots, unsigned count) noexcept
        {
            SP_PROFILE_SCOPE("Anim.SampleWaistHold");
            if (seconds < 0.0F || !std::isfinite(seconds) || !slots || count < Mirror::Joints.size()) return;
            ThirdPersonPose(actor, slots, count, [&](const ActorBinding& b) {
                ApplyCarryPose(b, Mirror::CarrySlots(slots).data(), 1.0F, 0.0F);
            });
        }
        void SampleHeldToStow(unsigned actor, float seconds, float* const* slots, unsigned count) noexcept
        {
            SP_PROFILE_SCOPE("Anim.SampleHeldToStow");
            if (seconds < 0.0F || !std::isfinite(seconds) || !slots || count < Mirror::Joints.size()) return;
            const float frame = seconds * static_cast<float>(kLibraryFps);
            // Fade per-helmet waist-hold carrier offset smoothly out across F02..F12, and ramp
            // bulky-suit belt reach shift smoothly into the F16..F17 fly-through clip and back by F25.
            const float waistW = 1.0F - SmoothWeight((frame - 2.0F) / 10.0F);
            const float reachW = frame <= 2.0F ? 0.0F
                : (frame <= 16.0F ? SmoothWeight((frame - 2.0F) / 14.0F)
                : (frame <= 17.0F ? 1.0F : 1.0F - SmoothWeight((frame - 17.0F) / 8.0F)));
            // Pre-stow down-right hip glance (~220 ms smoothstep bell leading the F16 carabiner clip).
            const auto glance = Juice::EvaluateHipGlance(frame, 5.0F, 12.5F, 20.5F);
            ThirdPersonPose(actor, slots, count, [&](const ActorBinding& b) {
                ApplyCarryPose(b, Mirror::CarrySlots(slots).data(), waistW, frame, reachW);
                Juice::ApplyHeadNeckAdditive(slots[Mirror::Neck], slots[Mirror::Head], glance);
            });
        }
        void SampleStowToHeld(unsigned actor, float seconds, float* const* slots, unsigned count) noexcept
        {
            SP_PROFILE_SCOPE("Anim.SampleStowToHeld");
            if (seconds < 0.0F || !std::isfinite(seconds) || !slots || count < Mirror::Joints.size()) return;
            const float frame = seconds * static_cast<float>(kLibraryFps);
            // Hold bulky-suit belt reach shift across grab (F11) through the carabiner-coupled
            // pull to fly-through unclip (F21), then release smoothly and fade waist-hold tuck into F33.
            const float waistW = SmoothWeight((frame - 21.0F) / 11.0F);
            const float reachW = frame <= 11.0F ? SmoothWeight(frame / 11.0F)
                : (frame <= 21.0F ? 1.0F : 1.0F - SmoothWeight((frame - 21.0F) / 10.0F));
            // Pre-unstow down-right hip glance (~220 ms smoothstep bell across grab F11 -> unclip F21).
            const auto glance = Juice::EvaluateHipGlance(frame, 3.0F, 12.0F, 21.0F);
            ThirdPersonPose(actor, slots, count, [&](const ActorBinding& b) {
                ApplyCarryPose(b, Mirror::CarrySlots(slots).data(), waistW, 33.0F - frame, reachW);
                Juice::ApplyHeadNeckAdditive(slots[Mirror::Neck], slots[Mirror::Head], glance);
            });
        }
        void SampleHeldToStowTucked(unsigned actor, float seconds, float* const* slots, unsigned count) noexcept
        {
            SP_PROFILE_SCOPE("Anim.SampleHeldToStowTucked");
            if (seconds < 0.0F || !std::isfinite(seconds) || !slots || count < kTetherArmBones) return;
            const float frame = seconds * static_cast<float>(kLibraryFps);
            const float w = 1.0F - SmoothWeight((frame - 2.0F) / 14.0F);
            if (w <= 0.0F) return;
            WithBoundActor(actor, [&](const ActorBinding& b) {
                ApplyCarryPose(b, slots, w, frame);
            });
        }
        void SampleStowToHeldTucked(unsigned actor, float seconds, float* const* slots, unsigned count) noexcept
        {
            SP_PROFILE_SCOPE("Anim.SampleStowToHeldTucked");
            if (seconds < 0.0F || !std::isfinite(seconds) || !slots || count < kTetherArmBones) return;
            const float frame = seconds * static_cast<float>(kLibraryFps);
            const float w = SmoothWeight((frame - 15.0F) / 9.0F);
            if (w <= 0.0F) return;
            WithBoundActor(actor, [&](const ActorBinding& b) {
                ApplyCarryPose(b, slots, w, 24.0F - frame);
            });
        }
        template <EquipClip Clip> void SampleEquip(unsigned actor, float seconds, float* const* slots, unsigned count) noexcept
        {
            SP_PROFILE_SCOPE(Clip == EquipClip::Lin ? "Anim.SampleEquip.Lin" : "Anim.SampleEquip.Heller");
            if (seconds < 0.0F || !std::isfinite(seconds) || !slots || count < kEquipBones) return;
            constexpr float kWaistFadeFrames = Clip == EquipClip::Lin ? 28.0F : 20.0F;
            const float frame = seconds * static_cast<float>(kLibraryFps);
            ThirdPersonPose(actor, slots, count, [&](const ActorBinding& b) {
                if (b.motion) b.motion->ApplyEquip(Clip, seconds, slots, static_cast<unsigned>(kEquipBones));
                if (frame < kWaistFadeFrames && b.hasWaistHoldPose && slots[kShellBone]) {
                    const float w = 1.0F - SmoothWeight(frame / kWaistFadeFrames);
                    ApplyWaistHoldCarrierPose(slots[kShellBone], b.waistHoldPose, w);
                }
            });
        }
        template <EquipClip Clip, bool BeltClip, int OutSpliceFrame, int FrameOffset>
        void SampleStowedToHead(unsigned actor, float seconds, float* const* slots, unsigned count) noexcept
        {
            SP_PROFILE_SCOPE(BeltClip ? "Anim.SampleStowedToHead.Belt" : "Anim.SampleStowedToHead.Tucked");
            if (seconds < 0.0F || !std::isfinite(seconds) || !slots || count < kEquipBones) return;
            const float frame = seconds * static_cast<float>(kLibraryFps);
            const float srcFrame = frame - static_cast<float>(FrameOffset);

            // Belt-clip prefix (F00..F31): apply bulky-suit belt reach shift across grab (F11) through
            // unclip (F21), fading cleanly to zero by F31 (well before the OutSpliceFrame=42 join).
            const float reachW = BeltClip
                ? (frame <= 11.0F ? SmoothWeight(frame / 11.0F)
                : (frame <= 21.0F ? 1.0F : 1.0F - SmoothWeight((frame - 21.0F) / 10.0F)))
                : 0.0F;
            const bool inTail = frame >= static_cast<float>(OutSpliceFrame);
            const bool hasGlance = count >= kStowedToHeadBones;
            ThirdPersonPose(actor, slots, count, [&](const ActorBinding& b) {
                if (reachW > 0.0F && b.hasTetherReachDelta) {
                    (void)ApplyTetherReachShift(slots + 3, 3, b.tetherReachDelta, reachW);
                }
                if (inTail && b.motion) {
                    const float srcSeconds = srcFrame / static_cast<float>(kLibraryFps);
                    const float entryBlend = SmoothWeight((frame - static_cast<float>(OutSpliceFrame)) / 6.0F);
                    b.motion->ApplyEquip(Clip, srcSeconds, slots, static_cast<unsigned>(kEquipBones), entryBlend);
                }
                if (hasGlance) {
                    const auto glance = BeltClip
                        ? Juice::EvaluateHipGlance(frame, 3.0F, 12.0F, 21.0F)
                        : Juice::EvaluateHipGlance(frame, 5.0F, 14.0F, 23.0F);
                    Juice::ApplyHeadNeckAdditive(slots[Mirror::Neck], slots[Mirror::Head], glance);
                }
            });
        }
        template <bool Equip> void SampleFirstPerson(unsigned actor, float seconds, float* const* slots, unsigned count) noexcept
        {
            SP_PROFILE_SCOPE(Equip ? "Anim.SampleFirstPerson.Equip" : "Anim.SampleFirstPerson.Remove");
            WithBoundActor(actor, [&](const ActorBinding& b) {
                if (b.motion) {
                    SP_PROFILE_SCOPE("Anim.FirstPersonMotion");
                    b.motion->ApplyFirstPerson(seconds, Equip, slots, count);
                }
            });
        }
        RE::TESObjectCELL* LookupStudioCell()
        {
            static const RE::BSFixedString kStudioCell{ "SPHelmetStudio" };
            return RE::TESForm::LookupByEditorID<RE::TESObjectCELL>(kStudioCell);
        }
        Json ProfileJson(const Entry& e)
        {
            Json j = WriteAdjustment(e.edit);
            j["schema"] = 1;
            j["baseGrip"] = e.preset;
            j["wornMeshes"] = e.meshes;
            if (!e.ground.empty()) j["ground"] = e.ground;
            if (e.alignment) j["carriedAlignment"] = *e.alignment;
            return j;
        }
        std::string ExportName(const Entry& e, const Entry* other = nullptr)
        {
            uint64_t hash = 14695981039346656037ULL;
            auto append = [&](std::string_view bytes) {
                for (unsigned char c : bytes) {
                    hash ^= c;
                    hash *= 1099511628211ULL;
                }
            };
            auto appendModel = [&](const Entry& model) {
                for (const auto& mesh : model.meshes) {
                    append(mesh);
                    append("\n");
                }
                append(model.ground);
            };
            appendModel(e);
            if (other) {
                append("\n");
                appendModel(*other);
            }
            return std::format("90-studio-{:016x}.json", hash);
        }
        std::filesystem::path Save(const Entry& e, const Entry& other)
        {
            const auto logs = SFSE::log::log_directory();
            if (!logs) throw std::runtime_error("Starfield documents directory unavailable");
            const auto root = logs->parent_path() / "HelmetStudio/Exports" / PluginPaths::kFolder / "HelmetGrips";
            std::filesystem::create_directories(root);
            const bool distinct = !other.meshes.empty() && other.meshes != e.meshes;
            const bool currentFirst = !distinct || e.meshes < other.meshes;
            const auto file = root / (!distinct ? ExportName(e) : currentFirst ? ExportName(e, &other) : ExportName(other, &e));
            Json document = ProfileJson(e);
            if (distinct) {
                // Each body variant keeps its own grip and ground transform. Prior exports
                // take precedence over the installed copy during an author's editing session.
                std::optional<Entry> sibling;
                auto collect = [&](const std::vector<Entry>& rows) {
                    for (const auto& row : rows)
                        if (row.meshes == other.meshes && row.ground == other.ground) sibling = row;
                };
                collect(g_overrides);
                for (const auto& path : { root / ExportName(other), file })
                    if (std::filesystem::exists(path)) collect(ReadProfiles(path));
                if (sibling) {
                    auto secondary = ProfileJson(*sibling);
                    if (!currentFirst) document.swap(secondary);
                    document["variants"] = Json::array({ std::move(secondary) });
                }
            }
            auto temp = file;
            temp += ".tmp";
            std::ofstream out(temp, std::ios::binary | std::ios::trunc);
            out << document.dump(2) << '\n';
            out.close();
            std::error_code error;
            if (out) std::filesystem::rename(temp, file, error);
            if (!out || error) throw std::runtime_error("unable to export grip profile");
            return file;
        }
        Entry SelectEntry(RE::Actor* actor, RE::TESObjectARMO* armor, bool removal, const HelmetModelFit* fit)
        {
            auto e = Resolve(Identify(actor, armor), armor, fit, armor != nullptr);
            if (removal && actor->formID == kPlayerFormID && g_nextRemoval) {
                const auto draft = std::exchange(g_nextRemoval, std::nullopt);
                auto* room = LookupStudioCell();
                if (room && actor->parentCell == room && armor && draft->form == armor->formID && e.meshes == draft->selected.meshes &&
                    e.female == draft->selected.female)
                    e = draft->selected;
            }
            return e;
        }
    } // namespace
    std::uint64_t FitRevision(RE::Actor* actor)
    {
        const bool draft =
            g_studio.form && actor && actor->formID == kPlayerFormID && actor->parentCell && actor->parentCell->formID == g_studio.cell;
        return g_fitRevision * 2 + draft;
    }
    std::optional<CarriedAlignment> CarriedFit(RE::Actor* actor, RE::TESObjectARMO* armor)
    {
        if (!armor || !actor || (g_overrides.empty() && !g_studio.form)) return {};
        try {
            const auto identity = Identify(actor, armor);
            if ((FitRevision(actor) & 1) && g_studio.form == armor->formID && g_studio.selected.female == identity.female &&
                g_studio.selected.meshes == identity.meshes && g_studio.selected.ground == identity.ground)
                return g_studio.selected.alignment;
            return InstalledAlignment(identity);
        } catch (const std::exception& e) {
            REX::WARN("[HelmetFit] model identification: {}", e.what());
            return {};
        }
    }
    std::atomic_bool g_hasPendingFitWork{ false };
    bool HasPendingRuntimeFit() noexcept { return g_hasPendingFitWork.load(std::memory_order_acquire); }
    std::uint64_t CompletedFits() { return g_completedFits; }
    std::uint64_t CompletedSuitMeasures() { return g_completedSuitMeasures; }

    void CollectRuntimeFit()
    {
        if (!g_hasPendingFitWork.load(std::memory_order_acquire)) return;
        if (auto finished = FitWorker().Poll()) {
            if (finished->error) REX::WARN("[HelmetFit] geometric worker failed for '{}'", finished->key);
            REX::INFO("[HelmetFit] geometric worker '{}' {:.3f} ms, matched={}", finished->key, finished->workerMs,
                finished->fit.has_value());
            if (g_runtimeFitCache.size() >= 256) g_runtimeFitCache.clear();
            g_runtimeFitCache.emplace(std::move(finished->key), finished->fit ? std::optional{ finished->fit->fit } : std::nullopt);
            ++g_completedFits;
        }

        // Advance staged spacesuit VFS reads (at most 1 NIF per frame) and collect completed off-thread measurements.
        try {
            SuitHipWorker().StepStage([](const std::string& path) { return ReadResourceBytes(path); });
        } catch (const std::exception& e) {
            REX::WARN("[Proxy] suit hip measurement staging failed: {}", e.what());
        }
        if (auto finished = SuitHipWorker().Poll()) {
            if (finished->error) REX::WARN("[Proxy] suit hip measurement worker failed for {:08X}", finished->suitForm);
            const auto& base = finished->profile;
            if (g_suitHipCache.size() >= 128) g_suitHipCache.clear();
            g_suitHipCache.emplace(finished->key, base);
            ++g_completedSuitMeasures;
            std::string skinSummary;
            for (std::size_t i = 0; i < kBeltSkinBoneCount; ++i) {
                if (base.beltSkinWeights[i] < 0.01F) continue;
                if (!skinSummary.empty()) skinSummary.push_back(',');
                skinSummary += BeltSkinBoneName(static_cast<BeltSkinBone>(i));
                skinSummary.push_back('=');
                skinSummary += std::to_string(static_cast<int>(std::lround(base.beltSkinWeights[i] * 100.0F)));
                skinSummary.push_back('%');
            }
            constexpr float kRadToDeg = 180.0F / 3.14159265F;
            REX::DEBUG("[Proxy] measured spacesuit {:08X} ({}) belt={:.1f}mm upperHip={:.1f}mm lowerHip={:.1f}mm "
                       "normal=({:.1f},{:+.1f})deg skin=[{}] morph={}({:+.1f}/{:+.1f}/{:+.1f}mm) measured={} worker={:.2f}ms",
                finished->suitForm, finished->female ? "F" : "M",
                base.beltRadius * 1000.0F, base.upperHipRadius * 1000.0F, base.lowerHipRadius * 1000.0F,
                base.beltNormalAzRad * kRadToDeg, base.beltNormalPitchRad * kRadToDeg,
                skinSummary, base.morphMeasured ? "mdat" : "fallback",
                base.morphHeavyDelta * 1000.0F, base.morphMuscularDelta * 1000.0F, base.morphThinDelta * 1000.0F,
                base.measured, finished->workerMs);
        }
        if (!FitWorker().Busy() && !SuitHipWorker().Busy()) {
            g_hasPendingFitWork.store(false, std::memory_order_release);
        }
    }

    std::optional<HelmetModelFit> RuntimeHelmetFit(std::string_view ground, std::span<const std::string> wornPaths, bool& pending)
    {
        pending = false;
        const auto normGround = NormalizeModelPath(ground);
        if (!IsValidMeshPath(normGround) || IsSuitContainerModel(normGround)) return {};
        std::vector<std::string> normWorn;
        normWorn.reserve(wornPaths.size());
        for (const auto& w : wornPaths) {
            auto p = NormalizeModelPath(w);
            if (IsValidMeshPath(p)) normWorn.push_back(std::move(p));
        }
        if (normWorn.empty()) return {};
        std::ranges::sort(normWorn);
        normWorn.erase(std::unique(normWorn.begin(), normWorn.end()), normWorn.end());

        std::string key = normGround;
        for (const auto& w : normWorn) {
            key.push_back('|');
            key += w;
        }
        if (const auto it = g_runtimeFitCache.find(key); it != g_runtimeFitCache.end()) return it->second;
        if (FitWorker().Busy()) {
            pending = true;
            return {};
        }

        std::optional<HelmetModelFit> result;
        if (const auto* asset = CachedGround(normGround)) {
            SP_PROFILE_SCOPE("Fit.RuntimeSolve");
            FrameProfiler::Scope scope{ PerfZone::RuntimeFitSolve };
            GeometricHelmetFitJob geometric;
            if (auto solved = PrepareRuntimeHelmetFit(asset->partVertices, normWorn,
                    [](const std::string& path) { return ReadResourceBytes(path); }, geometric)) {
                const auto& r = solved->fit.rotation;
                const double cosA = std::clamp((double(r[0]) + r[4] + r[8] - 1.0) * 0.5, -1.0, 1.0);
                const double deg = std::acos(cosA) * (180.0 / std::numbers::pi);
                REX::INFO("[HelmetFit] {} '{}' <-> '{}' (err={:.2f}mm, rev={:.0f}%, verts={}) T=({:+.1f}, {:+.1f}, {:+.1f})mm rot={:.2f}deg",
                    solved->fit.id, normGround, solved->matchedWorn, solved->residualMm,
                    solved->reverseCoverage * 100.0F, solved->rigidVertices,
                    solved->fit.translation[0] * 1000.0F, solved->fit.translation[1] * 1000.0F,
                    solved->fit.translation[2] * 1000.0F, deg);
                result = solved->fit;
            } else if (geometric) {
                try {
                    pending = FitWorker().Start(key, std::move(geometric));
                    if (pending) {
                        g_hasPendingFitWork.store(true, std::memory_order_release);
                        return {};
                    }
                } catch (const std::system_error& e) {
                    REX::WARN("[HelmetFit] could not start geometric fit for '{}': {}", key, e.what());
                }
            }
        }
        if (g_runtimeFitCache.size() >= 256) g_runtimeFitCache.clear();
        g_runtimeFitCache.emplace(std::move(key), result);
        return result;
    }
    std::optional<HelmetModelFit> AutoCenterFit(std::string_view ground)
    {
        const auto* profile = CachedHelmetProfile(NormalizeModelPath(ground), nullptr);
        return profile ? EstimateAutoCenterFit(*profile) : std::nullopt;
    }
    std::optional<std::array<float, 3>> HipClearanceOffset(RE::TESObjectARMO* armor, const HelmetModelFit* fit)
    {
        if (!armor) return {};
        const char* ground = armor->worldModels[0].model.c_str();
        if (!ground || !*ground) return {};
        const auto* profile = CachedHelmetProfile(NormalizeModelPath(ground), fit);
        return profile ? EstimateHipClearanceOffset(*profile) : std::nullopt;
    }
    const HelmetProfile* CachedProfileForHelmet(RE::TESObjectARMO* armor, const HelmetModelFit* fit)
    {
        if (!armor) return nullptr;
        const char* ground = armor->worldModels[0].model.c_str();
        if (!ground || !*ground) return nullptr;
        return CachedHelmetProfile(NormalizeModelPath(ground), fit);
    }
    RE::TESObjectARMO* EquippedSuit(RE::Actor* actor)
    {
        if (!actor) return nullptr;

        constexpr RE::TESFormID kSpacesuitBodyKeywordID = 0x0023C7C0;
        constexpr RE::TESFormID kSpacesuitHelmetKeywordID = 0x0023C7C1;
        auto* suitKeyword = RE::TESForm::LookupByID<RE::BGSKeyword>(kSpacesuitBodyKeywordID);
        auto* helmetKeyword = RE::TESForm::LookupByID<RE::BGSKeyword>(kSpacesuitHelmetKeywordID);
        const auto* npc = actor->GetNPC();
        const bool female = npc && npc->IsFemale();
        const auto hasWornMesh = [&](const RE::TESObjectARMO& armor) {
            for (const auto& entry : armor.modelArray) {
                const auto* addon = entry.armorAddon;
                if (!addon) continue;
                const char* primary = addon->bipedModel[female ? 1 : 0].model.c_str();
                const char* fallback = addon->bipedModel[0].model.c_str();
                const char* raw = (primary && *primary) ? primary : fallback;
                if (!raw || !*raw) continue;
                const auto norm = NormalizeModelPath(raw);
                if (!IsValidMeshPath(norm)) continue;
                if (norm.find("_1st") != std::string::npos || norm.find("1stperson") != std::string::npos) continue;
                return true;
            }
            return false;
        };
        RE::TESObjectARMO* suitArmor{};
        int bestSuitRank = -1;
        if (suitKeyword) {
            actor->ForEachEquippedItem([&](const RE::BGSInventoryItem& item) {
                auto* armor = item.object ? item.object->As<RE::TESObjectARMO>() : nullptr;
                if (!armor || !armor->HasKeyword(suitKeyword)) return RE::BSContainer::ForEachResult::kContinue;
                const bool hasHelmet = helmetKeyword && armor->HasKeyword(helmetKeyword);
                if (hasHelmet && bestSuitRank >= 1) return RE::BSContainer::ForEachResult::kContinue;
                const int rank = SpacesuitBodyCandidateRank({
                    .hasBody = true,
                    .hasHelmet = hasHelmet,
                    .hasWornModel = hasWornMesh(*armor)
                });
                if (rank > bestSuitRank) {
                    bestSuitRank = rank;
                    suitArmor = armor;
                    if (bestSuitRank >= kMaxSpacesuitBodyCandidateRank) {
                        return RE::BSContainer::ForEachResult::kStop;
                    }
                }
                return RE::BSContainer::ForEachResult::kContinue;
            });
        }

        return suitArmor;
    }

    SuitHipProfile ResolveSuitHipProfile(RE::Actor* actor, const RE::TESObjectARMO* suitArmor, bool* outPending)
    {
        if (outPending) *outPending = false;
        SuitHipProfile base{};
        if (!actor) return base;
        const auto* npc = actor->GetNPC();
        const bool female = npc && npc->IsFemale();
        BodyMorphWeights morph{};
        if (npc) {
            morph.thin = npc->morphWeight.thin;
            morph.muscular = npc->morphWeight.muscular;
            morph.heavy = npc->morphWeight.fat;
        }
        if (!suitArmor) return ApplyBodyMorphToSuitProfile(base, morph);

        std::vector<std::string> wornPaths;
        std::vector<std::string> unfilteredPaths;
        for (const auto& entry : suitArmor->modelArray) {
            const auto* addon = entry.armorAddon;
            if (!addon) continue;
            const char* primary = addon->bipedModel[female ? 1 : 0].model.c_str();
            const char* fallback = addon->bipedModel[0].model.c_str();
            const char* raw = (primary && *primary) ? primary : fallback;
            if (!raw || !*raw) continue;
            auto norm = NormalizeModelPath(raw);
            if (!IsValidMeshPath(norm)) continue;
            if (norm.find("_1st") != std::string::npos || norm.find("1stperson") != std::string::npos) continue;
            if (!IsLikelyNonWaistSuitMesh(norm)) wornPaths.push_back(norm);
            unfilteredPaths.push_back(std::move(norm));
        }
        // Fallback if a custom modded suit only had filenames matching non-waist filter tokens.
        if (wornPaths.empty()) wornPaths = std::move(unfilteredPaths);

        if (!wornPaths.empty()) {
            std::ranges::sort(wornPaths);
            wornPaths.erase(std::unique(wornPaths.begin(), wornPaths.end()), wornPaths.end());

            std::string key = female ? "F" : "M";
            for (const auto& p : wornPaths) {
                key.push_back('|');
                key += p;
            }
            if (const auto it = g_suitHipCache.find(key); it != g_suitHipCache.end()) {
                base = it->second;
            } else {
                // Schedule staged VFS preload (1 NIF/frame) + off-thread CPU measurement so equipping
                // a new suit never hits the game thread with a multi-millisecond synchronous raycast stall.
                if (!SuitHipWorker().Busy()) {
                    if (SuitHipWorker().Start(std::move(key), suitArmor->formID, female, std::move(wornPaths))) {
                        g_hasPendingFitWork.store(true, std::memory_order_release);
                    }
                }
                if (outPending) *outPending = true;
            }
        }
        return ApplyBodyMorphToSuitProfile(base, morph);
    }
    bool HasSkinnedGroundModel(std::string_view ground, GroundCheck check)
    {
        const auto normGround = NormalizeModelPath(ground);
        if (!IsValidMeshPath(normGround) || IsSuitContainerModel(normGround)) return false;
        if (const auto it = g_groundSkinnedCache.find(normGround); it != g_groundSkinnedCache.end()) return it->second;
        if (g_missingGrounds.contains(normGround)) return false;
        (void)CachedGround(normGround, check);
        const auto it = g_groundSkinnedCache.find(normGround);
        return it != g_groundSkinnedCache.end() && it->second;
    }
    void Clear(unsigned actor)
    {
        const auto current = g_bindings.load();
        if (!current || std::ranges::find(*current, actor, &ActorBinding::actor) == current->end()) return;
        auto next = std::make_shared<Bindings>(*current);
        std::erase_if(*next, [actor](const auto& entry) { return entry.actor == actor; });
        const bool nonEmpty = !next->empty();
        g_bindings.store(nonEmpty ? std::move(next) : nullptr);
        g_hasBindings.store(nonEmpty, std::memory_order_release);
    }
    void ResetWorld()
    {
        g_hasBindings.store(false, std::memory_order_release);
        g_bindings.store(nullptr);
        g_studio = {};
        ++g_fitRevision;
        g_nextRemoval.reset();
    }
    namespace
    {
        std::uint64_t Fnv1a64(std::span<const std::uint8_t> bytes) noexcept
        {
            std::uint64_t h = 14695981039346656037ULL;
            for (const auto b : bytes) {
                h ^= b;
                h *= 1099511628211ULL;
            }
            return h;
        }

        std::filesystem::path GripCachePath()
        {
            if (const auto logs = SFSE::log::log_directory()) {
                return logs->parent_path() / "SuitProtocol" / "cache" / "grip-library.bin";
            }
            return {};
        }

        constexpr char kGripCacheMagic[4] = { 'S', 'P', 'G', 'C' };
        constexpr std::uint32_t kGripCacheVersion = 1;

        template <class T>
        void CacheWritePod(std::vector<std::uint8_t>& out, const T& val)
        {
            const auto off = out.size();
            out.resize(off + sizeof(T));
            std::memcpy(out.data() + off, &val, sizeof(T));
        }

        void CacheWriteStr(std::vector<std::uint8_t>& out, std::string_view s)
        {
            CacheWritePod(out, static_cast<std::uint32_t>(s.size()));
            out.insert(out.end(), s.begin(), s.end());
        }

        struct CacheReader
        {
            std::span<const std::uint8_t> data;
            std::size_t pos{};

            template <class T>
            bool ReadPod(T& out) noexcept
            {
                if (sizeof(T) > data.size() - pos) return false;
                std::memcpy(&out, data.data() + pos, sizeof(T));
                pos += sizeof(T);
                return true;
            }

            bool ReadStr(std::string& out, std::uint32_t maxLen = 4096)
            {
                std::uint32_t len{};
                if (!ReadPod(len) || len > maxLen || len > data.size() - pos) return false;
                out.assign(reinterpret_cast<const char*>(data.data() + pos), len);
                pos += len;
                return true;
            }
        };

        bool TryLoadGripCache(const std::filesystem::path& cachePath,
                              std::uint64_t sourceSize,
                              std::uint64_t sourceHash,
                              std::array<std::string, kOutputBones>& outNames)
        {
            if (cachePath.empty()) return false;
            std::error_code ec;
            const auto fileSize = std::filesystem::file_size(cachePath, ec);
            if (ec || fileSize < 32 || fileSize > 64ULL * 1024ULL * 1024ULL) return false;
            std::vector<std::uint8_t> buf(static_cast<std::size_t>(fileSize));
            std::ifstream in(cachePath, std::ios::binary);
            if (!in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()))) return false;

            CacheReader r{ buf, 0 };
            char magic[4]{};
            std::uint32_t ver{};
            std::uint64_t cachedSize{}, cachedHash{};
            if (!r.ReadPod(magic) || std::memcmp(magic, kGripCacheMagic, 4) != 0 ||
                !r.ReadPod(ver) || ver != kGripCacheVersion ||
                !r.ReadPod(cachedSize) || cachedSize != sourceSize ||
                !r.ReadPod(cachedHash) || cachedHash != sourceHash) {
                return false;
            }
            std::array<std::string, kOutputBones> names{};
            for (auto& n : names) {
                if (!r.ReadStr(n, 256) || n.empty()) return false;
            }
            std::uint32_t labelCount{};
            if (!r.ReadPod(labelCount) || labelCount > 4096) return false;
            Json labels = Json::object();
            for (std::uint32_t i = 0; i < labelCount; ++i) {
                std::string k, v;
                if (!r.ReadStr(k, 256) || !r.ReadStr(v, 512)) return false;
                labels[std::move(k)] = std::move(v);
            }
            std::uint32_t matchCount{};
            if (!r.ReadPod(matchCount) || matchCount > 8192) return false;
            std::vector<Entry> defaults;
            defaults.reserve(matchCount);
            for (std::uint32_t i = 0; i < matchCount; ++i) {
                Entry e{};
                std::uint32_t meshCount{};
                if (!r.ReadPod(meshCount) || meshCount > 256) return false;
                e.meshes.resize(meshCount);
                for (auto& m : e.meshes) {
                    if (!r.ReadStr(m, 1024)) return false;
                }
                if (!r.ReadStr(e.ground, 1024) || !r.ReadStr(e.preset, 256)) return false;
                if (!r.ReadPod(e.edit.hands) || !r.ReadPod(e.edit.liftClearanceMm)) return false;
                std::uint8_t flags{};
                if (!r.ReadPod(flags)) return false;
                e.edit.wideBrim = (flags & 1U) != 0;
                e.female = (flags & 2U) != 0;
                if ((flags & 4U) != 0) {
                    CarriedAlignment ca{};
                    if (!r.ReadPod(ca.positionMm) || !r.ReadPod(ca.rotationDegrees)) return false;
                    e.alignment = ca;
                }
                defaults.push_back(std::move(e));
            }
            std::uint32_t libSize{};
            if (!r.ReadPod(libSize) || libSize > buf.size() - r.pos || r.pos + libSize != buf.size()) return false;
            auto lib = CompiledLibrary::Deserialize(std::span<const std::uint8_t>(buf.data() + r.pos, libSize));
            if (!lib) return false;

            g_library = std::move(*lib);
            g_presetLabels = std::move(labels);
            g_defaults = std::move(defaults);
            outNames = std::move(names);
            return true;
        }

        void SaveGripCache(const std::filesystem::path& cachePath,
                           std::uint64_t sourceSize,
                           std::uint64_t sourceHash,
                           const std::array<std::string, kOutputBones>& names)
        {
            if (cachePath.empty() || !g_library) return;
            std::vector<std::uint8_t> libBlob;
            if (!g_library.Serialize(libBlob)) return;
            std::vector<std::uint8_t> out;
            out.reserve(libBlob.size() + 64 * 1024);
            out.insert(out.end(), std::begin(kGripCacheMagic), std::end(kGripCacheMagic));
            CacheWritePod(out, kGripCacheVersion);
            CacheWritePod(out, sourceSize);
            CacheWritePod(out, sourceHash);
            for (const auto& n : names) CacheWriteStr(out, n);
            const std::uint32_t labelCount = g_presetLabels.is_object() ? static_cast<std::uint32_t>(g_presetLabels.size()) : 0U;
            CacheWritePod(out, labelCount);
            if (g_presetLabels.is_object()) {
                for (const auto& [k, v] : g_presetLabels.items()) {
                    CacheWriteStr(out, k);
                    CacheWriteStr(out, v.is_string() ? v.get_ref<const std::string&>() : std::string{});
                }
            }
            CacheWritePod(out, static_cast<std::uint32_t>(g_defaults.size()));
            for (const auto& e : g_defaults) {
                CacheWritePod(out, static_cast<std::uint32_t>(e.meshes.size()));
                for (const auto& m : e.meshes) CacheWriteStr(out, m);
                CacheWriteStr(out, e.ground);
                CacheWriteStr(out, e.preset);
                CacheWritePod(out, e.edit.hands);
                CacheWritePod(out, e.edit.liftClearanceMm);
                const std::uint8_t flags = (e.edit.wideBrim ? 1U : 0U) | (e.female ? 2U : 0U) | (e.alignment ? 4U : 0U);
                CacheWritePod(out, flags);
                if (e.alignment) {
                    CacheWritePod(out, e.alignment->positionMm);
                    CacheWritePod(out, e.alignment->rotationDegrees);
                }
            }
            CacheWritePod(out, static_cast<std::uint32_t>(libBlob.size()));
            out.insert(out.end(), libBlob.begin(), libBlob.end());

            std::error_code ec;
            std::filesystem::create_directories(cachePath.parent_path(), ec);
            auto tmpPath = cachePath;
            tmpPath += ".tmp";
            {
                std::ofstream f(tmpPath, std::ios::binary | std::ios::trunc);
                if (!f.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()))) return;
            }
            std::filesystem::rename(tmpPath, cachePath, ec);
            if (ec) std::filesystem::remove(tmpPath, ec);
        }
    } // namespace

    bool Install()
    {
        try {
            const auto libraryPath = PluginPaths::Data() / "grip-library.json";
            std::string rawJson;
            {
                std::ifstream in(libraryPath, std::ios::binary | std::ios::ate);
                if (!in) throw std::runtime_error("missing grip-library.json");
                const auto sz = in.tellg();
                if (sz <= 0) throw std::runtime_error("empty grip-library.json");
                rawJson.resize(static_cast<std::size_t>(sz));
                in.seekg(0);
                if (!in.read(rawJson.data(), sz)) throw std::runtime_error("failed to read grip-library.json");
            }
            const auto sourceBytes = std::span<const std::uint8_t>(
                reinterpret_cast<const std::uint8_t*>(rawJson.data()), rawJson.size());
            const std::uint64_t sourceSize = sourceBytes.size();
            const std::uint64_t sourceHash = Fnv1a64(sourceBytes);
            const auto cachePath = GripCachePath();

            std::array<std::string, kOutputBones> names{};
            bool cacheHit = TryLoadGripCache(cachePath, sourceSize, sourceHash, names);
            if (!cacheHit) {
                const auto libraryJson = Json::parse(rawJson);
                if (libraryJson.at("schema") != 1 || libraryJson.at("fps") != kLibraryFps || libraryJson.at("first") != kGripFirstFrame)
                    throw std::runtime_error("invalid grip library");
                g_library = CompileLibrary(libraryJson);
                g_presetLabels = libraryJson.at("labels");
                g_defaults.clear();
                for (const auto& j : libraryJson.at("matches")) g_defaults.push_back(ParseEntry(j));
                names = libraryJson.at("output").get<std::array<std::string, kOutputBones>>();
                SaveGripCache(cachePath, sourceSize, sourceHash, names);
            }
            ReadOverrides();
            auto module = REX::W32::GetModuleHandleW(L"OSF Animation.dll");
            auto fn =
                module ? reinterpret_cast<OSF::API::RegisterClipPose>(REX::W32::GetProcAddress(module, "OSF_RegisterClipPoseV1")) : nullptr;
            if (!std::equal(names.begin(), names.end(), Mirror::Joints.begin()))
                throw std::runtime_error("Unexpected grip-library joint order");
            const auto registerThirdPerson = [fn](const char* file, OSF::API::ClipPoseCallback sample) {
                return fn && fn(file, Mirror::Joints.data(), static_cast<unsigned>(Mirror::Joints.size()), sample);
            };
            g_ready = registerThirdPerson(kGripResource, SampleGrip);
            g_leftReady = false;
            if (g_ready && g_library.HasEquipReference()) {
                const bool lin = registerThirdPerson("OSF/SuitProtocol/Animations/helmet_held_to_head.af", SampleEquip<EquipClip::Lin>);
                const bool heller = registerThirdPerson("OSF/SuitProtocol/Animations/helmet_held_to_head_heller.af", SampleEquip<EquipClip::Heller>);
                const bool contLin = registerThirdPerson(
                    "OSF/SuitProtocol/Animations/helmet_stowed_to_head.af",
                    SampleStowedToHead<EquipClip::Lin, true, kContinuousLinOutSplice, kContinuousLinFrameOffset>);
                const bool contHeller = registerThirdPerson(
                    "OSF/SuitProtocol/Animations/helmet_stowed_to_head_heller.af",
                    SampleStowedToHead<EquipClip::Heller, true, kContinuousHellerOutSplice, kContinuousHellerFrameOffset>);
                g_leftReady = lin && heller && contLin && contHeller;
                const bool contTuckedLin = fn(
                    "OSF/SuitProtocol/Animations/helmet_stowed_to_head_tucked.af",
                    Mirror::Joints.data(), kStowedToHeadBones,
                    SampleStowedToHead<EquipClip::Lin, false, kContinuousTuckedLinOutSplice, kContinuousTuckedLinFrameOffset>);
                const bool contTuckedHeller = fn(
                    "OSF/SuitProtocol/Animations/helmet_stowed_to_head_heller_tucked.af",
                    Mirror::Joints.data(), kStowedToHeadBones,
                    SampleStowedToHead<EquipClip::Heller, false, kContinuousTuckedHellerOutSplice, kContinuousTuckedHellerFrameOffset>);
                if (!(lin && heller && contLin && contHeller && contTuckedLin && contTuckedHeller)) {
                    REX::WARN("[HelmetGrip] equip playback registration incomplete: Lin={} Heller={} Continuous=({},{}) Tucked=({},{})",
                        lin, heller, contLin, contHeller, contTuckedLin, contTuckedHeller);
                } else {
                    REX::DEBUG("[HelmetGrip] equip playback Lin={} Heller={} Continuous=({},{}) Tucked=({},{})",
                        lin, heller, contLin, contHeller, contTuckedLin, contTuckedHeller);
                }
            }
            if (g_ready) {
                const bool hold = registerThirdPerson("OSF/SuitProtocol/Animations/helmet_hold.af", SampleWaistHold);
                const bool toStow = registerThirdPerson("OSF/SuitProtocol/Animations/helmet_held_to_stow.af", SampleHeldToStow);
                const bool fromStow = registerThirdPerson("OSF/SuitProtocol/Animations/helmet_stow_to_held.af", SampleStowToHeld);
                g_leftReady = g_leftReady && hold && toStow && fromStow;
                const char* stowGlance[]{ "R_Biceps", "R_Forearm", "R_Wrist", "R_AnimObject1" };
                const bool toStowTucked = fn("OSF/SuitProtocol/Animations/helmet_held_to_stow_tucked.af",
                    stowGlance, kTetherArmBones, SampleHeldToStowTucked);
                const bool fromStowTucked = fn("OSF/SuitProtocol/Animations/helmet_stow_to_held_tucked.af",
                    stowGlance, kTetherArmBones, SampleStowToHeldTucked);
                if (!(hold && toStow && fromStow && toStowTucked && fromStowTucked)) {
                    REX::WARN("[HelmetGrip] waist-hold playback registration incomplete: Hold={} HeldToStow={} StowToHeld={} Tucked=({},{})",
                        hold, toStow, fromStow, toStowTucked, fromStowTucked);
                } else {
                    REX::DEBUG("[HelmetGrip] waist-hold playback Hold={} HeldToStow={} StowToHeld={} Tucked=({},{})",
                        hold, toStow, fromStow, toStowTucked, fromStowTucked);
                }

                std::array<const char*, kFirstPersonBones> fpPointers{};
                fpPointers[0] = "L_Clavicle";
                fpPointers[1] = "R_Clavicle";
                for (size_t i = 0; i < names.size(); ++i) fpPointers[2 + i] = names[i].c_str();
                const bool fpEquip = fn("OSF/SuitProtocol/Animations/helmet_1p_equip.af", fpPointers.data(),
                    kFirstPersonBones, SampleFirstPerson<true>);
                const bool fpRemove = fn("OSF/SuitProtocol/Animations/helmet_1p_remove.af", fpPointers.data(),
                    kFirstPersonBones, SampleFirstPerson<false>);
                if (!(fpEquip && fpRemove)) {
                    REX::WARN("[HelmetGrip] first-person playback registration incomplete: Equip={} Remove={}", fpEquip, fpRemove);
                } else {
                    REX::DEBUG("[HelmetGrip] first-person playback Equip={} Remove={}", fpEquip, fpRemove);
                }
            }
            REX::INFO("[HelmetGrip] shared playback {} (leftHand={}, {} fitted profiles, cache={})",
                g_ready, g_leftReady, g_defaults.size(), cacheHit ? "hit" : "built");
            return g_ready;
        } catch (const std::exception& e) {
            REX::WARN("[HelmetGrip] {}", e.what());
            return false;
        }
    }
    bool Select(RE::Actor* actor,
                RE::TESObjectARMO* armor,
                bool removal,
                const HelmetModelFit* fit,
                const std::array<float, 3>& tetherReachDeltaActor, bool leftHand)
    {
        if (!actor || !g_ready) return false;
        try {
            auto e = SelectEntry(actor, armor, removal, fit);
            if (leftHand && !g_leftReady) {
                Clear(actor->formID);
                return false;
            }
            if (!e.preset.empty() || leftHand) {
                Publish(actor->formID, e, fit, tetherReachDeltaActor, leftHand);
                REX::DEBUG("[HelmetGrip] actor {:08X} using {}", actor->formID, e.preset);
                return true;
            }
        } catch (const std::exception& e) {
            REX::WARN("[HelmetGrip] selection: {}", e.what());
        }
        Clear(actor->formID);
        return false;
    }
    // Called only from the studio's verified game-thread drain. A different item requires
    // a fresh preview so an equip event cannot accidentally export the previous helmet.
    extern "C" __declspec(dllexport) void SuitProtocol_StudioGripV1(const char* payload, void (*reply)(const char*, void*),
                                                                    void* context) noexcept
    {
        if (!reply) return;
        try {
            if (!g_ready) throw std::runtime_error("Shared grip playback is unavailable. Check the Suit Protocol and OSF Animation builds.");
            auto j = Json::parse(payload);
            auto op = j.at("op").get<std::string>();
            auto* a = RE::PlayerCharacter::GetSingleton();
            auto* room = RE::TESForm::LookupByEditorID<RE::TESObjectCELL>(RE::BSFixedString("SPHelmetStudio"));
            if (!a || !room || a->parentCell != room || room->GetFormID() != j.at("studio").get<unsigned>())
                throw std::runtime_error("Load Helmet Studio first.");
            auto* runtime = RuntimeService::Get().StudioPlayer();
            if (!runtime) throw std::runtime_error("Player runtime is unavailable.");
            if (op == "endEdit" || op == "clear") {
                if (op == "clear") {
                    Clear(kPlayerFormID);
                    g_nextRemoval.reset();
                }
                const bool hadDraft = g_studio.form != 0;
                g_studio = {};
                if (hadDraft) {
                    ++g_fitRevision;
                    runtime->RefreshStudioAlignment();
                }
                reply("{}", context);
                return;
            }
            auto* armor = RuntimeService::Get().StudioHelmet();
            if (!armor) throw std::runtime_error("Equip a helmet first.");
            auto identity = Identify(a, armor);
            if (identity.meshes.empty()) throw std::runtime_error("No third-person worn mesh on this helmet.");
            if (op == "begin" || op == "reload") {
                g_studio = {};
                ++g_fitRevision;
                if (op == "reload") ReadOverrides();
                auto e = Resolve(std::move(identity), armor, runtime->StudioCurrentFit(), true);
                if (e.preset.empty()) e.preset = "constellation-v1";
                Publish(kPlayerFormID, e, runtime->StudioCurrentFit());
                const auto starting = CarriedAlignment::FromFit(runtime->StudioCurrentFit());
                g_studio = { armor->formID, std::move(e), room->formID, starting };
                runtime->RefreshStudioAlignment();
            } else if (g_studio.form != armor->formID || g_studio.selected.female != identity.female ||
                       g_studio.selected.meshes != identity.meshes || g_studio.selected.ground != identity.ground)
                throw std::runtime_error("Equipment changed. Start a fresh preview.");
            Json result;
            if (op == "set") {
                auto candidate = g_studio.selected;
                candidate.edit = ReadAdjustment(j.at("offsets"));
                const auto& offsets = j.at("offsets");
                if (offsets.contains("carriedAlignment")) {
                    if (!runtime->EquippedHelmetCarriable())
                        throw std::runtime_error("This helmet cannot supply a carried model for Automatic mode.");
                    candidate.alignment = offsets.at("carriedAlignment").get<CarriedAlignment>();
                } else candidate.alignment.reset();
                if (j.contains("baseGrip")) candidate.preset = j.at("baseGrip").get<std::string>();
                if (!g_library.HasPreset(candidate.preset)) throw std::runtime_error("Unknown base grip.");
                const auto draftFit = candidate.alignment ? std::optional{ candidate.alignment->Fit() } : std::nullopt;
                Publish(kPlayerFormID, candidate, draftFit ? &*draftFit : runtime->StudioCurrentFit());
                const bool changed = candidate.alignment != g_studio.selected.alignment;
                g_studio.selected = std::move(candidate);
                if (changed) {
                    ++g_fitRevision;
                    runtime->RefreshStudioAlignment();
                }
            } else if (op == "play" || op == "carried") {
                if (op == "carried" && !runtime->VisualSealed())
                    throw std::runtime_error("Re-equip the helmet first, then inspect it in hand.");
                g_nextRemoval = g_studio;
                RuntimeService::Get().QueueRequest(Request{ .target = TargetFor(false), .kind = RequestKind::Manual });
            } else if (op == "seal" || op == "hip") {
                if (op == "hip" && !runtime->StudioHipAvailable())
                    throw std::runtime_error("Set Stowed helmet to Belt clip or Tucked in Suit Protocol settings.");
                RuntimeService::Get().QueueRequest(
                    Request{ .target = TargetFor(op == "seal"), .kind = RequestKind::Manual, .instant = true });
            } else if (op == "export") result["path"] = Save(g_studio.selected, Identify(armor, !a->GetNPC()->IsFemale())).string();
            else if (op != "begin" && op != "reload" && op != "state") throw std::runtime_error("Unknown studio action.");
            result["profile"] = ProfileJson(g_studio.selected);
            result["form"] = g_studio.form;
            if (op == "begin" || op == "reload" || op == "state") {
                result["presets"] = g_presetLabels;
                result["startingAlignment"] = g_studio.startingAlignment;
                result["canAlign"] = runtime->EquippedHelmetCarriable();
                result["automaticFit"] = runtime->EquippedHelmetFitted();
            }
            result["name"] = armor->GetFullName() ? armor->GetFullName() : "Helmet";
            if (op == "export") REX::INFO("[HelmetGripStudio] exported {}", result.at("path").get<std::string>());
            reply(result.dump().c_str(), context);
        } catch (const std::exception& e) {
            Json error = { { "error", e.what() } };
            REX::WARN("[HelmetGripStudio] {}", e.what());
            reply(error.dump().c_str(), context);
        }
    }
} // namespace SuitProtocol::Grip
