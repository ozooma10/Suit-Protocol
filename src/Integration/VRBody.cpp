#include "Integration/VRBody.h"

#include <Windows.h>
#include <Psapi.h>
#include <vector>

namespace SuitProtocol
{
    namespace
    {
        VRBody DiscoverVRBody()
        {
            std::vector<HMODULE> modules(256);
            for (;;) {
                const auto capacityBytes = static_cast<DWORD>(modules.size() * sizeof(HMODULE));
                DWORD requiredBytes{};
                if (!::EnumProcessModules(::GetCurrentProcess(), modules.data(), capacityBytes, &requiredBytes)) {
                    REX::WARN("[VR] Could not enumerate loaded modules (Win32 error {})", ::GetLastError());
                    return { nullptr, nullptr };
                }
                modules.resize(requiredBytes / sizeof(HMODULE));
                if (requiredBytes <= capacityBytes) break;
            }

            // A proxy chain can give the VR provider any filename. Both exports
            // must come from the same module, even if a partial bridge loads first.
            for (const auto candidate : modules) {
                HMODULE module{};
                if (!::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                        reinterpret_cast<LPCWSTR>(candidate), &module)) continue;

                const auto query = reinterpret_cast<VRBody::Query>(::GetProcAddress(module, "SFVR_PlayerBodyActiveV1"));
                const auto arms = reinterpret_cast<VRBody::SetArms>(::GetProcAddress(module, "SFVR_SetAnimatedArmsV1"));
                if (query && arms) {
                    // Keep this reference for the lifetime of the cached function pointers.
                    REX::INFO("[VR] Starfield2VR body and animated arm controls connected");
                    return { query, arms };
                }
                ::FreeLibrary(module);
                if (query || arms) {
                    REX::WARN("[VR] Skipping incomplete Starfield2VR bridge (missing {})",
                        query ? "SFVR_SetAnimatedArmsV1" : "SFVR_PlayerBodyActiveV1");
                }
            }
            return { nullptr, nullptr };
        }
    }

    VRBody& PlayerVRBody()
    {
        static VRBody bridge = DiscoverVRBody();
        return bridge;
    }
}
