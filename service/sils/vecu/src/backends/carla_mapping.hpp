#pragma once

#include <cstdint>
#include <string>
#include <cmath>
#include <algorithm>

#include "plant_backend.hpp"
#include "vehicle_wire.hpp"
#include "autoware_mapping.hpp"
#include "carla_msgs/msg/CarlaEgoVehicleControl.hpp"
#include "carla_msgs/msg/CarlaEgoVehicleStatus.hpp"

namespace sils::backends {

struct CarlaConfig {
    std::string role_name = "ego_vehicle";
    std::string cmd_topic = "";    // 비어 있으면 "rt/carla/" + role_name + "/vehicle_control_cmd"
    std::string status_topic = ""; // 비어 있으면 "rt/carla/" + role_name + "/vehicle_status"
    double max_steer_deg = 70.0;   // autoware_carla_interface 기본 최대 조향각
    double max_steer_ratio = 1.0;
};

inline carla_msgs::msg::CarlaEgoVehicleControl ToCarlaControl(
    const VehicleActuationCommand& cmd,
    const CarlaConfig& cfg) noexcept {

    carla_msgs::msg::CarlaEgoVehicleControl out;
    out.header().stamp().sec(static_cast<int32_t>(cmd.stamp_ns / 1'000'000'000LL));
    out.header().stamp().nanosec(static_cast<uint32_t>(cmd.stamp_ns % 1'000'000'000LL));
    out.header().frame_id("base_link");

    double max_steer_rad = std::max(1e-6, cfg.max_steer_deg * (M_PI / 180.0));
    // CARLA는 우회전이 +, Autoware는 좌회전이 +이므로 조향 명령 부호 반전 (-)
    double normalized_steer = -(cmd.steering_tire_angle / max_steer_rad) * cfg.max_steer_ratio;
    out.steer(static_cast<float>(std::clamp(normalized_steer, -1.0, 1.0)));

    out.throttle(static_cast<float>(std::clamp(cmd.accel_pedal, 0.0, 1.0)));
    out.brake(static_cast<float>(std::clamp(cmd.brake_pedal, 0.0, 1.0)));
    out.reverse(cmd.gear == 1 /* kReverse */);
    out.hand_brake(cmd.gear == 0 /* kPark */ || cmd.emergency);
    out.gear(cmd.gear == 1 ? -1 : (cmd.gear == 3 ? 1 : 0));
    out.manual_gear_shift(false);

    return out;
}

inline EgoStateSample FromCarlaStatus(
    const carla_msgs::msg::CarlaEgoVehicleStatus& msg,
    const CarlaConfig& cfg,
    uint64_t seq) noexcept {

    EgoStateSample sample{};
    sample.seq = seq;
    sample.stamp_ns = static_cast<int64_t>(msg.header().stamp().sec()) * 1'000'000'000LL +
                      msg.header().stamp().nanosec();

    autoware::QuaternionToRpy(
        msg.orientation().x(), msg.orientation().y(), msg.orientation().z(), msg.orientation().w(),
        sample.roll, sample.pitch, sample.yaw);

    double sign = msg.control().reverse() ? -1.0 : 1.0;
    sample.vx = static_cast<double>(msg.velocity()) * sign;

    sample.ax = msg.acceleration().linear().x();
    sample.ay = msg.acceleration().linear().y();
    sample.az = msg.acceleration().linear().z();
    sample.yaw_rate = msg.acceleration().angular().z();

    // 조향각 부호 반전 (-) 및 라디안 복원
    double max_steer_rad = std::max(1e-6, cfg.max_steer_deg * (M_PI / 180.0));
    sample.steering_angle = -static_cast<double>(msg.control().steer()) * max_steer_rad;

    sample.gear = msg.control().hand_brake() ? 0 : (msg.control().reverse() ? 1 : 3);

    return sample;
}

} // namespace sils::backends
