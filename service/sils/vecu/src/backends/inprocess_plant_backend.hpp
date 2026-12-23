#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <cmath>
#include <algorithm>

#include "plant_backend.hpp"
#include "vehicle_wire.hpp"

namespace sils::backends {

class InProcessPlantBackend : public IPlantBackend {
public:
    explicit InProcessPlantBackend(double wheelbase = 2.7)
        : wheelbase_(wheelbase) {}

    const char* name() const override { return "inprocess"; }

    bool Initialize(std::string& /*error*/) override {
        state_.seq = 0;
        state_.stamp_ns = 0;
        state_.px = 0.0;
        state_.py = 0.0;
        state_.pz = 0.0;
        state_.yaw = 0.0;
        state_.vx = 0.0;
        state_.vy = 0.0;
        state_.vz = 0.0;
        state_.ax = 0.0;
        state_.yaw_rate = 0.0;
        state_.steering_angle = 0.0;
        state_.gear = 3; // Drive

        last_cmd_.acceleration = 0.0;
        last_cmd_.steering_tire_angle = 0.0;
        last_cmd_.gear = 3;
        sim_time_ns_ = 0;

        return true;
    }

    bool SendActuation(const VehicleActuationCommand& cmd) override {
        last_cmd_ = cmd;
        return true;
    }

    std::vector<EgoStateSample> PollStates(int64_t dt_ns) override {
        if (dt_ns <= 0) dt_ns = 10'000'000LL; // 10ms fallback
        double dt_s = static_cast<double>(dt_ns) * 1e-9;
        sim_time_ns_ += dt_ns;

        double accel = last_cmd_.acceleration;
        double steer = last_cmd_.steering_tire_angle;
        uint8_t gear = last_cmd_.gear;

        // 속도 업데이트
        double vx = state_.vx;
        if (gear == 1 /* kReverse */) {
            vx += accel * dt_s;
            if (vx > 0.0) vx = 0.0; // 후진 기어에서는 전진 불가
        } else if (gear == 0 /* kPark */ || gear == 2 /* kNeutral */) {
            // 중립/파킹 타행 감속
            if (vx > 0.0) vx = std::max(0.0, vx - 1.0 * dt_s);
            else if (vx < 0.0) vx = std::min(0.0, vx + 1.0 * dt_s);
        } else {
            // Drive
            vx += accel * dt_s;
            if (vx < 0.0) vx = 0.0; // 전진 기어에서는 후진 불가
        }

        // 2자유도 자전거 모델 기구학
        double yaw_rate = (vx / std::max(0.1, wheelbase_)) * std::tan(steer);
        double yaw = state_.yaw + yaw_rate * dt_s;

        // yaw 각도 [-pi, pi] 정규화
        while (yaw > M_PI) yaw -= 2.0 * M_PI;
        while (yaw < -M_PI) yaw += 2.0 * M_PI;

        double px = state_.px + vx * std::cos(yaw) * dt_s;
        double py = state_.py + vx * std::sin(yaw) * dt_s;

        state_.seq++;
        state_.stamp_ns = sim_time_ns_;
        state_.px = px;
        state_.py = py;
        state_.pz = 0.0;
        state_.yaw = yaw;
        state_.vx = vx;
        state_.vy = 0.0;
        state_.vz = 0.0;
        state_.ax = accel;
        state_.yaw_rate = yaw_rate;
        state_.steering_angle = steer;
        state_.gear = gear;

        return {state_};
    }

    void Shutdown() override {}

private:
    double wheelbase_ = 2.7;
    int64_t sim_time_ns_ = 0;
    EgoStateSample state_{};
    VehicleActuationCommand last_cmd_{};
};

} // namespace sils::backends
