#pragma once

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include "clock_source.hpp"
#include "config.hpp"
#include "autoware_fastdds_port.hpp"
#include "vehicle_interface_core.hpp"
#include "plant_backend_factory.hpp"
#include "vehicle_input_fault.hpp"

namespace sils {

inline std::atomic<bool> g_vi_stop{false};
inline void OnViSignal(int /*signum*/) { g_vi_stop.store(true); }

inline long long ViWallMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

inline void ViTrace(const std::string& run_id, const std::string& instance_id,
                    const std::string& event, const std::string& extra = "") {
    std::lock_guard<std::mutex> lk(TraceMutex());
    std::cout << "{\"run_id\":\"" << run_id << "\",\"instance_id\":\"" << instance_id
              << "\",\"event\":\"" << event << "\",\"wall_time_ms\":" << ViWallMs()
              << (extra.empty() ? "" : ("," + extra)) << "}" << std::endl;
}

inline int RunVehicleInterfaceVecu(int /*argc*/ = 0, char** /*argv*/ = nullptr) {
    std::signal(SIGINT, OnViSignal);
    std::signal(SIGTERM, OnViSignal);

    const VecuConfig cfg = ConfigFromEnv();
    const std::string run_id = cfg.run_id;
    const std::string instance_id = cfg.instance_id;

    // 1. Backend 생성
    std::string backend_name = "";
    if (const char* b = std::getenv("SILS_BACKEND")) {
        backend_name = b;
    }
    auto plant = MakePlantBackend(backend_name);
    std::string plant_err;
    if (!plant->Initialize(plant_err)) {
        std::cerr << "vehicle_interface: failed to init plant backend ["
                  << plant->name() << "]: " << plant_err << std::endl;
        return 1;
    }

    // 2. Autoware FastDDS Adapter 생성 (모든 DDS 참가자와 동일한 3단계 우선순위 도메인 ID 해석 사용)
    AutowarePortConfig aw_cfg;
    aw_cfg.domain_id = cfg.domain_id;
    AutowareFastDdsAdapter aw_port(aw_cfg);
    std::string aw_err;
    if (!aw_port.Initialize(aw_err)) {
        std::cerr << "vehicle_interface: failed to init Autoware port: " << aw_err << std::endl;
        plant->Shutdown();
        return 1;
    }

    // 3. Core Engine 생성
    VehicleInterfaceConfig core_cfg;
    core_cfg.steer_limit_rad = GetEnvDoubleOr("SILS_VI_STEER_LIMIT", core_cfg.steer_limit_rad);
    core_cfg.max_steer_rate_rad_s = GetEnvDoubleOr("SILS_VI_MAX_STEER_RATE", core_cfg.max_steer_rate_rad_s);
    core_cfg.min_accel_mps2 = GetEnvDoubleOr("SILS_VI_MIN_ACCEL", core_cfg.min_accel_mps2);
    core_cfg.max_accel_mps2 = GetEnvDoubleOr("SILS_VI_MAX_ACCEL", core_cfg.max_accel_mps2);
    core_cfg.safe_decel_mps2 = GetEnvDoubleOr("SILS_VI_SAFE_DECEL", core_cfg.safe_decel_mps2);
    core_cfg.emergency_decel_mps2 = GetEnvDoubleOr("SILS_VI_EMERGENCY_DECEL", core_cfg.emergency_decel_mps2);
    {
        const int default_timeout_ms = static_cast<int>(core_cfg.command_timeout_ns / 1'000'000LL);
        const int timeout_ms = GetEnvIntOr("SILS_VI_CMD_TIMEOUT_MS", default_timeout_ms);
        core_cfg.command_timeout_ns = static_cast<int64_t>(timeout_ms) * 1'000'000LL;
    }
    VehicleInterfaceCore core(core_cfg);

    // 4. Fault 모델 생성
    auto fault = MakeInputFault(cfg.input_faults);

    // 5. Clock Source 생성
    std::unique_ptr<IClockSource> clock =
        MakeClockSource(cfg.clock_mode, cfg.period_ms, &g_vi_stop, aw_port.participant(), run_id, instance_id);

    ViTrace(run_id, instance_id, "ready",
            "\"backend\":\"" + std::string(plant->name()) +
            "\",\"clock_mode\":\"" + cfg.clock_mode + "\"");

    EgoStateSample latest_ego{};
    bool has_ego = false;
    TickInfo current_tick{};
    uint64_t tick_count = 0;
    const int64_t default_dt_ns = static_cast<int64_t>(cfg.period_ms) * 1'000'000LL;
    const bool is_lockstep = (std::string(clock->mode()) == "lockstep");
    const int max_ticks = GetEnvIntOr("SILS_TICKS", 0);

    while (!g_vi_stop.load()) {
        if (!clock->WaitForNextTick(current_tick)) {
            break;
        }

        const auto wall_tp = std::chrono::system_clock::now();
        const int64_t wall_now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                        wall_tp.time_since_epoch()).count();
        const int64_t tick_dt_ns = (current_tick.dt_ns > 0) ? current_tick.dt_ns : default_dt_ns;
        const int64_t core_now_ns =
            (is_lockstep && current_tick.sim_time_ns > 0) ? current_tick.sim_time_ns : wall_now_ns;

        // 1. Autoware 명령 수신
        auto cmd_in = aw_port.PollCommands(core_now_ns);
        if (cmd_in.has_control) {
            std::ostringstream os;
            os << "\"tick_seq\":" << current_tick.seq
               << ",\"accel\":" << cmd_in.acceleration << ",\"steer\":" << cmd_in.steering_tire_angle;
            ViTrace(run_id, instance_id, "target_received", os.str());
        }

        // 2. Simulator / Plant 차량 상태 수신
        auto states = plant->PollStates(tick_dt_ns);
        const InputFault cur_fault = fault->OnTick(current_tick.seq);
        for (auto& s : states) {
            bool have_fresh = true;
            ApplyInputFault(cur_fault, s, have_fresh);
            if (!have_fresh) {
                continue;
            }
            core.UpdateEgoState(s);
            latest_ego = s;
            has_ego = true;

            std::ostringstream os;
            os << "\"tick_seq\":" << current_tick.seq
               << ",\"vx\":" << s.vx << ",\"steering\":" << s.steering_angle
               << ",\"sim_time_ns\":" << s.stamp_ns;
            ViTrace(run_id, instance_id, "state_received", os.str());
        }

        // 3. Core 연산
        auto res = core.Step(core_now_ns, tick_dt_ns, cmd_in);

        // 4. 백엔드로 제어 명령 송신
        plant->SendActuation(res.actuation);
        {
            std::ostringstream os;
            os << "\"tick_seq\":" << current_tick.seq
               << ",\"behavior\":\"vehicle_interface\""
               << ",\"accel\":" << res.actuation.acceleration
               << ",\"steer\":" << res.actuation.steering_tire_angle
               << ",\"gear\":" << static_cast<int>(res.actuation.gear)
               << ",\"watchdog\":" << (res.watchdog_triggered ? "true" : "false")
               << ",\"emergency\":" << (res.emergency_triggered ? "true" : "false");
            ViTrace(run_id, instance_id, "control_published", os.str());
        }

        // 5. Autoware로 차량 상태 리포트 발행 (ROS 2 StampAnchor 앵커링은 wall_now_ns 유지)
        if (has_ego) {
            aw_port.PublishStatus(latest_ego, res.actuation, cmd_in.engaged, wall_now_ns);
            ViTrace(run_id, instance_id, "status_published", "\"tick_seq\":" + std::to_string(current_tick.seq));
        }

        clock->TickDone(current_tick);
        ++tick_count;

        if (max_ticks > 0 && tick_count >= static_cast<uint64_t>(max_ticks)) {
            break;
        }
    }

    if (clock) {
        clock->Shutdown();
        clock.reset();
    }
    aw_port.Shutdown();
    plant->Shutdown();

    ViTrace(run_id, instance_id, "teardown", "\"ticks\":" + std::to_string(tick_count));
    return 0;
}

} // namespace sils
