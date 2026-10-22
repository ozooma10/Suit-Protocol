// Cross-language acceptance: validate fitter output with the actual runtime loader.
#include "Core/HelmetFitCatalog.h"

#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>

#include <nlohmann/json.hpp>

int main(int argc, char** argv)
{
    if (argc != 2) {
        std::cerr << "Usage: suit-protocol-fit-check generated-corrections.json\n";
        return 2;
    }
    try {
        std::ifstream input{ argv[1] };
        const auto document = nlohmann::json::parse(input, nullptr, true, true);
        std::istringstream serialized{ document.dump() };
        SuitProtocol::HelmetFitCatalog catalog;
        std::string error;
        if (!catalog.Load(serialized, error)) throw std::runtime_error(error);
        std::size_t enabled{}, disabled{};
        for (const auto& row : document.at("fits")) {
            const auto ground = row.at("ground").get<std::string>();
            const auto worn = row.at("worn").get<std::string>();
            const auto* fit = catalog.Find(ground, worn);
            if (row.value("disabled", false)) {
                if (fit || !catalog.Disabled(ground, worn)) throw std::runtime_error("disabled pair inherited a fit");
                ++disabled;
            } else {
                if (!fit || fit->id != row.at("id").get<std::string>()) throw std::runtime_error("fit lookup mismatch");
                const auto pose = SuitProtocol::AlignHelmetPlacement(SuitProtocol::ProxyAttachment{}, fit);
                if (!std::isfinite(pose.scale)) throw std::runtime_error("invalid composed placement");
                ++enabled;
            }
        }
        if (catalog.Size() != enabled + disabled) throw std::runtime_error("catalog count mismatch");
        std::cout << "Native catalog acceptance: " << enabled << " corrections, " << disabled << " exclusions PASS\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
