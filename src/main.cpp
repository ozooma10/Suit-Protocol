#include "Integration/Settings.h"
#include "Integration/HelmetGripRuntime.h"
#include "Integration/OSFSceneAPI.h"
#include "Papyrus.h"
#include "RuntimeService.h"

namespace
{
    constexpr REL::Version kVerifiedGameVersion{ 1, 16, 244, 0 };
    bool verifiedVersion{};

    void OnMessage(SFSE::MessagingInterface::Message* message)
    {
        if (!message) return;
        if (message->type == SFSE::MessagingInterface::kPostLoad) {
            SuitProtocol::API::InstallSettings();
            return;
        }
        if (message->type != SFSE::MessagingInterface::kPostDataLoad) return;

        const auto minimumOSF = OSF::API::ReportMinimumVersion("Suit Protocol", 2, 0, 0);
        if (minimumOSF == OSF::API::MinimumVersionResult::kUpgradeRequired) {
            REX::ERROR("[Boot] installed OSF Animation is older than required 2.0.0");
        } else if (minimumOSF == OSF::API::MinimumVersionResult::kUnavailable) {
            REX::ERROR("[Boot] OSF Animation 2.0.0 is required; runtime cannot start without its frame service");
        }
        if (verifiedVersion) SuitProtocol::Grip::Install();
        if (!SuitProtocol::Papyrus::Register()) REX::ERROR("[Boot] Papyrus VM unavailable; native functions were not registered");
        if (!SuitProtocol::RuntimeService::Get().Initialize()) REX::ERROR("[Boot] Suit Protocol runtime failed to initialize");
    }
}

SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* sfse)
{
    SFSE::Init(sfse);
    const auto runtime = sfse->RuntimeVersion();
    REX::INFO("[Boot] {} v{} loading; verified on Starfield {}, running {}", SFSE::GetPluginName(), SFSE::GetPluginVersion().string(),
        kVerifiedGameVersion.string(), runtime.string());
    // Gates every address-library-pinned native and scene-graph integration.
    const bool verified = runtime == kVerifiedGameVersion;
    verifiedVersion = verified;
    if (!verified) REX::WARN("[Boot] game version has not been verified; pinned native integrations will be disabled");
    SuitProtocol::RuntimeService::Get().SetGameVersionVerified(verified);
    SFSE::GetMessagingInterface()->RegisterListener(OnMessage);
    return true;
}
