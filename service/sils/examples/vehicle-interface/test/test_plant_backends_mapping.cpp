#include <cassert>
#include <cmath>
#include <cstdio>
#include <string>

#include "autoware_mapping.hpp"
#include "backends/morai_mapping.hpp"
#include "backends/carla_mapping.hpp"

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

void CheckNear(double got, double want, const std::string& what, double eps = 1e-4) {
    Check(std::fabs(got - want) <= eps,
          what + " (got " + std::to_string(got) + ", want " + std::to_string(want) + ")");
}

void TestMoraiMapping() {
    sils::backends::MoraiConfig cfg;
    cfg.longl_cmd_type = 2; // Velocity mode [km/h]
    cfg.normalize_steer = true;
    cfg.max_steer_deg = 36.25;

    sils::VehicleActuationCommand cmd;
    cmd.seq = 10;
    cmd.stamp_ns = 5'000'000'000LL;
    cmd.velocity = 10.0; // 10 m/s
    cmd.acceleration = 1.2;
    double max_steer_rad = 36.25 * (M_PI / 180.0);
    cmd.steering_tire_angle = max_steer_rad; // 최대 조향 입력
    cmd.accel_pedal = 0.5;
    cmd.brake_pedal = 0.0;
    cmd.gear = 3; // kDrive
    cmd.turn_signal = 2; // LEFT
    cmd.hazard_signal = 1;

    // ToMoraiCtrlCmd 검증
    auto ctrl_cmd = sils::backends::ToMoraiCtrlCmd(cmd, cfg);
    Check(ctrl_cmd.longl_cmd_type() == 2, "MORAI: CmdType == 2");
    CheckNear(ctrl_cmd.velocity(), 36.0, "MORAI: 10 m/s -> 36 km/h");
    CheckNear(ctrl_cmd.front_steer(), 1.0, "MORAI: Steer normalized to +1.0");

    // ToMoraiLamps 검증
    auto lamps = sils::backends::ToMoraiLamps(cmd);
    Check(lamps.turn_signal() == 1, "MORAI: Left turn signal -> 1");
    Check(lamps.emergency_signal() == 0, "MORAI: Emergency signal -> 0");

    // ToMoraiEventInfo 검증
    auto event_info = sils::backends::ToMoraiEventInfo(cmd);
    Check(event_info.gear() == 4, "MORAI: Drive gear -> 4");

    // FromMoraiEgoStatus 검증
    morai_msgs::msg::EgoVehicleStatus status_msg;
    status_msg.header().stamp().sec(5);
    status_msg.header().stamp().nanosec(0);
    status_msg.heading(90.0); // 90 deg = pi/2 rad
    status_msg.front_steer(18.0); // 18 deg = pi/10 rad
    status_msg.velocity().x(20.0);
    status_msg.velocity().y(0.0);
    status_msg.velocity().z(0.0);
    status_msg.angular_velocity().z(45.0); // 45 deg/s = pi/4 rad/s
    status_msg.position().x(100.0);
    status_msg.position().y(200.0);

    auto ego = sils::backends::FromMoraiEgoStatus(status_msg, cfg, 1);
    CheckNear(ego.yaw, M_PI / 2.0, "MORAI Ego: 90 deg -> pi/2 rad");
    CheckNear(ego.steering_angle, 18.0 * (M_PI / 180.0), "MORAI Ego: 18 deg steer -> rad");
    CheckNear(ego.yaw_rate, 45.0 * (M_PI / 180.0), "MORAI Ego: 45 deg/s yaw_rate -> rad/s");
    CheckNear(ego.vx, 20.0, "MORAI Ego: Velocity x matches");
}

void TestCarlaMapping() {
    sils::backends::CarlaConfig cfg;
    cfg.max_steer_deg = 70.0;
    double max_steer_rad = 70.0 * (M_PI / 180.0);

    sils::VehicleActuationCommand cmd;
    cmd.stamp_ns = 2'000'000'000LL;
    cmd.steering_tire_angle = 0.5 * max_steer_rad; // 좌회전 절반
    cmd.accel_pedal = 0.4;
    cmd.brake_pedal = 0.0;
    cmd.gear = 1; // kReverse

    // ToCarlaControl 검증: 조향 부호 반전 (-) 확인
    auto carla_cmd = sils::backends::ToCarlaControl(cmd, cfg);
    CheckNear(carla_cmd.steer(), -0.5f, "CARLA: Steer sign inverted (-0.5)");
    CheckNear(carla_cmd.throttle(), 0.4f, "CARLA: Throttle matches");
    Check(carla_cmd.reverse(), "CARLA: Reverse flag true");

    // FromCarlaStatus 검증: 조향 상태 부호 반전 (-) 및 라디안 복원 확인
    carla_msgs::msg::CarlaEgoVehicleStatus carla_status;
    carla_status.header().stamp().sec(2);
    carla_status.control().steer(-0.5f);
    carla_status.velocity(15.0f);
    // quaternion yaw = 0 (identity)
    carla_status.orientation().w(1.0);

    auto ego = sils::backends::FromCarlaStatus(carla_status, cfg, 1);
    CheckNear(ego.steering_angle, 0.5 * max_steer_rad, "CARLA Ego: -0.5 steer restored to +half max_steer_rad");
    CheckNear(ego.vx, 15.0, "CARLA Ego: Velocity matches");
}

void TestAutowareMappingAndStampAnchor() {
    using namespace sils::autoware;

    // Gear 매핑 검증
    Check(MapAutowareGearToCanonical(0) == std::nullopt, "AW Gear: NONE -> nullopt");
    Check(*MapAutowareGearToCanonical(1) == CanonicalGear::kNeutral, "AW Gear: NEUTRAL -> kNeutral");
    Check(*MapAutowareGearToCanonical(2) == CanonicalGear::kDrive, "AW Gear: DRIVE -> kDrive");
    Check(*MapAutowareGearToCanonical(20) == CanonicalGear::kReverse, "AW Gear: REVERSE -> kReverse");
    Check(*MapAutowareGearToCanonical(22) == CanonicalGear::kPark, "AW Gear: PARK -> kPark");

    Check(MapCanonicalGearToAutowareReport(static_cast<uint8_t>(CanonicalGear::kPark)) == 22, "AW Report: Park -> 22");
    Check(MapCanonicalGearToAutowareReport(static_cast<uint8_t>(CanonicalGear::kReverse)) == 20, "AW Report: Reverse -> 20");
    Check(MapCanonicalGearToAutowareReport(static_cast<uint8_t>(CanonicalGear::kNeutral)) == 1, "AW Report: Neutral -> 1");
    Check(MapCanonicalGearToAutowareReport(static_cast<uint8_t>(CanonicalGear::kDrive)) == 2, "AW Report: Drive -> 2");

    // StampAnchor 검증
    StampAnchor anchor;
    int64_t wall_base = 1'700'000'000'000'000'000LL; // Epoch now
    // sim_time = 100ms
    auto t1 = anchor.Resolve(100'000'000LL, wall_base);
    int64_t expected_t1_ns = wall_base; // sim_ns + (wall_base - 100ms) = wall_base
    int64_t got_t1_ns = static_cast<int64_t>(t1.sec()) * 1'000'000'000LL + t1.nanosec();
    Check(got_t1_ns == expected_t1_ns, "StampAnchor: Anchor latched offset");

    // sim_time = 200ms -> wall_base + 100ms
    auto t2 = anchor.Resolve(200'000'000LL, wall_base + 100'000'000LL);
    int64_t got_t2_ns = static_cast<int64_t>(t2.sec()) * 1'000'000'000LL + t2.nanosec();
    Check(got_t2_ns == expected_t1_ns + 100'000'000LL, "StampAnchor: Monotonic increment with sim time");

    // BuildAutowareStatusReports 검증
    sils::EgoStateSample ego;
    ego.stamp_ns = 500'000'000LL;
    ego.vx = 8.5;
    ego.vy = -0.1;
    ego.yaw_rate = 0.05;
    ego.steering_angle = 0.15;

    auto reports = BuildAutowareStatusReports(
        ego, 3 /* kDrive */, 2 /* LEFT */, 1 /* HAZARD_DIS */, true,
        0.3, 0.0, 0.15, anchor, wall_base);

    CheckNear(reports.velocity_report.longitudinal_velocity(), 8.5f, "AW Report: Velocity matches");
    CheckNear(reports.steering_report.steering_tire_angle(), 0.15f, "AW Report: Steering matches");
    Check(reports.gear_report.report() == 2 /* DRIVE */, "AW Report: Gear is DRIVE");
    Check(reports.control_mode_report.mode() == 1 /* AUTONOMOUS */, "AW Report: Mode is AUTONOMOUS");
    Check(reports.turn_indicators_report.report() == 2 /* LEFT */, "AW Report: Turn is LEFT");
    Check(reports.hazard_lights_report.report() == 1 /* DISABLE */, "AW Report: Hazard is DISABLE");
    CheckNear(reports.actuation_status.status().accel_status(), 0.3, "AW Report: Accel status matches");
}

} // namespace

int main() {
    std::printf("Running test_plant_backends_mapping...\n");
    TestMoraiMapping();
    TestCarlaMapping();
    TestAutowareMappingAndStampAnchor();

    std::printf("Total checks: %d, Failures: %d\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
