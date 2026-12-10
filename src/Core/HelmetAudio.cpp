#include "Core/HelmetAudio.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>

namespace SuitProtocol
{
    namespace
    {
        constexpr float kHeavyWeightKg = 4.10F;
        constexpr float kSleekWeightKg = 2.05F;
        constexpr double kBulkyHalfWidthM = 0.142;
        constexpr double kBulkyHalfDepthM = 0.180;
        constexpr double kBulkyPairWidthM = 0.135;
        constexpr double kBulkyPairDepthM = 0.172;
        constexpr double kSleekHalfWidthM = 0.112;
        constexpr double kSleekHalfDepthM = 0.142;

        bool EqualNoCase(std::string_view a, std::string_view b) noexcept
        {
            if (a.size() != b.size()) return false;
            for (std::size_t i = 0; i < a.size(); ++i) {
                if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
                    return false;
                }
            }
            return true;
        }

        bool ContainsNoCase(std::string_view haystack, std::string_view needle) noexcept
        {
            if (needle.empty() || needle.size() > haystack.size()) return false;
            for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
                if (EqualNoCase(haystack.substr(i, needle.size()), needle)) return true;
            }
            return false;
        }

        bool MatchesAnyToken(std::string_view text, std::span<const std::string_view> tokens) noexcept
        {
            if (text.empty()) return false;
            for (const auto token : tokens) {
                if (ContainsNoCase(text, token)) return true;
            }
            return false;
        }

        bool MatchesInput(const HelmetAcousticInput& input, std::span<const std::string_view> tokens) noexcept
        {
            if (MatchesAnyToken(input.editorID, tokens) ||
                MatchesAnyToken(input.fullName, tokens) ||
                MatchesAnyToken(input.modelPath, tokens)) {
                return true;
            }
            for (const auto kw : input.keywords) {
                if (MatchesAnyToken(kw, tokens)) return true;
            }
            return false;
        }

        bool IsFiniteVel(const TetherVelocity& v) noexcept
        {
            return std::isfinite(v.strapOut) && std::isfinite(v.strapTan) &&
                std::isfinite(v.helmOut) && std::isfinite(v.helmTan) &&
                std::isfinite(v.helmTwist);
        }

        float VelocityMagnitude(const TetherVelocity& v) noexcept
        {
            const float sumSq =
                v.strapOut * v.strapOut +
                v.strapTan * v.strapTan +
                v.helmOut * v.helmOut +
                v.helmTan * v.helmTan +
                0.5F * v.helmTwist * v.helmTwist;
            return std::sqrt(std::max(0.0F, sumSq));
        }

        float VelocityDeltaMagnitude(const TetherVelocity& a, const TetherVelocity& b) noexcept
        {
            const float d0 = a.strapOut - b.strapOut;
            const float d1 = a.strapTan - b.strapTan;
            const float d2 = a.helmOut - b.helmOut;
            const float d3 = a.helmTan - b.helmTan;
            const float d4 = a.helmTwist - b.helmTwist;
            return std::sqrt(std::max(0.0F, d0 * d0 + d1 * d1 + d2 * d2 + d3 * d3 + 0.5F * d4 * d4));
        }
    } // namespace

    HelmetAcousticArchetype ClassifyHelmetArchetype(const HelmetAcousticInput& input) noexcept
    {
        static constexpr std::array<std::string_view, 24> kHeavyTokens{
            "bountyhunter", "bounty_hunter", "bounty hunter",
            "deepcore", "deep_core", "deep core",
            "marine_helmet_armored", "uc_marine_armored",
            "shocktroop", "shockarmor", "shock_armor", "shock armor",
            "antixeno", "anti_xeno", "anti-xeno", "xenospecialist",
            "mercenary", "ecliptic", "varuun", "mercury",
            "heavy", "juggernaut", "bulwark", "armored"
        };
        static constexpr std::array<std::string_view, 15> kSleekTokens{
            "recon", "sniper", "groundcrew", "ground_crew",
            "striker", "stealth", "operative",
            "infiltrator", "scout", "sleek", "lightweight",
            "agile", "assassin", "sy-920", "sy920"
        };

        const bool heavyMatch = MatchesInput(input, kHeavyTokens);
        const bool sleekMatch = MatchesInput(input, kSleekTokens);
        if (heavyMatch && !sleekMatch) return HelmetAcousticArchetype::HeavyArmored;
        if (sleekMatch && !heavyMatch) return HelmetAcousticArchetype::SleekRecon;

        const bool hasWeight = std::isfinite(input.weightKg) && input.weightKg > 0.01F && input.weightKg < 100.0F;
        if (hasWeight) {
            if (input.weightKg >= kHeavyWeightKg) return HelmetAcousticArchetype::HeavyArmored;
            if (input.weightKg <= kSleekWeightKg) return HelmetAcousticArchetype::SleekRecon;
        }

        if (input.profile) {
            const double w = input.profile->hasWideBrim
                ? std::max(input.profile->halfWidthX, 0.5 * (input.profile->brimRightX - input.profile->brimLeftX))
                : input.profile->halfWidthX;
            const double d = input.profile->halfDepthY;
            if (std::isfinite(w) && std::isfinite(d) && w > 0.04 && d > 0.04) {
                if (w >= kBulkyHalfWidthM || d >= kBulkyHalfDepthM ||
                    (w >= kBulkyPairWidthM && d >= kBulkyPairDepthM)) {
                    return HelmetAcousticArchetype::HeavyArmored;
                }
                if ((!hasWeight || input.weightKg < 2.9F) &&
                    w <= kSleekHalfWidthM && d <= kSleekHalfDepthM) {
                    return HelmetAcousticArchetype::SleekRecon;
                }
            }
        }

        return HelmetAcousticArchetype::StandardComposite;
    }

    const char* ArchetypeName(HelmetAcousticArchetype archetype) noexcept
    {
        switch (archetype) {
        case HelmetAcousticArchetype::StandardComposite: return "StandardComposite";
        case HelmetAcousticArchetype::HeavyArmored: return "HeavyArmored";
        case HelmetAcousticArchetype::SleekRecon: return "SleekRecon";
        default: return "StandardComposite";
        }
    }

    const char* LatchStemFor(HelmetAcousticArchetype archetype) noexcept
    {
        switch (archetype) {
        case HelmetAcousticArchetype::HeavyArmored: return FoleyStems::kLatchHeavy;
        case HelmetAcousticArchetype::SleekRecon: return FoleyStems::kLatchSleek;
        case HelmetAcousticArchetype::StandardComposite:
        default: return FoleyStems::kLatchStandard;
        }
    }

    const char* UnsealGasketStem(bool recentlyExposed) noexcept
    {
        return recentlyExposed ? FoleyStems::kGasketHiss : FoleyStems::kGasketPop;
    }

    const char* SealPressurizeStem() noexcept
    {
        return FoleyStems::kSealPressurize;
    }

    const char* CarabinerGateStem() noexcept
    {
        return FoleyStems::kGateTink;
    }

    const char* RattleStemFor(RattleKind kind) noexcept
    {
        switch (kind) {
        case RattleKind::SoftRattle: return FoleyStems::kRattleSoft;
        case RattleKind::SettleTap: return FoleyStems::kSettleTap;
        case RattleKind::None:
        default: return nullptr;
        }
    }

    ExposureAudioTracker::ExposureAudioTracker(double windowSeconds) noexcept :
        m_windowSeconds(std::isfinite(windowSeconds) && windowSeconds > 0.0 ? windowSeconds : kDefaultWindowSeconds)
    {}

    void ExposureAudioTracker::Observe(double nowSeconds, bool breathable, bool airlockActive) noexcept
    {
        if (!std::isfinite(nowSeconds)) return;
        if (!breathable || airlockActive) {
            m_lastExposedAt = nowSeconds;
            m_hasExposure = true;
            m_equalizedSinceExposure = false;
        }
    }

    bool ExposureAudioTracker::WasRecentlyExposed(double nowSeconds) const noexcept
    {
        if (!m_hasExposure || m_equalizedSinceExposure || !std::isfinite(nowSeconds)) return false;
        const double elapsed = nowSeconds - m_lastExposedAt;
        return elapsed >= 0.0 && elapsed <= m_windowSeconds;
    }

    bool ExposureAudioTracker::ConsumeUnsealPressureState(double nowSeconds) noexcept
    {
        const bool exposed = WasRecentlyExposed(nowSeconds);
        if (exposed) m_equalizedSinceExposure = true;
        return exposed;
    }

    void ExposureAudioTracker::Reset() noexcept
    {
        m_lastExposedAt = -1.0;
        m_hasExposure = false;
        m_equalizedSinceExposure = false;
    }

    RattleImpulseDetector::RattleImpulseDetector(const RattleConfig& config) noexcept :
        m_config(config)
    {
        if (!std::isfinite(m_config.cooldownSeconds) || m_config.cooldownSeconds < 1.8) {
            m_config.cooldownSeconds = 2.10;
        }
    }

    void RattleImpulseDetector::NotifyReleaseDrop(double nowSeconds) noexcept
    {
        if (!std::isfinite(nowSeconds)) return;
        m_releaseDropAt = nowSeconds;
        m_releaseDropArmed = true;
    }

    RattleKind RattleImpulseDetector::Observe(double nowSeconds,
                                              float dt,
                                              bool stowedAndLoaded,
                                              const TetherVelocity& velocity,
                                              float hipImpactSpeedRadPerSec,
                                              bool releaseDropActive) noexcept
    {
        if (!stowedAndLoaded || !std::isfinite(nowSeconds) || !std::isfinite(dt) || dt <= 1e-4F || !IsFiniteVel(velocity)) {
            m_hasPrevVel = false;
            if (!stowedAndLoaded) m_releaseDropArmed = false;
            return RattleKind::None;
        }

        const float clampedDt = std::clamp(dt, 0.005F, 0.050F);
        const float safeImpact = std::isfinite(hipImpactSpeedRadPerSec) ? std::max(0.0F, hipImpactSpeedRadPerSec) : 0.0F;
        const float velMag = VelocityMagnitude(velocity);

        if (!m_hasPrevVel) {
            m_prevVel = velocity;
            m_hasPrevVel = true;
            return RattleKind::None;
        }

        const float jerkMag = VelocityDeltaMagnitude(velocity, m_prevVel) / clampedDt;
        const float prevHelmOutVel = m_prevVel.helmOut;
        m_prevVel = velocity;

        // Guard against clock jump backwards
        if (m_hasFired && nowSeconds < m_lastFiredAt) {
            m_hasFired = false;
        }
        if (m_releaseDropArmed && nowSeconds < m_releaseDropAt) {
            m_releaseDropArmed = false;
        }

        // Strict cooldown rate-limit so carabiner rattle never spams.
        if (m_hasFired && (nowSeconds - m_lastFiredAt) < m_config.cooldownSeconds) {
            if (m_releaseDropArmed && (nowSeconds - m_releaseDropAt) > m_config.postDropSettleWindowSeconds) {
                m_releaseDropArmed = false;
            }
            return RattleKind::None;
        }

        // Post-clip-on drop settle bounce (muted briefly right at F16 so it never masks the latch click).
        if (m_releaseDropArmed) {
            const double sinceDrop = nowSeconds - m_releaseDropAt;
            if (sinceDrop < m_config.postDropMuteSeconds) {
                return RattleKind::None;
            }
            if (sinceDrop <= m_config.postDropSettleWindowSeconds) {
                const bool bottomBounce = prevHelmOutVel < -0.75F && velocity.helmOut >= -0.35F;
                if (safeImpact >= m_config.postDropImpactThresholdRadPerSec || bottomBounce) {
                    m_releaseDropArmed = false;
                    m_lastFiredAt = nowSeconds;
                    m_hasFired = true;
                    return RattleKind::SettleTap;
                }
                return RattleKind::None;
            }
            m_releaseDropArmed = false;
        }

        // While release drop is still active outside the settle window, wait for normal settle.
        if (releaseDropActive && safeImpact < m_config.hipImpactThresholdRadPerSec) {
            return RattleKind::None;
        }

        if (safeImpact >= m_config.hipImpactThresholdRadPerSec) {
            m_lastFiredAt = nowSeconds;
            m_hasFired = true;
            return RattleKind::SettleTap;
        }

        if (velMag >= m_config.velocityThresholdRadPerSec || jerkMag >= m_config.jerkThresholdRadPerSec2) {
            m_lastFiredAt = nowSeconds;
            m_hasFired = true;
            return RattleKind::SoftRattle;
        }

        return RattleKind::None;
    }

    void RattleImpulseDetector::Reset() noexcept
    {
        m_prevVel = {};
        m_hasPrevVel = false;
        m_lastFiredAt = -1000.0;
        m_hasFired = false;
        m_releaseDropAt = -1000.0;
        m_releaseDropArmed = false;
    }
} // namespace SuitProtocol
