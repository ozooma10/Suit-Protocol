#include "Integration/UISettings.h"
#include "Papyrus.h"
#include "RuntimeService.h"

namespace
{
	constexpr REL::Version kVerifiedGameVersion{ 1, 16, 244, 0 };

	void OnMessage(SFSE::MessagingInterface::Message* a_message)
	{
		if (a_message->type != SFSE::MessagingInterface::kPostDataLoad) {
			return;
		}
		if (!SuitProtocol::Papyrus::Register()) {
			REX::ERROR("[Boot] Papyrus VM unavailable; native functions were not registered");
		}
		if (!SuitProtocol::RuntimeService::GetSingleton().Initialize()) {
			REX::ERROR("[Boot] Suit Protocol runtime failed to initialize");
		}
		// LAST, and unconditional. The subscribe replay lands on a later
		// main-thread Pump, not inside the call, but the sinks still queue onto
		// RuntimeService, so the runtime must exist before the first Pump.
		// Registering the schema even after a failed Initialize keeps the
		// settings menu populated instead of blank.
		SuitProtocol::API::InstallUISettings();
	}
}

SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* a_sfse)
{
	SFSE::Init(a_sfse);
	const auto runtime = a_sfse->RuntimeVersion();
	REX::INFO("[Boot] {} v{} loading; verified on Starfield {}, running {}",
		SFSE::GetPluginName(), SFSE::GetPluginVersion().string(),
		kVerifiedGameVersion.string(), runtime.string());
	const bool verified = runtime == kVerifiedGameVersion;
	if (!verified) {
		REX::WARN("[Boot] game version has not been verified; render behavior may differ");
	}
	// Gates the address-library-pinned hooks; the render path stays version-agnostic.
	SuitProtocol::RuntimeService::GetSingleton().SetGameVersionVerified(verified);
	SFSE::GetMessagingInterface()->RegisterListener(OnMessage);
	return true;
}

