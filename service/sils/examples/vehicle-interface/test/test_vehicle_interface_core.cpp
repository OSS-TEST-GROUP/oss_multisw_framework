#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>

#include "vehicle_interface_core.hpp"

namespace {

int checks = 0;
int failures = 0;

void Check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) {
        ++failures;
        std::printf("  FAIL: %s\n", what.c_str());
    }
}

void CheckNear(double got, double want, const std::string& what, double eps = 1e-6) {
    Check(std::fabs(got - want) <= eps,
          what + " (got " + std::to_string(got) + ", want " + std::to_string(want) + ")");
}

void TestNormalOperation() {
    sils::VehicleInterfaceConfig cfg;
    sils::VehicleInterfaceCore core(cfg);

    sils::autoware::AutowareCommandInput in;
    in.has_control = true;
    in.last_control_rx_ns = 1'000'000'000LL;
    in.acceleration = 1.5;
    in.velocity = 10.0;
    in.steering_tire_angle = 0.2;
    in.aw_gear_cmd = 2; // DRIVE
    in.engaged = true;

    sils::CoreStepResult res;
    for (int i = 0; i < 15; ++i) {
        int64_t t = 1'000'000'000LL + (i + 1) * 10'000'000LL;
        in.last_control_rx_ns = t;
        res = core.Step(t, 10'000'000LL, in);
    }
    Check(!res.watchdog_triggered, "Normal: No watchdog");
    Check(!res.emergency_triggered, "Normal: No emergency");
    CheckNear(res.actuation.acceleration, 1.5, "Normal: Accel matches");
    CheckNear(res.actuation.velocity, 10.0, "Normal: Velocity matches");
    CheckNear(res.actuation.steering_tire_angle, 0.2, "Normal: Steer reaches target after rate limiting");
    Check(res.actuation.gear == 3 /* kDrive */, "Normal: Gear is DRIVE");
    Check(res.actuation.accel_pedal > 0.0, "Normal: Accel pedal > 0");
    CheckNear(res.actuation.brake_pedal, 0.0, "Normal: Brake pedal == 0");
}

void TestWatchdogTimeoutAndRecovery() {
    sils::VehicleInterfaceConfig cfg;
    cfg.command_timeout_ns = 200'000'000LL; // 200ms
    cfg.safe_decel_mps2 = 3.0;
    sils::VehicleInterfaceCore core(cfg);

    sils::autoware::AutowareCommandInput in;
    in.has_control = true;
    in.last_control_rx_ns = 1'000'000'000LL;
    in.acceleration = 2.0;
    in.steering_tire_angle = 0.3;

    // 100ms 후 -> 정상 동작
    auto res1 = core.Step(1'100'000'000LL, 10'000'000LL, in);
    Check(!res1.watchdog_triggered, "Watchdog: 100ms no timeout");
    CheckNear(res1.actuation.acceleration, 2.0, "Watchdog: Accel active");

    // 250ms 경과 (now = 1.25s) -> 타임아웃 발생 -> Safe Stop (조향은 0으로 rate limit 수렴)
    auto res2 = core.Step(1'250'000'000LL, 10'000'000LL, in);
    Check(res2.watchdog_triggered, "Watchdog: 250ms timeout triggered");
    CheckNear(res2.actuation.acceleration, -3.0, "Watchdog: Safe decel applied");
    CheckNear(res2.actuation.velocity, 0.0, "Watchdog: Target vel is 0");
    Check(res2.actuation.steering_tire_angle < 0.3, "Watchdog: Target steer ramping down towards 0");

    // 명령 재개 (now = 1.26s, rx = 1.26s) -> 즉시 정상 복구
    in.last_control_rx_ns = 1'260'000'000LL;
    in.acceleration = 1.0;
    in.steering_tire_angle = 0.1;
    auto res3 = core.Step(1'260'000'000LL, 10'000'000LL, in);
    Check(!res3.watchdog_triggered, "Watchdog: Recovered after new command");
    CheckNear(res3.actuation.acceleration, 1.0, "Watchdog: Recovered accel matches");
}

void TestEmergencyOverride() {
    sils::VehicleInterfaceConfig default_cfg;
    CheckNear(default_cfg.safe_decel_mps2, 3.0, "DefaultConfig: safe_decel_mps2 == 3.0");
    CheckNear(default_cfg.emergency_decel_mps2, 5.0, "DefaultConfig: emergency_decel_mps2 == 5.0");

    sils::VehicleInterfaceCore core(default_cfg);

    sils::autoware::AutowareCommandInput in;
    in.has_control = true;
    in.last_control_rx_ns = 1'000'000'000LL;
    in.acceleration = 2.0;
    in.engaged = true;
    in.emergency = true;

    auto res = core.Step(1'010'000'000LL, 10'000'000LL, in);
    Check(res.emergency_triggered, "Emergency: Triggered");
    CheckNear(res.actuation.acceleration, -5.0, "Emergency: Emergency decel (-5.0) applied");
    CheckNear(res.actuation.accel_pedal, 0.0, "Emergency: Accel pedal zeroed");
    CheckNear(res.actuation.brake_pedal, 0.8, "Emergency: Brake pedal == 0.8 ((5/5)*0.8)");

    // Compare against non-emergency Watchdog timeout (-3.0 m/s^2, brake_pedal == 0.48)
    sils::VehicleInterfaceCore wd_core(default_cfg);
    sils::autoware::AutowareCommandInput wd_in;
    wd_in.has_control = false;
    wd_in.emergency = false;
    auto wd_res = wd_core.Step(1'010'000'000LL, 10'000'000LL, wd_in);
    Check(wd_res.watchdog_triggered, "Emergency vs Watchdog: Watchdog triggered");
    CheckNear(wd_res.actuation.acceleration, -3.0, "Emergency vs Watchdog: Safe decel (-3.0) applied");
    CheckNear(wd_res.actuation.brake_pedal, 0.48, "Emergency vs Watchdog: Brake pedal == 0.48 ((3/5)*0.8)");

    // Verify configurable emergency_decel_mps2 overrides default (5.0 -> 4.0)
    sils::VehicleInterfaceConfig custom_cfg = default_cfg;
    custom_cfg.emergency_decel_mps2 = 4.0;
    sils::VehicleInterfaceCore custom_core(custom_cfg);
    auto custom_res = custom_core.Step(1'010'000'000LL, 10'000'000LL, in);
    Check(custom_res.emergency_triggered, "CustomEmergency: Triggered");
    CheckNear(custom_res.actuation.acceleration, -4.0, "CustomEmergency: Override decel (-4.0) applied");
    CheckNear(custom_res.actuation.brake_pedal, 0.64, "CustomEmergency: Brake pedal == 0.64 ((4/5)*0.8)");
}

void TestClampingAndRateLimiting() {
    sils::VehicleInterfaceConfig cfg;
    cfg.steer_limit_rad = 0.5;
    cfg.max_steer_rate_rad_s = 1.0; // 1 rad/s
    cfg.min_accel_mps2 = -4.0;
    cfg.max_accel_mps2 = 2.5;
    sils::VehicleInterfaceCore core(cfg);

    sils::autoware::AutowareCommandInput in;
    in.has_control = true;
    in.last_control_rx_ns = 1'000'000'000LL;
    in.acceleration = 10.0;          // 한계 초과
    in.steering_tire_angle = 0.8;    // 한계 초과 (한계: 0.5)

    // 첫 step (dt = 100ms): 최대 조향 변화량 = 1.0 * 0.1 = 0.1 rad
    auto res1 = core.Step(1'000'000'000LL, 100'000'000LL, in);
    CheckNear(res1.actuation.acceleration, 2.5, "Clamp: Accel clamped to max_accel");
    CheckNear(res1.actuation.steering_tire_angle, 0.1, "RateLimit: Steer rate limited to 0.1 rad in 100ms");

    // 다음 500ms 경과: 최대 누적 변화량 = 0.1 + 0.5 = 0.6 -> 한계 0.5에 의해 클램프
    in.last_control_rx_ns = 1'500'000'000LL;
    auto res2 = core.Step(1'500'000'000LL, 500'000'000LL, in);
    CheckNear(res2.actuation.steering_tire_angle, 0.5, "Clamp: Steer clamped to steer_limit");
}

void TestGearInterlock() {
    sils::VehicleInterfaceConfig cfg;
    cfg.gear_shift_velocity_threshold_mps = 0.1;
    sils::VehicleInterfaceCore core(cfg);

    sils::autoware::AutowareCommandInput in;
    in.has_control = true;
    in.last_control_rx_ns = 1'000'000'000LL;
    in.aw_gear_cmd = 2; // DRIVE

    // 주행 상태 피드백 (vx = 5.0 m/s)
    sils::EgoStateSample ego;
    ego.vx = 5.0;
    core.UpdateEgoState(ego);

    core.Step(1'000'000'000LL, 10'000'000LL, in);
    Check(core.current_gear() == 3 /* kDrive */, "Gear: Initial Drive");

    // 주행 중 REVERSE(20) 명령 수신 -> 차단되어야 함
    in.aw_gear_cmd = 20; // REVERSE
    auto res1 = core.Step(1'010'000'000LL, 10'000'000LL, in);
    Check(res1.gear_interlock_blocked, "Interlock: Shift to Reverse blocked while moving");
    Check(core.current_gear() == 3 /* kDrive 유지 */, "Interlock: Stays in Drive");

    // 주행 중 PARK(22) 명령 수신 -> 차단되어야 함
    in.aw_gear_cmd = 22; // PARK
    auto res2 = core.Step(1'020'000'000LL, 10'000'000LL, in);
    Check(res2.gear_interlock_blocked, "Interlock: Shift to Park blocked while moving");
    Check(core.current_gear() == 3 /* kDrive 유지 */, "Interlock: Stays in Drive");

    // 차량 정차 (vx = 0.0 m/s)
    ego.vx = 0.0;
    core.UpdateEgoState(ego);

    // 정차 후 REVERSE 변속 시도 -> 허용되어야 함
    in.aw_gear_cmd = 20; // REVERSE
    auto res3 = core.Step(1'030'000'000LL, 10'000'000LL, in);
    Check(!res3.gear_interlock_blocked, "Interlock: Shift allowed when stopped");
    Check(core.current_gear() == 1 /* kReverse */, "Interlock: Now Reverse");
}

void TestLightsAndSignals() {
    sils::VehicleInterfaceConfig cfg;
    sils::VehicleInterfaceCore core(cfg);

    sils::autoware::AutowareCommandInput in;
    in.has_control = true;
    in.last_control_rx_ns = 1'000'000'000LL;
    in.turn_indicators_cmd = 2; // ENABLE_LEFT
    in.hazard_lights_cmd = 2;   // ENABLE

    auto res = core.Step(1'000'000'000LL, 10'000'000LL, in);
    Check(res.actuation.turn_signal == 2, "Lights: Turn signal is LEFT");
    Check(res.actuation.hazard_signal == 2, "Lights: Hazard signal is ENABLE");
}

void TestDisengagedBlocksDirectPedals() {
    sils::VehicleInterfaceConfig cfg;
    cfg.safe_decel_mps2 = 3.0;
    cfg.min_accel_mps2 = -5.0;
    cfg.max_brake_pedal = 0.8;
    sils::VehicleInterfaceCore core(cfg);

    sils::autoware::AutowareCommandInput in;
    in.has_control = true;
    in.last_control_rx_ns = 1'000'000'000LL;
    in.engaged = false;
    in.has_actuation = true;
    in.accel_pedal = 0.8;
    in.brake_pedal = 0.0;

    // Disengaged 상태에서는 timeout이 아니더라도 직접 페달 통과를 차단하고 Safe-Stop 브레이크 답력을 산출해야 함
    auto res1 = core.Step(1'010'000'000LL, 10'000'000LL, in);
    Check(!res1.watchdog_triggered, "Disengaged: Not watchdog timeout");
    Check(!res1.actuation.has_direct_pedals, "Disengaged: Direct pedals blocked");
    CheckNear(res1.actuation.acceleration, -3.0, "Disengaged: Safe decel applied");
    CheckNear(res1.actuation.accel_pedal, 0.0, "Disengaged: Accel pedal zeroed");
    CheckNear(res1.actuation.brake_pedal, 0.48, "Disengaged: Safe-Stop brake pedal computed ((3/5)*0.8)");

    // Engaged + Direct Pedal 입력에서 NaN 페달 방어 확인
    in.engaged = true;
    in.last_control_rx_ns = 1'020'000'000LL;
    in.accel_pedal = std::numeric_limits<double>::quiet_NaN();
    in.brake_pedal = 0.25;
    auto res2 = core.Step(1'020'000'000LL, 10'000'000LL, in);
    Check(res2.actuation.has_direct_pedals, "DirectPedal: Engaged passes direct pedals");
    CheckNear(res2.actuation.accel_pedal, 0.0, "DirectPedal: NaN accel_pedal sanitized to 0.0");
    CheckNear(res2.actuation.brake_pedal, 0.25, "DirectPedal: Finite brake_pedal preserved");
}

} // namespace

int main() {
    std::printf("Running test_vehicle_interface_core...\n");
    TestNormalOperation();
    TestWatchdogTimeoutAndRecovery();
    TestEmergencyOverride();
    TestClampingAndRateLimiting();
    TestGearInterlock();
    TestLightsAndSignals();
    TestDisengagedBlocksDirectPedals();

    std::printf("Total checks: %d, Failures: %d\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
