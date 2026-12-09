#include "Integration/StarfieldRuntime.h"
#include "Integration/StarfieldRuntimeDetail.h"
#include "Integration/HelmetGripRuntime.h"
#include "Core/HelmetScenes.h"
#include "Integration/PluginPaths.h"
#include "Integration/PapyrusDispatch.h"
#include "Integration/PresentationPersistence.h"
#include "Integration/HelmetAppearance.h"
#include "Integration/HelmetModelSelection.h"
#include "Integration/CompanionApparel.h"
#include "Integration/OSFEngineAPI.h"

#include "RE/B/BSScriptUtil.h"
#include "RE/S/Script.h"
#include "Util/FrameProfiler.h"
#include "Util/SceneGraph.h"

#include <bit>
#include <fstream>
#include <nlohmann/json.hpp>
#include "Core/Types.h"

namespace SuitProtocol
{
    namespace
    {
        using namespace RuntimeDetail;

        // Hidden-stow scale: sub-pixel at any distance, but far enough from
        // zero that nothing in the engine divides by a degenerate scale.
        constexpr float kStashedProxyScale = 0.0001F;
        constexpr char kBeltTetherMeshPath[] = "SuitProtocol\\helmet_carabiner.nif";

        bool EqualNoCase(std::string_view lhs, std::string_view rhs)
        {
            const auto lower = [](unsigned char c) { return std::tolower(c); };
            return std::ranges::equal(lhs, rhs, {}, lower, lower);
        }

        std::optional<std::uint32_t> ParseHex(std::string_view text)
        {
            if (text.starts_with("0x") || text.starts_with("0X")) text.remove_prefix(2);
            std::uint32_t result{};
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), result, 16);
            if (text.empty() || error != std::errc{} || end != text.data() + text.size()) return std::nullopt;
            return result;
        }

        ModelPlacement PlacementFromTransform(const RE::NiTransform& transform)
        {
            const auto& r = transform.rotate;
            const auto& t = transform.translate;
            // Engine storage is transposed relative to column-vector math.
            // Read it with the exact inverse mapping of TransformFromPlacement.
            return { { r[0].x, r[1].x, r[2].x, r[0].y, r[1].y, r[2].y, r[0].z, r[1].z, r[2].z },
                { t.x, t.y, t.z }, transform.scale };
        }

        const char* SafeStr(const char* value) noexcept
        {
            return value ? value : "";
        }

        void LogTransform(std::string_view label, const RE::NiTransform& transform)
        {
            const auto& t = transform.translate;
            const auto& r = transform.rotate;
            REX::INFO("[Proxy] transform {}: T ({:.6f}, {:.6f}, {:.6f}) S {:.6f} R [{:.6f}, {:.6f}, {:.6f}; {:.6f}, {:.6f}, {:.6f}; "
                "{:.6f}, {:.6f}, {:.6f}]", label, t.x, t.y, t.z, transform.scale, r[0].x, r[0].y, r[0].z, r[1].x, r[1].y, r[1].z,
                r[2].x, r[2].y, r[2].z);
        }

        void LogAttachment(std::string_view label, const ProxyAttachment& placement)
        {
            const auto& p = placement.position;
            const auto& r = placement.rotation;
            REX::INFO("[Proxy] {} '{}' pos ({:.6f}, {:.6f}, {:.6f}) rot ({:.3f}, {:.3f}, {:.3f}) scale {:.3f}", label, placement.node,
                p[0], p[1], p[2], r[0], r[1], r[2], placement.scale);
        }

        // Live Numpad physics & hang tuner (player-only, foreground-window-guarded, saves to tether-tuning.json).
        TetherTuning g_tetherTuning{};
        std::uint64_t g_tetherTuningVersion{ 1 };
        bool g_tetherTuningLoaded{};

        std::filesystem::path TetherTuningPath()
        {
            return PluginPaths::Data() / "tether-tuning.json";
        }

        void EnsureTetherTuningLoaded()
        {
            if (g_tetherTuningLoaded) return;
            g_tetherTuningLoaded = true;
            const auto path = TetherTuningPath();
            std::error_code ec;
            if (!std::filesystem::exists(path, ec)) return;
            try {
                std::ifstream in(path);
                const auto j = nlohmann::json::parse(in);
                auto read = [&](const char* key, float& field, float lo, float hi) {
                    if (j.contains(key) && j[key].is_number()) {
                        const float v = j[key].get<float>();
                        if (std::isfinite(v)) field = std::clamp(v, lo, hi);
                    }
                };
                read("motionGain", g_tetherTuning.motionGain, 0.20F, 4.00F);
                read("damping", g_tetherTuning.damping, 0.15F, 1.00F);
                read("stiffness", g_tetherTuning.stiffness, 2.50F, 10.0F);
                read("maxSwingDeg", g_tetherTuning.maxSwingDeg, 4.0F, 36.0F);
                read("thighPush", g_tetherTuning.thighPush, 0.00F, 0.70F);
                read("filterMs", g_tetherTuning.filterMs, 20.0F, 140.0F);
                read("restDroopDeg", g_tetherTuning.restDroopDeg, 30.0F, 72.0F);
                read("restStrapDeg", g_tetherTuning.restStrapDeg, 4.0F, 28.0F);
                ++g_tetherTuningVersion;
                REX::INFO("[Proxy] loaded tether tuning from '{}': gain={:.2f} damp={:.2f} stiff={:.1f} maxDeg={:.0f} thigh={:.2f} filter={:.0f}ms droop={:.0f}deg strap={:.0f}deg",
                    path.string(), g_tetherTuning.motionGain, g_tetherTuning.damping, g_tetherTuning.stiffness,
                    g_tetherTuning.maxSwingDeg, g_tetherTuning.thighPush, g_tetherTuning.filterMs,
                    g_tetherTuning.restDroopDeg, g_tetherTuning.restStrapDeg);
            } catch (const std::exception& e) {
                REX::WARN("[Proxy] failed to parse '{}': {}", path.string(), e.what());
            }
        }

        bool SaveTetherTuning()
        {
            const auto path = TetherTuningPath();
            try {
                std::filesystem::create_directories(path.parent_path());
                nlohmann::json j{
                    { "motionGain", g_tetherTuning.motionGain },
                    { "damping", g_tetherTuning.damping },
                    { "stiffness", g_tetherTuning.stiffness },
                    { "maxSwingDeg", g_tetherTuning.maxSwingDeg },
                    { "thighPush", g_tetherTuning.thighPush },
                    { "filterMs", g_tetherTuning.filterMs },
                    { "restDroopDeg", g_tetherTuning.restDroopDeg },
                    { "restStrapDeg", g_tetherTuning.restStrapDeg },
                };
                std::ofstream out(path, std::ios::binary | std::ios::trunc);
                out << j.dump(2) << '\n';
                out.close();
                REX::INFO("[Proxy] saved tether tuning to '{}': gain={:.2f} damp={:.2f} stiff={:.1f} maxDeg={:.0f} thigh={:.2f} filter={:.0f}ms droop={:.0f}deg strap={:.0f}deg",
                    path.string(), g_tetherTuning.motionGain, g_tetherTuning.damping, g_tetherTuning.stiffness,
                    g_tetherTuning.maxSwingDeg, g_tetherTuning.thighPush, g_tetherTuning.filterMs,
                    g_tetherTuning.restDroopDeg, g_tetherTuning.restStrapDeg);
                return static_cast<bool>(out);
            } catch (const std::exception& e) {
                REX::WARN("[Proxy] failed to save '{}': {}", path.string(), e.what());
                return false;
            }
        }

        struct TunerKeysApi
        {
            using GetAsyncKeyStateFn = std::int16_t(__stdcall*)(int);
            using GetForegroundWindowFn = void*(__stdcall*)();
            using GetWindowThreadProcessIdFn = std::uint32_t(__stdcall*)(void*, std::uint32_t*);
            using GetCurrentProcessIdFn = std::uint32_t(__stdcall*)();
            GetAsyncKeyStateFn getAsyncKeyState{};
            GetForegroundWindowFn getForegroundWindow{};
            GetWindowThreadProcessIdFn getWindowThreadProcessId{};
            GetCurrentProcessIdFn getCurrentProcessId{};
            bool checked{};
            bool available{};
        };

        const TunerKeysApi& ResolveTunerKeysApi() noexcept
        {
            static TunerKeysApi api{};
            if (api.checked) return api;
            api.checked = true;
            auto user32 = REX::W32::GetModuleHandleW(L"user32.dll");
            auto kernel32 = REX::W32::GetModuleHandleW(L"kernel32.dll");
            if (!user32 || !kernel32) return api;
            api.getAsyncKeyState = reinterpret_cast<TunerKeysApi::GetAsyncKeyStateFn>(
                REX::W32::GetProcAddress(user32, "GetAsyncKeyState"));
            api.getForegroundWindow = reinterpret_cast<TunerKeysApi::GetForegroundWindowFn>(
                REX::W32::GetProcAddress(user32, "GetForegroundWindow"));
            api.getWindowThreadProcessId = reinterpret_cast<TunerKeysApi::GetWindowThreadProcessIdFn>(
                REX::W32::GetProcAddress(user32, "GetWindowThreadProcessId"));
            api.getCurrentProcessId = reinterpret_cast<TunerKeysApi::GetCurrentProcessIdFn>(
                REX::W32::GetProcAddress(kernel32, "GetCurrentProcessId"));
            api.available = api.getAsyncKeyState && api.getForegroundWindow &&
                            api.getWindowThreadProcessId && api.getCurrentProcessId;
            return api;
        }

        bool IsStarfieldForegroundAndUnpaused() noexcept
        {
            const auto& api = ResolveTunerKeysApi();
            if (!api.available) return false;
            void* fg = api.getForegroundWindow();
            if (!fg) return false;
            std::uint32_t pid{};
            (void)api.getWindowThreadProcessId(fg, &pid);
            if (pid != api.getCurrentProcessId()) return false;
            if (auto* ui = RE::UI::GetSingleton()) {
                static const RE::BSFixedString kConsole{ "Console" };
                static const RE::BSFixedString kPause{ "PauseMenu" };
                static const RE::BSFixedString kMain{ "MainMenu" };
                if (ui->IsMenuOpen(kConsole) || ui->IsMenuOpen(kPause) || ui->IsMenuOpen(kMain)) return false;
            }
            return true;
        }

        struct TunerParam
        {
            const char* label;
            float TetherTuning::*field;
            float lo;
            float hi;
            float step;
            const char* unit;
            bool updatesLayout;
        };

        constexpr std::array<TunerParam, 8> kTunerParams{ {
            { "Motion Gain", &TetherTuning::motionGain,   0.20F, 4.00F, 0.20F, "",    false },
            { "Damping",     &TetherTuning::damping,      0.15F, 1.00F, 0.04F, "",    false },
            { "Stiffness",   &TetherTuning::stiffness,    2.50F, 10.0F, 0.40F, "",    false },
            { "Max Swing",   &TetherTuning::maxSwingDeg,  4.00F, 36.0F, 2.00F, "deg", false },
            { "Thigh Push",  &TetherTuning::thighPush,    0.00F, 0.70F, 0.04F, "",    false },
            { "Smoothing",   &TetherTuning::filterMs,     20.0F, 140.F, 10.0F, "ms",  false },
            { "Hang Droop",  &TetherTuning::restDroopDeg, 30.0F, 72.0F, 2.00F, "deg", true  },
            { "Strap Tilt",  &TetherTuning::restStrapDeg, 4.00F, 28.0F, 1.00F, "deg", true  },
        } };

        struct TetherTunerResult
        {
            bool layoutChanged{};
            bool testKick{};
            std::string toast;
        };

        TetherTunerResult PollLiveTetherTuner()
        {
            TetherTunerResult result{};
            // VK_NUMPAD0..9 = 0x60..0x69, VK_DECIMAL = 0x6E.
            constexpr std::array<int, 11> kVks{
                0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6E
            };
            static std::array<bool, 11> s_prevDown{};
            static std::size_t s_selected{};

            if (!IsStarfieldForegroundAndUnpaused()) {
                s_prevDown.fill(false);
                return result;
            }
            const auto& api = ResolveTunerKeysApi();
            std::array<bool, 11> pressed{};
            for (std::size_t i = 0; i < kVks.size(); ++i) {
                const bool down = (api.getAsyncKeyState(kVks[i]) & 0x8000) != 0;
                pressed[i] = down && !s_prevDown[i];
                s_prevDown[i] = down;
            }

            auto formatVal = [](const TunerParam& p) {
                const float v = g_tetherTuning.*(p.field);
                return p.step >= 1.0F ? std::format("{:.0f}{}", v, p.unit) : std::format("{:.2f}{}", v, p.unit);
            };
            auto stepParam = [&](std::size_t idx, float dir) {
                const auto& p = kTunerParams[idx];
                float& v = g_tetherTuning.*(p.field);
                v = std::clamp(v + dir * p.step, p.lo, p.hi);
                if (p.updatesLayout) {
                    ++g_tetherTuningVersion;
                    result.layoutChanged = true;
                }
                result.toast = std::format("Tether: {} = {}", p.label, formatVal(p));
                REX::INFO("[Proxy] live tune: {} = {}", p.label, formatVal(p));
            };

            if (pressed[7]) { // Num7: prev param
                s_selected = (s_selected + kTunerParams.size() - 1) % kTunerParams.size();
                const auto& p = kTunerParams[s_selected];
                result.toast = std::format("Tether [{}/{}]: {} = {} (Num4-/6+)", s_selected + 1, kTunerParams.size(), p.label, formatVal(p));
            } else if (pressed[8]) { // Num8: next param
                s_selected = (s_selected + 1) % kTunerParams.size();
                const auto& p = kTunerParams[s_selected];
                result.toast = std::format("Tether [{}/{}]: {} = {} (Num4-/6+)", s_selected + 1, kTunerParams.size(), p.label, formatVal(p));
            } else if (pressed[4]) { // Num4: decrease selected
                stepParam(s_selected, -1.0F);
            } else if (pressed[6]) { // Num6: increase selected
                stepParam(s_selected, +1.0F);
            } else if (pressed[1]) { // Num1: quick Motion Gain -
                s_selected = 0;
                stepParam(0, -1.0F);
            } else if (pressed[3]) { // Num3: quick Motion Gain +
                s_selected = 0;
                stepParam(0, +1.0F);
            } else if (pressed[2]) { // Num2: quick Damping + (calmer)
                s_selected = 1;
                stepParam(1, +1.0F);
            } else if (pressed[5]) { // Num5: quick Damping - (livelier)
                s_selected = 1;
                stepParam(1, -1.0F);
            } else if (pressed[9]) { // Num9: test impulse kick
                result.testKick = true;
                result.toast = std::format("Tether: Test impulse (gain={:.2f}, damp={:.2f})",
                    g_tetherTuning.motionGain, g_tetherTuning.damping);
            } else if (pressed[0]) { // Num0: save & log preset
                result.toast = SaveTetherTuning()
                    ? std::format("Tether: Saved (gain={:.2f} damp={:.2f} stiff={:.1f} max={:.0f}deg)",
                        g_tetherTuning.motionGain, g_tetherTuning.damping, g_tetherTuning.stiffness, g_tetherTuning.maxSwingDeg)
                    : "Tether: Save failed (check log)";
            } else if (pressed[10]) { // Num.: reset defaults
                g_tetherTuning = {};
                ++g_tetherTuningVersion;
                result.layoutChanged = true;
                std::error_code ec;
                std::filesystem::remove(TetherTuningPath(), ec);
                result.toast = "Tether: Reset to defaults";
                REX::INFO("[Proxy] live tune: reset to defaults");
            }
            return result;
        }
    }

    void StarfieldRuntime::LoadHelmetProfiles()
    {
        // No profiles.json ships; its absence is the normal built-in placement.
        const auto file = PluginPaths::HelmetProfiles();
        if (std::error_code ec; !std::filesystem::exists(file, ec)) {
            REX::INFO("[Proxy] no '{}'; using the built-in placement", file.string());
            return;
        }
        std::string error;
        if (!s_profiles.Load(file, error)) {
            REX::WARN("[Proxy] profile file '{}' was not loaded: {}; using the built-in placement", file.string(), error);
            return;
        }
        ResolveHelmetProfiles();
    }

    void StarfieldRuntime::ResolveHelmetProfiles()
    {
        m_equippedHelmetForm.reset();
        m_equippedProfile = nullptr;
        m_equippedModelFit.reset();
        s_resolvedProfiles.clear();
        for (const auto& profile : s_profiles.Profiles()) {
            const auto formID = ResolveProfileForm(profile.form);
            if (!formID) {
                REX::WARN("[Proxy] profile form '{}' could not be resolved", profile.form);
                continue;
            }
            if (s_resolvedProfiles.contains(*formID)) REX::WARN("[Proxy] multiple entries resolve to {:08X}; last profile wins", *formID);
            s_resolvedProfiles[*formID] = &profile;
            REX::INFO("[Proxy] profile '{}' ({}) -> {:08X}", profile.form, HelmetProfileSet::KindName(profile.kind), *formID);
        }
        REX::INFO("[Proxy] loaded {} profile(s), resolved {}", s_profiles.Profiles().size(), s_resolvedProfiles.size());
        LogAttachment("fallback stow", s_profiles.Fallback().stow);
    }

    std::optional<std::uint32_t> StarfieldRuntime::ResolveProfileForm(std::string_view form) const
    {
        const auto isArmor = [](std::uint32_t formID) { return RE::TESForm::LookupByID<RE::TESObjectARMO>(formID) != nullptr; };
        if (const auto separator = form.find('|'); separator != std::string_view::npos) {
            const auto plugin = form.substr(0, separator);
            const auto localID = ParseHex(form.substr(separator + 1));
            auto* dataHandler = RE::TESDataHandler::GetSingleton();
            if (!localID || plugin.empty() || !dataHandler) return std::nullopt;
            const auto find = [&](const auto& files) -> const RE::TESFile* {
                for (const auto* file : files) {
                    if (file && EqualNoCase(file->fileName, plugin)) return file;
                }
                return nullptr;
            };
            // Full, medium and small plugins occupy FormID ranges XX......, FDXX.... and FEXXX....
            const auto& loaded = dataHandler->compiledFileCollection;
            std::uint32_t formID{};
            if (const auto* file = find(loaded.files)) {
                formID = (static_cast<std::uint32_t>(file->compileIndex) << 24U) | (*localID & 0x00FFFFFFU);
            } else if (const auto* medium = find(loaded.mediumFiles)) {
                formID = 0xFD000000U | (static_cast<std::uint32_t>(medium->fileIndex.mediumIndex) << 16U) | (*localID & 0x0000FFFFU);
            } else if (const auto* small = find(loaded.smallFiles)) {
                formID = 0xFE000000U | (static_cast<std::uint32_t>(small->fileIndex.smallIndex) << 12U) | (*localID & 0x00000FFFU);
            } else {
                return std::nullopt;
            }
            return isArmor(formID) ? std::optional{ formID } : std::nullopt;
        }
        if (const auto formID = ParseHex(form); formID && isArmor(*formID)) return formID;
        if (auto* armor = LookupEditorID<RE::TESObjectARMO>(form)) return armor->formID;
        return std::nullopt;
    }

    const HelmetProfile& StarfieldRuntime::ResolveProfile(std::uint32_t formID) const
    {
        // Fallback(), not Default(): the loaded file's `default` block is what
        // every helmet without its own entry uses, and on a stock install that
        // is every helmet.
        if (s_resolvedProfiles.empty()) return s_profiles.Fallback();
        const auto it = s_resolvedProfiles.find(formID);
        return it != s_resolvedProfiles.end() ? *it->second : s_profiles.Fallback();
    }

    bool StarfieldRuntime::UseBeltTetherFor(std::uint32_t helmetForm) const
    {
        if (!helmetForm || s_resolvedProfiles.contains(helmetForm)) return false;
        const auto& profile = ResolveProfile(helmetForm);
        return profile.SupportsProxy() && profile.stow.node == "C_Hips";
    }

    void StarfieldRuntime::RefreshTetherLayout(bool force)
    {
        EnsureTetherTuningLoaded();
        const auto* helmet = ResolveStandaloneHelmet();
        const std::uint32_t helmetForm = helmet ? helmet->formID : 0U;
        const auto* fit = helmetForm ? ResolveEquippedModelFit() : nullptr;
        const std::string_view fitId = fit ? std::string_view{ fit->id } : std::string_view{};
        if (!force && m_tetherLayoutReady && !m_tetherSuitDirty &&
            m_tetherHelmetForm == helmetForm && m_tetherFitId == fitId &&
            m_tetherTuningVersion == g_tetherTuningVersion) {
            return;
        }
        std::uint32_t suitForm{};
        const auto suitProfile = Grip::ResolveSuitHipProfile(GetActor(), &suitForm);
        const auto* helmetProfile = helmet ? Grip::CachedProfileForHelmet(ResolveStandaloneHelmet(), fit) : nullptr;
        const auto next = SolveBeltTetherLayout(suitProfile, helmetProfile, g_tetherTuning);
        const bool anchorChanged = !m_tetherLayoutReady ||
            m_tetherSuitForm != suitForm ||
            std::abs(next.anchorInHips.translation[0] - m_tetherLayout.anchorInHips.translation[0]) > 1e-4F ||
            std::abs(next.anchorInHips.translation[1] - m_tetherLayout.anchorInHips.translation[1]) > 1e-4F ||
            std::abs(next.anchorInHips.translation[2] - m_tetherLayout.anchorInHips.translation[2]) > 1e-4F;
        m_tetherLayout = next;
        m_tetherLayoutReady = true;
        m_tetherSuitDirty = false;
        m_tetherSuitForm = suitForm;
        m_tetherHelmetForm = helmetForm;
        m_tetherTuningVersion = g_tetherTuningVersion;
        m_tetherFitId = std::string{ fitId };
        if (anchorChanged) m_tetherAnchorDirty = true;
        if (!m_tetherHasTick) {
            m_tetherPendulum.Reset(m_stowedHelmetDesired ? m_tetherLayout.loadedRestOutRad : m_tetherLayout.emptyRestOutRad);
        }
    }

    bool StarfieldRuntime::EnsureTether(bool loading)
    {
        if (m_tether) return true;
        if (m_tetherLoadFailed) return false;
        RE::NiPointer<RE::NiAVObject> clone;
        if (!Util::CreateLooseModelVisual(kBeltTetherMeshPath, clone)) {
            if (!loading) {
                m_tetherLoadFailed = true;
                REX::WARN("[Proxy] belt carabiner NIF '{}' could not be loaded; using bare suit-aware hang", kBeltTetherMeshPath);
            }
            return false;
        }
        clone->name = "SuitProtocol_BeltTether";
        static const RE::BSFixedString kPivotName{ "TetherPivot" };
        auto* pivotObj = clone->GetObjectByName(kPivotName);
        auto* pivotNode = pivotObj ? pivotObj->GetAsNiNode() : nullptr;
        if (!pivotNode) {
            if (!loading) {
                m_tetherLoadFailed = true;
                REX::WARN("[Proxy] belt carabiner NIF '{}' is missing TetherPivot node; using bare suit-aware hang", kBeltTetherMeshPath);
            }
            return false;
        }
        m_tether = std::move(clone);
        m_tetherPivot = RE::NiPointer<RE::NiAVObject>{ pivotNode };
        m_tetherLocation = ProxyLocation::Detached;
        m_tetherAnchorDirty = true;
        REX::INFO("[Proxy] loaded belt carabiner '{}' for actor {:08X}", kBeltTetherMeshPath, ActorFormID());
        return true;
    }

    bool StarfieldRuntime::AttachTether(const RE::NiPointer<RE::NiAVObject>& root, bool loading)
    {
        if (!root) return false;
        if (!m_tether && !EnsureTether(loading)) return false;
        auto* target = ResolveProxyTarget(root, "C_Hips");
        if (!target) return false;
        m_tether->local = TransformFromPlacement(m_tetherLayout.anchorInHips);
        if (m_tether->parent != target) {
            if (!Util::AttachChild(target, m_tether.get())) {
                REX::ERROR("[Proxy] AttachChild('C_Hips') failed for belt carabiner");
                DestroyTether();
                m_tetherLoadFailed = !loading;
                return false;
            }
        }
        if (m_tetherPivot) {
            m_tetherPivot->local = TransformFromPlacement(
                BuildTetherPivotPlacement(m_tetherLayout.pivotOriginInAnchor, m_tetherPendulum.OutTiltRad(), m_tetherPendulum.TanSwayRad()));
            Util::UpdateOwnedVisual(m_tetherPivot.get(), root.get());
        }
        if (!Util::UpdateOwnedVisual(m_tether.get(), root.get())) return false;
        m_tetherLocation = ProxyLocation::Stow;
        m_tetherAnchorDirty = false;
        return true;
    }

    void StarfieldRuntime::StashTether()
    {
        if (!m_tether || m_tetherLocation != ProxyLocation::Stow) return;
        m_tether->local.scale = kStashedProxyScale;
        Util::UpdateOwnedVisual(m_tether.get(), m_proxyActorRoot.get());
        m_tetherLocation = ProxyLocation::Stashed;
    }

    bool StarfieldRuntime::DetachTether()
    {
        auto* parent = m_tether ? m_tether->parent : nullptr;
        if (!parent) return true;
        return Util::DetachChild(parent, m_tether.get());
    }

    void StarfieldRuntime::ClearTetherBinding()
    {
        m_tetherLocation = ProxyLocation::Detached;
        m_tetherAnchorDirty = true;
        m_tetherHasTick = false;
        m_tetherRightThigh.reset();
    }

    void StarfieldRuntime::DestroyTether()
    {
        if (m_tether && !DetachTether()) {
            REX::ERROR("[Proxy] retaining belt carabiner because detach failed");
            return;
        }
        DiscardTether();
    }

    void StarfieldRuntime::DiscardTether()
    {
        m_tether.reset();
        m_tetherPivot.reset();
        ClearTetherBinding();
        m_tetherWasLoaded = false;
    }

    void StarfieldRuntime::ApplyProxyTransform(const ProxyAttachment& attachment)
    {
        // Explicit per-form profiles contain final, user-fitted hip placements.
        // Inherited placements use the suit-aware Candidate B belt-carabiner layout.
        const bool inherited = !s_resolvedProfiles.contains(m_proxyHelmetForm) && m_proxyHelmetForm == EquippedHelmetForm();
        const auto* fit = inherited ? ResolveEquippedModelFit() : nullptr;
        if (inherited && UseBeltTetherFor(m_proxyHelmetForm)) {
            RefreshTetherLayout();
            const float restOut = m_tetherLayout.loadedRestOutRad;
            m_proxy->local = TransformFromPlacement(EvaluateTetheredHelmetInHips(m_tetherLayout, restOut, 0.0F, fit));
            return;
        }
        ProxyAttachment adjusted = attachment;
        if (inherited) {
            if (const auto shift = Grip::HipClearanceOffset(ResolveStandaloneHelmet(), fit)) {
                for (std::size_t i = 0; i < 3; ++i) adjusted.position[i] += (*shift)[i];
            }
        }
        ApplyTransform(*m_proxy, adjusted, fit);
    }

    bool StarfieldRuntime::EnsureProxy(bool loading)
    {
        if (!m_settings.helmetProxyEnabled) return false;
        auto* helmet = ResolveStandaloneHelmet();
        if (!helmet) return false;
        if (m_proxy && m_proxyHelmetForm == helmet->formID && m_proxyHelmetInstance.get() == m_equippedHelmetInstance.get()) return true;
        if (m_proxyFailures >= kMaxProxyFailures && m_proxyFailedForm == helmet->formID &&
            m_proxyFailedInstance.get() == m_equippedHelmetInstance.get()) return false;
        DestroyProxy();
        if (m_proxy) {
            REX::ERROR("[Proxy] previous proxy could not be released; refusing to replace it");
            return false;
        }
        const auto& profile = ResolveProfile(helmet->formID);
        if (!profile.SupportsProxy()) {
            REX::INFO("[Proxy] helmet {:08X} profile '{}' does not create a proxy", helmet->formID, HelmetProfileSet::KindName(profile.kind));
            return false;
        }

        RE::NiPointer<RE::NiAVObject> clone;
        bool cloned{};
        auto& profiler = FrameProfiler::Get();
        const FrameProfiler::ZoneDelta cloneTime{ profiler, PerfZone::ProxyClone };
        const FrameProfiler::ZoneDelta nativeTime{ profiler, PerfZone::ProxyCloneNative };
        {
            // Clone3D can synchronously touch model data, making it the prime
            // hitch suspect on the seal/unseal edge.
            FrameProfiler::Scope scope{ PerfZone::ProxyClone };
            cloned = Util::CreateEquippedHelmetVisual(helmet, clone);
        }
        if (!cloned) {
            REX::WARN("[Proxy] helmet {:08X} Clone3D produced no visual", helmet->formID);
            NoteProxyFailure(helmet->formID, loading);
            return false;
        }
        clone->name = "SuitProtocol_HelmetProxy";
        (void)ResolveEquippedModelFit();
        if (!m_equippedModelFitDisabled && !ApplyHelmetAppearance(clone.get(), helmet, m_equippedHelmetInstance.get())) {
            NoteProxyFailure(helmet->formID, loading);
            return false;
        }
        // Failures are forgotten only once AttachProxy places the clone.
        m_proxy = std::move(clone);
        m_proxyHelmetForm = helmet->formID;
        m_proxyHelmetInstance = m_equippedHelmetInstance;
        // Clone3D(nullptr, ...) is independent of the actor's current 3D. Keep
        // the owned clone unbound until a live root is available for attachment.
        ClearProxyBinding();
        REX::INFO("[Proxy] cloned helmet {:08X} '{}' using {} profile during {} (total {:.3f} ms, native {:.3f} ms)", helmet->formID,
            SafeStr(helmet->GetFormEditorID()), HelmetProfileSet::KindName(profile.kind), loading ? "loading" : "gameplay",
            cloneTime.Milliseconds(), nativeTime.Milliseconds());
        return true;
    }

    // Each attempt can be a synchronous Clone3D plus topology work. Clone and
    // attach failures share one count, cleared only once the helmet is placed
    // on the hip: a clone that succeeds but never attaches would otherwise be
    // re-cloned forever. A helmet that keeps failing in gameplay stops being
    // retried until a different helmet is equipped, the profiles reload, or
    // the game loads. Returns true when this failure reached the cap.
    bool StarfieldRuntime::NoteProxyFailure(std::uint32_t helmetForm, bool loading)
    {
        // Loading can expose the form before its model or skeleton is ready.
        if (loading) return false;
        if (m_proxyFailedForm != helmetForm || m_proxyFailedInstance.get() != m_equippedHelmetInstance.get()) {
            m_proxyFailedForm = helmetForm;
            m_proxyFailedInstance = m_equippedHelmetInstance;
            m_proxyFailures = 0;
        }
        if (++m_proxyFailures != kMaxProxyFailures) return false;
        REX::WARN("[Proxy] helmet {:08X} failed to clone or attach {} times; no stowed helmet until another helmet is equipped, "
            "profiles reload or the game loads", helmetForm, kMaxProxyFailures);
        return true;
    }

    void StarfieldRuntime::ForgetProxyFailures()
    {
        m_proxyFailedForm = 0;
        m_proxyFailedInstance.reset();
        m_proxyFailures = 0;
    }

    bool StarfieldRuntime::RefreshProxyVisual()
    {
        FrameProfiler::Scope scope{ PerfZone::ProxyTransformUpdate };
        if (Util::UpdateOwnedVisual(m_proxy.get(), m_proxyActorRoot.get())) return true;
        REX::ERROR("[Proxy] visual update failed");
        return false;
    }

    bool StarfieldRuntime::DetachProxy()
    {
        auto* parent = m_proxy ? m_proxy->parent : nullptr;
        if (!parent) return true;
        FrameProfiler::Scope scope{ PerfZone::ProxyDetach };
        if (Util::DetachChild(parent, m_proxy.get())) return true;
        REX::ERROR("[Proxy] DetachChild failed");
        return false;
    }

    void StarfieldRuntime::ClearProxyBinding()
    {
        m_proxyActorRoot.reset();
        m_proxyTarget.reset();
        m_proxyTargetName.clear();
        m_proxyLocation = ProxyLocation::Detached;
    }

    bool StarfieldRuntime::DetachProxyForRebind()
    {
        if (m_tether) {
            (void)DetachTether();
            ClearTetherBinding();
        }
        if (!m_proxy) return true;
        if (!DetachProxy()) return false;
        // Suit Protocol still owns the unparented clone. Only the attachment
        // belongs to the retired actor 3D, so a same-helmet regeneration does
        // not need another synchronous Clone3D call.
        ClearProxyBinding();
        if (m_stowHandoffPhase == StowHandoffPhase::Active) m_stowHandoffPhase = StowHandoffPhase::Pending;
        return true;
    }

    RE::NiNode* StarfieldRuntime::ResolveProxyTarget(const RE::NiPointer<RE::NiAVObject>& root, std::string_view node)
    {
        if (!root) return nullptr;
        if (m_proxyTarget && m_proxyTargetName == node) return m_proxyTarget->GetAsNiNode();

        FrameProfiler::Scope scope{ PerfZone::ProxyTargetLookup };
        RE::NiNode* target{};
        if (node == "$ActorRoot") {
            target = root->GetAsNiNode();
        } else {
            const std::string name{ node };
            auto* object = root->GetObjectByName(RE::BSFixedString(name.c_str()));
            target = object ? object->GetAsNiNode() : nullptr;
        }
        m_proxyTarget = RE::NiPointer<RE::NiAVObject>{ target };
        m_proxyTargetName = target ? std::string{ node } : std::string{};
        return target;
    }

    bool StarfieldRuntime::AttachProxy(const ProxyAttachment& attachment, bool loading)
    {
        if (!m_proxy && !EnsureProxy(loading)) return false;
        const auto root = ResolveActorRoot();
        if (!root) {
            REX::WARN("[Proxy] actor 3D unavailable before attachment");
            DetachProxyForRebind();
            return false;
        }
        if (m_proxyActorRoot && root.get() != m_proxyActorRoot.get()) {
            REX::INFO("[Proxy] rebinding owned helmet clone to regenerated actor 3D");
            if (!DetachProxyForRebind()) return false;
        }
        m_proxyActorRoot = root;

        auto* target = ResolveProxyTarget(root, attachment.node);
        if (!target) {
            REX::WARN("[Proxy] target node '{}' was not found or is not attachable", attachment.node);
            return false;
        }
        ApplyProxyTransform(attachment);
        auto* currentParent = m_proxy->parent;
        if (currentParent != target) {
            auto& profiler = FrameProfiler::Get();
            const FrameProfiler::ZoneDelta attachTime{ profiler, PerfZone::ProxyAttach };
            const FrameProfiler::ZoneDelta nativeTime{ profiler, PerfZone::ProxyAttachNative, PerfZone::ProxyDetachNative };
            bool attached{};
            {
                FrameProfiler::Scope scope{ PerfZone::ProxyAttach };
                attached = Util::AttachChild(target, m_proxy.get());
            }
            if (!attached) {
                REX::ERROR("[Proxy] AttachChild('{}') failed", attachment.node);
                // Do not retain a detached or ambiguously parented clone. A null
                // proxy makes maintenance recreate and retry it on a later frame,
                // until the shared failure cap stops re-cloning this helmet.
                const auto form = m_proxyHelmetForm;
                DestroyProxy();
                NoteProxyFailure(form, loading);
                return false;
            }
            REX::INFO("[Proxy] topology attached helmet {:08X} to '{}' during {} (total {:.3f} ms, native {:.3f} ms)", m_proxyHelmetForm,
                attachment.node, loading ? "loading" : "gameplay", attachTime.Milliseconds(),
                nativeTime.Milliseconds());
        }
        if (!RefreshProxyVisual()) {
            // The clone stays parented but unplaced. Retry on a throttle, not
            // every frame; at the cap, give the hip up rather than show it wrong.
            if (NoteProxyFailure(m_proxyHelmetForm, loading)) DestroyProxy();
            else m_stowedRetryFrames = 60;
            return false;
        }
        ForgetProxyFailures();
        m_proxyLocation = ProxyLocation::Stow;
        REX::DEBUG("[Proxy] helmet {:08X} placed on '{}' at ({:.3f}, {:.3f}, {:.3f}), scale {:.3f}", m_proxyHelmetForm, attachment.node,
            attachment.position[0], attachment.position[1], attachment.position[2], attachment.scale);
        return true;
    }

    void StarfieldRuntime::AttachStowedProxy(bool loading)
    {
        if (EnsureProxy(loading)) AttachProxy(ResolveProfile(m_proxyHelmetForm).stow, loading);
    }

    // Hides the stow without touching scene-graph topology. Detach looked like
    // the natural hide lever, but its guarded wrapper measured as a hitch
    // (2026-07-30: DetachChild 35-45 ms, reattach 145 ms; every topology
    // operation on this subtree was expensive, not just the first). Those
    // timings included per-field VirtualQuery validation; native-only profiling
    // now separates the two. Keep the accepted behavior: attached with a
    // sub-pixel, nonzero scale. Showing again is AttachProxy's same-parent
    // path, which rewrites the full profile transform. Equipment changes
    // destroy it; actor-3D regeneration detaches and rebinds the same clone.
    void StarfieldRuntime::StashProxy()
    {
        // A clone that never attached is not in the scene graph; there is nothing to hide.
        if (!m_proxy || m_proxyLocation != ProxyLocation::Stow) return;
        m_proxy->local.scale = kStashedProxyScale;
        RefreshProxyVisual();
        m_proxyLocation = ProxyLocation::Stashed;
        REX::DEBUG("[Proxy] stashed helmet {:08X} in place (scale {})", m_proxyHelmetForm, kStashedProxyScale);
    }

    void StarfieldRuntime::DestroyProxy()
    {
        CancelStowHandoff();
        DestroyTether();
        if (m_proxy) {
            if (!DetachProxy()) {
                REX::ERROR("[Proxy] retaining ownership because detach failed");
                return;
            }
            REX::DEBUG("[Proxy] destroying owned helmet proxy {:08X}", m_proxyHelmetForm);
        }
        DiscardProxy();
    }

    void StarfieldRuntime::ResetProxyForLoad()
    {
        // A failed load can keep the original skeleton alive. Only detach
        // from that skeleton if it still belongs to the player.
        if (m_proxyActorRoot && ResolveActorRoot() == m_proxyActorRoot) DestroyProxy();
        else DiscardProxy();
        ForgetProxyFailures();
        m_tetherLoadFailed = false;
        m_tetherSuitDirty = true;
    }

    void StarfieldRuntime::DiscardProxy()
    {
        CancelStowHandoff();
        DiscardTether();
        m_proxy.reset();
        m_proxyHelmetInstance.reset();
        ClearProxyBinding();
        m_proxyHelmetForm = 0;
    }

    void StarfieldRuntime::SetStowedHelmetVisible(bool visible)
    {
        if (visible && HelmetPresentationExcluded()) visible = false;
        const bool alreadyResolved = visible ? m_proxy && m_proxyLocation == ProxyLocation::Stow :
            !m_proxy || m_proxyLocation != ProxyLocation::Stow;
        if (m_stowedHelmetDesired == visible && alreadyResolved) return;
        m_stowedHelmetDesired = visible;
        m_stowedRetryFrames = 0;
        if (m_actor && !ActorLoaded()) {
            CancelStowHandoff();
            return;
        }
        if (!visible) {
            StashProxy();
            CancelStowHandoff();
            return;
        }
        // A parentless clone is completed by staged maintenance. A normal
        // stashed show stays synchronous so the authored cue remains exact,
        // but it is only a transform write on the already-cached parent.
        if (m_proxy && m_proxyLocation == ProxyLocation::Stashed) AttachStowedProxy();
    }

    void StarfieldRuntime::BeginStowedHelmetHandoff()
    {
        m_stowedHelmetDesired = true;
        m_stowedRetryFrames = 0;
        m_stowHandoffPhase = StowHandoffPhase::Pending;
        TickStowHandoff();
    }

    void StarfieldRuntime::TickStowHandoff(bool loading)
    {
        if (m_stowHandoffPhase == StowHandoffPhase::Inactive || !m_stowedHelmetDesired) return;
        if (!m_proxy && !EnsureProxy(loading)) return;
        const auto& profile = ResolveProfile(m_proxyHelmetForm);
        if (!profile.HasHandoff()) {
            CancelStowHandoff();
            AttachProxy(profile.stow, loading);
            return;
        }
        if (m_stowHandoffPhase == StowHandoffPhase::Pending) {
            // Capture the rendered source before attaching/rebuilding the rig.
            // The authored pose is only a fallback: rightArm leaves the live
            // torso untouched, so its exact release varies with the idle pose.
            std::optional<RE::NiTransform> source;
            auto* actor = GetActor();
            const auto root = ResolveActorRoot();
            static const RE::BSFixedString kCarrier{ "R_AnimObject1" };
            auto* carrier = root ? root->GetObjectByName(kCarrier) : nullptr;
            auto* target = root ? ResolveProxyTarget(root, profile.stow.node) : nullptr;
            if (actor && m_osf && m_sceneOwnership.Owns(m_osf->GetSceneForActor(actor)) &&
                m_appearanceSceneProp && carrier && target &&
                m_appearanceSceneProp->parent == carrier) {
                // Convert both native matrices before doing world-to-local
                // math. Treating engine rows as column-vector rows can mirror
                // the below-hip offset upward and reverse rotation order.
                const auto local = RelativeHelmetPlacement(PlacementFromTransform(m_appearanceSceneProp->world),
                    PlacementFromTransform(target->world));
                if (local) source = TransformFromPlacement(*local);
            }
            if (!AttachProxy(profile.stow, loading)) return;
            const auto targetTransform = m_proxy->local;
            if (source) {
                m_proxy->local = *source; // Includes the model fit; never apply it twice.
                if (!RefreshProxyVisual()) return;
            }
            const auto& origin = m_proxy->local;
            m_stowHandoffLerp = {
                .fromPos = origin.translate,
                .toPos = targetTransform.translate,
                .fromRot = RE::NiQuaternion{ origin.rotate }.Normalize(),
                .toRot = RE::NiQuaternion{ targetTransform.rotate }.Normalize(),
                .fromScale = origin.scale,
                .toScale = targetTransform.scale
            };
            m_stowHandoffStarted = std::chrono::steady_clock::now();
            m_stowHandoffPhase = StowHandoffPhase::Active;
            return;
        }
        if (m_proxyLocation != ProxyLocation::Stow) {
            m_stowHandoffPhase = StowHandoffPhase::Pending;
            return;
        }

        const float elapsedMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - m_stowHandoffStarted).count();
        const auto holdMs = static_cast<float>(profile.handoffHoldMs);
        const auto settleMs = static_cast<float>(profile.handoffSettleMs);
        if (elapsedMs < holdMs) return;
        if (settleMs <= 0.0F || elapsedMs >= holdMs + settleMs) {
            CancelStowHandoff();
            AttachProxy(profile.stow, loading);
            return;
        }
        const float linear = (elapsedMs - holdMs) / settleMs;
        const float t = linear * linear * (3.0F - 2.0F * linear);
        auto& local = m_proxy->local;
        local.translate = m_stowHandoffLerp.fromPos * (1.0F - t) + m_stowHandoffLerp.toPos * t;
        RE::NiQuaternion::Slerp(m_stowHandoffLerp.fromRot, m_stowHandoffLerp.toRot, t).Normalize().ToMatrix(local.rotate);
        local.scale = std::lerp(m_stowHandoffLerp.fromScale, m_stowHandoffLerp.toScale, t);
        RefreshProxyVisual();
    }

    void StarfieldRuntime::TickProxyMaintenance(bool loading)
    {
        if (loading) ForgetProxyFailures();
        if ((m_proxy || m_tether || m_settings.helmetProxyEnabled) && HelmetPresentationExcluded()) {
            m_stowedHelmetDesired = false;
            if (m_proxy || m_tether) DestroyProxy();
            return;
        }
        if (!m_proxy) {
            // Clone independently of actor 3D so loading can pay this cost as soon
            // as inventory is ready. Target lookup and topology attachment remain
            // staged on later game-thread ticks when a live root exists.
            if (!m_settings.helmetProxyEnabled) {
                if (m_tether) DestroyTether();
                return;
            }
            const auto* standalone = ResolveStandaloneHelmet();
            const auto helmetForm = standalone ? standalone->formID : 0U;
            if (helmetForm != m_stowedRetryHelmetForm) {
                ResetStowRetry(helmetForm);
            }
            if (!helmetForm || !ResolveProfile(helmetForm).SupportsProxy()) return;
            if (m_stowedRetryFrames > 0) {
                --m_stowedRetryFrames;
                return;
            }
            // Loading can expose the form before its model is ready. Retry there
            // soon enough to keep the work behind the loading screen; throttle
            // ordinary gameplay failures more heavily to avoid log spam.
            if (!EnsureProxy(loading)) m_stowedRetryFrames = loading ? 30 : 300;
            return;
        }

        const auto root = ResolveActorRoot();
        const auto* standalone = ResolveStandaloneHelmet();
        const auto helmetForm = standalone ? standalone->formID : 0U;
        if (helmetForm != m_proxyHelmetForm || m_proxyHelmetInstance.get() != m_equippedHelmetInstance.get()) {
            REX::INFO("[Proxy] invalidated by equipment change");
            DestroyProxy();
            ResetStowRetry(helmetForm);
            return;
        }
        if (m_proxyActorRoot && root.get() != m_proxyActorRoot.get()) {
            REX::INFO("[Proxy] invalidated by actor 3D change; retaining owned clone");
            // Never compound detach with lookup/attach in this frame. The same
            // clone resumes its preparation pipeline on a later game-thread tick.
            if (DetachProxyForRebind()) {
                ResetStowRetry(helmetForm);
            }
            return;
        }
        // A loading tick may already have cloned the inventory model while the
        // replacement actor root is not ready. Retain it until that root exists.
        if (!root) return;
        // Bind the target cache to this exact root before skeleton lookup.
        if (!m_proxyActorRoot) m_proxyActorRoot = root;

        if (m_proxyLocation == ProxyLocation::Detached) {
            if (m_stowedRetryFrames > 0) {
                --m_stowedRetryFrames;
                return;
            }
            const auto& profile = ResolveProfile(m_proxyHelmetForm);
            const auto& node = profile.stow.node;
            if (!m_proxyTarget || m_proxyTargetName != node) {
                if (!ResolveProxyTarget(root, node)) {
                    REX::WARN("[Proxy] stow target '{}' was not found or is not attachable", node);
                    m_stowedRetryFrames = 60;
                }
                return;
            }
            if (m_stowHandoffPhase != StowHandoffPhase::Inactive) TickStowHandoff(loading);
            else AttachStowedProxy(loading);
            if (!m_proxy) m_stowedRetryFrames = 60;
            else if (!m_stowedHelmetDesired) StashProxy();
            return;
        }

        // Stable show/hide requests are idempotent. In particular, Finish()
        // reasserting the stow after the authored resume cue does no work.
        // A failed placement throttles its own retry instead of repeating
        // every frame.
        if (!m_stowedHelmetDesired) StashProxy();
        else if (m_stowedRetryFrames > 0) --m_stowedRetryFrames;
        else if (m_stowHandoffPhase != StowHandoffPhase::Inactive) TickStowHandoff(loading);
        else if (m_proxyLocation != ProxyLocation::Stow) AttachStowedProxy(loading);
        else if (!loading && !m_sceneOwnership.Active()) {
            if (m_waitingForModelFit && m_completedFits != Grip::CompletedFits()) (void)ResolveEquippedModelFit();
            if (std::exchange(m_stowFitChanged, false)) {
                m_tetherSuitDirty = true;
                ApplyProxyTransform(ResolveProfile(m_proxyHelmetForm).stow);
                RefreshProxyVisual();
            }
        }

        TickBeltTether(root, loading);
    }

    void StarfieldRuntime::TickBeltTether(const RE::NiPointer<RE::NiAVObject>& root, bool loading)
    {
        const bool companionSuitHidden = m_actor && (!m_companionSuitAllowed || !m_presentationValues.showSuit);
        if (!root || !m_settings.helmetProxyEnabled || HelmetPresentationExcluded() || companionSuitHidden ||
            !UseBeltTetherFor(m_proxyHelmetForm)) {
            StashTether();
            m_tetherWasLoaded = false;
            return;
        }

        RefreshTetherLayout();
        if (m_tetherLocation != ProxyLocation::Stow) {
            (void)AttachTether(root, loading);
        } else if (m_tetherAnchorDirty && m_tether) {
            m_tether->local = TransformFromPlacement(m_tetherLayout.anchorInHips);
            Util::UpdateOwnedVisual(m_tether.get(), root.get());
            m_tetherAnchorDirty = false;
        }

        if (loading) {
            m_tetherHasTick = false;
            return;
        }

        if (!m_actor) {
            const auto tune = PollLiveTetherTuner();
            if (tune.layoutChanged) RefreshTetherLayout(true);
            if (tune.testKick) m_tetherPendulum.KickReleaseImpulse(g_tetherTuning);
            if (!tune.toast.empty()) Notify(tune.toast);
        }

        auto* hipsNode = ResolveProxyTarget(root, "C_Hips");
        if (!hipsNode) return;

        const auto now = std::chrono::steady_clock::now();
        float dt = 1.0F / 60.0F;
        if (m_tetherHasTick) {
            dt = std::chrono::duration<float>(now - m_tetherLastTick).count();
        }
        m_tetherLastTick = now;
        m_tetherHasTick = true;

        const auto hipsWorld = PlacementFromTransform(hipsNode->world);
        const auto anchorWorld = ComposePlacement(hipsWorld, m_tetherLayout.anchorInHips);
        const auto& ar = anchorWorld.rotation;
        const auto& po = m_tetherLayout.pivotOriginInAnchor;
        // Combine actor->data.location (true world meters, immune to Starfield's camera-relative
        // floating origin) with the bone's actor-local offset from root so running, stopping,
        // jumping and landing all drive true inertial acceleration.
        const auto* actor = GetActor();
        const auto actorLoc = actor ? actor->data.location : RE::NiPoint3{};
        const std::array<float, 3> hipsRelRoot{
            hipsNode->world.translate.x - root->world.translate.x,
            hipsNode->world.translate.y - root->world.translate.y,
            hipsNode->world.translate.z - root->world.translate.z,
        };
        const std::array<float, 3> anchorOffsetInHips = {
            anchorWorld.translation[0] - hipsWorld.translation[0],
            anchorWorld.translation[1] - hipsWorld.translation[1],
            anchorWorld.translation[2] - hipsWorld.translation[2],
        };
        const std::array<float, 3> pivotWorldPos{
            actorLoc.x + hipsRelRoot[0] + anchorOffsetInHips[0] + anchorWorld.scale * (ar[0] * po[0] + ar[1] * po[1] + ar[2] * po[2]),
            actorLoc.y + hipsRelRoot[1] + anchorOffsetInHips[1] + anchorWorld.scale * (ar[3] * po[0] + ar[4] * po[1] + ar[5] * po[2]),
            actorLoc.z + hipsRelRoot[2] + anchorOffsetInHips[2] + anchorWorld.scale * (ar[6] * po[0] + ar[7] * po[1] + ar[8] * po[2]),
        };

        // Sample live right-thigh rearward stride angle so walking/jogging/sprinting physically
        // bumps the hanging helmet outward off the leg instead of clipping through it.
        if (!m_tetherRightThigh) {
            static const RE::BSFixedString kRightThigh{ "R_Thigh" };
            m_tetherRightThigh = RE::NiPointer<RE::NiAVObject>{ root->GetObjectByName(kRightThigh) };
        }
        float thighRearward = 0.0F;
        if (m_tetherRightThigh) {
            const auto thighWorld = PlacementFromTransform(m_tetherRightThigh->world);
            // Column 0 of R_Thigh is the +X bone axis pointing from hip down to knee.
            const float tx = thighWorld.rotation[0];
            const float ty = thighWorld.rotation[3];
            const float tz = thighWorld.rotation[6];
            // Project onto anchor outward axis uOut (rear-right -55 deg).
            const float dotOut = tx * ar[0] + ty * ar[3] + tz * ar[6];
            thighRearward = std::clamp(dotOut - 0.06F, 0.0F, 0.70F);
        }

        const bool handoffActive = m_stowHandoffPhase == StowHandoffPhase::Active && m_stowedHelmetDesired;
        const bool loaded = m_stowedHelmetDesired && m_proxyLocation == ProxyLocation::Stow && !handoffActive;

        TetherPose pose = m_tetherPendulum.Pose();
        if (handoffActive) {
            const auto& profile = ResolveProfile(m_proxyHelmetForm);
            const float elapsedMs = std::chrono::duration<float, std::milli>(now - m_stowHandoffStarted).count();
            const float totalMs = std::max(1.0F, static_cast<float>(profile.handoffHoldMs + profile.handoffSettleMs));
            const float u = std::clamp(elapsedMs / totalMs, 0.0F, 1.0F);
            const float s = u * u * (3.0F - 2.0F * u);
            pose = {};
            pose.strapOutRad = std::lerp(m_tetherLayout.emptyRestOutRad, m_tetherLayout.loadedRestOutRad, s);
            m_tetherPendulum.Reset(pose.strapOutRad);
        } else {
            if (loaded && !m_tetherWasLoaded) {
                m_tetherPendulum.Reset(m_tetherLayout.loadedRestOutRad);
                m_tetherPendulum.KickReleaseImpulse(g_tetherTuning);
            } else if (!loaded && m_tetherWasLoaded) {
                m_tetherPendulum.Reset(m_tetherLayout.emptyRestOutRad);
            }
            const float minOut = loaded ? m_tetherLayout.loadedRestOutRad : m_tetherLayout.emptyRestOutRad;
            m_tetherPendulum.Step(dt, anchorWorld.rotation, pivotWorldPos, minOut, loaded, thighRearward, g_tetherTuning);
            pose = m_tetherPendulum.Pose();
        }
        m_tetherWasLoaded = loaded;

        if (m_tether && m_tetherPivot && m_tetherLocation == ProxyLocation::Stow) {
            m_tetherPivot->local = TransformFromPlacement(
                BuildTetherPivotPlacement(m_tetherLayout.pivotOriginInAnchor, pose.strapOutRad, pose.strapTanRad));
            Util::UpdateOwnedVisual(m_tetherPivot.get(), root.get());
            Util::UpdateOwnedVisual(m_tether.get(), root.get());
        }

        if (loaded && m_proxy) {
            const auto* fit = ResolveEquippedModelFit();
            m_proxy->local = TransformFromPlacement(EvaluateTetheredHelmetInHips(m_tetherLayout, pose, fit));
            RefreshProxyVisual();
        }
    }

    void StarfieldRuntime::LogHelmetDiagnostics() const
    {
        REX::INFO("[Presentation {:08X}] visual={} showSuit={} suitAllowed={} externalSuitChange={} ownership={:#x}",
            ActorFormID(), SealedName(VisualSealed()), m_presentationValues.showSuit,
            m_companionSuitAllowed, m_suitOverrideChanged, m_presentation.Snapshot());
        REX::INFO("[Hair] diagnostic: fade alpha={:.2f} scalp targets={}", m_hairVisibility.Alpha(), m_hairVisibility.TargetCount());
        std::size_t equippedArmorCount{};
        if (auto* actor = GetActor()) {
            if (auto* process = actor->currentProcess; process && process->middleHigh) {
                auto& middle = *process->middleHigh;
                const auto current = middle.currentFurniture.get();
                const auto occupied = middle.occupiedFurniture.get();
                REX::INFO("[Availability {:08X}] state2={:#x} currentFurniture={:08X} ref={:08X} base='{}' occupiedFurniture={:08X} ref={:08X} base='{}'",
                    actor->formID, actor->actorState2, middle.currentFurniture.get_handle(), current ? current->formID : 0,
                    current && current->GetBaseObject() ? SafeStr(current->GetBaseObject()->GetFormEditorID()) : "",
                    middle.occupiedFurniture.get_handle(), occupied ? occupied->formID : 0,
                    occupied && occupied->GetBaseObject() ? SafeStr(occupied->GetBaseObject()->GetFormEditorID()) : "");
            }
            actor->ForEachEquippedItem([&](const RE::BGSInventoryItem& item) {
                if (auto* armor = item.object ? item.object->As<RE::TESObjectARMO>() : nullptr) {
                    ++equippedArmorCount;
                    REX::INFO("[Proxy] diagnostic: equipped ARMO {:08X} '{}', base slots {:#010x}, addon slots {:#010x}, helmet keyword {}",
                        armor->formID, SafeStr(armor->GetFormEditorID()), armor->bipedModelData.bipedObjectSlots, AddonSlots(*armor), HasHelmetKeyword(*armor));
                }
                return RE::BSContainer::ForEachResult::kContinue;
            });
        }
        if (!equippedArmorCount) REX::INFO("[Proxy] diagnostic: no equipped ARMO records were found");

        auto* helmet = ResolveEquippedHelmet();
        if (!helmet) {
            REX::INFO("[Proxy] diagnostic: no equipped helmet matched slots or keywords");
            return;
        }
        const auto& profile = ResolveProfile(helmet->formID);
        REX::INFO("[Proxy] diagnostic: helmet {:08X} '{}', slots {:#010x}, {} {} profile", helmet->formID, SafeStr(helmet->GetFormEditorID()),
            helmet->bipedModelData.bipedObjectSlots, s_resolvedProfiles.contains(helmet->formID) ? "custom" : "fallback",
            HelmetProfileSet::KindName(profile.kind));
        LogAttachment("stow node", profile.stow);
        const auto* fit = ResolveEquippedModelFit();
        const std::string_view alignmentLabel = fit ? fit->id
            : m_equippedSkinnedGround ? std::string_view{ "none (skinned ground model)" }
            : std::string_view{ "none (profile placement)" };
        REX::INFO("[Proxy] model alignment: {}; ground='{}'; explicit hip placement={}",
            alignmentLabel, helmet->worldModels[0].model.c_str(),
            s_resolvedProfiles.contains(helmet->formID));
        for (const auto& entry : helmet->modelArray) {
            if (const auto* addon = entry.armorAddon) {
                REX::INFO("[Proxy] ARMA {:08X} '{}' slots {:#010x}; model[0]='{}', model[1]='{}'", addon->formID, SafeStr(addon->GetFormEditorID()),
                    addon->bipedModelData.bipedObjectSlots, addon->bipedModel[0].model.c_str(), addon->bipedModel[1].model.c_str());
                const auto* actor = GetActor();
                const auto* npc = actor ? actor->GetNPC() : nullptr;
                const auto* selected = npc ? ResolveHelmetWornModel(addon, npc->IsFemale()) : nullptr;
                REX::INFO("[HelmetModel] ARMA {:08X} sex={} selected='{}' source={}", addon->formID,
                    npc && npc->IsFemale() ? "female" : "male", selected ? selected->model.c_str() : "<unavailable>",
                    selected == &addon->bipedModel[0] ? "model[0]" : selected == &addon->bipedModel[1] ? "model[1]" : "unknown");
            }
        }
        constexpr std::array kLocationNames{ "detached", "stow", "stashed" };
        REX::INFO("[Proxy] diagnostic: proxy={} location={} desiredVisible={} cachedTarget='{}'", m_proxy ? "present" : "absent",
            kLocationNames[static_cast<std::size_t>(m_proxyLocation)], m_stowedHelmetDesired, m_proxyTargetName);
        if (UseBeltTetherFor(helmet->formID)) {
            constexpr float kRadToDeg = 180.0F / 3.14159265F;
            const auto p = m_tetherPendulum.Pose();
            REX::INFO("[Proxy] belt tether: visual={} location={} suit={:08X} loadedRest={:.1f}deg strap=({:.1f},{:.1f})deg helm=({:.1f},{:.1f},{:.1f})deg",
                m_tether ? "present" : (m_tetherLoadFailed ? "failed" : "absent"),
                kLocationNames[static_cast<std::size_t>(m_tetherLocation)], m_tetherSuitForm,
                m_tetherLayout.loadedRestOutRad * kRadToDeg,
                p.strapOutRad * kRadToDeg, p.strapTanRad * kRadToDeg,
                p.helmOutRad * kRadToDeg, p.helmTanRad * kRadToDeg, p.helmTwistRad * kRadToDeg);
        }
        if (!m_proxy) return;

        auto* parent = m_proxy->parent;
        if (!parent || !m_proxyActorRoot) {
            REX::WARN("[Proxy] transform diagnostic could not resolve parent/root");
            return;
        }
        const auto rootInverse = m_proxyActorRoot->world.Inverse();
        const auto parentFromRoot = rootInverse * parent->world;
        LogTransform("actor root world", m_proxyActorRoot->world);
        LogTransform("attachment parent local", parent->local);
        LogTransform("attachment parent from root", parentFromRoot);
        LogTransform("proxy local", m_proxy->local);
        LogTransform("proxy world", m_proxy->world);
        LogTransform("proxy from root", rootInverse * m_proxy->world);
        LogTransform("computed proxy from root", parentFromRoot * m_proxy->local);
    }
}
