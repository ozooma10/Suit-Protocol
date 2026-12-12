#include "Core/HipFits.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <nlohmann/json.hpp>

namespace SuitProtocol
{
    HipFitSelection HipFits::Resolve(const HipFitKey& key) const
    {
        if (key.suit.empty()) return {};
        const auto it = m_suits.find(key.suit);
        if (it == m_suits.end()) return {};
        const auto& entries = it->second;
        if (const auto pair = entries.find(key.helmet); key.Valid() && pair != entries.end())
            return { pair->second, FitScope::Pair };
        if (const auto suit = entries.find(""); suit != entries.end()) return { suit->second, FitScope::Suit };
        return {};
    }

    void HipFits::Set(const HipFitKey& key, FitScope scope, const HipFit& mm)
    {
        if (key.suit.empty() || scope == FitScope::Automatic || (scope == FitScope::Pair && !key.Valid()) ||
            std::ranges::any_of(mm, [](int v) { return v < -50 || v > 50; }))
            throw std::invalid_argument("Invalid hip fit");
        m_suits[key.suit][scope == FitScope::Pair ? key.helmet : ""] = mm;
    }

    void HipFits::Reset(const HipFitKey& key, FitScope scope)
    {
        const auto it = m_suits.find(key.suit);
        if (it == m_suits.end() || scope == FitScope::Automatic || (scope == FitScope::Pair && !key.Valid())) return;
        it->second.erase(scope == FitScope::Pair ? key.helmet : "");
        if (it->second.empty()) m_suits.erase(it);
    }

    HipFits HipFits::Read(const std::filesystem::path& path)
    {
        HipFits result;
        if (!std::filesystem::exists(path)) return result;
        std::ifstream in(path);
        const auto doc = nlohmann::json::parse(in);
        if (doc.at("version") != 1 || !doc.at("suits").is_object()) throw std::runtime_error("Unsupported hip fits");
        for (const auto& [suit, entries] : doc.at("suits").items()) {
            if (!entries.is_object()) throw std::runtime_error("Invalid suit record");
            for (const auto& [helmet, value] : entries.items()) {
                if (!value.is_array() || value.size() != 3) throw std::runtime_error("Expected three offsets");
                for (const auto& axis : value)
                    if (!axis.is_number_integer() || axis.get<double>() < -50 || axis.get<double>() > 50)
                        throw std::runtime_error("Invalid hip offset");
                result.Set({ suit, helmet }, helmet.empty() ? FitScope::Suit : FitScope::Pair, value.get<HipFit>());
            }
        }
        return result;
    }

    void HipFits::Write(const std::filesystem::path& path) const
    {
        if (path.empty()) throw std::runtime_error("No hip fit storage");
        std::filesystem::create_directories(path.parent_path());
        auto temp = path;
        temp += ".tmp";
        std::ofstream out;
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out.open(temp, std::ios::trunc);
        out << nlohmann::json{ { "version", 1 }, { "suits", m_suits } }.dump(2);
        out.close();
        std::filesystem::rename(temp, path);
    }

    void NudgeHipFit(HipFit& fit, unsigned axis, int mm)
    {
        if (axis < fit.size()) fit[axis] = std::clamp(fit[axis] + std::clamp(mm, -100, 100), -50, 50);
    }

    void HipFitDraft::Begin(HipFitSelection selection)
    {
        baseline = selection;
        draft = selection.mm;
        along = height = 0;
    }

    void HipFitDraft::Drag(float rightMm, float upMm, float projectedTangent)
    {
        // Keep fractional movement across frames and limit the gain when
        // the belt is nearly edge-on. Orbiting to the other side reverses X.
        along += rightMm / std::copysign(std::max(std::abs(projectedTangent), 0.4F), projectedTangent);
        height += upMm;
        const auto horizontal = int(std::round(along)), vertical = int(std::round(height));
        along -= horizontal;
        height -= vertical;
        NudgeHipFit(draft, 0, horizontal);
        NudgeHipFit(draft, 1, vertical);
    }
}
