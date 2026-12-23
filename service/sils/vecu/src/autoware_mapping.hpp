#pragma once

#include <cstdint>
#include <optional>
#include <cmath>
#include <string>
#include <algorithm>

#include "vehicle_wire.hpp"
#include "builtin_interfaces/msg/Time.hpp"
#include "autoware_vehicle_msgs/msg/VelocityReport.hpp"
#include "autoware_vehicle_msgs/msg/SteeringReport.hpp"
#include "autoware_vehicle_msgs/msg/GearReport.hpp"
#include "autoware_vehicle_msgs/msg/ControlModeReport.hpp"
#include "autoware_vehicle_msgs/msg/TurnIndicatorsReport.hpp"
#include "autoware_vehicle_msgs/msg/HazardLightsReport.hpp"
#include "tier4_vehicle_msgs/msg/ActuationStatusStamped.hpp"

namespace sils::autoware {

enum class CanonicalGear : uint8_t {
    kPark = 0,
    kReverse = 1,
    kNeutral = 2,
    kDrive = 3
};

struct StampAnchor {
    std::optional<int64_t> offset_ns_;

    builtin_interfaces::msg::Time Resolve(int64_t sim_ns, int64_t wall_now_ns) {
        builtin_interfaces::msg::Time t;
        if (sim_ns <= 0) {
            t.sec(static_cast<int32_t>(wall_now_ns / 1'000'000'000LL));
            t.nanosec(static_cast<uint32_t>(wall_now_ns % 1'000'000'000LL));
            return t;
        }

        if (!offset_ns_.has_value()) {
            offset_ns_ = wall_now_ns - sim_ns;
        }

        int64_t out_ns = std::max<int64_t>(0, sim_ns + *offset_ns_);
        t.sec(static_cast<int32_t>(out_ns / 1'000'000'000LL));
        t.nanosec(static_cast<uint32_t>(out_ns % 1'000'000'000LL));
        return t;
    }

    void Reset() noexcept {
        offset_ns_.reset();
    }
};

struct AutowareCommandInput {
    bool has_control = false;
    int64_t last_control_rx_ns = -1;
    double steering_tire_angle = 0.0;
    double steering_tire_rotation_rate = 0.0;
    double velocity = 0.0;
    double acceleration = 0.0;

    bool has_actuation = false;
    double accel_pedal = 0.0;
    double brake_pedal = 0.0;
    double steer_cmd_raw = 0.0;

    uint8_t aw_gear_cmd = 0;
    uint8_t turn_indicators_cmd = 1; // DISABLE
    uint8_t hazard_lights_cmd = 1;   // DISABLE
    bool emergency = false;
    bool engaged = true;
};

struct AutowareStatusOutput {
    autoware_vehicle_msgs::msg::VelocityReport velocity_report;
    autoware_vehicle_msgs::msg::SteeringReport steering_report;
    autoware_vehicle_msgs::msg::GearReport gear_report;
    autoware_vehicle_msgs::msg::ControlModeReport control_mode_report;
    autoware_vehicle_msgs::msg::TurnIndicatorsReport turn_indicators_report;
    autoware_vehicle_msgs::msg::HazardLightsReport hazard_lights_report;
    tier4_vehicle_msgs::msg::ActuationStatusStamped actuation_status;
};

inline std::optional<CanonicalGear> MapAutowareGearToCanonical(uint8_t aw_gear) noexcept {
    if (aw_gear == 0) { // NONE
        return std::nullopt;
    }
    if (aw_gear == 1) { // NEUTRAL
        return CanonicalGear::kNeutral;
    }
    if ((aw_gear >= 2 && aw_gear <= 19) || aw_gear == 23 || aw_gear == 24) { // DRIVE, DRIVE_2..18, LOW, LOW_2
        return CanonicalGear::kDrive;
    }
    if (aw_gear == 20 || aw_gear == 21) { // REVERSE, REVERSE_2
        return CanonicalGear::kReverse;
    }
    if (aw_gear == 22) { // PARK
        return CanonicalGear::kPark;
    }
    return std::nullopt;
}

inline uint8_t MapCanonicalGearToAutowareReport(uint8_t canonical_gear) noexcept {
    switch (canonical_gear) {
        case static_cast<uint8_t>(CanonicalGear::kPark):
            return 22; // PARK
        case static_cast<uint8_t>(CanonicalGear::kReverse):
            return 20; // REVERSE
        case static_cast<uint8_t>(CanonicalGear::kNeutral):
            return 1;  // NEUTRAL
        case static_cast<uint8_t>(CanonicalGear::kDrive):
            return 2;  // DRIVE
        default:
            return 0;  // NONE
    }
}

inline void QuaternionToRpy(double qx, double qy, double qz, double qw,
                            double& roll, double& pitch, double& yaw) noexcept {
    double norm_sq = qx * qx + qy * qy + qz * qz + qw * qw;
    if (norm_sq < 1e-12) {
        roll = 0.0;
        pitch = 0.0;
        yaw = 0.0;
        return;
    }
    double inv_norm = 1.0 / std::sqrt(norm_sq);
    double x = qx * inv_norm;
    double y = qy * inv_norm;
    double z = qz * inv_norm;
    double w = qw * inv_norm;

    // roll (x-axis rotation)
    double sinr_cosp = 2.0 * (w * x + y * z);
    double cosr_cosp = 1.0 - 2.0 * (x * x + y * y);
    roll = std::atan2(sinr_cosp, cosr_cosp);

    // pitch (y-axis rotation)
    double sinp = 2.0 * (w * y - z * x);
    if (std::abs(sinp) >= 1.0) {
        pitch = std::copysign(M_PI / 2.0, sinp);
    } else {
        pitch = std::asin(sinp);
    }

    // yaw (z-axis rotation)
    double siny_cosp = 2.0 * (w * z + x * y);
    double cosy_cosp = 1.0 - 2.0 * (y * y + z * z);
    yaw = std::atan2(siny_cosp, cosy_cosp);
}

inline AutowareStatusOutput BuildAutowareStatusReports(
    const EgoStateSample& ego,
    uint8_t current_canonical_gear,
    uint8_t current_turn_signal,
    uint8_t current_hazard_signal,
    bool engaged,
    double last_accel_status,
    double last_brake_status,
    double last_steer_status,
    StampAnchor& anchor,
    int64_t wall_now_ns,
    const std::string& frame_id = "base_link") {

    AutowareStatusOutput out;
    builtin_interfaces::msg::Time stamp = anchor.Resolve(ego.stamp_ns, wall_now_ns);

    out.velocity_report.header().stamp(stamp);
    out.velocity_report.header().frame_id(frame_id);
    out.velocity_report.longitudinal_velocity(static_cast<float>(ego.vx));
    out.velocity_report.lateral_velocity(static_cast<float>(ego.vy));
    out.velocity_report.heading_rate(static_cast<float>(ego.yaw_rate));

    out.steering_report.stamp(stamp);
    out.steering_report.steering_tire_angle(static_cast<float>(ego.steering_angle));

    out.gear_report.stamp(stamp);
    out.gear_report.report(MapCanonicalGearToAutowareReport(current_canonical_gear));

    out.control_mode_report.stamp(stamp);
    out.control_mode_report.mode(engaged ? 1 /* AUTONOMOUS */ : 4 /* MANUAL */);

    out.turn_indicators_report.stamp(stamp);
    uint8_t turn_rep = (current_turn_signal >= 1 && current_turn_signal <= 3) ? current_turn_signal : 1;
    out.turn_indicators_report.report(turn_rep);

    out.hazard_lights_report.stamp(stamp);
    uint8_t hazard_rep = (current_hazard_signal == 2) ? 2 : 1;
    out.hazard_lights_report.report(hazard_rep);

    out.actuation_status.header().stamp(stamp);
    out.actuation_status.header().frame_id(frame_id);
    out.actuation_status.status().accel_status(last_accel_status);
    out.actuation_status.status().brake_status(last_brake_status);
    out.actuation_status.status().steer_status(last_steer_status);

    return out;
}

} // namespace sils::autoware
