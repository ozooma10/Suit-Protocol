#pragma once

#include "Core/BeltTether.h"
#include "Core/HelmetBoundsGrip.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace SuitProtocol
{
    // Acoustic helmet hardware classes derived automatically from armor weight,
    // measured shell dimensions, and form/model keywords.
    enum class HelmetAcousticArchetype : std::uint8_t
    {
        StandardComposite,
        HeavyArmored,
        SleekRecon
    };

    enum class RattleKind : std::uint8_t
    {
        None,
        SoftRattle,
        SettleTap
    };

    struct HelmetAcousticInput
    {
        float weightKg{ -1.0F };                   // <= 0 when unavailable
        const Grip::HelmetProfile* profile{};      // optional measured shell profile
        std::string_view editorID;
        std::string_view fullName;
        std::string_view modelPath;
        std::span<const std::string_view> keywords{};
    };

    namespace FoleyStems
    {
        inline constexpr char kLatchStandard[] = "Sound/OSF/SuitProtocol/helmet_latch_standard.wav";
        inline constexpr char kLatchHeavy[] = "Sound/OSF/SuitProtocol/helmet_latch_heavy.wav";
        inline constexpr char kLatchSleek[] = "Sound/OSF/SuitProtocol/helmet_latch_sleek.wav";
        inline constexpr char kGasketHiss[] = "Sound/OSF/SuitProtocol/helmet_gasket_hiss.wav";
        inline constexpr char kGasketPop[] = "Sound/OSF/SuitProtocol/helmet_gasket_pop.wav";
        inline constexpr char kSealPressurize[] = "Sound/OSF/SuitProtocol/helmet_seal_pressurize.wav";
        inline constexpr char kRattleSoft[] = "Sound/OSF/SuitProtocol/carabiner_rattle_soft.wav";
        inline constexpr char kSettleTap[] = "Sound/OSF/SuitProtocol/carabiner_settle_tap.wav";
        inline constexpr char kGateTink[] = "Sound/OSF/SuitProtocol/carabiner_gate_tink.wav";
    } // namespace FoleyStems

    [[nodiscard]] HelmetAcousticArchetype ClassifyHelmetArchetype(const HelmetAcousticInput& input) noexcept;
    [[nodiscard]] const char* ArchetypeName(HelmetAcousticArchetype archetype) noexcept;
    [[nodiscard]] const char* LatchStemFor(HelmetAcousticArchetype archetype) noexcept;
    [[nodiscard]] const char* UnsealGasketStem(bool recentlyExposed) noexcept;
    [[nodiscard]] const char* SealPressurizeStem() noexcept;
    [[nodiscard]] const char* CarabinerGateStem() noexcept;
    [[nodiscard]] const char* RattleStemFor(RattleKind kind) noexcept;

    // Tracks recent vacuum / exposed-atmosphere / airlock transitions so unsealing
    // immediately after leaving vacuum plays a crisp pressure-equalize hiss, while
    // casual unsealing in warm breathable air plays a soft dry rubber gasket pop.
    class ExposureAudioTracker
    {
    public:
        static constexpr double kDefaultWindowSeconds = 45.0;

        explicit ExposureAudioTracker(double windowSeconds = kDefaultWindowSeconds) noexcept;

        void Observe(double nowSeconds, bool breathable, bool airlockActive) noexcept;
        [[nodiscard]] bool WasRecentlyExposed(double nowSeconds) const noexcept;
        // Returns true if the suit currently has a recent un-equalized exposure differential
        // and consumes it so subsequent casual unseals in the same breathable room play a dry pop.
        [[nodiscard]] bool ConsumeUnsealPressureState(double nowSeconds) noexcept;
        void Reset() noexcept;

    private:
        double m_windowSeconds{ kDefaultWindowSeconds };
        double m_lastExposedAt{ -1.0 };
        bool m_hasExposure{};
        bool m_equalizedSinceExposure{};
    };

    struct RattleConfig
    {
        double cooldownSeconds{ 2.80 };             // strict rate-limit so belt gear never spams
        float velocityThresholdRadPerSec{ 4.60F };  // hard sprint-stop / sharp spin / jump landing only
        float jerkThresholdRadPerSec2{ 85.0F };     // sharp angular acceleration spike (normal jogging stays silent)
        float hipImpactThresholdRadPerSec{ 2.40F }; // crisp padded-hip impact speed
        double postDropMuteSeconds{ 0.14 };         // leave room for the F16 carabiner clip-in click
        double postDropSettleWindowSeconds{ 0.55 }; // settle bounce window after BeginReleaseDrop
        float postDropImpactThresholdRadPerSec{ 0.85F };
    };

    // Physics-driven rate-limited impulse detector for belt-carabiner gear rattle.
    // Driven by TetherPendulum angular velocity, angular jerk, and padded-hip settle contact.
    class RattleImpulseDetector
    {
    public:
        explicit RattleImpulseDetector(const RattleConfig& config = {}) noexcept;

        void NotifyReleaseDrop(double nowSeconds) noexcept;
        [[nodiscard]] RattleKind Observe(double nowSeconds,
                                         float dt,
                                         bool stowedAndLoaded,
                                         const TetherVelocity& velocity,
                                         float hipImpactSpeedRadPerSec = 0.0F,
                                         bool releaseDropActive = false) noexcept;
        void Reset() noexcept;

        [[nodiscard]] const RattleConfig& Config() const noexcept { return m_config; }

    private:
        RattleConfig m_config{};
        TetherVelocity m_prevVel{};
        bool m_hasPrevVel{};
        double m_lastFiredAt{ -1000.0 };
        bool m_hasFired{};
        double m_releaseDropAt{ -1000.0 };
        bool m_releaseDropArmed{};
    };
} // namespace SuitProtocol
