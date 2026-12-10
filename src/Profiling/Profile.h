#pragma once

// Development-only profiler instrumentation for Suit Protocol (docs/PROFILING.md).
//
// Only the profiling override build (`xmake f --profiling=y`) and `suit-protocol-profiler-test`
// define SUIT_PROTOCOL_PROFILING=1. Everywhere else every macro below expands to nothing (or the
// plain C++ statement it wraps), so the shipping DLL carries zero timers, zero branches, zero
// global operator-new hooks, and zero profiler state.
//
// Rules:
// - Never pass side effects in macro arguments (except SP_PROFILE_CALL, which evaluates its
//   expression exactly once in both builds).
// - Names are string literals of the form "Category.Sub.Leaf". The category is the prefix before
//   the first '.'. Lock waits use "Lock.<owner>.<mutex>".

#if defined(SUIT_PROTOCOL_PROFILING) && SUIT_PROTOCOL_PROFILING

#include "Profiling/Profiler.h"

#define SP_PP_CAT_(a_left, a_right) a_left##a_right
#define SP_PP_CAT(a_left, a_right) SP_PP_CAT_(a_left, a_right)

#define SP_PROFILE_DESC(a_name)                                                              \
    ([]() -> ::SuitProtocol::Profiling::ScopeDesc& {                                         \
        static ::SuitProtocol::Profiling::ScopeDesc spProfDesc{ a_name, __FILE__, __LINE__ }; \
        return spProfDesc;                                                                   \
    }())

// Times the enclosing block on the calling thread (inclusive + exclusive self time + heap allocs).
#define SP_PROFILE_SCOPE(a_name)                                                                            \
    static ::SuitProtocol::Profiling::ScopeDesc SP_PP_CAT(spProfDesc_, __LINE__){ a_name, __FILE__, __LINE__ }; \
    const ::SuitProtocol::Profiling::ScopeGuard SP_PP_CAT(spProfScope_, __LINE__){ SP_PP_CAT(spProfDesc_, __LINE__) }

// Times a single expression and yields its value. Evaluates expr exactly once in both builds.
#define SP_PROFILE_CALL(a_name, ...) \
    ([&]() -> decltype(auto) {       \
        SP_PROFILE_SCOPE(a_name);    \
        return __VA_ARGS__;          \
    }())

// Adds a_delta to a global running counter (emitted as Chrome "C" counter in trace mode).
#define SP_PROFILE_COUNTER(a_name, a_delta) \
    ::SuitProtocol::Profiling::Counter(SP_PROFILE_DESC(a_name), static_cast<std::int64_t>(a_delta))

// Samples a per-thread gauge (min/max/last; emitted as Chrome "C" counter in trace mode).
#define SP_PROFILE_GAUGE(a_name, a_value) \
    ::SuitProtocol::Profiling::Gauge(SP_PROFILE_DESC(a_name), static_cast<std::int64_t>(a_value))

// Declares `Type var{ mutexes... }` and records how long lock acquisition waited.
#define SP_PROFILE_LOCK(Type, a_var, a_name, ...)                                                      \
    const std::uint64_t SP_PP_CAT(spLockBegin_, __LINE__) = ::SuitProtocol::Profiling::Now();          \
    Type a_var{ __VA_ARGS__ };                                                                         \
    ::SuitProtocol::Profiling::RecordInterval(SP_PROFILE_DESC(a_name), SP_PP_CAT(spLockBegin_, __LINE__), \
        ::SuitProtocol::Profiling::Now())

// Wraps a callable so a named scope opens whenever it runs.
#define SP_PROFILE_TASK(a_name, ...) ::SuitProtocol::Profiling::Tagged(SP_PROFILE_DESC(a_name), __VA_ARGS__)

#define SP_PROFILE_THREAD_NAME(a_name) ::SuitProtocol::Profiling::NameCurrentThread(a_name)

// Once per gameplay frame, on the frame-drain thread only.
#define SP_PROFILE_FRAME() ::SuitProtocol::Profiling::FrameMark()

// Instant timeline annotation.
#define SP_PROFILE_MARK(a_label) ::SuitProtocol::Profiling::Mark(a_label)

#else

#define SP_PROFILE_SCOPE(a_name) ((void)0)
#define SP_PROFILE_CALL(a_name, ...) (__VA_ARGS__)
#define SP_PROFILE_COUNTER(a_name, a_delta) ((void)0)
#define SP_PROFILE_GAUGE(a_name, a_value) ((void)0)
#define SP_PROFILE_LOCK(Type, a_var, a_name, ...) Type a_var{ __VA_ARGS__ }
#define SP_PROFILE_TASK(a_name, ...) (__VA_ARGS__)
#define SP_PROFILE_THREAD_NAME(a_name) ((void)0)
#define SP_PROFILE_FRAME() ((void)0)
#define SP_PROFILE_MARK(a_label) ((void)0)

#endif
