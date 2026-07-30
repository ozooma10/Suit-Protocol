#pragma once

namespace SuitProtocol::API
{
	// Registers the OSF UI settings schema for "osf.suit-protocol" and
	// subscribes the settings + hotkey sinks. Call once at kPostDataLoad,
	// AFTER RuntimeService::Initialize().
	//
	// The subscribe replay is NOT synchronous: per OSF UI's contract
	// (docs/native-plugin-api.md section 7, "any thread, applied next tick")
	// SubscribeSettings only marks the subscription for replay, and
	// SettingsSubscriptions::Pump dispatches it from a later main-thread tick.
	// So this function returns before any sink has fired, and the plugin runs
	// on the schema defaults for the frames in between. The ordering rule
	// stands anyway, for a simpler reason: the sinks call
	// RuntimeService::GetSingleton() and queue commands, so the runtime must
	// already exist when the first Pump lands.
	//
	// Absence of OSF UI is a supported, silent configuration -- the schema
	// defaults are already the C++ defaults.
	void InstallUISettings();
}
