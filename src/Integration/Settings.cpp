#include "Integration/Settings.h"
#include "Integration/OSFEngineAPI.h"
#include "Integration/OSFSettingsRegistry.h"
#include "Integration/PlayerPreviewAPI.h"
#include "Integration/HipPreview.h"
#include "Integration/HipFitStore.h"
#include "Core/SettingsBridge.h"
#include "RuntimeService.h"

#include <nlohmann/json.hpp>

#include <span>

namespace SuitProtocol::API
{
    namespace
    {
        constexpr const char* kModId = "osf.suit-protocol";
        OSFSettings::API::Client g_settings;
        OSFSettings::API::Subscription g_subscription{};
        std::mutex g_refreshMutex;
        LiveSettings g_live;

        template <bool Rebuild>
        bool PreviewFrame(void* root, const char*, const OSFSettings::Preview::Input* input,
            OSFSettings::Preview::View* view, OSFSettings::Preview::Panel* panel) noexcept
        {
            try {
                if (!root) {
                    HipPreview::Close();
                    return true;
                }
                LiveSettings draft;
                {
                    std::lock_guard lock{ g_refreshMutex };
                    draft = g_live;
                }
                if (!input || !view || !panel) return false;
                if constexpr (Rebuild)
                    return HipPreview::Rebuild(static_cast<RE::NiAVObject*>(root), draft.showUnownedHelmets, *view, *panel);
                bool saved{};
                const bool ready = HipPreview::Update(static_cast<RE::NiAVObject*>(root), draft, *input, *view, *panel, saved);
                if (saved) {
                    std::lock_guard lock{ g_refreshMutex };
                    ++g_live.hipFitsRevision;
                    RuntimeService::Get().QueueApplySettings(g_live);
                }
                return ready;
            } catch (...) {
                REX::WARN("[HipPreview] could not prepare menu model");
                return false;
            }
        }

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
        if (const auto module = REX::W32::GetModuleHandleW(OSFSettings::API::kModuleName)) {
            const auto add = reinterpret_cast<OSFSettings::Preview::Register>(
                REX::W32::GetProcAddress(module, OSFSettings::Preview::Export));
            if (add) {
                constexpr const char* keys[]{ "proxy.rightCm", "proxy.forwardCm", "proxy.upCm" };
                const OSFSettings::Preview::Provider provider{ PreviewFrame<false>, 0x05, "Helmet fit",
                    "Equip a spacesuit and set Stowed helmet to Belt clip or Tucked. You can choose a helmet here without equipping it." };
                const bool registered = add(kModId, keys, std::size(keys), &provider);
                constexpr const char* cacheKeys[]{ "rebuildThumbnails" };
                const OSFSettings::Preview::Provider cache{ PreviewFrame<true>, 0x05 };
                const bool maintenance = add(kModId, cacheKeys, std::size(cacheKeys), &cache);
                REX::INFO("[HipPreview] expanded preview registered={} cache action={}", registered, maintenance);
            }
        }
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
