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
        if (!input) throw std::runtime_error(std::string{ "cannot open " } + argv[1]);
        const auto document = nlohmann::json::parse(input, nullptr, true, true);
        std::istringstream serialized{ document.dump() };
        SuitProtocol::HelmetFitCatalog catalog;
        std::string error;
        if (!catalog.Load(serialized, error)) throw std::runtime_error(error);
        // Generated output is a standalone mod directory, so exercise the same
        // directory-loading path used at runtime as well as the stream parser.
        SuitProtocol::HelmetFitCatalog directory;
        const auto parent = std::filesystem::absolute(argv[1]).parent_path();
        if (!directory.LoadDirectory(parent, error)) throw std::runtime_error(error);
        std::size_t enabled{}, disabled{};
        for (const auto& row : document.at("fits")) {
            const auto ground = row.at("ground").get<std::string>();
            const auto worn = row.at("worn").get<std::string>();
            const auto* fit = catalog.Find(ground, worn);
            const auto* installedFit = directory.Find(ground, worn);
            if (row.value("disabled", false)) {
                if (fit || installedFit || !catalog.Disabled(ground, worn) || !directory.Disabled(ground, worn))
                    throw std::runtime_error("disabled pair inherited a fit");
                ++disabled;
            } else {
                if (!fit || !installedFit || fit->id != row.at("id").get<std::string>() || installedFit->id != fit->id)
                    throw std::runtime_error("fit lookup mismatch (another file may override this pair)");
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
