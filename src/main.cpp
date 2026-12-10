#include "BuildConfig.h"
#include "Integration/FirstPersonCameraHook.h"
#include "Integration/Settings.h"
#include "Integration/HelmetGripRuntime.h"
#include "Integration/OSFSceneAPI.h"
#include "Integration/PoseTelemetry.h"
#include "Papyrus.h"
#include "Profiling/Profile.h"
#include "Profiling/ProfilerHost.h"
#include "RuntimeService.h"

namespace
{
    constexpr REL::Version kVerifiedGameVersion{ 1, 16, 244, 0 };

    void OnMessage(SFSE::MessagingInterface::Message* message)
    {
        if (!message) return;
        if (message->type == SFSE::MessagingInterface::kPostLoad) {
            SuitProtocol::API::InstallSettings();
            return;
        }
        if (message->type == SFSE::MessagingInterface::kPostPostDataLoad) {
            if constexpr (SuitProtocol::Build::kDevTelemetry) {
                (void)SuitProtocol::Telemetry::PoseTelemetry::Get().InstallInputHook();
            }
            return;
        }
        if (message->type != SFSE::MessagingInterface::kPostDataLoad) return;
        SP_PROFILE_SCOPE("Boot.PostDataLoad");

        const auto minimumOSF = OSF::API::ReportMinimumVersion("Suit Protocol", 2, 0, 0);
        if (minimumOSF == OSF::API::MinimumVersionResult::kUpgradeRequired) {
            REX::ERROR("[Boot] installed OSF Animation is older than required 2.0.0");
        } else if (minimumOSF == OSF::API::MinimumVersionResult::kUnavailable) {
            REX::ERROR("[Boot] OSF Animation 2.0.0 is required; runtime cannot start without its frame service");
        }
        SP_PROFILE_CALL("Boot.GripInstall", SuitProtocol::Grip::Install());
        if constexpr (SuitProtocol::Build::kDevTelemetry) {
            (void)SuitProtocol::Telemetry::PoseTelemetry::Get().InstallComposeHook();
        }
        if (!SP_PROFILE_CALL("Boot.PapyrusRegister", SuitProtocol::Papyrus::Register())) REX::ERROR("[Boot] Papyrus VM unavailable; native functions were not registered");
        if (!SP_PROFILE_CALL("Boot.RuntimeInit", SuitProtocol::RuntimeService::Get().Initialize())) REX::ERROR("[Boot] Suit Protocol runtime failed to initialize");
    }
}

SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* sfse)
{
    SFSE::Init(sfse);
    const auto version = sfse->RuntimeVersion();
    SP_PROFILE_HOST_INIT(version.string());
    SP_PROFILE_SCOPE("Boot.PluginLoad");
    REX::INFO("[Boot] {} v{} loading on Starfield {}{}", SFSE::GetPluginName(), SFSE::GetPluginVersion().string(),
        version.string(), SuitProtocol::Build::kDevTelemetry ? " [dev-telemetry]" : "");
    SuitProtocol::FirstPersonCameraHook::SetRawLayoutSupport(version == kVerifiedGameVersion);
    SuitProtocol::Telemetry::PoseTelemetry::Get().SetRawLayoutSupport(version == kVerifiedGameVersion);
    SuitProtocol::StarfieldRuntime::SetSkyWindLayoutSupported(version == kVerifiedGameVersion);
    SFSE::GetMessagingInterface()->RegisterListener(OnMessage);
    return true;
}
