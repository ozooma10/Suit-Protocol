#pragma once

#include "Core/HelmetBoundsGrip.h"

#include <chrono>
#include <condition_variable>
#include <future>
#include <mutex>
#include <type_traits>
#include <utility>

namespace SuitProtocol::Grip
{
    // Once get() consumes a future, no further frame can collect it. Retire
    // the request and wake consumers even if logging or cache publication fails.
    template <class Request, class Publish>
    void PublishCompletedHelmetAsset(std::optional<Request>& active, std::uint64_t& revision, Publish&& publish)
    {
        static_assert(std::is_nothrow_move_constructible_v<Request>);
        auto request = std::move(*active);
        active.reset();
        ++revision;
        std::forward<Publish>(publish)(request);
    }

    // The frame thread owns Start and Poll. One CPU job may request one resource
    // at a time. Only the worker waits for it. Nullopt from the frame reader
    // leaves a partially read stream outstanding until the next frame.
    template <class Result>
    class DeferredHelmetAssets
    {
    public:
        using Bytes = std::vector<std::uint8_t>;

        ~DeferredHelmetAssets()
        {
            {
                std::scoped_lock lock{ m_mutex };
                m_stopping = true;
            }
            m_wake.notify_one();
            if (Busy()) m_job.wait();
        }

        bool Busy() const { return m_job.valid(); }

        template <class Job>
        bool Start(Job&& job)
        {
            if (Busy()) return false;
            m_job = std::async(std::launch::async, [this, job = std::forward<Job>(job)]() mutable {
                return job(MeshBytesLoader{ [this](const auto& path) { return Read(path); } });
            });
            return true;
        }

        template <class Reader>
        std::optional<Result> Poll(Reader&& reader)
        {
            if (!Busy()) return {};
            if (m_job.wait_for(std::chrono::seconds{0}) == std::future_status::ready) return m_job.get();
            const std::string* path{};
            {
                std::unique_lock lock{ m_mutex, std::try_to_lock };
                if (!lock || !m_path) return {};
                // Read() holds this string unchanged while its worker waits.
                // This frame is the only owner that can clear the request.
                path = &*m_path;
            }
            std::optional<Bytes> bytes;
            std::exception_ptr failure;
            try { bytes = reader(*path); }
            catch (...) { failure = std::current_exception(); }
            if (!bytes && !failure) return {};
            {
                std::scoped_lock lock{ m_mutex };
                m_path.reset();
                m_bytes = std::move(bytes);
                m_failure = failure;
            }
            m_wake.notify_one();
            return {};
        }

    private:
        Bytes Read(const std::string& path)
        {
            std::unique_lock lock{ m_mutex };
            if (m_stopping) return {};
            m_path = path;
            m_wake.wait(lock, [&] { return m_stopping || !m_path; });
            if (m_stopping) return {};
            if (auto failure = std::exchange(m_failure, {})) std::rethrow_exception(failure);
            return std::move(*m_bytes);
        }

        std::mutex m_mutex;
        std::condition_variable m_wake;
        std::optional<std::string> m_path;
        std::optional<Bytes> m_bytes;
        std::exception_ptr m_failure;
        bool m_stopping{};
        std::future<Result> m_job;
    };
}
