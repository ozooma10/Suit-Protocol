#pragma once
#include "Core/HelmetModelFits.h"
#include <nlohmann/json_fwd.hpp>

namespace SuitProtocol
{
    // Absolute ground-model correction in the Constellation carrier coordinate system.
    struct CarriedAlignment
    {
        std::array<float, 3> positionMm{}, rotationDegrees{};
        bool operator==(const CarriedAlignment&) const = default;
        HelmetModelFit Fit() const;
        static CarriedAlignment FromFit(const HelmetModelFit* fit);
    };
    void to_json(nlohmann::json& json, const CarriedAlignment& value);
    void from_json(const nlohmann::json& json, CarriedAlignment& value);
}
