#include "Core/CarriedAlignment.h"
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace SuitProtocol
{
    HelmetModelFit CarriedAlignment::Fit() const
    {
        ProxyAttachment pose;
        pose.rotation = rotationDegrees;
        for (unsigned i = 0; i < 3; ++i) pose.position[i] = positionMm[i] / 1000.0f;
        const auto matrix = AlignHelmetPlacement(pose, nullptr);
        return {"helmet-studio", {}, {}, matrix.rotation, matrix.translation};
    }

    CarriedAlignment CarriedAlignment::FromFit(const HelmetModelFit* fit)
    {
        CarriedAlignment value;
        if (!fit) return value;
        const auto& r = fit->rotation; // Rz * Ry * Rx, including a stable choice at gimbal lock.
        const auto cy = std::hypot(r[0], r[3]);
        const float deg = 180.0f / std::numbers::pi_v<float>;
        value.rotationDegrees = {deg * (cy > 1e-6f ? std::atan2(r[7], r[8]) : std::atan2(-r[5], r[4])),
            deg * std::atan2(-r[6], cy), deg * (cy > 1e-6f ? std::atan2(r[3], r[0]) : 0.0f)};
        for (unsigned i = 0; i < 3; ++i) value.positionMm[i] = fit->translation[i] * 1000.0f;
        return value;
    }

    void to_json(nlohmann::json& j, const CarriedAlignment& value)
    {
        j = {{"positionMm", value.positionMm}, {"rotationDegrees", value.rotationDegrees}};
    }

    void from_json(const nlohmann::json& j, CarriedAlignment& value)
    {
        auto vector = [&](const char* key, float limit) {
            const auto& field = j.at(key);
            if (!field.is_array() || field.size() != 3) throw std::runtime_error(std::string(key) + " needs X, Y and Z");
            std::array<float, 3> result;
            for (unsigned i = 0; i < 3; ++i) {
                if (!field[i].is_number()) throw std::runtime_error(std::string(key) + " must contain numbers");
                result[i] = field[i].get<float>();
                if (!std::isfinite(result[i]) || std::abs(result[i]) > limit)
                    throw std::runtime_error(std::string(key) + " outside supported range");
            }
            return result;
        };
        value = {vector("positionMm", 2000), vector("rotationDegrees", 180)};
    }
}
