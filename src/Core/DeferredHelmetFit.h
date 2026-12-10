#pragma once

#include "Core/RuntimeHelmetFit.h"
#include "Profiling/Profile.h"

#include <chrono>
#include <future>

namespace SuitProtocol::Grip
{
    // One owner on the frame drain. The worker owns decoded data only. Cache
    // misses for other assets retry after this job's completion is consumed.
    class DeferredHelmetFit
    {
    public:
        struct Result
        {
            std::string key;
            std::optional<RuntimeFitResult> fit;
            double workerMs{};
            std::exception_ptr error;
        };

        bool Busy() const { return m_pending.valid(); }

        bool Start(std::string key, GeometricHelmetFitJob job)
        {
            if (Busy() || !job) return false;
            m_pending = std::async(std::launch::async, [key = std::move(key), job = std::move(job)]() mutable {
                SP_PROFILE_THREAD_NAME("SuitProtocol FitWorker");
                SP_PROFILE_SCOPE("Fit.WorkerThread");
                Result result{ .key = std::move(key) };
                const auto start = std::chrono::steady_clock::now();
                try { result.fit = job(); }
                catch (...) { result.error = std::current_exception(); }
                job = nullptr; // Release the decoded candidates on this worker.
                result.workerMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
                return result;
            });
            return true;
        }

        std::optional<Result> Poll()
        {
            if (!Busy() || m_pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return {};
            return m_pending.get();
        }

    private:
        std::future<Result> m_pending;
    };
}
