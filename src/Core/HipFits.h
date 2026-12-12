#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>

namespace SuitProtocol
{
    // Signed millimetres along the belt, up, and away from the suit.
    using HipFit = std::array<int, 3>;
    enum class FitScope { Automatic, Suit, Pair };
    struct HipFitSelection
    {
        HipFit mm{};
        FitScope scope{};
    };
    struct HipFitKey
    {
        std::string suit, helmet;
        bool Valid() const { return !suit.empty() && !helmet.empty(); }
    };

    // Per-helmet values replace the suit correction. The game's automatic
    // placement and the user's existing all-gear calibration are preserved.
    class HipFits
    {
    public:
        HipFitSelection Resolve(const HipFitKey& key) const;
        void Set(const HipFitKey& key, FitScope scope, const HipFit& mm);
        void Reset(const HipFitKey& key, FitScope scope);
        static HipFits Read(const std::filesystem::path& path);
        void Write(const std::filesystem::path& path) const;
        bool Empty() const { return m_suits.empty(); }

    private:
        // Empty helmet key denotes the suit default.
        std::map<std::string, std::map<std::string, HipFit>> m_suits;
    };

    std::array<float, 3> AdjustedHipOffset(std::array<float, 3> globalCm, const HipFit& mm);
    void NudgeHipFit(HipFit& fit, unsigned axis, int mm);

    struct HipFitDraft
    {
        HipFitSelection baseline{};
        HipFit draft{};
        float along{}, height{};

        bool Dirty() const { return draft != baseline.mm; }
        void Begin(HipFitSelection selection);
        void Drag(float rightMm, float upMm, float projectedTangent);
    };
}
