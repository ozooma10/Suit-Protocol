// Compiled with SUIT_PROTOCOL_PROFILING=0 to guarantee production macros have zero side effects,
// evaluate SP_PROFILE_CALL exactly once, and keep SP_PROFILE_LOCK as an ordinary RAII lock.

#include "Profiling/Profile.h"
#include "Profiling/ProfilerHost.h"
#include "Util/FrameProfiler.h"

#include <mutex>
#include <stdexcept>
#include <type_traits>

namespace SuitProtocol::Profiling::Test
{
    void RunNoopMacroChecks()
    {
        int sideEffects = 0;
        auto bump = [&]() -> int {
            ++sideEffects;
            return 42;
        };

        // Non-CALL macros must NOT evaluate arguments when SUIT_PROTOCOL_PROFILING=0.
        SP_PROFILE_SCOPE("Noop.Scope");
        SP_PROFILE_COUNTER("Noop.Counter", bump());
        SP_PROFILE_GAUGE("Noop.Gauge", bump());
        SP_PROFILE_THREAD_NAME("NoopThread");
        SP_PROFILE_FRAME();
        SP_PROFILE_MARK("noop-mark");
        SP_PROFILE_HOST_INIT("1.16.244");
        SP_PROFILE_HOST_POLL();
        SP_PROFILE_HOST_SCENE_END("noop");
        SP_PROFILE_HOST_WORLD_RESET("noop");
        if (sideEffects != 0) {
            throw std::runtime_error("Non-CALL profiling macro evaluated argument in production build");
        }

        // SP_PROFILE_CALL must evaluate its expression exactly once and preserve return value.
        const int val = SP_PROFILE_CALL("Noop.Call", bump());
        if (val != 42 || sideEffects != 1) {
            throw std::runtime_error("SP_PROFILE_CALL did not evaluate expression exactly once");
        }

        // SP_PROFILE_LOCK must act as an ordinary RAII lock.
        std::mutex mtx;
        {
            SP_PROFILE_LOCK(std::scoped_lock<std::mutex>, guard, "Lock.Noop", mtx);
            if (mtx.try_lock()) {
                mtx.unlock();
                throw std::runtime_error("SP_PROFILE_LOCK failed to lock mutex in production build");
            }
        }
        if (!mtx.try_lock()) {
            throw std::runtime_error("SP_PROFILE_LOCK failed to unlock mutex on scope exit");
        }
        mtx.unlock();

        // SP_PROFILE_TASK must pass callable through cleanly.
        auto task = SP_PROFILE_TASK("Noop.Task", [&]() { return bump(); });
        if (task() != 42 || sideEffects != 2) {
            throw std::runtime_error("SP_PROFILE_TASK did not preserve callable in production build");
        }

        // FrameProfiler must compile down to trivial empty no-ops in production builds.
        static_assert(!SuitProtocol::FrameProfiler::kEnabled);
        static_assert(std::is_empty_v<SuitProtocol::FrameProfiler::Scope>);
        static_assert(std::is_empty_v<SuitProtocol::FrameProfiler::ZoneDelta>);
        auto& fp = SuitProtocol::FrameProfiler::Get();
        fp.BeginFrame();
        {
            SuitProtocol::FrameProfiler::Scope scope{ SuitProtocol::PerfZone::ProtocolTick };
            SuitProtocol::FrameProfiler::ZoneDelta delta{ fp, SuitProtocol::PerfZone::ProxyAttach };
            if (delta.Milliseconds() != 0.0) {
                throw std::runtime_error("FrameProfiler::ZoneDelta must be 0.0 in production build");
            }
        }
        if (fp.EndFrame() != 0.0 || fp.Frames() != 0 || fp.SummaryLines().empty()) {
            throw std::runtime_error("FrameProfiler production stub behaved unexpectedly");
        }
    }
} // namespace SuitProtocol::Profiling::Test
