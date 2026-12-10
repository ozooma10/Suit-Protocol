#include "Integration/HelmetGripRuntime.h"
#include "Core/GripMotion.h"
#include "Core/HelmetBoundsGrip.h"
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
        constexpr std::size_t kUpperBodyExtraBones = 5;
        constexpr std::size_t kUpperBodyGripBones = kOutputBones + kUpperBodyExtraBones; // 32 <= 64 cap
        constexpr std::size_t kIdxSpine1 = kOutputBones + 0;
        constexpr std::size_t kIdxNeck = kOutputBones + 1;
        constexpr std::size_t kIdxNeck1 = kOutputBones + 2;
        constexpr std::size_t kIdxHead = kOutputBones + 3;
        constexpr std::size_t kIdxRClav = kOutputBones + 4;

        constexpr std::size_t kStowUpperBodyBones = 8; // R_Biceps..R_AnimObject1 + C_Spine1, C_Neck, C_Head, R_Clavicle
        constexpr std::size_t kRightArmHoldBones = 5;  // R_Clavicle, R_Biceps, R_Forearm, R_Wrist, R_AnimObject1

        // Lock-free per-actor kinematics updated on the game-thread tick and read in animation worker callbacks.
        struct AtomicActorKinematics
        {
            std::atomic<float> horizontalSpeedMps{ 0.0F };
            std::atomic<float> yawRateRadPerSec{ 0.0F };
            std::atomic<float> monotonicSeconds{ 0.0F };
            std::atomic<float> stridePhaseRad{ 0.0F };
            std::atomic<std::uint8_t> valid{ 0 };

            void Store(const Juice::ActorKinematicsSnapshot& s) noexcept
            {
                horizontalSpeedMps.store(s.horizontalSpeedMps, std::memory_order_relaxed);
                yawRateRadPerSec.store(s.yawRateRadPerSec, std::memory_order_relaxed);
                monotonicSeconds.store(s.monotonicSeconds, std::memory_order_relaxed);
                stridePhaseRad.store(s.stridePhaseRad, std::memory_order_relaxed);
                valid.store(s.valid ? 1U : 0U, std::memory_order_release);
            }

            [[nodiscard]] Juice::ActorKinematicsSnapshot Load() const noexcept
            {
                if (valid.load(std::memory_order_acquire) == 0U) return {};
                return {
                    .horizontalSpeedMps = horizontalSpeedMps.load(std::memory_order_relaxed),
                    .yawRateRadPerSec = yawRateRadPerSec.load(std::memory_order_relaxed),
                    .monotonicSeconds = monotonicSeconds.load(std::memory_order_relaxed),
                    .stridePhaseRad = stridePhaseRad.load(std::memory_order_relaxed),
                    .valid = true,
                };
            }
        };

        // Game-thread writers publish a complete snapshot for animation worker callbacks.
        struct ActorBinding
        {
            unsigned actor{};
            std::shared_ptr<const Motion> motion;
            WaistHoldPose waistHoldPose{};
            bool hasWaistHoldPose{};
            std::array<float, 3> tetherReachDelta{};
            bool hasTetherReachDelta{};
            Juice::HelmetMassProfile massProfile{};
            float bulkyChinTuckMaxDeg{};
            std::shared_ptr<const AtomicActorKinematics> kinematics;
            SocialGlance socialGlance{};
        };
        using Bindings = std::vector<ActorBinding>;
        std::atomic<std::shared_ptr<const Bindings>> g_bindings;
        std::atomic_bool g_hasBindings{ false };
        // Game-thread only: keeps each actor's AtomicActorKinematics alive across frame updates and Publish calls.
        std::unordered_map<unsigned, std::shared_ptr<AtomicActorKinematics>> g_actorKinematics;
        std::shared_ptr<AtomicActorKinematics> EnsureActorKinematics(unsigned actor)
        {
            auto& slot = g_actorKinematics[actor];
            if (!slot) slot = std::make_shared<AtomicActorKinematics>();
            return slot;
        }
        float ReadArmorWeightKg(const RE::TESObjectARMO* armor) noexcept
        {
            if (!armor || !armor->instanceData.has_value()) return 0.0F;
            const float w = armor->instanceData->weight;
            return std::isfinite(w) ? w : 0.0F;
        }

        static_assert(FirstPerson::kFirstPersonSlotCount == kFirstPersonBones);
        struct SeqlockLag
        {
            std::atomic<std::uint32_t> seq{ 0 };
            FirstPerson::ViewmodelLagPose value{};
        };
        SeqlockLag g_firstPersonLag{};
        std::atomic_bool g_hasFirstPersonLag{ false };

        bool TryReadFirstPersonLag(FirstPerson::ViewmodelLagPose& out) noexcept
        {
            for (int attempt = 0; attempt < 4; ++attempt) {
                const auto s1 = g_firstPersonLag.seq.load(std::memory_order_acquire);
                if (s1 & 1U) continue;
                const auto copy = g_firstPersonLag.value;
                std::atomic_thread_fence(std::memory_order_acquire);
                const auto s2 = g_firstPersonLag.seq.load(std::memory_order_relaxed);
                if (s1 == s2) {
                    out = copy;
                    return true;
                }
            }
            return false;
        }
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
            REX::INFO("[HelmetGrip] loaded {} author profiles", g_overrides.size());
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
        const CachedGroundAsset* CachedGround(const std::string& ground)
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
                    asset.partVertices = std::make_shared<const GroundPartVertices>(LoadGroundPartVertices(
                        asset.parts, [](const std::string& path) { return ReadResourceBytes(path); }, &skinned));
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
                     RE::TESObjectARMO* armor = nullptr,
                     const HelmetModelFit* fit = nullptr,
                     const std::array<float, 3>& tetherReachDelta = {},
                     const SocialGlance& socialGlance = {})
        {
            SP_PROFILE_SCOPE("Fit.PublishBinding");
            const auto current = g_bindings.load();
            auto motion = PreparedGrip(row);
            const auto* profile = CachedHelmetProfile(row.ground, fit);
            const auto waist = (row.edit.wideBrim || !profile) ? std::nullopt : EstimateWaistHoldPose(*profile);
            const bool hasReach = HasReachDelta(tetherReachDelta);
            const auto mass = Juice::ComputeHelmetMassProfile(ReadArmorWeightKg(armor), profile);
            const float chinTuckMaxDeg = Juice::ComputeBulkyChinTuckMaxDeg(profile);
            auto kinematics = EnsureActorKinematics(actor);
            if (current) {
                if (const auto existing = std::ranges::find(*current, actor, &ActorBinding::actor);
                    existing != current->end() && existing->motion == motion && SameWaistHold(*existing, waist) &&
                    existing->hasTetherReachDelta == hasReach && existing->tetherReachDelta == tetherReachDelta &&
                    existing->massProfile.massFactor == mass.massFactor &&
                    existing->bulkyChinTuckMaxDeg == chinTuckMaxDeg &&
                    existing->kinematics == kinematics &&
                    existing->socialGlance == socialGlance) {
                    return;
                }
            }
            auto next = current ? std::make_shared<Bindings>(*current) : std::make_shared<Bindings>();
            if (waist) {
                REX::INFO("[HelmetGrip] actor {:08X} waist-hold tuck '{}' pitch={:+.1f}deg T=({:+.1f}, {:+.1f}, {:+.1f}) mm",
                    actor, row.ground, waist->pitchRad * (180.0F / std::numbers::pi_v<float>),
                    waist->translation[0] * 1000.0F, waist->translation[1] * 1000.0F, waist->translation[2] * 1000.0F);
            }
            if (hasReach) {
                REX::DEBUG("[HelmetGrip] actor {:08X} tether reach delta ({:+.1f}, {:+.1f}, {:+.1f}) mm",
                    actor, tetherReachDelta[0] * 1000.0F, tetherReachDelta[1] * 1000.0F, tetherReachDelta[2] * 1000.0F);
            }
            REX::INFO("[HelmetGrip] actor {:08X} juice mass={:.2f}kg (factor={:.2f}, tempo={:.3f}x, {}) chinTuck={:.1f}deg",
                actor, mass.weightKg, mass.massFactor, mass.tempoMultiplier,
                mass.fromWeight ? "weight" : "volume", chinTuckMaxDeg);
            ActorBinding updated{
                actor,
                std::move(motion),
                waist.value_or(WaistHoldPose{}),
                waist.has_value(),
                tetherReachDelta,
                hasReach,
                mass,
                chinTuckMaxDeg,
                std::move(kinematics),
                socialGlance,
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
            const bool hasExtra = count >= kUpperBodyGripBones;
            WithBoundActor(actor, [&](const ActorBinding& b) {
                if (inGrip && b.motion) {
                    SP_PROFILE_SCOPE("Anim.MotionApply");
                    b.motion->Apply(seconds, slots, static_cast<unsigned>(kOutputBones));
                }
                if (waistW > 0.0F && b.hasWaistHoldPose && slots[kShellBone]) {
                    SP_PROFILE_SCOPE("Anim.WaistHoldPose");
                    ApplyWaistHoldCarrierPose(slots[kShellBone], b.waistHoldPose, waistW);
                }
                if (!hasExtra) return;

                {
                    SP_PROFILE_SCOPE("Anim.HeadNeckJuice");
                    const auto chinTuck = Juice::EvaluateBulkyChinTuck(frame, 64.0F, 88.0F, b.bulkyChinTuckMaxDeg);
                    Juice::ApplyHeadNeckAdditive(slots[kIdxNeck], slots[kIdxHead], chinTuck);
                    if (b.socialGlance.active) {
                        (void)ApplySocialGlance(slots[kIdxNeck], slots[kIdxHead], seconds, b.socialGlance);
                    }
                }

                {
                    SP_PROFILE_SCOPE("Anim.MassBalance");
                    const float balanceEnv = Juice::SmoothWindowEnvelope(frame, 66.0F, 84.0F, 134.0F, 141.0F);
                    const float droopEnv = Juice::SmoothWindowEnvelope(frame, 86.0F, 114.0F, 141.0F, 142.0F);
                    const float catchEnv = Juice::SmoothWindowEnvelope(frame, 84.0F, 95.0F, 100.0F, 122.0F);
                    const auto bal = Juice::EvaluateUpperBodyMassBalance(balanceEnv, droopEnv, catchEnv, b.massProfile, false);
                    Juice::ApplySpineClavicleBalance(slots[kIdxSpine1], slots[kIdxRClav],
                        bal.spineLeanLeftDeg, bal.spineLeanBackDeg, bal.clavicleDroopDeg);
                    if (bal.wristCatchDroopDeg > 1e-4F) {
                        (void)Juice::ApplyWristActorRotation(slots[kIdxRClav], slots[3], slots[4], slots[5],
                            -bal.wristCatchDroopDeg, 0.0F, 0.0F);
                    }
                }

                const float handoffW = Juice::EvaluateHeadHandoffEnvelope(frame, 63.0F, false, 3.0F);
                if (handoffW > 1e-5F) {
                    SP_PROFILE_SCOPE("Anim.HeadHandoff");
                    (void)Juice::ApplyLiveHeadHandoffConvergence(
                        slots[kIdxNeck], slots[kIdxNeck1], slots[kIdxHead],
                        slots[kIdxRClav], slots[3], slots[4], slots[5], slots[kShellBone], handoffW);
                }
            });
        }
        void SampleWaistHold(unsigned actor, float seconds, float* const* slots, unsigned count) noexcept
        {
            SP_PROFILE_SCOPE("Anim.SampleWaistHold");
            if (seconds < 0.0F || !std::isfinite(seconds) || !slots || count < kRightArmHoldBones) return;
            WithBoundActor(actor, [&](const ActorBinding& b) {
                if (b.hasWaistHoldPose && slots[4]) {
                    ApplyWaistHoldCarrierPose(slots[4], b.waistHoldPose, 1.0F);
                }
                const auto kin = b.kinematics ? b.kinematics->Load() : Juice::ActorKinematicsSnapshot{};
                const auto idle = Juice::EvaluateHoldIdle(kin, b.massProfile);
                Juice::ApplySpineClavicleBalance(nullptr, slots[0], 0.0F, 0.0F, idle.clavicleDroopDeg);
                (void)ApplyTetherReachShift(slots + 1, 3, idle.wristShiftActor, 1.0F);
                (void)Juice::ApplyWristActorRotation(slots[0], slots[1], slots[2], slots[3],
                    idle.wristPitchDeg, idle.wristRollDeg, idle.wristYawDeg);
            });
        }
        void SampleHeldToStow(unsigned actor, float seconds, float* const* slots, unsigned count) noexcept
        {
            SP_PROFILE_SCOPE("Anim.SampleHeldToStow");
            if (seconds < 0.0F || !std::isfinite(seconds) || !slots || count < kStowUpperBodyBones) return;
            const float frame = seconds * static_cast<float>(kLibraryFps);
            // Fade per-helmet waist-hold carrier offset smoothly out across F02..F12, and ramp
            // bulky-suit belt reach shift smoothly into the F16..F17 fly-through clip and back by F25.
            const float waistW = 1.0F - SmoothWeight((frame - 2.0F) / 10.0F);
            const float reachW = frame <= 2.0F ? 0.0F
                : (frame <= 16.0F ? SmoothWeight((frame - 2.0F) / 14.0F)
                : (frame <= 17.0F ? 1.0F : 1.0F - SmoothWeight((frame - 17.0F) / 8.0F)));
            // Pre-stow down-right hip glance (~220 ms smoothstep bell leading the F16 carabiner clip).
            const auto glance = Juice::EvaluateHipGlance(frame, 5.0F, 12.5F, 20.5F);
            const float balanceEnv = Juice::SmoothWindowEnvelope(frame, 0.0F, 4.0F, 15.0F, 24.0F);
            const float droopEnv = 1.0F - SmoothWeight((frame - 14.0F) / 9.0F);
            WithBoundActor(actor, [&](const ActorBinding& b) {
                if (reachW > 0.0F && b.hasTetherReachDelta) {
                    (void)ApplyTetherReachShift(slots, 3, b.tetherReachDelta, reachW);
                }
                if (waistW > 0.0F && b.hasWaistHoldPose && slots[3]) {
                    ApplyWaistHoldCarrierPose(slots[3], b.waistHoldPose, waistW);
                }
                Juice::ApplyHeadNeckAdditive(slots[5], slots[6], glance);
                const auto bal = Juice::EvaluateUpperBodyMassBalance(balanceEnv, droopEnv, 0.0F, b.massProfile, false);
                Juice::ApplySpineClavicleBalance(slots[4], slots[7],
                    bal.spineLeanLeftDeg, bal.spineLeanBackDeg, bal.clavicleDroopDeg);
            });
        }
        void SampleStowToHeld(unsigned actor, float seconds, float* const* slots, unsigned count) noexcept
        {
            SP_PROFILE_SCOPE("Anim.SampleStowToHeld");
            if (seconds < 0.0F || !std::isfinite(seconds) || !slots || count < kStowUpperBodyBones) return;
            const float frame = seconds * static_cast<float>(kLibraryFps);
            // Hold bulky-suit belt reach shift across grab (F11) through the carabiner-coupled
            // pull to fly-through unclip (F21), then release smoothly and fade waist-hold tuck into F33.
            const float waistW = SmoothWeight((frame - 21.0F) / 11.0F);
            const float reachW = frame <= 11.0F ? SmoothWeight(frame / 11.0F)
                : (frame <= 21.0F ? 1.0F : 1.0F - SmoothWeight((frame - 21.0F) / 10.0F));
            // Pre-unstow down-right hip glance (~220 ms smoothstep bell across grab F11 -> unclip F21).
            const auto glance = Juice::EvaluateHipGlance(frame, 3.0F, 12.0F, 21.0F);
            const float balanceEnv = Juice::SmoothWindowEnvelope(frame, 11.0F, 22.0F, 30.0F, 34.0F);
            const float droopEnv = SmoothWeight((frame - 11.0F) / 14.0F);
            const float catchEnv = Juice::SmoothWindowEnvelope(frame, 20.0F, 24.5F, 26.0F, 32.5F);
            WithBoundActor(actor, [&](const ActorBinding& b) {
                if (reachW > 0.0F && b.hasTetherReachDelta) {
                    (void)ApplyTetherReachShift(slots, 3, b.tetherReachDelta, reachW);
                }
                if (waistW > 0.0F && b.hasWaistHoldPose && slots[3]) {
                    ApplyWaistHoldCarrierPose(slots[3], b.waistHoldPose, waistW);
                }
                Juice::ApplyHeadNeckAdditive(slots[5], slots[6], glance);
                const auto bal = Juice::EvaluateUpperBodyMassBalance(balanceEnv, droopEnv, catchEnv, b.massProfile, false);
                Juice::ApplySpineClavicleBalance(slots[4], slots[7],
                    bal.spineLeanLeftDeg, bal.spineLeanBackDeg, bal.clavicleDroopDeg);
                if (bal.wristCatchDroopDeg > 1e-4F) {
                    (void)Juice::ApplyWristActorRotation(slots[7], slots[0], slots[1], slots[2],
                        -bal.wristCatchDroopDeg, 0.0F, 0.0F);
                }
            });
        }
        void SampleHeldToStowTucked(unsigned actor, float seconds, float* const* slots, unsigned count) noexcept
        {
            SP_PROFILE_SCOPE("Anim.SampleHeldToStowTucked");
            if (seconds < 0.0F || !std::isfinite(seconds) || !slots || count < kRightArmHoldBones) return;
            const float frame = seconds * static_cast<float>(kLibraryFps);
            const float w = 1.0F - SmoothWeight((frame - 2.0F) / 14.0F);
            const float droopEnv = 1.0F - SmoothWeight((frame - 2.0F) / 14.0F);
            if (w <= 0.0F && droopEnv <= 0.0F) return;
            WithBoundActor(actor, [&](const ActorBinding& b) {
                if (w > 0.0F && b.hasWaistHoldPose && slots[4]) {
                    ApplyWaistHoldCarrierPose(slots[4], b.waistHoldPose, w);
                }
                const auto bal = Juice::EvaluateUpperBodyMassBalance(0.0F, droopEnv, 0.0F, b.massProfile, false);
                Juice::ApplySpineClavicleBalance(nullptr, slots[0], 0.0F, 0.0F, bal.clavicleDroopDeg);
            });
        }
        void SampleStowToHeldTucked(unsigned actor, float seconds, float* const* slots, unsigned count) noexcept
        {
            SP_PROFILE_SCOPE("Anim.SampleStowToHeldTucked");
            if (seconds < 0.0F || !std::isfinite(seconds) || !slots || count < kRightArmHoldBones) return;
            const float frame = seconds * static_cast<float>(kLibraryFps);
            const float w = SmoothWeight((frame - 15.0F) / 9.0F);
            const float droopEnv = SmoothWeight((frame - 15.0F) / 9.0F);
            const float catchEnv = Juice::SmoothWindowEnvelope(frame, 15.0F, 18.5F, 19.5F, 24.0F);
            if (w <= 0.0F && droopEnv <= 0.0F && catchEnv <= 0.0F) return;
            WithBoundActor(actor, [&](const ActorBinding& b) {
                if (w > 0.0F && b.hasWaistHoldPose && slots[4]) {
                    ApplyWaistHoldCarrierPose(slots[4], b.waistHoldPose, w);
                }
                const auto bal = Juice::EvaluateUpperBodyMassBalance(0.0F, droopEnv, catchEnv, b.massProfile, false);
                Juice::ApplySpineClavicleBalance(nullptr, slots[0], 0.0F, 0.0F, bal.clavicleDroopDeg);
                if (bal.wristCatchDroopDeg > 1e-4F) {
                    (void)Juice::ApplyWristActorRotation(slots[0], slots[1], slots[2], slots[3],
                        -bal.wristCatchDroopDeg, 0.0F, 0.0F);
                }
            });
        }
        template <EquipClip Clip> void SampleEquip(unsigned actor, float seconds, float* const* slots, unsigned count) noexcept
        {
            SP_PROFILE_SCOPE(Clip == EquipClip::Lin ? "Anim.SampleEquip.Lin" : "Anim.SampleEquip.Heller");
            if (seconds < 0.0F || !std::isfinite(seconds) || !slots || count < kEquipBones) return;
            constexpr float kWaistFadeFrames = Clip == EquipClip::Lin ? 28.0F : 20.0F;
            constexpr float kShowHeadFrame = Clip == EquipClip::Lin ? 71.0F : 73.0F;
            constexpr float kSeatSettledFrame = Clip == EquipClip::Lin ? 74.0F : 76.0F;
            constexpr float kChinTuckStart = Clip == EquipClip::Lin ? 44.0F : 46.0F;
            constexpr float kChinTuckEnd = Clip == EquipClip::Lin ? 68.0F : 70.0F;
            const float frame = seconds * static_cast<float>(kLibraryFps);
            const bool hasExtra = count >= kUpperBodyGripBones;
            WithBoundActor(actor, [&](const ActorBinding& b) {
                if (b.motion) b.motion->ApplyEquip(Clip, seconds, slots, static_cast<unsigned>(kEquipBones));
                if (frame < kWaistFadeFrames && b.hasWaistHoldPose && slots[kShellBone]) {
                    const float w = 1.0F - SmoothWeight(frame / kWaistFadeFrames);
                    ApplyWaistHoldCarrierPose(slots[kShellBone], b.waistHoldPose, w);
                }
                if (!hasExtra) return;

                // Bulky-shell crown-clearance chin-tuck + post-seal comfort micro-nod + companion social glance.
                const auto headDelta =
                    Juice::EvaluateBulkyChinTuck(frame, kChinTuckStart, kChinTuckEnd, b.bulkyChinTuckMaxDeg) +
                    Juice::EvaluatePostSealComfortNod(frame, kSeatSettledFrame, b.massProfile.massFactor);
                Juice::ApplyHeadNeckAdditive(slots[kIdxNeck], slots[kIdxHead], headDelta);
                if (b.socialGlance.active) {
                    (void)ApplySocialGlance(slots[kIdxNeck], slots[kIdxHead], seconds, b.socialGlance);
                }

                // Mass-scaled upper-body counter-balance during lift, settling to 0 before show_head.
                const float balanceEnv = Juice::SmoothWindowEnvelope(frame, 4.0F, 24.0F, kShowHeadFrame - 9.0F, kShowHeadFrame - 3.0F);
                const float droopEnv = 1.0F - SmoothWeight(frame / (Clip == EquipClip::Lin ? 24.0F : 18.0F));
                const auto bal = Juice::EvaluateUpperBodyMassBalance(balanceEnv, droopEnv, 0.0F, b.massProfile, true);
                Juice::ApplySpineClavicleBalance(slots[kIdxSpine1], slots[kIdxRClav],
                    bal.spineLeanLeftDeg, bal.spineLeanBackDeg, bal.clavicleDroopDeg);

                // Zero-pop head handoff micro-convergence entering show_head (3 frames into F71/F73).
                const float handoffW = Juice::EvaluateHeadHandoffEnvelope(frame, kShowHeadFrame, true, 3.0F);
                if (handoffW > 1e-5F) {
                    (void)Juice::ApplyLiveHeadHandoffConvergence(
                        slots[kIdxNeck], slots[kIdxNeck1], slots[kIdxHead],
                        slots[kIdxRClav], slots[3], slots[4], slots[5], slots[kShellBone], handoffW);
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
            constexpr float kShowHeadFrame = (Clip == EquipClip::Lin ? 71.0F : 73.0F) + static_cast<float>(FrameOffset);
            constexpr float kSeatSettledFrame = (Clip == EquipClip::Lin ? 74.0F : 76.0F) + static_cast<float>(FrameOffset);
            constexpr float kChinTuckStart = Clip == EquipClip::Lin ? 44.0F : 46.0F;
            constexpr float kChinTuckEnd = Clip == EquipClip::Lin ? 68.0F : 70.0F;
            constexpr float kGrabFrame = BeltClip ? 11.0F : 15.0F;
            constexpr float kUnclipFrame = BeltClip ? 21.0F : 15.0F;

            // Belt-clip prefix (F00..F31): apply bulky-suit belt reach shift across grab (F11) through
            // unclip (F21), fading cleanly to zero by F31 (well before the OutSpliceFrame=42 join).
            const float reachW = BeltClip
                ? (frame <= 11.0F ? SmoothWeight(frame / 11.0F)
                : (frame <= 21.0F ? 1.0F : 1.0F - SmoothWeight((frame - 21.0F) / 10.0F)))
                : 0.0F;
            const bool inTail = frame >= static_cast<float>(OutSpliceFrame);
            const bool hasExtra = count >= kUpperBodyGripBones;
            WithBoundActor(actor, [&](const ActorBinding& b) {
                if (reachW > 0.0F && b.hasTetherReachDelta) {
                    (void)ApplyTetherReachShift(slots + 3, 3, b.tetherReachDelta, reachW);
                }
                if (inTail && b.motion) {
                    const float srcSeconds = srcFrame / static_cast<float>(kLibraryFps);
                    const float entryBlend = SmoothWeight((frame - static_cast<float>(OutSpliceFrame)) / 6.0F);
                    b.motion->ApplyEquip(Clip, srcSeconds, slots, static_cast<unsigned>(kEquipBones), entryBlend);
                }
                if (!hasExtra) return;

                // Pre-unstow hip glance + bulky chin-tuck during crown pass + post-seal comfort micro-nod + companion social glance.
                const auto glance = BeltClip
                    ? Juice::EvaluateHipGlance(frame, 3.0F, 12.0F, 21.0F)
                    : Juice::EvaluateHipGlance(frame, 5.0F, 14.0F, 23.0F);
                const auto headDelta = glance +
                    Juice::EvaluateBulkyChinTuck(srcFrame, kChinTuckStart, kChinTuckEnd, b.bulkyChinTuckMaxDeg) +
                    Juice::EvaluatePostSealComfortNod(frame, kSeatSettledFrame, b.massProfile.massFactor);
                Juice::ApplyHeadNeckAdditive(slots[kIdxNeck], slots[kIdxHead], headDelta);
                if (b.socialGlance.active) {
                    (void)ApplySocialGlance(slots[kIdxNeck], slots[kIdxHead], seconds, b.socialGlance);
                }

                // Mass-scaled spine counter-balance, single-arm shoulder droop on sweep, and post-unclip catch droop.
                const float balanceEnv = Juice::SmoothWindowEnvelope(frame, kGrabFrame, kUnclipFrame + 8.0F,
                    kShowHeadFrame - 9.0F, kShowHeadFrame - 3.0F);
                const float droopEnv = Juice::SmoothWindowEnvelope(frame, kGrabFrame, kUnclipFrame + 4.0F,
                    static_cast<float>(OutSpliceFrame) - 4.0F, static_cast<float>(OutSpliceFrame) + 8.0F);
                const float catchEnv = Juice::SmoothWindowEnvelope(frame, kUnclipFrame, kUnclipFrame + 5.0F,
                    kUnclipFrame + 7.0F, std::min(static_cast<float>(OutSpliceFrame), kUnclipFrame + 15.0F));
                const auto bal = Juice::EvaluateUpperBodyMassBalance(balanceEnv, droopEnv, catchEnv, b.massProfile, inTail);
                Juice::ApplySpineClavicleBalance(slots[kIdxSpine1], slots[kIdxRClav],
                    bal.spineLeanLeftDeg, bal.spineLeanBackDeg, bal.clavicleDroopDeg);
                if (bal.wristCatchDroopDeg > 1e-4F) {
                    (void)Juice::ApplyWristActorRotation(slots[kIdxRClav], slots[3], slots[4], slots[5],
                        -bal.wristCatchDroopDeg, 0.0F, 0.0F);
                }

                // Zero-pop head handoff micro-convergence entering show_head (3 frames into kShowHeadFrame).
                const float handoffW = Juice::EvaluateHeadHandoffEnvelope(frame, kShowHeadFrame, true, 3.0F);
                if (handoffW > 1e-5F) {
                    (void)Juice::ApplyLiveHeadHandoffConvergence(
                        slots[kIdxNeck], slots[kIdxNeck1], slots[kIdxHead],
                        slots[kIdxRClav], slots[3], slots[4], slots[5], slots[kShellBone], handoffW);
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
            if (actor == kPlayerFormID && g_hasFirstPersonLag.load(std::memory_order_acquire)) {
                SP_PROFILE_SCOPE("Anim.FirstPersonLag");
                FirstPerson::ViewmodelLagPose lag{};
                if (TryReadFirstPersonLag(lag) && !lag.IsNeutral()) {
                    (void)FirstPerson::ApplyViewmodelLag(slots, count, lag);
                }
            }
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
    std::uint64_t CompletedFits() { return g_completedFits; }
    std::uint64_t CompletedSuitMeasures() { return g_completedSuitMeasures; }

    void CollectRuntimeFit()
    {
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
            REX::INFO("[Proxy] measured spacesuit {:08X} ({}) belt={:.1f}mm upperHip={:.1f}mm lowerHip={:.1f}mm "
                      "normal=({:.1f},{:+.1f})deg skin=[{}] morph={}({:+.1f}/{:+.1f}/{:+.1f}mm) measured={} worker={:.2f}ms",
                finished->suitForm, finished->female ? "F" : "M",
                base.beltRadius * 1000.0F, base.upperHipRadius * 1000.0F, base.lowerHipRadius * 1000.0F,
                base.beltNormalAzRad * kRadToDeg, base.beltNormalPitchRad * kRadToDeg,
                skinSummary, base.morphMeasured ? "mdat" : "fallback",
                base.morphHeavyDelta * 1000.0F, base.morphMuscularDelta * 1000.0F, base.morphThinDelta * 1000.0F,
                base.measured, finished->workerMs);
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
                    if (pending) return {};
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
    SuitHipProfile ResolveSuitHipProfile(RE::Actor* actor, std::uint32_t* outSuitForm, bool* outPending)
    {
        if (outSuitForm) *outSuitForm = 0;
        if (outPending) *outPending = false;
        SuitHipProfile base{};
        if (!actor) return base;

        constexpr RE::TESFormID kSpacesuitBodyKeywordID = 0x0023C7C0;
        auto* suitKeyword = RE::TESForm::LookupByID<RE::BGSKeyword>(kSpacesuitBodyKeywordID);
        RE::TESObjectARMO* suitArmor{};
        actor->ForEachEquippedItem([&](const RE::BGSInventoryItem& item) {
            auto* armor = item.object ? item.object->As<RE::TESObjectARMO>() : nullptr;
            if (!armor) return RE::BSContainer::ForEachResult::kContinue;
            if (suitKeyword && armor->HasKeyword(suitKeyword)) {
                suitArmor = armor;
                return RE::BSContainer::ForEachResult::kStop;
            }
            return RE::BSContainer::ForEachResult::kContinue;
        });

        const auto* npc = actor->GetNPC();
        const bool female = npc && npc->IsFemale();
        BodyMorphWeights morph{};
        if (npc) {
            morph.thin = npc->morphWeight.thin;
            morph.muscular = npc->morphWeight.muscular;
            morph.heavy = npc->morphWeight.fat;
        }
        if (!suitArmor) return ApplyBodyMorphToSuitProfile(base, morph);
        if (outSuitForm) *outSuitForm = suitArmor->formID;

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
                    (void)SuitHipWorker().Start(std::move(key), suitArmor->formID, female, std::move(wornPaths));
                }
                if (outPending) *outPending = true;
            }
        }
        return ApplyBodyMorphToSuitProfile(base, morph);
    }
    bool HasSkinnedGroundModel(std::string_view ground)
    {
        const auto normGround = NormalizeModelPath(ground);
        if (!IsValidMeshPath(normGround) || IsSuitContainerModel(normGround)) return false;
        if (const auto it = g_groundSkinnedCache.find(normGround); it != g_groundSkinnedCache.end()) return it->second;
        if (g_missingGrounds.contains(normGround)) return false;
        (void)CachedGround(normGround);
        const auto it = g_groundSkinnedCache.find(normGround);
        return it != g_groundSkinnedCache.end() && it->second;
    }
    void UpdateActorKinematics(unsigned actor, const Juice::ActorKinematicsSnapshot& snapshot) noexcept
    {
        if (!actor) return;
        const auto it = g_actorKinematics.find(actor);
        if (it != g_actorKinematics.end() && it->second) {
            it->second->Store(snapshot);
        }
    }
    Juice::HelmetMassProfile ResolveHelmetMassProfile(RE::TESObjectARMO* armor, const HelmetModelFit* fit)
    {
        const auto* profile = CachedProfileForHelmet(armor, fit);
        return Juice::ComputeHelmetMassProfile(ReadArmorWeightKg(armor), profile);
    }
    void PublishFirstPersonLag(const FirstPerson::ViewmodelLagPose& lag) noexcept
    {
        const bool active = !lag.IsNeutral();
        const auto next = active ? lag : FirstPerson::ViewmodelLagPose{};
        const auto s = g_firstPersonLag.seq.load(std::memory_order_relaxed);
        g_firstPersonLag.seq.store(s + 1U, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        g_firstPersonLag.value = next;
        g_firstPersonLag.seq.store(s + 2U, std::memory_order_release);
        g_hasFirstPersonLag.store(active, std::memory_order_release);
    }
    void ResetFirstPersonLag() noexcept
    {
        PublishFirstPersonLag({});
    }
    void Clear(unsigned actor)
    {
        g_actorKinematics.erase(actor);
        if (actor == kPlayerFormID) ResetFirstPersonLag();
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
        ResetFirstPersonLag();
        g_hasBindings.store(false, std::memory_order_release);
        g_bindings.store(nullptr);
        g_actorKinematics.clear();
        g_studio = {};
        ++g_fitRevision;
        g_nextRemoval.reset();
    }
    bool Install()
    {
        try {
            std::ifstream in(PluginPaths::Data() / "grip-library.json");
            const auto libraryJson = Json::parse(in);
            if (libraryJson.at("schema") != 1 || libraryJson.at("fps") != kLibraryFps || libraryJson.at("first") != kGripFirstFrame)
                throw std::runtime_error("invalid grip library");
            g_library = CompileLibrary(libraryJson);
            g_presetLabels = libraryJson.at("labels");
            g_defaults.clear();
            for (const auto& j : libraryJson.at("matches")) g_defaults.push_back(ParseEntry(j));
            ReadOverrides();
            auto module = REX::W32::GetModuleHandleW(L"OSF Animation.dll");
            auto fn =
                module ? reinterpret_cast<OSF::API::RegisterClipPose>(REX::W32::GetProcAddress(module, "OSF_RegisterClipPoseV1")) : nullptr;
            auto names = libraryJson.at("output").get<std::array<std::string, kOutputBones>>();
            // Append upper-body procedural joints (C_Spine1, C_Neck, C_Neck1, C_Head, R_Clavicle)
            // after the 27 standard grip slots: 32 total joints (well within OSF's 64-joint cap).
            std::array<const char*, kUpperBodyGripBones> upperPointers{};
            for (size_t i = 0; i < names.size(); ++i) upperPointers[i] = names[i].c_str();
            upperPointers[kIdxSpine1] = "C_Spine1";
            upperPointers[kIdxNeck] = "C_Neck";
            upperPointers[kIdxNeck1] = "C_Neck1";
            upperPointers[kIdxHead] = "C_Head";
            upperPointers[kIdxRClav] = "R_Clavicle";
            g_ready = fn && fn(kGripResource, upperPointers.data(), static_cast<std::uint32_t>(kUpperBodyGripBones), SampleGrip);
            if (g_ready && libraryJson.contains("equipReference")) {
                const bool lin = fn("OSF/SuitProtocol/Animations/helmet_held_to_head.af",
                    upperPointers.data(), static_cast<std::uint32_t>(kUpperBodyGripBones), SampleEquip<EquipClip::Lin>);
                const bool heller = fn("OSF/SuitProtocol/Animations/helmet_held_to_head_heller.af",
                    upperPointers.data(), static_cast<std::uint32_t>(kUpperBodyGripBones), SampleEquip<EquipClip::Heller>);
                const bool contLin = fn(
                    "OSF/SuitProtocol/Animations/helmet_stowed_to_head.af",
                    upperPointers.data(), static_cast<std::uint32_t>(kUpperBodyGripBones),
                    SampleStowedToHead<EquipClip::Lin, true, kContinuousLinOutSplice, kContinuousLinFrameOffset>);
                const bool contHeller = fn(
                    "OSF/SuitProtocol/Animations/helmet_stowed_to_head_heller.af",
                    upperPointers.data(), static_cast<std::uint32_t>(kUpperBodyGripBones),
                    SampleStowedToHead<EquipClip::Heller, true, kContinuousHellerOutSplice, kContinuousHellerFrameOffset>);
                const bool contTuckedLin = fn(
                    "OSF/SuitProtocol/Animations/helmet_stowed_to_head_tucked.af",
                    upperPointers.data(), static_cast<std::uint32_t>(kUpperBodyGripBones),
                    SampleStowedToHead<EquipClip::Lin, false, kContinuousTuckedLinOutSplice, kContinuousTuckedLinFrameOffset>);
                const bool contTuckedHeller = fn(
                    "OSF/SuitProtocol/Animations/helmet_stowed_to_head_heller_tucked.af",
                    upperPointers.data(), static_cast<std::uint32_t>(kUpperBodyGripBones),
                    SampleStowedToHead<EquipClip::Heller, false, kContinuousTuckedHellerOutSplice, kContinuousTuckedHellerFrameOffset>);
                REX::INFO("[HelmetGrip] equip playback Lin={} Heller={} Continuous=({},{}) Tucked=({},{})",
                    lin, heller, contLin, contHeller, contTuckedLin, contTuckedHeller);
            }
            if (g_ready) {
                const char* rightArmHold[]{ "R_Clavicle", "R_Biceps", "R_Forearm", "R_Wrist", "R_AnimObject1" };
                const char* stowUpper[]{ "R_Biceps", "R_Forearm", "R_Wrist", "R_AnimObject1",
                                         "C_Spine1", "C_Neck", "C_Head", "R_Clavicle" };
                const bool hold = fn("OSF/SuitProtocol/Animations/helmet_hold.af",
                    rightArmHold, static_cast<std::uint32_t>(kRightArmHoldBones), SampleWaistHold);
                const bool toStow = fn("OSF/SuitProtocol/Animations/helmet_held_to_stow.af",
                    stowUpper, static_cast<std::uint32_t>(kStowUpperBodyBones), SampleHeldToStow);
                const bool fromStow = fn("OSF/SuitProtocol/Animations/helmet_stow_to_held.af",
                    stowUpper, static_cast<std::uint32_t>(kStowUpperBodyBones), SampleStowToHeld);
                const bool toStowTucked = fn("OSF/SuitProtocol/Animations/helmet_held_to_stow_tucked.af",
                    rightArmHold, static_cast<std::uint32_t>(kRightArmHoldBones), SampleHeldToStowTucked);
                const bool fromStowTucked = fn("OSF/SuitProtocol/Animations/helmet_stow_to_held_tucked.af",
                    rightArmHold, static_cast<std::uint32_t>(kRightArmHoldBones), SampleStowToHeldTucked);
                REX::INFO("[HelmetGrip] waist-hold playback Hold={} HeldToStow={} StowToHeld={} Tucked=({},{})",
                    hold, toStow, fromStow, toStowTucked, fromStowTucked);

                std::array<const char*, kFirstPersonBones> fpPointers{};
                fpPointers[0] = "L_Clavicle";
                fpPointers[1] = "R_Clavicle";
                for (size_t i = 0; i < names.size(); ++i) fpPointers[2 + i] = names[i].c_str();
                const bool fpEquip = fn("OSF/SuitProtocol/Animations/helmet_1p_equip.af", fpPointers.data(),
                    kFirstPersonBones, SampleFirstPerson<true>);
                const bool fpRemove = fn("OSF/SuitProtocol/Animations/helmet_1p_remove.af", fpPointers.data(),
                    kFirstPersonBones, SampleFirstPerson<false>);
                REX::INFO("[HelmetGrip] first-person playback Equip={} Remove={}", fpEquip, fpRemove);
            }
            REX::INFO("[HelmetGrip] shared playback {} ({} fitted profiles)", g_ready, g_defaults.size());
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
                const std::array<float, 3>& tetherReachDeltaActor,
                const SocialGlance& socialGlance)
    {
        if (!actor || !g_ready) return false;
        try {
            auto e = SelectEntry(actor, armor, removal, fit);
            if (!e.preset.empty()) {
                Publish(actor->formID, e, armor, fit, tetherReachDeltaActor, socialGlance);
                REX::INFO("[HelmetGrip] actor {:08X} using {}", actor->formID, e.preset);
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
                Publish(kPlayerFormID, e, armor, runtime->StudioCurrentFit());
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
                Publish(kPlayerFormID, candidate, armor, draftFit ? &*draftFit : runtime->StudioCurrentFit());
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
