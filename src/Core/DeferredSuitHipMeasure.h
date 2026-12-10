#pragma once

#include "Core/BeltTether.h"
#include "Core/StarfieldNif.h"
#include "Profiling/Profile.h"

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
    // The game thread pre-reads at most one NIF (plus its hip-region LOD0 .mesh and matching
    // morph.dat) per frame via BSResourceNiBinaryStream, then hands ONLY owned byte buffers
    // to a worker thread so MeasureSuitHipProfile never stalls the frame drain.
    class DeferredSuitHipMeasure
    {
    public:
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

        // Advance at most one NIF's VFS reads on the game thread. Once every NIF is staged,
        // launches the off-thread CPU worker owning ONLY the pre-loaded byte buffers.
        template <class ReadBytesFn>
        void StepStage(ReadBytesFn&& readBytes)
        {
            if (!m_staging) return;
            SP_PROFILE_SCOPE("Fit.SuitHipStageIO");
            auto& job = *m_staging;
            if (job.nextNif < job.wornPaths.size()) {
                const std::string& nifRel = job.wornPaths[job.nextNif++];
                if (!nifRel.empty()) {
                    const std::string query = nifRel.starts_with("meshes/") ? nifRel : ("meshes/" + nifRel);
                    auto nifBytes = readBytes(query);
                    if (!nifBytes.empty()) {
                        const auto parts = ParseWornNifGeometry(nifBytes);
                        bool nifHasHipPart = false;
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
                            nifHasHipPart = true;
                            if (!job.resources.contains(part.lod0MeshPath)) {
                                auto meshBytes = readBytes(part.lod0MeshPath);
                                if (!meshBytes.empty()) {
                                    job.resources.emplace(part.lod0MeshPath, std::move(meshBytes));
                                }
                            }
                        }
                        if (nifHasHipPart) {
                            for (const auto& cand : BuildSuitMorphDatCandidates(nifRel)) {
                                if (job.resources.contains(cand)) break;
                                auto mdat = readBytes(cand);
                                if (mdat.size() >= 24 && std::memcmp(mdat.data(), "MDAT", 4) == 0) {
                                    job.resources.emplace(cand, std::move(mdat));
                                    break;
                                }
                            }
                            job.resources.emplace(query, std::move(nifBytes));
                        }
                    }
                }
            }
            if (job.nextNif < job.wornPaths.size()) return;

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
        struct StagingJob
        {
            std::string key;
            std::uint32_t suitForm{};
            bool female{};
            std::vector<std::string> wornPaths;
            std::size_t nextNif{};
            std::unordered_map<std::string, std::vector<std::uint8_t>> resources;
        };

        std::optional<StagingJob> m_staging;
        std::string m_activeKey;
        std::future<Result> m_pending;
    };
} // namespace SuitProtocol::Grip
