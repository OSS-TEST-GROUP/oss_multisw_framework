#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <memory>

#include "vehicle_wire.hpp"

namespace sils {

struct VehicleActuationCommand {
    uint64_t seq = 0;
    int64_t stamp_ns = 0;
    double steering_tire_angle = 0.0;         // [rad], 전륜 조향각 (+: 좌회전, 오른손 좌표계)
    double steering_tire_rotation_rate = 0.0; // [rad/s]
    double velocity = 0.0;                    // [m/s], 목표 종방향 속도
    double acceleration = 0.0;                // [m/s^2], 목표 종방향 가감속도
    double accel_pedal = 0.0;                 // [0.0 ~ 1.0], 가속 페달 답력
    double brake_pedal = 0.0;                 // [0.0 ~ 1.0], 브레이크 페달 답력
    bool has_direct_pedals = false;           // ActuationCommandStamped 직접 수신 여부
    uint8_t gear = 3;                         // CanonicalGear: 0=P, 1=R, 2=N, 3=D
    uint8_t turn_signal = 1;                  // 1=DISABLE, 2=LEFT, 3=RIGHT
    uint8_t hazard_signal = 1;                // 1=DISABLE, 2=ENABLE
    bool emergency = false;                   // 비상 정지 활성 여부
};

class IPlantBackend {
public:
    virtual ~IPlantBackend() = default;
    virtual bool Initialize(std::string& error) = 0;
    virtual bool SendActuation(const VehicleActuationCommand& cmd) = 0;
    virtual std::vector<EgoStateSample> PollStates(int64_t dt_ns) = 0;
    virtual void Shutdown() = 0;
    virtual const char* name() const = 0;
};

} // namespace sils
