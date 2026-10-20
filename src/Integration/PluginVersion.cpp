#include <SFSE/SFSE.h>

SFSE_PLUGIN_VERSION = []() noexcept {
    SFSE::PluginVersionData version{};
    version.PluginVersion({
        SUIT_PROTOCOL_VERSION_MAJOR,
        SUIT_PROTOCOL_VERSION_MINOR,
        SUIT_PROTOCOL_VERSION_PATCH
    });
    version.PluginName("Suit Protocol");
    version.AuthorName("skunko");
    version.UsesSigScanning(false);
    version.UsesAddressLibrary(true);
    version.HasNoStructUse(false);
    version.IsLayoutDependent(true);
    version.CompatibleVersions({ SFSE::RUNTIME_LATEST });
    return version;
}();
