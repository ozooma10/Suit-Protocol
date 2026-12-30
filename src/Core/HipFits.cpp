#include "Core/HipFits.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <nlohmann/json.hpp>

namespace SuitProtocol
{
    namespace
    {
        int Step(int value, int by, int limit)
        {
            return static_cast<int>(std::clamp<std::int64_t>(std::int64_t{ value } + by, -limit, limit));
        }

        int ReadDegrees(const nlohmann::json& value, int limit)
        {
            if (!value.is_number_integer() || std::abs(value.get<double>()) > limit)
                throw std::runtime_error("Invalid clip angle or helmet tilt");
            return value.get<int>();
        }
    }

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

    void HipFits::Set(const HipFitKey& key, FitScope scope, const HipFit& fit)
    {
        if (key.suit.empty() || scope == FitScope::Automatic || (scope == FitScope::Pair && !key.Valid()) ||
            fit.clipAngleDeg < -kClipAngleLimitDeg || fit.clipAngleDeg > kClipAngleLimitDeg ||
            fit.helmetTiltDeg < -kHelmetTiltLimitDeg || fit.helmetTiltDeg > kHelmetTiltLimitDeg ||
            std::ranges::any_of(fit.mm, [](int v) { return v < -kHipFitLimitMm || v > kHipFitLimitMm; }))
            throw std::invalid_argument("Invalid hip fit");
        m_suits[key.suit][scope == FitScope::Pair ? key.helmet : ""] = fit;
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
                    if (!axis.is_number_integer() || std::abs(axis.get<double>()) > kHipFitLimitMm)
                        throw std::runtime_error("Invalid hip offset");
                result.Set({ suit, helmet }, helmet.empty() ? FitScope::Suit : FitScope::Pair, { value.get<HipOffsets>() });
            }
        }
        // Keep the version 1 offset triples readable by older editors. Clip
        // adjustments belong to the same entry and never inherit independently.
        if (const auto clips = doc.find("clips"); clips != doc.end()) {
            if (!clips->is_object()) throw std::runtime_error("Invalid clip records");
            for (const auto& [suit, entries] : clips->items()) {
                if (!entries.is_object()) throw std::runtime_error("Invalid suit clip record");
                for (const auto& [helmet, value] : entries.items()) {
                    auto& fit = result.m_suits.at(suit).at(helmet);
                    const auto& side = value.at("side");
                    if (side != "left" && side != "right") throw std::runtime_error("Invalid clip side");
                    fit.leftClip = side == "left";
                    fit.clipAngleDeg = ReadDegrees(value.at("angle"), kClipAngleLimitDeg);
                    // Fits saved before tilt was added have no entry for it.
                    if (const auto tilt = value.find("tilt"); tilt != value.end())
                        fit.helmetTiltDeg = ReadDegrees(*tilt, kHelmetTiltLimitDeg);
                }
            }
        }
        return result;
    }

    void HipFits::Overlay(const HipFits& other)
    {
        for (const auto& [suit, entries] : other.m_suits) {
            auto& target = m_suits[suit];
            for (const auto& [helmet, fit] : entries) target.insert_or_assign(helmet, fit);
        }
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
        nlohmann::json doc{ { "version", 1 }, { "suits", nlohmann::json::object() } };
        for (const auto& [suit, entries] : m_suits) {
            for (const auto& [helmet, fit] : entries) {
                doc["suits"][suit][helmet] = fit.mm;
                if (fit.leftClip || fit.clipAngleDeg || fit.helmetTiltDeg)
                    doc["clips"][suit][helmet] = { { "side", fit.leftClip ? "left" : "right" },
                        { "angle", fit.clipAngleDeg }, { "tilt", fit.helmetTiltDeg } };
            }
        }
        out << doc.dump(2);
        out.close();
        std::filesystem::rename(temp, path);
    }

    std::vector<std::string> HipFitLibrary::Load(const std::filesystem::path& data, const std::filesystem::path& personal)
    {
        namespace fs = std::filesystem;
        *this = {};
        std::vector<std::string> errors;
        const auto loadPublished = [&](const fs::path& path) {
            try {
                m_published.Overlay(HipFits::Read(path));
            } catch (const std::exception& e) {
                errors.push_back(path.string() + ": " + e.what());
            }
        };
        loadPublished(data / "HipFits.json");
        const auto packs = data / "HipFits";
        try {
            if (fs::exists(packs)) {
                std::vector<fs::path> paths;
                for (const auto& entry : fs::directory_iterator(packs)) {
                    if (entry.path().extension() == ".json" && entry.is_regular_file())
                        paths.push_back(entry.path());
                }
                std::sort(paths.begin(), paths.end());
                for (const auto& path : paths) loadPublished(path);
            }
        } catch (const std::exception& e) {
            errors.push_back(packs.string() + ": " + e.what());
        }

        if (personal.empty()) return errors;
        const auto custom = personal / "HipFits_Custom.json";
        auto source = custom;
        try {
            // Older editors wrote personal fits in Documents under the base
            // name. Carry them forward on the first edit, leaving the original intact.
            if (!fs::exists(custom)) source = personal / "HipFits.json";
            m_custom = HipFits::Read(source);
            m_storage = custom;
        } catch (const std::exception& e) {
            // Leave storage disabled so a bad or newer file cannot be overwritten.
            errors.push_back(source.string() + ": " + e.what());
        }
        return errors;
    }

    HipFitSelection HipFitLibrary::Resolve(const HipFitKey& key) const
    {
        const auto custom = m_custom.Resolve(key);
        if (custom.scope != FitScope::Automatic) return custom;
        auto published = m_published.Resolve(key);
        published.fromAuthor = published.scope != FitScope::Automatic;
        return published;
    }

    void HipFitLibrary::Save(const HipFitKey& key, FitScope scope, const HipFit* fit)
    {
        if (m_storage.empty()) throw std::runtime_error("Personal hip fit storage unavailable");
        if (!key.Valid() || scope == FitScope::Automatic) throw std::invalid_argument("Invalid hip fit");
        auto next = m_custom;
        if (fit) next.Set(key, scope, *fit);
        else next.Reset(key, scope);
        next.Write(m_storage);
        m_custom = std::move(next);
    }

    void NudgeHipFit(HipOffsets& fit, unsigned axis, int mm)
    {
        if (axis < fit.size()) fit[axis] = Step(fit[axis], mm, kHipFitLimitMm);
    }

    void HipFitDraft::Begin(HipFitSelection selection)
    {
        baseline = selection;
        draft = selection.fit;
        along = height = 0;
    }

    void HipFitDraft::SetClipSide(bool left)
    {
        if (draft.leftClip != left) along = 0;
        draft.leftClip = left;
    }

    void HipFitDraft::TurnClip(int degrees)
    {
        draft.clipAngleDeg = Step(draft.clipAngleDeg, degrees, kClipAngleLimitDeg);
    }

    void HipFitDraft::TiltHelmet(int degrees)
    {
        draft.helmetTiltDeg = Step(draft.helmetTiltDeg, degrees, kHelmetTiltLimitDeg);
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
        NudgeHipFit(draft.mm, 0, horizontal);
        NudgeHipFit(draft.mm, 1, vertical);
    }
}
