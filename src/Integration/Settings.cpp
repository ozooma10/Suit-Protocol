#include "Integration/Settings.h"
#include "Integration/OSFSettingsRegistry.h"
#include "Core/SettingsBridge.h"
#include "RuntimeService.h"
#include <nlohmann/json.hpp>

namespace SuitProtocol::API
{
	namespace
	{
		constexpr const char* kModId = "osf.suit-protocol";
		OSFSettings::API::Client g_settings;
		OSFSettings::API::Subscription g_subscription{};
		std::mutex g_refreshMutex;
		LiveSettings g_live;

		std::string Copy(OSFSettings::API::TextView text)
		{
			return text.data ? std::string(text.data, text.size) : std::string{};
		}

		struct Snapshot { LiveSettings values; bool valid{ true }; };

		void ReadSnapshot(const OSFSettings::API::RegistryView& registry, void* context) noexcept
		{
			auto& snapshot = *static_cast<Snapshot*>(context);
			try {
				auto& next = snapshot.values;
				for (std::uint32_t m = 0; m < registry.modCount; ++m) {
					const auto& mod = registry.mods[m];
					for (std::uint32_t g = 0; g < mod.groupCount; ++g) {
						const auto& group = mod.groups[g];
						for (std::uint32_t i = 0; i < group.settingCount; ++i) {
							const auto& setting = group.settings[i];
							nlohmann::json value;
							using OSFSettings::API::SettingType;
							switch (setting.type) {
							case SettingType::Bool: value = setting.value.boolean; break;
							case SettingType::Int: value = setting.value.integer; break;
							case SettingType::Float: value = setting.value.number; break;
							case SettingType::Enum: value = Copy(setting.value.text); break;
							default: continue;
							}
							const auto key = Copy(setting.key);
							if (ApplySetting(key, value.dump(), next) != SettingApply::kApplied) {
								snapshot.valid = false;
								REX::ERROR("[Config] invalid Suit Protocol setting '{}'; keeping prior value", key);
							}
						}
					}
				}
			} catch (...) { snapshot.valid = false; }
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
				RuntimeService::GetSingleton().QueueApplySettings(next.values);
			} catch (...) {
				REX::ERROR("[Config] could not refresh Suit Protocol settings");
			}
		}

		void OnHotkey(const char*, const char* id, void*) noexcept
		{
			try {
				const std::string_view key{ id ? id : "" };
				if (key == "toggle") RuntimeService::GetSingleton().QueueToggle();
				else if (key == "holdHelmet") RuntimeService::GetSingleton().QueueHelmetHold();
			} catch (...) {
				REX::ERROR("[Input] could not enqueue helmet hotkey");
			}
		}
	}

	void InstallSettings()
	{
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
		for (const auto* id : { "toggle", "holdHelmet" }) {
			const auto result = g_settings.RegisterHotkey(kModId, id, &OnHotkey, nullptr);
			if (result != Status::Ok) {
				REX::ERROR("[Config] hotkey '{}' registration failed ({})", id, static_cast<unsigned>(result));
			}
		}
		REX::INFO("[Feature] native OSF Settings connected");
	}
}
