#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace SuitProtocol
{
    // Signed millimetres along the belt, up, and away from the suit.
    using HipOffsets = std::array<int, 3>;
    inline constexpr int kHipFitLimitMm = 500;
    inline constexpr int kClipAngleLimitDeg = 180;
    inline constexpr int kHelmetTiltLimitDeg = 90;
    struct HipFit
    {
        HipOffsets mm{};
        bool leftClip{};
        int clipAngleDeg{};
        int helmetTiltDeg{}; // positive tips the helmet up and away from the suit

        bool operator==(const HipFit&) const = default;
    };

    enum class FitScope { Automatic, Suit, Pair };
    struct HipFitSelection
    {
        HipFit fit{};
        FitScope scope{};
        bool fromAuthor{};

        bool CanReset() const { return scope != FitScope::Automatic && !fromAuthor; }
    };
    struct HipFitKey
    {
        std::string suit, helmet;
        bool Valid() const { return !suit.empty() && !helmet.empty(); }
    };

    // Per-helmet values replace the suit correction. The game's automatic
    // placement remains the starting point.
    class HipFits
    {
    public:
        HipFitSelection Resolve(const HipFitKey& key) const;
        void Set(const HipFitKey& key, FitScope scope, const HipFit& fit);
        void Reset(const HipFitKey& key, FitScope scope);
        static HipFits Read(const std::filesystem::path& path);
        void Overlay(const HipFits& other);
        void Write(const std::filesystem::path& path) const;
        bool Empty() const { return m_suits.empty(); }

    private:
        // Empty helmet key denotes the suit default.
        std::map<std::string, std::map<std::string, HipFit>> m_suits;
    };

    // Author data lives under Data. Only personal entries are ever serialized.
    class HipFitLibrary
    {
    public:
        std::vector<std::string> Load(const std::filesystem::path& data, const std::filesystem::path& personal);
        HipFitSelection Resolve(const HipFitKey& key) const;
        void Save(const HipFitKey& key, FitScope scope, const HipFit* fit);
        bool Empty() const { return m_published.Empty() && m_custom.Empty(); }

    private:
        HipFits m_published, m_custom;
        std::filesystem::path m_storage;
    };

    std::array<float, 3> HipOffsetCm(const HipOffsets& mm, bool left = false) noexcept;
    void NudgeHipFit(HipOffsets& fit, unsigned axis, int mm);

    struct HipFitDraft
    {
        HipFitSelection baseline{};
        HipFit draft{};
        float along{}, height{};

        bool Dirty() const { return draft != baseline.fit; }
        void Begin(HipFitSelection selection);
        void SetClipSide(bool left);
        void TurnClip(int degrees);
        void TiltHelmet(int degrees);
        void Drag(float rightMm, float upMm, float projectedTangent);
    };
}
