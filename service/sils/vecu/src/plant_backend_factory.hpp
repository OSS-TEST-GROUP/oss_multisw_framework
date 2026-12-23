#pragma once

#include <memory>
#include <string>
#include <algorithm>
#include <cstdlib>

#include "plant_backend.hpp"
#include "backends/morai_backend.hpp"
#include "backends/carla_backend.hpp"
#include "backends/canonical_dds_backend.hpp"
#include "backends/inprocess_plant_backend.hpp"

namespace sils {

inline std::unique_ptr<IPlantBackend> MakePlantBackend(const std::string& name = "") {
    std::string backend = name;
    if (backend.empty()) {
        if (const char* v = std::getenv("SILS_BACKEND")) {
            backend = v;
        }
    }
    if (backend.empty()) {
        backend = "inprocess";
    }
    std::transform(backend.begin(), backend.end(), backend.begin(), ::tolower);

    if (backend == "morai") {
        return std::make_unique<backends::MoraiBackend>();
    }
    if (backend == "carla") {
        return std::make_unique<backends::CarlaBackend>();
    }
    if (backend == "canonical") {
        return std::make_unique<backends::CanonicalDdsBackend>();
    }
    // "inprocess", "analytic" fallback
    return std::make_unique<backends::InProcessPlantBackend>();
}

} // namespace sils
