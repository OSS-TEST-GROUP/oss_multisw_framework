#pragma once

#include <cstdint>
#include <string>
#include <cmath>
#include <algorithm>

#include "plant_backend.hpp"
#include "vehicle_wire.hpp"
#include "morai_msgs/msg/CtrlCmd.hpp"
#include "morai_msgs/msg/EgoVehicleStatus.hpp"
#include "morai_msgs/msg/Lamps.hpp"
#include "morai_msgs/msg/EventInfo.hpp"

namespace sils::backends {

struct MoraiConfig {
    std::string msg_pkg_name = "morai_msgs";
    std::string cmd_topic = "rt/ctrl_cmd";
    std::string ego_topic = "rt/Ego_topic";
    std::string lamps_topic = "rt/lamps";
    std::string event_topic = "rt/Service_MoraiEventCmd";
    int32_t longl_cmd_type = 3; // 1: Pedal, 2: Velocity [km/h], 3: Acceleration [m/s^2]
    bool normalize_steer = false;
    double max_steer_deg = 36.25;
    bool ego_velocity_in_kmh = false;
};

inline double SafeFinite(double val, double fallback = 0.0) noexcept {
    return (std::isnan(val) || std::isinf(val)) ? fallback : val;
}

inline morai_msgs::msg::CtrlCmd ToMoraiCtrlCmd(
    const VehicleActuationCommand& cmd,
    const MoraiConfig& cfg) noexcept {

    morai_msgs::msg::CtrlCmd out;
    out.header().stamp().sec(static_cast<int32_t>(cmd.stamp_ns / 1'000'000'000LL));
    out.header().stamp().nanosec(static_cast<uint32_t>(cmd.stamp_ns % 1'000'000'000LL));
    out.header().frame_id("base_link");

    out.longl_cmd_type(cfg.longl_cmd_type);
    out.accel(std::clamp(cmd.accel_pedal, 0.0, 1.0));
    out.brake(std::clamp(cmd.brake_pedal, 0.0, 1.0));

    if (cfg.normalize_steer) {
        double max_rad = std::max(1e-6, cfg.max_steer_deg * (M_PI / 180.0));
        out.front_steer(std::clamp(cmd.steering_tire_angle / max_rad, -1.0, 1.0));
    } else {
        out.front_steer(cmd.steering_tire_angle);
    }
    out.rear_steer(0.0);

    out.velocity(cmd.velocity * 3.6); // m/s -> km/h
    out.acceleration(cmd.acceleration);

    return out;
}

inline morai_msgs::msg::Lamps ToMoraiLamps(
    const VehicleActuationCommand& cmd) noexcept {

    morai_msgs::msg::Lamps out;
    out.header().stamp().sec(static_cast<int32_t>(cmd.stamp_ns / 1'000'000'000LL));
    out.header().stamp().nanosec(static_cast<uint32_t>(cmd.stamp_ns % 1'000'000'000LL));
    out.header().frame_id("base_link");

    int8_t turn = 0;
    if (cmd.turn_signal == 2) { // ENABLE_LEFT
        turn = 1;
    } else if (cmd.turn_signal == 3) { // ENABLE_RIGHT
        turn = 2;
    }
    out.turn_signal(turn);

    int8_t emergency = (cmd.hazard_signal == 2 || cmd.emergency) ? 1 : 0;
    out.emergency_signal(emergency);

    return out;
}

inline morai_msgs::msg::EventInfo ToMoraiEventInfo(
    const VehicleActuationCommand& cmd) noexcept {

    morai_msgs::msg::EventInfo out;
    out.header().stamp().sec(static_cast<int32_t>(cmd.stamp_ns / 1'000'000'000LL));
    out.header().stamp().nanosec(static_cast<uint32_t>(cmd.stamp_ns % 1'000'000'000LL));
    out.header().frame_id("base_link");

    out.option(2 | 4); // apply gear and lamps
    out.ctrl_mode(3);  // Automode

    int32_t morai_gear = 4; // Drive default
    switch (cmd.gear) {
        case 0: morai_gear = 1; break; // Park
        case 1: morai_gear = 2; break; // Reverse
        case 2: morai_gear = 3; break; // Neutral
        case 3: morai_gear = 4; break; // Drive
        default: morai_gear = 4; break;
    }
    out.gear(morai_gear);
    out.lamps_(ToMoraiLamps(cmd));
    out.set_pause(false);

    return out;
}

inline EgoStateSample FromMoraiEgoStatus(
    const morai_msgs::msg::EgoVehicleStatus& msg,
    const MoraiConfig& cfg,
    uint64_t seq) noexcept {

    EgoStateSample sample{};
    constexpr double kDegToRad = M_PI / 180.0;
    double vel_scale = cfg.ego_velocity_in_kmh ? (1.0 / 3.6) : 1.0;

    sample.seq = seq;
    sample.stamp_ns = static_cast<int64_t>(msg.header().stamp().sec()) * 1'000'000'000LL +
                      msg.header().stamp().nanosec();

    sample.px = SafeFinite(msg.position().x());
    sample.py = SafeFinite(msg.position().y());
    sample.pz = SafeFinite(msg.position().z());

    sample.yaw = SafeFinite(msg.heading()) * kDegToRad;

    sample.vx = SafeFinite(msg.velocity().x()) * vel_scale;
    sample.vy = SafeFinite(msg.velocity().y()) * vel_scale;
    sample.vz = SafeFinite(msg.velocity().z()) * vel_scale;

    sample.yaw_rate = SafeFinite(msg.angular_velocity().z()) * kDegToRad;

    sample.ax = SafeFinite(msg.acceleration().x());
    sample.ay = SafeFinite(msg.acceleration().y());
    sample.az = SafeFinite(msg.acceleration().z());

    sample.steering_angle = SafeFinite(msg.front_steer()) * kDegToRad;

    return sample;
}

} // namespace sils::backends
