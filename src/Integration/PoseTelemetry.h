#pragma once

#include "BuildConfig.h"
#include "Core/PoseTelemetryMath.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace RE
{
    class BGSModelNode;
}

namespace SuitProtocol::Telemetry
{
    struct RuntimeSnapshot
    {
        std::string phase;
        std::string carrier;
        bool holding{};
        bool redirecting{};
        std::int32_t sceneHandle{};
        std::string nodeId;
        float clipTimeSec{ -1.0F };
        float clipFrame{ -1.0F };
        float clipDurationSec{ -1.0F };
        float clipSpeed{};

        bool visualSealed{};
        std::string proxyLoc;
        std::string tetherTrack;
        bool pickupBlend{};
        std::string stowHandoff;
        bool camera1P{};

        float tetherStrapOutDeg{};
        float tetherStrapTanDeg{};
        float tetherHelmOutDeg{};
        float tetherHelmTanDeg{};
        float tetherHelmTwistDeg{};

        // Snapshot of attached visual local transforms copied safely on the game thread.
        bool propVisible{};
        float propScale{};
        std::array<float, 16> propLocal{};

        bool proxyVisible{};
        float proxyScale{};
        std::array<float, 16> proxyLocal{};

        bool tetherVisible{};
        std::array<float, 16> tetherLocal{};
        std::array<float, 16> tetherPivotLocal{};
        Vec3 tetherCradleInPivot{};
    };

    class PoseTelemetry
    {
    public:
        static PoseTelemetry& Get();

        void SetRawLayoutSupport(bool supported) noexcept;
        bool InstallComposeHook();
        bool InstallInputHook();

        bool IsRecording() const noexcept;
        void ToggleRecording();
        void StopAndFlush(const char* reason);

        // Main-thread updates called from RuntimeService::Tick / OnSceneEvent / ResetWorld.
        void UpdateAutoCapture(bool motionActive, bool paused, double nowSeconds);
        void PublishRuntimeState(const RuntimeSnapshot& snapshot, const RE::BGSModelNode* playerModel) noexcept;
        void NoteEvent(std::string_view label) noexcept;
        void OnWorldReset(const char* reason);
        std::optional<std::string> TakeHudNotice();

    private:
        PoseTelemetry() = default;
    };
} // namespace SuitProtocol::Telemetry
