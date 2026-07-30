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
	}
}

SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* a_sfse)
{
	SFSE::Init(a_sfse);
	const auto runtime = a_sfse->RuntimeVersion();
	REX::INFO("[Boot] {} v{} loading; verified on Starfield {}, running {}",
		SFSE::GetPluginName(), SFSE::GetPluginVersion().string(),
		kVerifiedGameVersion.string(), runtime.string());
	if (runtime != kVerifiedGameVersion) {
		REX::WARN("[Boot] game version has not been verified; render behavior may differ");
	}
	SFSE::GetMessagingInterface()->RegisterListener(OnMessage);
	return true;
}

