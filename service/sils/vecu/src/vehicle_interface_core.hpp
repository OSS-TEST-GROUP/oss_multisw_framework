#pragma once

#include <cstdint>
#include <cmath>
#include <algorithm>

#include "autoware_mapping.hpp"
#include "plant_backend.hpp"
#include "vehicle_wire.hpp"

namespace sils {

struct VehicleInterfaceConfig {
    double steer_limit_rad = 0.6;
    double max_steer_rate_rad_s = 1.5;
    double min_accel_mps2 = -5.0;
    double max_accel_mps2 = 3.0;
    double safe_decel_mps2 = 3.0;
    double emergency_decel_mps2 = 5.0;
    int64_t command_timeout_ns = 200'000'000LL; // 200ms
    double gear_shift_velocity_threshold_mps = 0.1;
    double max_throttle_pedal = 0.4;
    double max_brake_pedal = 0.8;
};

struct CoreStepResult {
    VehicleActuationCommand actuation;
    bool watchdog_triggered = false;
    bool emergency_triggered = false;
    bool gear_interlock_blocked = false;
};

class VehicleInterfaceCore {
public:
    explicit VehicleInterfaceCore(VehicleInterfaceConfig cfg = {})
        : cfg_(cfg) {}

    void UpdateEgoState(const EgoStateSample& ego) noexcept {
        latest_ego_ = ego;
        has_ego_ = true;
    }

    CoreStepResult Step(
        int64_t now_ns,
        int64_t dt_ns,
        const autoware::AutowareCommandInput& in) noexcept {

        CoreStepResult result;

        // Step 1: 등화 상태 갱신
        if (in.turn_indicators_cmd >= 1 && in.turn_indicators_cmd <= 3) {
            current_turn_signal_ = in.turn_indicators_cmd;
        }
        if (in.hazard_lights_cmd == 1 || in.hazard_lights_cmd == 2) {
            current_hazard_signal_ = in.hazard_lights_cmd;
        }

        // Step 2: 기어 인터록 상태 머신
        auto mapped_gear = autoware::MapAutowareGearToCanonical(in.aw_gear_cmd);
        if (mapped_gear.has_value()) {
            uint8_t req_g = static_cast<uint8_t>(*mapped_gear);
            if (req_g != current_gear_) {
                bool is_moving = has_ego_ && (std::abs(latest_ego_.vx) > cfg_.gear_shift_velocity_threshold_mps);
                bool d_to_r_or_p = (current_gear_ == 3 && (req_g == 1 || req_g == 0));
                bool r_to_d_or_p = (current_gear_ == 1 && (req_g == 3 || req_g == 0));

                if (is_moving && (d_to_r_or_p || r_to_d_or_p)) {
                    result.gear_interlock_blocked = true;
                } else {
                    current_gear_ = req_g;
                }
            }
        }

        // Step 3: 워치독 타임아웃 및 비상정지 판정
        bool timed_out = !in.has_control || (cfg_.command_timeout_ns > 0 &&
                                             in.last_control_rx_ns >= 0 &&
                                             (now_ns - in.last_control_rx_ns) > cfg_.command_timeout_ns);

        double target_accel = 0.0;
        double target_vel = 0.0;
        double target_steer = 0.0;

        if (in.emergency) {
            result.emergency_triggered = true;
            target_accel = -std::abs(cfg_.emergency_decel_mps2);
            target_vel = 0.0;
            target_steer = prev_steer_angle_;
        } else if (timed_out || !in.engaged) {
            result.watchdog_triggered = timed_out;
            target_accel = -std::abs(cfg_.safe_decel_mps2);
            target_vel = 0.0;
            target_steer = 0.0;
        } else {
            target_accel = in.acceleration;
            target_vel = in.velocity;
            target_steer = in.steering_tire_angle;
        }

        // NaN / Inf 방어
        if (std::isnan(target_accel) || std::isinf(target_accel)) {
            target_accel = -std::abs(cfg_.safe_decel_mps2);
        }
        if (std::isnan(target_vel) || std::isinf(target_vel)) {
            target_vel = 0.0;
        }
        if (std::isnan(target_steer) || std::isinf(target_steer)) {
            target_steer = 0.0;
        }

        // Step 4: 물리 한계 클램프 및 조향 각속도 제한
        target_steer = std::clamp(target_steer, -cfg_.steer_limit_rad, cfg_.steer_limit_rad);
        if (has_prev_steer_ && cfg_.max_steer_rate_rad_s > 0.0 && dt_ns > 0) {
            double dt_s = static_cast<double>(dt_ns) * 1e-9;
            double max_delta = cfg_.max_steer_rate_rad_s * dt_s;
            target_steer = std::clamp(target_steer, prev_steer_angle_ - max_delta, prev_steer_angle_ + max_delta);
        }
        prev_steer_angle_ = target_steer;
        has_prev_steer_ = true;

        target_accel = std::clamp(target_accel, cfg_.min_accel_mps2, cfg_.max_accel_mps2);

        // Step 5: 페달 답력 산출 및 VehicleActuationCommand 조립
        double accel_pedal = 0.0;
        double brake_pedal = 0.0;
        bool has_direct_pedals = false;

        if (!result.emergency_triggered && !result.watchdog_triggered && in.engaged && in.has_actuation) {
            double raw_accel = (std::isnan(in.accel_pedal) || std::isinf(in.accel_pedal)) ? 0.0 : in.accel_pedal;
            double raw_brake = (std::isnan(in.brake_pedal) || std::isinf(in.brake_pedal)) ? 0.0 : in.brake_pedal;
            accel_pedal = std::clamp(raw_accel, 0.0, 1.0);
            brake_pedal = std::clamp(raw_brake, 0.0, 1.0);
            has_direct_pedals = true;
        } else {
            if (target_accel >= 0.0) {
                double scale = (cfg_.max_accel_mps2 > 0.01) ? cfg_.max_accel_mps2 : 1.0;
                accel_pedal = std::clamp((target_accel / scale) * cfg_.max_throttle_pedal, 0.0, 1.0);
                brake_pedal = 0.0;
            } else {
                accel_pedal = 0.0;
                double scale = (std::abs(cfg_.min_accel_mps2) > 0.01) ? std::abs(cfg_.min_accel_mps2) : 1.0;
                brake_pedal = std::clamp((std::abs(target_accel) / scale) * cfg_.max_brake_pedal, 0.0, 1.0);
            }
        }

        result.actuation.seq = ++seq_;
        result.actuation.stamp_ns = now_ns;
        result.actuation.steering_tire_angle = target_steer;
        result.actuation.steering_tire_rotation_rate = in.steering_tire_rotation_rate;
        result.actuation.velocity = target_vel;
        result.actuation.acceleration = target_accel;
        result.actuation.accel_pedal = accel_pedal;
        result.actuation.brake_pedal = brake_pedal;
        result.actuation.has_direct_pedals = has_direct_pedals;
        result.actuation.gear = current_gear_;
        result.actuation.turn_signal = current_turn_signal_;
        result.actuation.hazard_signal = current_hazard_signal_;
        result.actuation.emergency = in.emergency;

        return result;
    }

    uint8_t current_gear() const noexcept { return current_gear_; }
    uint8_t current_turn_signal() const noexcept { return current_turn_signal_; }
    uint8_t current_hazard_signal() const noexcept { return current_hazard_signal_; }
    double prev_steer_angle() const noexcept { return prev_steer_angle_; }

private:
    VehicleInterfaceConfig cfg_;
    uint64_t seq_ = 0;
    uint8_t current_gear_ = 3;         // kDrive
    uint8_t current_turn_signal_ = 1;   // DISABLE
    uint8_t current_hazard_signal_ = 1; // DISABLE
    double prev_steer_angle_ = 0.0;
    bool has_prev_steer_ = true; // 차량 초기 기동 시 0.0 rad에서 시작
    EgoStateSample latest_ego_{};
    bool has_ego_ = false;
};

} // namespace sils
