#include "Integration/HelmetGripRuntime.h"
#include "Core/GripMotion.h"
#include "Core/HelmetBoundsGrip.h"
#include "Core/RuntimeHelmetFit.h"
#include "Core/DeferredHelmetAssets.h"
#include "Core/ModelPath.h"
#include "Integration/OSFClipPose.h"
#include "Integration/HelmetModelSelection.h"
#include "Integration/PluginPaths.h"
#include "RE/B/BSResourceNiBinaryStream.h"
#include "RuntimeService.h"
#include "Util/FrameProfiler.h"
#include <atomic>
#include <bit>
#include <deque>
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
        // Game-thread writers publish a complete snapshot for animation worker callbacks.
        struct ActorBinding
        {
            unsigned actor{};
            std::shared_ptr<const Motion> motion;
            WaistHoldPose waistHoldPose{};
            bool hasWaistHoldPose{};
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
            GroundPartVertices partVertices;
        };
        constexpr std::size_t kMaxGroundAssets = 4;
        std::unordered_map<std::string, std::optional<HelmetProfile>> g_profileCache;
        std::unordered_map<std::string, std::optional<HelmetModelFit>> g_runtimeFitCache;
        struct AssetRequest
        {
            std::string key, ground;
            std::vector<std::string> worn; // Nonempty only when computing a runtime fit.
            std::optional<HelmetModelFit> transform; // Only rotation and translation are used.
            std::chrono::steady_clock::time_point queuedAt{std::chrono::steady_clock::now()};
        };
        struct AssetResult
        {
            std::optional<RuntimeFitResult> solved;
            std::optional<HelmetProfile> profile;
            double workerMs{}, elapsedMs{};
        };
        // These caches and the worker can outlive world references. The worker
        // only holds asset names, byte buffers and math results. Joining it at
        // DLL process detach would wait for the game thread under loader lock.
        struct AssetPipeline
        {
            DeferredHelmetAssets<AssetResult> worker;
            std::vector<CachedGroundAsset> groundCache; // Accessed by the single worker only.
            std::unordered_set<std::string> missingGrounds;
            std::optional<AssetRequest> active; // Frame thread owns request queue and result caches.
            std::deque<AssetRequest> queued;
        };
        AssetPipeline& Pipeline()
        {
            static auto* pipeline = new AssetPipeline;
            return *pipeline;
        }
        std::uint64_t g_completedFits{};
        std::uint64_t g_profileCacheEpoch{};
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
        std::optional<StudioState> g_preparingStudio;
        std::uint64_t g_studioPreparationID{};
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
        // BSResourceNiBinaryStream is opened, read and closed only on the game
        // thread. A large loose or archived asset cannot monopolize one tick
        // through a long sequence of reads or a full-file zero initialization.
        class FrameResourceReader
        {
        public:
            using Bytes = std::vector<std::uint8_t>;
            std::optional<Bytes> Read(const std::string& path)
            {
                FrameProfiler::Scope scope{ PerfZone::GroundGeometryLoad };
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::microseconds{450};
                if (!m_stream) {
                    if (path.empty()) return Bytes{};
                    std::string preferred = path;
                    std::ranges::replace(preferred, '/', '\\');
                    m_stream = std::make_unique<RE::BSResourceNiBinaryStream>(preferred);
                    m_size = m_stream->Good() ? m_stream->GetSize() : 0;
                    if (!m_size || m_size > 32 * 1024 * 1024) {
                        Reset();
                        return Bytes{};
                    }
                    m_bytes.reserve(m_size);
                    if (std::chrono::steady_clock::now() >= deadline) return {};
                }
                for (unsigned chunk = 0; chunk < 4; ++chunk) {
                    const auto offset = m_bytes.size();
                    const auto count = std::min<std::size_t>(m_size - offset, 128 * 1024);
                    m_bytes.resize(offset + count);
                    if (m_stream->DoRead(m_bytes.data() + offset, count) != count) {
                        Reset();
                        return Bytes{};
                    }
                    if (m_bytes.size() == m_size) {
                        m_stream.reset();
                        return std::exchange(m_bytes, {});
                    }
                    if (std::chrono::steady_clock::now() >= deadline) break;
                }
                return {};
            }
            void Reset()
            {
                m_stream.reset();
                Bytes{}.swap(m_bytes);
            }
        private:
            std::unique_ptr<RE::BSResourceNiBinaryStream> m_stream;
            Bytes m_bytes;
            std::size_t m_size{};
        };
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
        const CachedGroundAsset* WorkerGround(const std::string& ground, const MeshBytesLoader& load)
        {
            auto& cache = Pipeline().groundCache;
            auto& missing = Pipeline().missingGrounds;
            if (const auto it = std::ranges::find(cache, ground, &CachedGroundAsset::ground); it != cache.end()) {
                if (it != cache.begin()) std::rotate(cache.begin(), it, it + 1);
                return &cache.front();
            }
            if (missing.contains(ground)) return nullptr;
            CachedGroundAsset asset{};
            asset.ground = ground;
            const auto nif = load("meshes/" + ground);
            if (!nif.empty()) {
                asset.parts = ParseGroundNifGeometry(nif);
                if (!asset.parts.empty()) asset.partVertices = LoadGroundPartVertices(asset.parts, load);
            }
            if (asset.parts.empty()) {
                if (missing.size() >= 256) missing.clear();
                missing.insert(ground);
                return nullptr;
            }
            if (cache.size() >= kMaxGroundAssets) cache.pop_back();
            cache.insert(cache.begin(), std::move(asset));
            return &cache.front();
        }
        AssetResult ComputeAsset(const AssetRequest& request, const MeshBytesLoader& load)
        {
            using Clock = std::chrono::steady_clock;
            const auto start = Clock::now();
            Clock::duration resourceWait{};
            const MeshBytesLoader timedLoader = [&](const std::string& path) {
                const auto begin = Clock::now();
                auto bytes = load(path);
                resourceWait += Clock::now() - begin;
                return bytes;
            };
            AssetResult result;
            if (const auto* ground = WorkerGround(request.ground, timedLoader)) {
                if (!request.worn.empty()) {
                    result.solved = SolveRuntimeHelmetFitFromVertices(ground->partVertices, request.worn, timedLoader);
                }
                const auto* transform = result.solved ? &result.solved->fit :
                    (request.transform ? &*request.transform : nullptr);
                if (request.worn.empty() || result.solved)
                    result.profile = MeasureHelmetProfileFromVertices(ground->parts, ground->partVertices, transform);
            }
            const auto elapsed = Clock::now() - start;
            result.workerMs = std::chrono::duration<double, std::milli>(elapsed - resourceWait).count();
            result.elapsedMs = std::chrono::duration<double, std::milli>(elapsed).count();
            return result;
        }
        void PublishAsset(const AssetRequest& request, const AssetResult& result)
        {
            if (g_profileCache.size() >= 256) {
                g_profileCache.clear();
                ++g_profileCacheEpoch;
            }
            if (request.worn.empty()) {
                g_profileCache.insert_or_assign(request.key, result.profile);
            } else {
                const auto& solved = result.solved;
                const auto readyMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - request.queuedAt).count();
                REX::INFO("[HelmetFit] geometric worker '{}' {:.3f} ms, matched={}, elapsed={:.3f} ms, ready={:.3f} ms",
                    request.key, result.workerMs, solved.has_value(), result.elapsedMs, readyMs);
                if (solved) {
                    REX::INFO("[HelmetFit] {} '{}' <-> '{}' (err={:.2f}mm, rev={:.0f}%, verts={})",
                        solved->fit.id, request.ground, solved->matchedWorn, solved->residualMm,
                        solved->reverseCoverage * 100.0F, solved->rigidVertices);
                    g_profileCache.insert_or_assign(ParametricCacheKey(request.ground, &solved->fit), result.profile);
                }
                if (g_runtimeFitCache.size() >= 256) g_runtimeFitCache.clear();
                g_runtimeFitCache.insert_or_assign(request.key, solved ? std::optional{solved->fit} : std::nullopt);
            }
        }
        void QueueAsset(AssetRequest request)
        {
            auto& pipeline = Pipeline();
            if (pipeline.active && pipeline.active->key == request.key) return;
            if (pipeline.queued.size() < 16 && std::ranges::find(pipeline.queued, request.key, &AssetRequest::key) == pipeline.queued.end())
                pipeline.queued.push_back(std::move(request));
            // A saturated queue completes other requests first. Its completion
            // revision wakes pending actors so they can try admission again.
        }
        const HelmetProfile* CachedHelmetProfile(const std::string& ground, const HelmetModelFit* fit, bool* pending = nullptr)
        {
            if (!IsValidMeshPath(ground) || IsSuitContainerModel(ground)) return nullptr;
            const auto key = ParametricCacheKey(ground, fit);
            if (const auto it = g_profileCache.find(key); it != g_profileCache.end())
                return it->second ? &*it->second : nullptr;
            AssetRequest request{ .key = key, .ground = ground };
            // Catalog and Studio string_views are game-thread data. Transfer
            // only the numerical transform consumed by profile measurement.
            if (fit) request.transform = HelmetModelFit{ {}, {}, {}, fit->rotation, fit->translation };
            QueueAsset(std::move(request));
            if (pending) *pending = true;
            return nullptr;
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
        std::optional<WaistHoldPose> WaistHoldAdjustment(const std::string& ground, const HelmetModelFit* fit)
        {
            const auto* profile = CachedHelmetProfile(ground, fit);
            return profile ? EstimateWaistHoldPose(*profile) : std::nullopt;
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
        void Publish(unsigned actor, const Entry& row, const HelmetModelFit* fit = nullptr)
        {
            const auto current = g_bindings.load();
            auto motion = PreparedGrip(row);
            const auto waist = row.edit.wideBrim ? std::nullopt : WaistHoldAdjustment(row.ground, fit);
            if (current) {
                if (const auto existing = std::ranges::find(*current, actor, &ActorBinding::actor);
                    existing != current->end() && existing->motion == motion && SameWaistHold(*existing, waist)) {
                    return;
                }
            }
            auto next = current ? std::make_shared<Bindings>(*current) : std::make_shared<Bindings>();
            if (waist) {
                REX::INFO("[HelmetGrip] actor {:08X} waist-hold tuck '{}' pitch={:+.1f}deg T=({:+.1f}, {:+.1f}, {:+.1f}) mm",
                    actor, row.ground, waist->pitchRad * (180.0F / std::numbers::pi_v<float>),
                    waist->translation[0] * 1000.0F, waist->translation[1] * 1000.0F, waist->translation[2] * 1000.0F);
            }
            ActorBinding updated{ actor, std::move(motion), waist.value_or(WaistHoldPose{}), waist.has_value() };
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
            if (seconds < 0.0F || !std::isfinite(seconds)) return;
            if (seconds <= float(kGripLastFrame) / kLibraryFps) {
                WithBoundActor(actor, [&](const ActorBinding& b) {
                    if (b.motion) b.motion->Apply(seconds, slots, count);
                });
                return;
            }
            if (!slots || count <= kShellBone || !slots[kShellBone]) return;
            const float frame = seconds * static_cast<float>(kLibraryFps);
            const float w = SmoothWeight((frame - 120.0F) / 18.0F);
            if (w <= 0.0F) return;
            WithBoundActor(actor, [&](const ActorBinding& b) {
                if (b.hasWaistHoldPose) ApplyWaistHoldCarrierPose(slots[kShellBone], b.waistHoldPose, w);
            });
        }
        void SampleWaistHold(unsigned actor, float seconds, float* const* slots, unsigned count) noexcept
        {
            if (seconds < 0.0F || !std::isfinite(seconds) || !slots || count < 1 || !slots[0]) return;
            WithBoundActor(actor, [&](const ActorBinding& b) {
                if (b.hasWaistHoldPose) ApplyWaistHoldCarrierPose(slots[0], b.waistHoldPose, 1.0F);
            });
        }
        void SampleHeldToStow(unsigned actor, float seconds, float* const* slots, unsigned count) noexcept
        {
            if (seconds < 0.0F || !std::isfinite(seconds) || !slots || count < 1 || !slots[0]) return;
            const float frame = seconds * static_cast<float>(kLibraryFps);
            const float w = 1.0F - SmoothWeight((frame - 2.0F) / 14.0F);
            if (w <= 0.0F) return;
            WithBoundActor(actor, [&](const ActorBinding& b) {
                if (b.hasWaistHoldPose) ApplyWaistHoldCarrierPose(slots[0], b.waistHoldPose, w);
            });
        }
        void SampleStowToHeld(unsigned actor, float seconds, float* const* slots, unsigned count) noexcept
        {
            if (seconds < 0.0F || !std::isfinite(seconds) || !slots || count < 1 || !slots[0]) return;
            const float frame = seconds * static_cast<float>(kLibraryFps);
            const float w = SmoothWeight((frame - 15.0F) / 9.0F);
            if (w <= 0.0F) return;
            WithBoundActor(actor, [&](const ActorBinding& b) {
                if (b.hasWaistHoldPose) ApplyWaistHoldCarrierPose(slots[0], b.waistHoldPose, w);
            });
        }
        template <EquipClip Clip> void SampleEquip(unsigned actor, float seconds, float* const* slots, unsigned count) noexcept
        {
            if (seconds < 0.0F || !std::isfinite(seconds)) return;
            constexpr float kWaistFadeFrames = Clip == EquipClip::Lin ? 28.0F : 20.0F;
            const float frame = seconds * static_cast<float>(kLibraryFps);
            WithBoundActor(actor, [&](const ActorBinding& b) {
                if (b.motion) b.motion->ApplyEquip(Clip, seconds, slots, count);
                if (frame < kWaistFadeFrames && b.hasWaistHoldPose && slots && count > kShellBone && slots[kShellBone]) {
                    const float w = 1.0F - SmoothWeight(frame / kWaistFadeFrames);
                    ApplyWaistHoldCarrierPose(slots[kShellBone], b.waistHoldPose, w);
                }
            });
        }
        template <bool Equip> void SampleFirstPerson(unsigned actor, float seconds, float* const* slots, unsigned count) noexcept
        {
            WithBoundActor(actor, [&](const ActorBinding& b) {
                if (b.motion) b.motion->ApplyFirstPerson(seconds, Equip, slots, count);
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
    std::uint64_t CompletedFits() { return g_completedFits; }
    std::uint64_t ProfileCacheEpoch() { return g_profileCacheEpoch; }

    void CollectRuntimeFit()
    {
        auto& pipeline = Pipeline();
        if (!pipeline.active && pipeline.queued.empty()) return;
        FrameProfiler::Scope frameWork{ PerfZone::RuntimeFitSolve };
        if (pipeline.active) {
            // Stream destruction also belongs on the frame thread. Process-lifetime
            // storage avoids running engine code after the resource system exits.
            static auto* reader = new FrameResourceReader;
            std::optional<AssetResult> result;
            std::exception_ptr failure;
            try {
                result = pipeline.worker.Poll([&](const std::string& path) { return reader->Read(path); });
            } catch (...) {
                // A frame-side polling error leaves the future intact for
                // another frame. A consumed future has already released its job.
                if (pipeline.worker.Busy()) throw;
                reader->Reset();
                failure = std::current_exception();
            }
            if (!result && !failure) return;
            PublishCompletedHelmetAsset(pipeline.active, g_completedFits, [&](const AssetRequest& request) {
                if (failure) {
                    try { std::rethrow_exception(failure); }
                    catch (const std::bad_alloc&) {
                        REX::WARN("[HelmetFit] insufficient memory preparing '{}'; retrying on demand", request.ground);
                        return;
                    } catch (const std::exception& e) {
                        REX::WARN("[HelmetFit] asset worker failed for '{}': {}", request.ground, e.what());
                    } catch (...) {
                        REX::WARN("[HelmetFit] asset worker failed for '{}'", request.ground);
                    }
                    result.emplace();
                }
                PublishAsset(request, *result);
            });
        }
        if (pipeline.queued.empty()) return;
        // Drop redundant profile requests if a coupled fit job supplied that
        // exact transform while the request waited for its turn.
        const auto& request = pipeline.queued.front();
        if (request.worn.empty() && g_profileCache.contains(request.key)) {
            pipeline.queued.pop_front();
            return;
        }
        static auto retryAt = std::chrono::steady_clock::time_point::min();
        if (std::chrono::steady_clock::now() < retryAt) return;
        try {
            if (pipeline.worker.Start([request](const MeshBytesLoader& load) { return ComputeAsset(request, load); })) {
                pipeline.active.emplace(std::move(pipeline.queued.front()));
                pipeline.queued.pop_front();
            }
        } catch (const std::system_error& e) {
            retryAt = std::chrono::steady_clock::now() + std::chrono::seconds{1};
            REX::WARN("[HelmetFit] could not start asset worker for '{}': {}", request.ground, e.what());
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
        if (normWorn.size() > 64) return {};

        std::string key = normGround;
        for (const auto& w : normWorn) {
            key.push_back('|');
            key += w;
        }
        if (const auto it = g_runtimeFitCache.find(key); it != g_runtimeFitCache.end()) return it->second;
        // Prepare the translation-only fallback before the potentially longer
        // worn solve. A scene keeps the transform it selected at its start.
        (void)CachedHelmetProfile(normGround, nullptr);
        QueueAsset({ .key = std::move(key), .ground = normGround, .worn = std::move(normWorn) });
        pending = true;
        return {};
    }
    bool ProfilePending(std::string_view ground, const HelmetModelFit* fit)
    {
        bool pending = false;
        (void)CachedHelmetProfile(NormalizeModelPath(ground), fit, &pending);
        return pending;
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
        g_preparingStudio.reset();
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
            std::array<const char*, kOutputBones> pointers{};
            for (size_t i = 0; i < names.size(); ++i) pointers[i] = names[i].c_str();
            g_ready = fn && fn(kGripResource, pointers.data(), kOutputBones, SampleGrip);
            if (g_ready && libraryJson.contains("equipReference")) {
                const bool lin =
                    fn("OSF/SuitProtocol/Animations/helmet_held_to_head.af", pointers.data(), kEquipBones, SampleEquip<EquipClip::Lin>);
                const bool heller =
                    fn("OSF/SuitProtocol/Animations/helmet_held_to_head_heller.af", pointers.data(), kEquipBones, SampleEquip<EquipClip::Heller>);
                REX::INFO("[HelmetGrip] equip playback Lin={} Heller={}", lin, heller);
            }
            if (g_ready) {
                const char* shellOnly[]{ "R_AnimObject1" };
                const bool hold = fn("OSF/SuitProtocol/Animations/helmet_hold.af", shellOnly, 1, SampleWaistHold);
                const bool toStow = fn("OSF/SuitProtocol/Animations/helmet_held_to_stow.af", shellOnly, 1, SampleHeldToStow);
                const bool fromStow = fn("OSF/SuitProtocol/Animations/helmet_stow_to_held.af", shellOnly, 1, SampleStowToHeld);
                REX::INFO("[HelmetGrip] waist-hold playback Hold={} HeldToStow={} StowToHeld={}", hold, toStow, fromStow);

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
    bool Select(RE::Actor* actor, RE::TESObjectARMO* armor, bool removal, const HelmetModelFit* fit)
    {
        if (!actor || !g_ready) return false;
        try {
            auto e = SelectEntry(actor, armor, removal, fit);
            if (!e.preset.empty()) {
                Publish(actor->formID, e, fit);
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
                g_preparingStudio.reset();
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
            if (op == "begin" || op == "reload" || op == "resumeBegin") {
                if (op == "resumeBegin") {
                    if (!g_preparingStudio || j.at("preparation").get<std::uint64_t>() != g_studioPreparationID ||
                        g_preparingStudio->form != armor->formID || g_preparingStudio->cell != room->formID ||
                        g_preparingStudio->selected.female != identity.female || g_preparingStudio->selected.ground != identity.ground ||
                        g_preparingStudio->selected.meshes != identity.meshes)
                        throw std::runtime_error("Equipment or preview changed. Start a fresh preview.");
                    op = "begin";
                } else {
                    g_preparingStudio.reset();
                    ++g_studioPreparationID;
                    g_studio = {};
                    ++g_fitRevision;
                    if (op == "reload") ReadOverrides();
                }
                const auto* fit = runtime->StudioCurrentFit();
                if (runtime->StudioFitPending() || ProfilePending(identity.ground, fit)) {
                    if (!g_preparingStudio) g_preparingStudio.emplace(StudioState{ armor->formID, std::move(identity), room->formID, {} });
                    const Json pending = { { "error", "Helmet measurements are loading. Inspect the helmet again." },
                        { "preparation", g_studioPreparationID } };
                    reply(pending.dump().c_str(), context);
                    return;
                }
                g_preparingStudio.reset();
                auto e = Resolve(std::move(identity), armor, fit, true);
                if (e.preset.empty()) e.preset = "constellation-v1";
                Publish(kPlayerFormID, e, fit);
                const auto starting = CarriedAlignment::FromFit(fit);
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
                    throw std::runtime_error("Enable Show helmet on hip in Suit Protocol settings.");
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
