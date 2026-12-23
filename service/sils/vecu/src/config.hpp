#ifndef SILS_VECU_CONFIG_HPP
#define SILS_VECU_CONFIG_HPP

#include <cstdlib>
#include <iostream>
#include <string>

#include "sils_participant_qos.hpp"

namespace sils {

inline std::string GetEnvOr(const char* name, const std::string& fallback) {
    const char* v = std::getenv(name);
    return v ? std::string(v) : fallback;
}

inline int GetEnvIntOr(const char* name, int fallback) {
    const char* v = std::getenv(name);
    if (!v) return fallback;
    try {
        return std::stoi(v);
    } catch (const std::exception&) {
        std::cerr << "Invalid integer for " << name << "=\"" << v << "\", using default "
                  << fallback << std::endl;
        return fallback;
    }
}

inline double GetEnvDoubleOr(const char* name, double fallback) {
    const char* v = std::getenv(name);
    if (!v) return fallback;
    try {
        return std::stod(v);
    } catch (const std::exception&) {
        std::cerr << "Invalid number for " << name << "=\"" << v << "\", using default "
                  << fallback << std::endl;
        return fallback;
    }
}

// Runtime configuration snapshot for the unified vehicle_interface vECU.
struct VecuConfig {
    std::string run_id = "local";                   // SILS_RUN_ID
    std::string instance_id = "vehicle_interface";  // SILS_VECU_INSTANCE_ID
    int domain_id = 0;                              // SILS_DOMAIN_ID -> DDS_DOMAIN_ID -> ROS_DOMAIN_ID -> 0
    int period_ms = 500;                            // SILS_PERIOD_MS (> 0; fallback 500)
    std::string clock_mode = "wall";                // SILS_CLOCK_MODE (wall|lockstep)
    std::string input_faults;                       // SILS_INPUT_FAULTS (fallback: SILS_SCENARIO_FAULTS)
};

inline VecuConfig ConfigFromEnv() {
    VecuConfig c;
    c.run_id = GetEnvOr("SILS_RUN_ID", "local");
    c.instance_id = GetEnvOr("SILS_VECU_INSTANCE_ID", "vehicle_interface");
    if (c.instance_id.empty()) {
        c.instance_id = "vehicle_interface";
    }
    c.domain_id = ResolveDomainId();
    c.period_ms = GetEnvIntOr("SILS_PERIOD_MS", 500);
    if (c.period_ms <= 0) {
        std::cerr << "Non-positive SILS_PERIOD_MS=" << c.period_ms << ", using default 500"
                  << std::endl;
        c.period_ms = 500;
    }
    c.clock_mode = GetEnvOr("SILS_CLOCK_MODE", "wall");

    const char* faults_env = std::getenv("SILS_INPUT_FAULTS");
    c.input_faults = faults_env ? std::string(faults_env) : GetEnvOr("SILS_SCENARIO_FAULTS", "");
    return c;
}

}  // namespace sils

#endif  // SILS_VECU_CONFIG_HPP
