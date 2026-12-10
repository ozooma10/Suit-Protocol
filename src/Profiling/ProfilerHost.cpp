// Development-only profiler host for Suit Protocol: compiled ONLY when `--profiling=y`.
// Owns <Documents>\My Games\Starfield\SFSE\SuitProtocol\profiles\, command.json / status.json IPC,
// automatic dump triggers, and [Profile] log summaries.

#include "Profiling/ProfilerHost.h"
#include "Profiling/Profiler.h"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#ifndef NOMINMAX
#    define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#undef ERROR

namespace SuitProtocol::Profiling::Host
{
    namespace
    {
        using json = nlohmann::ordered_json;

        constexpr auto        kPollInterval = std::chrono::seconds(1);
        constexpr std::size_t kMaxCommandBytes = 64 * 1024;
        constexpr int         kMaxParseFailures = 3;

        std::string LoadedBuildId()
        {
            const auto base = REX::FModule::GetCurrentModule().GetBaseAddress();
            const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
            const auto& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
            const auto size = nt->OptionalHeader.SizeOfImage;
            if (!directory.VirtualAddress || directory.VirtualAddress >= size || directory.Size > size - directory.VirtualAddress) return {};
            const auto* entries = reinterpret_cast<const IMAGE_DEBUG_DIRECTORY*>(base + directory.VirtualAddress);
            for (std::size_t i = 0; i < directory.Size / sizeof(*entries); ++i) {
                const auto& entry = entries[i];
                if (entry.Type != IMAGE_DEBUG_TYPE_CODEVIEW || entry.SizeOfData < 24 ||
                    !entry.AddressOfRawData || entry.AddressOfRawData >= size || entry.SizeOfData > size - entry.AddressOfRawData) continue;
                const auto* record = reinterpret_cast<const std::uint8_t*>(base + entry.AddressOfRawData);
                if (std::memcmp(record, "RSDS", 4) != 0) continue;
                std::string id;
                for (const auto byte : std::span(record + 4, 16)) std::format_to(std::back_inserter(id), "{:02x}", byte);
                std::uint32_t age{};
                std::memcpy(&age, record + 20, sizeof(age));
                return std::format("{}-{}", id, age);
            }
            return {};
        }

        struct State
        {
            std::mutex            lock;
            bool                  statusDirty = false;
            std::filesystem::path dir;
            std::string           gameVersion;
            std::string           dllVersion;
            std::string           buildId;
            std::string           label = "session";
            std::string           captureStartedAt;
            bool                  autoDump = false; // Default off so steady gameplay runs stay unperturbed unless requested.
            std::uint64_t         sequence = 0;
            int                   parseFailures = 0;
            json                  lastCommand = nullptr;
            json                  lastDump = nullptr;
            std::string           pendingLabel;
            std::string           pendingReason;
        };

        // Intentionally leaked process-lifetime state so detached writer threads never race static destruction.
        State& Get()
        {
            static auto* state = new State;
            return *state;
        }

        std::atomic<bool> g_writing{ false };
        std::atomic<bool> g_dumpQueued{ false };

        std::string UtcNow()
        {
            return std::format("{:%FT%T}Z", std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now()));
        }

        std::optional<Mode> ParseMode(std::string_view a_text)
        {
            if (a_text == "off") return Mode::kOff;
            if (a_text == "stats") return Mode::kStats;
            if (a_text == "trace") return Mode::kTrace;
            return std::nullopt;
        }

        // Caller holds state.lock.
        void WriteStatusLocked(State& a_state)
        {
            if (a_state.dir.empty()) return;
            a_state.statusDirty = true;
            const json status{
                { "sequence", ++a_state.sequence },
                { "build", kProfilingBuildMarker },
                { "dllVersion", a_state.dllVersion },
                { "buildId", a_state.buildId },
                { "gameVersion", a_state.gameVersion },
                { "mode", ModeName(CurrentMode()) },
                { "label", a_state.label },
                { "captureStartedAt", a_state.captureStartedAt },
                { "autoDump", a_state.autoDump },
                { "ringEvents", RingCapacity() },
                { "busy", g_writing.load() },
                { "dir", a_state.dir.string() },
                { "lastCommand", a_state.lastCommand },
                { "lastDump", a_state.lastDump },
                { "updatedAt", UtcNow() }
            };
            const auto target = a_state.dir / "status.json";
            const auto temp = a_state.dir / "status.json.tmp";
            std::error_code ec;
            {
                std::ofstream file(temp, std::ios::binary | std::ios::trunc);
                file << status.dump(2) << '\n';
                if (!file) return;
            }
            std::filesystem::rename(temp, target, ec);
            a_state.statusDirty = static_cast<bool>(ec);
        }

        bool Dump(std::string a_label, std::string a_reason, bool a_resetAfter)
        {
            auto& state = Get();
            if (g_writing.exchange(true)) {
                REX::WARN("[Profile] dump '{}' skipped: previous dump is still writing", a_label);
                return false;
            }
            struct WritingRollback
            {
                bool committed = false;
                ~WritingRollback()
                {
                    if (!committed) {
                        g_writing.store(false, std::memory_order_release);
                    }
                }
            } rollback;

            try {
                auto snapshot = std::make_shared<Snapshot>(Capture());
                if (a_resetAfter) {
                    Reset();
                }

                DumpMeta meta;
                std::filesystem::path dir;
                {
                    std::scoped_lock lock{ state.lock };
                    if (a_resetAfter) state.captureStartedAt = UtcNow();
                    dir = state.dir;
                    meta.label = a_label.empty() ? state.label : a_label;
                    meta.reason = std::move(a_reason);
                    meta.plugin = "Suit Protocol";
                    meta.dllVersion = state.dllVersion;
                    meta.buildId = state.buildId;
                    meta.gameVersion = state.gameVersion;
                    WriteStatusLocked(state);
                }

                std::thread([snapshot = std::move(snapshot), dir = std::move(dir), meta = std::move(meta)]() mutable {
                    try {
                        const auto res = Write(*snapshot, dir, meta);
                        for (const auto& line : res.summary) {
                            REX::INFO("[Profile] {}", line);
                        }
                        if (!res.error.empty()) {
                            REX::ERROR("[Profile] dump '{}' failed: {}", meta.label, res.error);
                        }
                        auto& st = Get();
                        std::scoped_lock lock{ st.lock };
                        st.lastDump = {
                            { "at", UtcNow() },
                            { "label", meta.label },
                            { "reason", meta.reason },
                            { "stats", res.stats.empty() ? json(nullptr) : json(res.stats.string()) },
                            { "trace", res.trace.empty() ? json(nullptr) : json(res.trace.string()) },
                            { "error", res.error.empty() ? json(nullptr) : json(res.error) }
                        };
                        g_writing.store(false, std::memory_order_release);
                        WriteStatusLocked(st);
                    } catch (const std::exception& e) {
                        REX::ERROR("[Profile] dump thread failed: {}", e.what());
                        g_writing.store(false, std::memory_order_release);
                    } catch (...) {
                        g_writing.store(false, std::memory_order_release);
                    }
                }).detach();
                rollback.committed = true;
                return true;
            } catch (const std::exception& e) {
                REX::ERROR("[Profile] dump '{}' launch failed: {}", a_label, e.what());
                return false;
            } catch (...) {
                REX::ERROR("[Profile] dump '{}' launch failed", a_label);
                return false;
            }
        }

        void ExecuteCommand(const json& a_cmd)
        {
            auto& state = Get();
            const std::string command = a_cmd.value("command", std::string{});
            bool ok = true;
            std::string error;

            std::string dumpLabel;
            bool doDump = false;
            bool resetAfter = false;

            {
                std::scoped_lock lock{ state.lock };
                if (a_cmd.contains("autoDump") && a_cmd["autoDump"].is_boolean()) {
                    state.autoDump = a_cmd["autoDump"].get<bool>();
                }
                if (a_cmd.contains("ringEvents") && a_cmd["ringEvents"].is_number_unsigned()) {
                    SetRingCapacity(a_cmd["ringEvents"].get<std::uint32_t>());
                }
                if (a_cmd.contains("label") && a_cmd["label"].is_string()) {
                    const auto lbl = a_cmd["label"].get<std::string>();
                    if (!lbl.empty()) state.label = lbl;
                }

                if (command == "start") {
                    const auto modeStr = a_cmd.value("mode", std::string{ "stats" });
                    if (const auto parsed = ParseMode(modeStr)) {
                        SetMode(*parsed);
                        Reset();
                        state.captureStartedAt = UtcNow();
                        REX::INFO("[Profile] started capture '{}' (mode={})", state.label, ModeName(*parsed));
                    } else {
                        ok = false;
                        error = "unknown mode: " + modeStr;
                    }
                } else if (command == "stop") {
                    SetMode(Mode::kOff);
                    REX::INFO("[Profile] stopped capture");
                } else if (command == "reset") {
                    Reset();
                    state.captureStartedAt = UtcNow();
                    REX::INFO("[Profile] reset capture window '{}'", state.label);
                } else if (command == "mark") {
                    const auto lbl = a_cmd.value("label", std::string{ "mark" });
                    Mark(lbl);
                } else if (command == "dump") {
                    doDump = true;
                    dumpLabel = a_cmd.value("label", state.label);
                    resetAfter = a_cmd.value("reset", false);
                } else if (command == "status") {
                    // Status report only.
                } else {
                    ok = false;
                    error = "unknown command: " + command;
                }

                state.lastCommand = {
                    { "at", UtcNow() },
                    { "command", command },
                    { "ok", ok },
                    { "error", error.empty() ? json(nullptr) : json(error) }
                };
                WriteStatusLocked(state);
            }

            if (doDump && ok) {
                (void)Dump(std::move(dumpLabel), "command", resetAfter);
            }
        }
    } // namespace

    void Initialize(std::string_view a_gameVersion)
    {
        try {
            auto& state = Get();
            std::filesystem::path dir;
            if (const auto logs = SFSE::log::log_directory()) {
                dir = logs->parent_path() / "SuitProtocol" / "profiles";
            } else {
                dir = std::filesystem::current_path() / "SuitProtocolProfiles";
            }
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            // Delete any stale command.json from a previous session.
            std::filesystem::remove(dir / "command.json", ec);

            NameCurrentThread("Game Main");
            SetMode(Mode::kStats);
            Reset();

            {
                std::scoped_lock lock{ state.lock };
                state.dir = dir;
                state.gameVersion = std::string(a_gameVersion);
                state.dllVersion = SFSE::GetPluginVersion().string();
                state.buildId = LoadedBuildId();
                state.label = "boot";
                state.captureStartedAt = UtcNow();
                WriteStatusLocked(state);
            }
            REX::WARN("[Profile] {}: development-only profiler build of Suit Protocol. Never ship or package this DLL.",
                kProfilingBuildMarker);
            REX::INFO("[Profile] capture started (stats) at load; commands go to {}", (dir / "command.json").string());
        } catch (const std::exception& e) {
            REX::ERROR("[Profile] host init failed: {}", e.what());
        }
    }

    void Poll() noexcept
    {
        try {
            auto& state = Get();

            if (g_dumpQueued.exchange(false, std::memory_order_acq_rel)) {
                std::string lbl, reason;
                {
                    std::scoped_lock lock{ state.lock };
                    lbl = std::move(state.pendingLabel);
                    reason = std::move(state.pendingReason);
                }
                if (!reason.empty()) {
                    (void)Dump(std::move(lbl), std::move(reason), true);
                }
            }

            static auto lastPoll = std::chrono::steady_clock::now();
            const auto now = std::chrono::steady_clock::now();
            if (now - lastPoll < kPollInterval) return;
            lastPoll = now;

            std::filesystem::path cmdPath;
            {
                std::scoped_lock lock{ state.lock };
                if (state.statusDirty) WriteStatusLocked(state);
                if (state.dir.empty()) return;
                cmdPath = state.dir / "command.json";
            }

            std::error_code ec;
            if (!std::filesystem::exists(cmdPath, ec)) return;
            const auto size = std::filesystem::file_size(cmdPath, ec);
            if (ec || size == 0 || size > kMaxCommandBytes) return;

            std::string raw(static_cast<std::size_t>(size), '\0');
            {
                std::ifstream in(cmdPath, std::ios::binary);
                if (!in.read(raw.data(), static_cast<std::streamsize>(size))) return;
            }

            json parsed;
            try {
                parsed = json::parse(raw);
            } catch (const std::exception& e) {
                std::scoped_lock lock{ state.lock };
                if (++state.parseFailures >= kMaxParseFailures) {
                    state.parseFailures = 0;
                    std::filesystem::rename(cmdPath, state.dir / "command.rejected.json", ec);
                    REX::WARN("[Profile] rejected malformed command.json: {}", e.what());
                }
                return;
            }

            {
                std::scoped_lock lock{ state.lock };
                state.parseFailures = 0;
            }
            std::filesystem::remove(cmdPath, ec);
            ExecuteCommand(parsed);
        } catch (...) {}
    }

    void OnSceneEnd(std::string_view a_label) noexcept
    {
        try {
            auto& state = Get();
            std::scoped_lock lock{ state.lock };
            if (!state.autoDump) return;
            state.pendingLabel = "scene-end-" + std::string(a_label);
            state.pendingReason = "scene-end";
            g_dumpQueued.store(true, std::memory_order_release);
        } catch (...) {}
    }

    void OnWorldReset(std::string_view a_reason) noexcept
    {
        try {
            auto& state = Get();
            std::scoped_lock lock{ state.lock };
            if (!state.autoDump) return;
            state.pendingLabel = "world-reset-" + std::string(a_reason);
            state.pendingReason = "world-reset";
            g_dumpQueued.store(true, std::memory_order_release);
        } catch (...) {}
    }
} // namespace SuitProtocol::Profiling::Host
