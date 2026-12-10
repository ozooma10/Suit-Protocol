#pragma once

#include "Core/BeltTether.h"
#include "Core/StarfieldNif.h"
#include "Profiling/Profile.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <exception>
#include <future>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace SuitProtocol::Grip
{
    // Staged VFS preload + off-thread CPU measurement for spacesuit belt/hip geometry.
    // The game thread pre-reads at most one NIF, one hip-region LOD0 .mesh, or up to
    // 0.75 ms of morph.dat candidate probes (stopping immediately after one loaded MDAT)
    // per frame via BSResourceNiBinaryStream, then hands ONLY owned byte buffers to a
    // worker thread so MeasureSuitHipProfile never causes multi-millisecond frame hitches.
    class DeferredSuitHipMeasure
    {
    public:
        static constexpr double kMaxProbeBudgetMs = 0.75;

        struct Result
        {
            std::string key;
            std::uint32_t suitForm{};
            bool female{};
            SuitHipProfile profile{};
            double workerMs{};
            std::exception_ptr error;
        };

        [[nodiscard]] bool Busy() const noexcept { return m_staging.has_value() || m_pending.valid(); }

        [[nodiscard]] bool IsActiveKey(std::string_view key) const noexcept
        {
            return (m_staging && m_staging->key == key) || (m_pending.valid() && m_activeKey == key);
        }

        bool Start(std::string key, std::uint32_t suitForm, bool female, std::vector<std::string> wornPaths)
        {
            if (Busy() || key.empty() || wornPaths.empty()) return false;
            m_staging = StagingJob{
                .key = std::move(key),
                .suitForm = suitForm,
                .female = female,
                .wornPaths = std::move(wornPaths),
            };
            return true;
        }

        // Advance at most one resource read (or <= kMaxProbeBudgetMs of missing-path probes)
        // on the game thread. Once every NIF is staged, launches the off-thread CPU worker
        // owning ONLY the pre-loaded byte buffers.
        template <class ReadBytesFn>
        void StepStage(ReadBytesFn&& readBytes)
        {
            if (!m_staging) return;
            SP_PROFILE_SCOPE("Fit.SuitHipStageIO");
            auto& job = *m_staging;
            const auto stageStart = std::chrono::steady_clock::now();

            const auto finishCurrentNif = [&]() {
                if (job.currentNifHasHip && !job.currentNifQuery.empty() && !job.currentNifBytes.empty()) {
                    job.resources.emplace(std::move(job.currentNifQuery), std::move(job.currentNifBytes));
                }
                job.currentNifQuery.clear();
                job.currentNifBytes.clear();
                job.currentNifHasHip = false;
                job.pendingMeshes.clear();
                job.nextMesh = 0;
                job.pendingMorphs.clear();
                job.nextMorph = 0;
                job.phase = StagePhase::ReadNif;
            };

            if (job.phase == StagePhase::ReadNif) {
                if (job.nextNif < job.wornPaths.size()) {
                    const std::string& nifRel = job.wornPaths[job.nextNif++];
                    if (!nifRel.empty()) {
                        std::string query = nifRel.starts_with("meshes/") ? nifRel : ("meshes/" + nifRel);
                        auto nifBytes = readBytes(query);
                        if (!nifBytes.empty()) {
                            const auto parts = ParseWornNifGeometry(nifBytes);
                            for (const auto& part : parts) {
                                if (part.lod0MeshPath.empty() || part.bones.empty()) continue;
                                bool anyHip = false;
                                for (const auto& bone : part.bones) {
                                    if (IsHipRegionBoneName(bone.boneName)) {
                                        anyHip = true;
                                        break;
                                    }
                                }
                                if (!anyHip) continue;
                                job.currentNifHasHip = true;
                                if (!job.resources.contains(part.lod0MeshPath) &&
                                    std::find(job.pendingMeshes.begin(), job.pendingMeshes.end(), part.lod0MeshPath) == job.pendingMeshes.end()) {
                                    job.pendingMeshes.push_back(part.lod0MeshPath);
                                }
                            }
                            if (job.currentNifHasHip) {
                                job.currentNifQuery = std::move(query);
                                job.currentNifBytes = std::move(nifBytes);
                                job.pendingMorphs = BuildSuitMorphDatCandidates(nifRel);
                                job.nextMesh = 0;
                                job.nextMorph = 0;
                                job.phase = !job.pendingMeshes.empty() ? StagePhase::ReadMesh : StagePhase::ProbeMorph;
                            }
                        }
                    }
                    if (job.phase != StagePhase::ReadNif || job.nextNif < job.wornPaths.size()) {
                        return; // At most one NIF read per frame.
                    }
                }
            } else if (job.phase == StagePhase::ReadMesh) {
                while (job.nextMesh < job.pendingMeshes.size()) {
                    const std::string& meshPath = job.pendingMeshes[job.nextMesh++];
                    if (job.resources.contains(meshPath)) continue;
                    auto meshBytes = readBytes(meshPath);
                    if (!meshBytes.empty()) {
                        job.resources.emplace(meshPath, std::move(meshBytes));
                        if (job.nextMesh >= job.pendingMeshes.size()) {
                            job.phase = StagePhase::ProbeMorph;
                        }
                        return; // One .mesh file read completed for this frame.
                    }
                    if (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - stageStart).count() >= kMaxProbeBudgetMs) {
                        return;
                    }
                }
                job.phase = StagePhase::ProbeMorph;
                return;
            } else if (job.phase == StagePhase::ProbeMorph) {
                bool foundMorph = false;
                while (job.nextMorph < job.pendingMorphs.size()) {
                    const std::string& cand = job.pendingMorphs[job.nextMorph++];
                    if (job.resources.contains(cand)) {
                        foundMorph = true;
                        break;
                    }
                    auto mdat = readBytes(cand);
                    if (mdat.size() >= 24 && std::memcmp(mdat.data(), "MDAT", 4) == 0) {
                        job.resources.emplace(cand, std::move(mdat));
                        foundMorph = true;
                        break;
                    }
                    if (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - stageStart).count() >= kMaxProbeBudgetMs) {
                        return;
                    }
                }
                if (foundMorph || job.nextMorph >= job.pendingMorphs.size()) {
                    finishCurrentNif();
                    if (job.nextNif < job.wornPaths.size() || foundMorph) {
                        return; // Loaded one MDAT or still have remaining NIFs.
                    }
                } else {
                    return;
                }
            }

            if (job.phase != StagePhase::ReadNif || job.nextNif < job.wornPaths.size()) return;

            auto finishedStage = std::move(*m_staging);
            m_staging.reset();
            m_activeKey = finishedStage.key;
            try {
                m_pending = std::async(std::launch::async, [stage = std::move(finishedStage)]() mutable {
                    SP_PROFILE_THREAD_NAME("SuitProtocol SuitWorker");
                    SP_PROFILE_SCOPE("Fit.SuitHipWorker");
                    Result out{
                        .key = std::move(stage.key),
                        .suitForm = stage.suitForm,
                        .female = stage.female,
                    };
                    const auto start = std::chrono::steady_clock::now();
                    try {
                        const auto& res = stage.resources;
                        out.profile = MeasureSuitHipProfile(stage.wornPaths,
                            [&res](const std::string& path) -> std::vector<std::uint8_t> {
                                const auto it = res.find(path);
                                return it != res.end() ? it->second : std::vector<std::uint8_t>{};
                            });
                    } catch (...) {
                        out.error = std::current_exception();
                    }
                    out.workerMs = std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - start).count();
                    return out;
                });
            } catch (...) {
                m_activeKey.clear();
                throw;
            }
        }

        std::optional<Result> Poll()
        {
            if (!m_pending.valid() || m_pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
                return {};
            }
            m_activeKey.clear();
            return m_pending.get();
        }

    private:
        enum class StagePhase : std::uint8_t { ReadNif, ReadMesh, ProbeMorph };

        struct StagingJob
        {
            std::string key;
            std::uint32_t suitForm{};
            bool female{};
            std::vector<std::string> wornPaths;
            std::size_t nextNif{};
            StagePhase phase{ StagePhase::ReadNif };
            std::string currentNifQuery;
            std::vector<std::uint8_t> currentNifBytes;
            bool currentNifHasHip{};
            std::vector<std::string> pendingMeshes;
            std::size_t nextMesh{};
            std::vector<std::string> pendingMorphs;
            std::size_t nextMorph{};
            std::unordered_map<std::string, std::vector<std::uint8_t>> resources;
        };

        std::optional<StagingJob> m_staging;
        std::string m_activeKey;
        std::future<Result> m_pending;
    };
} // namespace SuitProtocol::Grip
