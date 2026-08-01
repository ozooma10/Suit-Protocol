#include "Integration/UISettings.h"

#include "Integration/OSFUI_API.h"

#include "Core/SettingsBridge.h"
#include "Core/SettingsSchema.h"
#include "RuntimeService.h"

namespace SuitProtocol::API
{
	namespace
	{
		constexpr const char* kModId = "osf.suit-protocol";

		// The version-gated wrapper. Namespace-scope on purpose: the sinks are
		// never unsubscribed, so both it and the shadow below must outlive
		// everything else in the process.
		OSFUI::API::Client g_bridge;

		// Main-thread-only shadow of the OSF-UI-owned subset. A default
		// constructed LiveSettings already equals the schema defaults, so no
		// seeding pass is needed before the subscribe replay lands.
		LiveSettings g_live;

		// SubscribeSettings sink - OSF UI replays the mod's current values once
		// per key on the first Pump after subscribing, then fires on every
		// commit. Game main thread; keep it cheap.
		void OnSetting(const char* /*a_modId*/, const char* a_key,
			const char* a_valueJson, void*) noexcept
		{
			const std::string_view key{ a_key ? a_key : "" };
			const std::string_view value{ a_valueJson ? a_valueJson : "" };
			switch (ApplyUISetting(key, value, g_live)) {
			case UISettingApply::kApplied:
				RuntimeService::GetSingleton().QueueApplySettings(g_live);
				break;
			case UISettingApply::kIgnored:
				break;
			case UISettingApply::kUnknownKey:
				REX::WARN("[Config] OSF UI delivered unknown setting '{}' - ignored", key);
				break;
			case UISettingApply::kBadValue:
				REX::ERROR(
					"[Config] OSF UI value for '{}' could not be read ('{}') - keeping current",
					key, value);
				break;
			}
		}

		// SubscribeHotkey sink - the press already passed OSF UI's gates
		// (console closed, no text capture, no rebind armed). Game main thread.
		void OnHotkey(const char* /*a_modId*/, const char* a_key, void*) noexcept
		{
			const std::string_view key{ a_key ? a_key : "" };
			if (key == "hotkeys.toggle") {
				RuntimeService::GetSingleton().QueueToggle();
			} else if (key == "hotkeys.holdHelmet") {
				RuntimeService::GetSingleton().QueueHelmetHold();
			}
		}
	}

	void InstallUISettings()
	{
		using namespace OSFUI::API;

		if (!g_bridge.Init()) {
			REX::INFO(
				"[Config] OSF UI not present - settings menu + action hotkeys unavailable, "
				"defaults in effect");
			return;
		}

		if (!g_bridge.Has(Feature::kSettings)) {
			REX::WARN(
				"[Config] installed OSF UI has no settings surface (bridge MINOR < 2) - "
				"update OSF UI for the settings menu; defaults in effect");
			g_bridge.Attach(nullptr);
			return;
		}

		if (!g_bridge.RegisterSettingsSchema(kUISettingsSchemaJson)) {
			REX::ERROR("[Config] OSF UI rejected the settings schema - defaults in effect");
			g_bridge.Attach(nullptr);
			return;
		}

		// Token discarded on purpose; the subscription is never withdrawn.
		g_bridge.SubscribeSettings(kModId, &OnSetting, nullptr);

		if (g_bridge.Has(Feature::kHotkeys)) {
			g_bridge.SubscribeHotkey(kModId, "hotkeys.toggle", &OnHotkey, nullptr);
			g_bridge.SubscribeHotkey(kModId, "hotkeys.holdHelmet", &OnHotkey, nullptr);
			REX::INFO(
				"[Feature] OSF UI settings CONNECTED "
				"(schema 'osf.suit-protocol' registered, 2 hotkeys subscribed)");
		} else {
			REX::WARN(
				"[Feature] OSF UI settings CONNECTED, but hotkey dispatch needs OSF UI "
				"bridge MINOR >= 4 - action hotkeys are inert");
		}
	}
}
