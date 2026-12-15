#include "BuildConfig.h"
#include "Integration/ApparelVisibilityHook.h"
#include "Integration/FavoriteHelmetHook.h"
#include "Integration/Settings.h"
#include "Integration/HelmetFitMenu.h"
#include "SFSE/Version.h"
#include "Integration/HelmetGripRuntime.h"
#include "Integration/OSFSceneAPI.h"
#include "Integration/OSFSettings_Diagnostics.h"
#include "Integration/PoseTelemetry.h"
#include "Papyrus.h"
#include "Profiling/Profile.h"
#include "Profiling/ProfilerHost.h"
#include "RuntimeService.h"

namespace
{
    bool runtime116244{};

    // OSF Animation before 2.0 cannot report this itself, and when absent or outdated Suit Protocol stays disabled.
    void ReportAnimationIssue(const char* title)
    {
        namespace Diagnostics = OSFSettings::API::Diagnostics;
        Diagnostics::Client diagnostics;
        (void)diagnostics.Init();
        const auto status = diagnostics.Report({
            .modId = "osf.suit-protocol",
            .id = "osf-animation-version",
            .severity = Diagnostics::Severity::Error,
            .title = title,
            .impact = "Suit Protocol is turned off. Helmets will not animate.",
            .nextSteps = "Install OSF Animation 2.1.0 or newer."
        });
        if (status != OSFSettings::API::Status::Ok) {
            REX::WARN("[Boot] could not list the OSF Animation problem in Mod Issues ({})", static_cast<unsigned>(status));
        }
    }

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

        const auto minimumOSF = OSF::API::ReportMinimumVersion("Suit Protocol", 2, 1, 0);
        if (minimumOSF == OSF::API::MinimumVersionResult::kUpgradeRequired) {
            REX::ERROR("[Boot] installed OSF Animation is older than required 2.1.0");
            ReportAnimationIssue("OSF Animation is too old");
            return;
        } else if (minimumOSF == OSF::API::MinimumVersionResult::kUnavailable) {
            REX::ERROR("[Boot] OSF Animation 2.1.0 is required; runtime cannot start without its frame service");
            ReportAnimationIssue("OSF Animation is not installed");
            return;
        }
        SP_PROFILE_CALL("Boot.GripInstall", SuitProtocol::Grip::Install());
        if constexpr (SuitProtocol::Build::kDevTelemetry) {
            (void)SuitProtocol::Telemetry::PoseTelemetry::Get().InstallComposeHook();
        }
        if (!SP_PROFILE_CALL("Boot.ApparelVisibilityHook", SuitProtocol::ApparelVisibilityHook::Install())) {
            REX::ERROR("[Boot] apparel visibility hook failed to install; helmets keep vanilla presentation");
            return;
        }
        if (!SP_PROFILE_CALL("Boot.RuntimeInit", SuitProtocol::RuntimeService::Get().Initialize())) {
            REX::ERROR("[Boot] Suit Protocol runtime failed to initialize");
        } else {
            if (runtime116244) {
                SuitProtocol::RegisterHelmetFitMenu();
                SuitProtocol::Papyrus::InstallHelmetConditionHook();
            }
            SP_PROFILE_CALL("Boot.FavoriteHelmetHook", SuitProtocol::FavoriteHelmetHook::Install());
        }
    }
}

SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* sfse)
{
    SFSE::Init(sfse, { .trampoline = true, .trampolineSize = 256 });
    const auto version = sfse->RuntimeVersion();
    runtime116244 = version == SFSE::RUNTIME_SF_1_16_244;
    SP_PROFILE_HOST_INIT(version.string());
    SP_PROFILE_SCOPE("Boot.PluginLoad");
    REX::INFO("[Boot] {} v{} loading on Starfield {}{}", SFSE::GetPluginName(), SFSE::GetPluginVersion().string(),
        version.string(), SuitProtocol::Build::kDevTelemetry ? " [dev-telemetry]" : "");
    SuitProtocol::Papyrus::InstallBindHook();
    SFSE::GetMessagingInterface()->RegisterListener(OnMessage);
    return true;
}
