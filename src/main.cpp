#include "Integration/Settings.h"
#include "Integration/OSFSceneAPI.h"
#include "Integration/HairCompression.h"
#include "Papyrus.h"
#include "RuntimeService.h"

namespace
{
	constexpr REL::Version kVerifiedGameVersion{ 1, 16, 244, 0 };

	void OnMessage(SFSE::MessagingInterface::Message* a_message)
	{
		if (a_message->type == SFSE::MessagingInterface::kPostLoad) {
			SuitProtocol::API::InstallSettings();
			return;
		}
		if (a_message->type != SFSE::MessagingInterface::kPostDataLoad) {
			return;
		}
		const auto minimumOSF = OSF::API::ReportMinimumVersion(
			"Suit Protocol", 1, 5, 0);
		if (minimumOSF == OSF::API::MinimumVersionResult::kUpgradeRequired) {
			REX::ERROR("[Boot] installed OSF Animation is older than required 1.5.0");
		} else if (minimumOSF == OSF::API::MinimumVersionResult::kUnavailable) {
			REX::ERROR("[Boot] OSF Animation 1.5.0 is required; runtime cannot start without its frame service");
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
	SFSE::Init(a_sfse, { .trampoline = true, .trampolineSize = 128 });
	const auto runtime = a_sfse->RuntimeVersion();
	REX::INFO("[Boot] {} v{} loading; verified on Starfield {}, running {}",
		SFSE::GetPluginName(), SFSE::GetPluginVersion().string(),
		kVerifiedGameVersion.string(), runtime.string());
	const bool verified = runtime == kVerifiedGameVersion;
	if (!verified) {
		REX::WARN("[Boot] game version has not been verified; pinned native integrations will be disabled");
	}
	// Gates every address-library-pinned hook and scene-graph integration.
	SuitProtocol::RuntimeService::GetSingleton().SetGameVersionVerified(verified);
	if (verified) SuitProtocol::HairCompression::Install();
	SFSE::GetMessagingInterface()->RegisterListener(OnMessage);
	return true;
}

