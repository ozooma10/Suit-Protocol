#include "Integration/Settings.h"
#include "Integration/HelmetFitMenu.h"
#include "Integration/OSFEngineAPI.h"
#include "Integration/OSFSettingsRegistry.h"
#include "Integration/HipFitStore.h"
#include "Core/SettingsBridge.h"
#include "RuntimeService.h"
#include "RE/U/UI.h"
#include "RE/U/UIMessageQueue.h"

#include <nlohmann/json.hpp>

#include <atomic>
#include <span>
#include <utility>

namespace SuitProtocol::API
{
    namespace
    {
        constexpr const char* kModId = "osf.suit-protocol";
        OSFSettings::API::Client g_settings;
        OSFSettings::API::Subscription g_subscription{};
        struct FitRequest
        {
            OSFSettings::API::Invocation invocation{};
            bool rebuild{};
        };
        std::mutex g_fitMutex;
        FitRequest g_fitRequest;
        std::atomic<bool> g_rebuildOnOpen{};
        std::mutex g_refreshMutex;
        LiveSettings g_live;

        std::string Copy(OSFSettings::API::TextView text)
        {
            return text.data ? std::string(text.data, text.size) : std::string{};
        }

        std::optional<nlohmann::json> ToJson(const OSFSettings::API::SettingView& setting)
        {
            using OSFSettings::API::SettingType;
            switch (setting.type) {
            case SettingType::Bool: return setting.value.boolean;
            case SettingType::Int: return setting.value.integer;
            case SettingType::Float: return setting.value.number;
            case SettingType::Enum: return Copy(setting.value.text);
            default: return std::nullopt; // Hotkeys are registered separately.
            }
        }

        struct Snapshot
        {
            LiveSettings values;
            bool valid{ true };
        };

        // A bad value keeps the prior one; the rest of the snapshot still applies.
        void ReadSnapshot(const OSFSettings::API::RegistryView& registry, void* context) noexcept
        {
            auto& snapshot = *static_cast<Snapshot*>(context);
            try {
                for (const auto& mod : std::span(registry.mods, registry.modCount)) {
                    for (const auto& group : std::span(mod.groups, mod.groupCount)) {
                        for (const auto& setting : std::span(group.settings, group.settingCount)) {
                            const auto value = ToJson(setting);
                            if (!value) continue;
                            const auto key = Copy(setting.key);
                            const auto result = ApplySetting(key, *value, snapshot.values);
                            if (result == SettingApply::UnknownKey || result == SettingApply::BadValue) {
                                REX::ERROR("[Config] invalid Suit Protocol setting '{}'; keeping prior value", key);
                            }
                        }
                    }
                }
            } catch (const std::exception& e) {
                REX::ERROR("[Config] could not read Suit Protocol settings: {}", e.what());
                snapshot.valid = false;
            } catch (...) {
                snapshot.valid = false;
            }
        }

        void OnSetting(const char*, const char*, void*) noexcept
        {
            try {
                std::lock_guard lock{ g_refreshMutex };
                Snapshot next{ g_live };
                const auto status = g_settings.ReadRegistry(kModId, &ReadSnapshot, &next);
                if (status != OSFSettings::API::Status::Ok || !next.valid) {
                    REX::ERROR("[Config] settings read failed ({}); check osf.suit-protocol.json", static_cast<unsigned>(status));
                    return;
                }
                g_live = next.values;
                RuntimeService::Get().QueueApplySettings(next.values);
            } catch (const std::exception& e) {
                REX::ERROR("[Config] could not refresh Suit Protocol settings: {}", e.what());
            } catch (...) {
                REX::ERROR("[Config] could not refresh Suit Protocol settings");
            }
        }

        void OnOpenHelmetFit(OSFSettings::API::Invocation invocation, const char*, const char* id, void*) noexcept
        {
            auto* ui = RE::UI::GetSingleton();
            auto* queue = RE::UIMessageQueue::GetSingleton();
            if (!ui || !queue || !ui->IsMenuRegistered(kHelmetFitMenuName) || !ui->IsMenuOpen("OSFSettingsMenu") ||
                ui->IsMenuOpen("MainMenu") || ui->IsMenuOpen("LoadingMenu")) {
                g_settings.CompleteAction(invocation, false, "Helmet Fit Editor is unavailable right now.");
                return;
            }

            // An action runs inside Settings. Wait for its close event before giving the editor the cursor.
            {
                std::lock_guard lock{ g_fitMutex };
                g_fitRequest = { invocation, id && std::string_view(id) == kRebuildThumbnailAction };
            }
            if (ui->IsMenuOpen("PauseMenu")) queue->AddMessage("PauseMenu", RE::UI_MESSAGE_TYPE::kHide);
            queue->AddMessage("OSFSettingsMenu", RE::UI_MESSAGE_TYPE::kHide);
        }

        void OnRecoverCompanion(OSFSettings::API::Invocation invocation, const char*, const char*, void*) noexcept
        {
            const auto* engine = OSF::API::RequestEngineAPI();
            const auto recover = [](void* context, bool execute) noexcept {
                const auto token = reinterpret_cast<std::uintptr_t>(context);
                if (!execute) {
                    g_settings.CompleteAction(token, false, "Recovery cancelled because the game changed saves.");
                    return;
                }
                try {
                    const auto [ok, message] = RuntimeService::Get().RecoverCompanionVisibility();
                    g_settings.CompleteAction(token, ok, message.c_str());
                } catch (...) {
                    g_settings.CompleteAction(token, false, "Could not complete companion visibility recovery.");
                }
            };
            static_assert(sizeof(invocation) == sizeof(std::uintptr_t));
            if (!engine || !engine->Post(recover, reinterpret_cast<void*>(invocation))) {
                g_settings.CompleteAction(invocation, false, "Load a save with OSF Animation active and try again.");
            }
        }

        void OnHotkey(const char*, const char* id, void*) noexcept
        {
            try {
                const std::string_view key{ id ? id : "" };
                if (key == "toggle") RuntimeService::Get().QueueAction(RuntimeService::Action::Toggle);
                else if (key == "holdHelmet") RuntimeService::Get().QueueAction(RuntimeService::Action::HelmetHold);
            } catch (const std::exception& e) {
                REX::ERROR("[Input] could not enqueue helmet hotkey: {}", e.what());
            } catch (...) {
                REX::ERROR("[Input] could not enqueue helmet hotkey");
            }
        }
    }

    bool TakeThumbnailRebuild() noexcept
    {
        return g_rebuildOnOpen.exchange(false);
    }

    void OnSettingsMenu(bool opening) noexcept
    {
        // A fresh Settings session also owns the launcher card. A missed show
        // from a previous session must never turn that card into a rebuild.
        if (opening) {
            g_rebuildOnOpen.store(false);
            std::lock_guard lock{ g_fitMutex };
            g_fitRequest = {};
            return;
        }
        std::unique_lock lock{ g_fitMutex };
        const auto [invocation, rebuild] = std::exchange(g_fitRequest, FitRequest{});
        lock.unlock();
        if (!invocation) return;
        auto* ui = RE::UI::GetSingleton();
        auto* queue = RE::UIMessageQueue::GetSingleton();
        const bool ready = ui && queue && !ui->IsMenuOpen("MainMenu") && !ui->IsMenuOpen("LoadingMenu");
        // A save change expires the invocation and cancels the handoff.
        if (g_settings.CompleteAction(invocation, ready) == OSFSettings::API::Status::Ok && ready) {
            g_rebuildOnOpen.store(rebuild);
            queue->AddMessage(kHelmetFitMenuName, RE::UI_MESSAGE_TYPE::kShow);
        }
    }

    LiveSettings CurrentSettings()
    {
        std::lock_guard lock{ g_refreshMutex };
        return g_live;
    }

    bool UseJapaneseLabels()
    {
        std::string language;
        return g_settings.GetLanguage(language) == OSFSettings::API::Status::Ok && language == "ja";
    }

    void NotifyFitSaved()
    {
        std::lock_guard lock{ g_refreshMutex };
        ++g_live.hipFitsRevision;
        RuntimeService::Get().QueueApplySettings(g_live);
    }

    void InstallSettings()
    {
        HipFitStore::Load();
        using OSFSettings::API::Status;
        if (!g_settings.Init() || !g_settings.IsReady()) {
            REX::ERROR("[Config] OSF Settings is required for settings and hotkeys; using Automatic defaults");
            return;
        }
        const auto status = g_settings.Subscribe(kModId, &OnSetting, nullptr, &g_subscription);
        if (status != Status::Ok) {
            REX::ERROR("[Config] settings subscription failed ({})", static_cast<unsigned>(status));
            return;
        }
        OnSetting(nullptr, nullptr, nullptr);
        const auto editor = g_settings.RegisterAction(kModId, kOpenHelmetFitAction, &OnOpenHelmetFit, nullptr);
        if (editor != Status::Ok)
            REX::ERROR("[Config] helmet fit action registration failed ({})", static_cast<unsigned>(editor));
        const auto rebuild = g_settings.RegisterAction(kModId, kRebuildThumbnailAction, &OnOpenHelmetFit, nullptr);
        if (rebuild != Status::Ok)
            REX::ERROR("[Config] thumbnail rebuild registration failed ({})", static_cast<unsigned>(rebuild));
        const auto recovery = g_settings.RegisterAction(kModId, "recoverCompanionVisibility", &OnRecoverCompanion, nullptr);
        if (recovery != Status::Ok)
            REX::ERROR("[Config] companion visibility recovery registration failed ({})", static_cast<unsigned>(recovery));
        for (const auto* id : { "toggle", "holdHelmet" }) {
            const auto result = g_settings.RegisterHotkey(kModId, id, &OnHotkey, nullptr);
            if (result != Status::Ok) REX::ERROR("[Config] hotkey '{}' registration failed ({})", id, static_cast<unsigned>(result));
        }
        REX::INFO("[Feature] native OSF Settings connected");
    }
}
