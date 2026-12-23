#include <iostream>
#include <atomic>
#include <cassert>
#include <chrono>
#include <thread>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <fastdds/dds/domain/DomainParticipantFactory.hpp>
#include <fastdds/dds/domain/DomainParticipant.hpp>
#include <fastdds/dds/publisher/Publisher.hpp>
#include <fastdds/dds/publisher/DataWriter.hpp>
#include <fastdds/dds/subscriber/Subscriber.hpp>
#include <fastdds/dds/subscriber/DataReader.hpp>
#include <fastdds/dds/subscriber/SampleInfo.hpp>

// Autoware & Simulator IDL headers
#include "autoware_control_msgs/msg/Control.hpp"
#include "autoware_control_msgs/msg/ControlPubSubTypes.hpp"
#include "autoware_vehicle_msgs/msg/GearCommand.hpp"
#include "autoware_vehicle_msgs/msg/GearCommandPubSubTypes.hpp"
#include "autoware_vehicle_msgs/msg/VelocityReport.hpp"
#include "autoware_vehicle_msgs/msg/VelocityReportPubSubTypes.hpp"
#include "autoware_vehicle_msgs/msg/SteeringReport.hpp"
#include "autoware_vehicle_msgs/msg/SteeringReportPubSubTypes.hpp"
#include "autoware_vehicle_msgs/msg/GearReport.hpp"
#include "autoware_vehicle_msgs/msg/GearReportPubSubTypes.hpp"

#include "morai_msgs/msg/CtrlCmd.hpp"
#include "morai_msgs/msg/CtrlCmdPubSubTypes.hpp"
#include "morai_msgs/msg/EgoVehicleStatus.hpp"
#include "morai_msgs/msg/EgoVehicleStatusPubSubTypes.hpp"

#include "carla_msgs/msg/CarlaEgoVehicleControl.hpp"
#include "carla_msgs/msg/CarlaEgoVehicleControlPubSubTypes.hpp"
#include "carla_msgs/msg/CarlaEgoVehicleStatus.hpp"
#include "carla_msgs/msg/CarlaEgoVehicleStatusPubSubTypes.hpp"

// vECU components
#include "autoware_fastdds_port.hpp"
#include "clock_source.hpp"
#include "config.hpp"
#include "vehicle_interface_core.hpp"
#include "backends/inprocess_plant_backend.hpp"
#include "backends/morai_backend.hpp"
#include "backends/carla_backend.hpp"

using namespace eprosima::fastdds::dds;

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(expr, msg) do { \
    ++g_checks; \
    if (expr) { \
        std::cout << "  [PASS] " << msg << std::endl; \
    } else { \
        ++g_failures; \
        std::cerr << "  [FAIL] " << msg << " (" #expr ")" << std::endl; \
    } \
} while(0)

#define CHECK_NEAR(a, b, eps, msg) do { \
    ++g_checks; \
    if (std::abs((a) - (b)) <= (eps)) { \
        std::cout << "  [PASS] " << msg << " (" << (a) << " ~= " << (b) << ")" << std::endl; \
    } else { \
        ++g_failures; \
        std::cerr << "  [FAIL] " << msg << " (got " << (a) << ", expected " << (b) << ")" << std::endl; \
    } \
} while(0)

// Helper: Setup Mock Autoware Participant
struct MockAutoware {
    int domain_id;
    DomainParticipant* participant = nullptr;
    Publisher* pub = nullptr;
    Subscriber* sub = nullptr;

    // Writers
    TypeSupport control_type;
    Topic* control_topic = nullptr;
    DataWriter* control_writer = nullptr;

    TypeSupport gear_cmd_type;
    Topic* gear_cmd_topic = nullptr;
    DataWriter* gear_cmd_writer = nullptr;

    // Readers
    TypeSupport velocity_type;
    Topic* velocity_topic = nullptr;
    DataReader* velocity_reader = nullptr;

    TypeSupport steering_type;
    Topic* steering_topic = nullptr;
    DataReader* steering_reader = nullptr;

    TypeSupport gear_rep_type;
    Topic* gear_rep_topic = nullptr;
    DataReader* gear_rep_reader = nullptr;

    explicit MockAutoware(int dom) : domain_id(dom) {
        DomainParticipantQos pqos = DomainParticipantFactory::get_instance()->get_default_participant_qos();
        pqos.name("mock_autoware");
        participant = DomainParticipantFactory::get_instance()->create_participant(domain_id, pqos);
        assert(participant != nullptr);

        pub = participant->create_publisher(PUBLISHER_QOS_DEFAULT, nullptr);
        sub = participant->create_subscriber(SUBSCRIBER_QOS_DEFAULT, nullptr);

        // Control writer
        control_type = TypeSupport(new autoware_control_msgs::msg::ControlPubSubType());
        control_type.register_type(participant);
        control_topic = participant->create_topic("rt/control/command/control_cmd", control_type.get_type_name(), TOPIC_QOS_DEFAULT);
        control_writer = pub->create_datawriter(control_topic, DATAWRITER_QOS_DEFAULT, nullptr);

        // GearCmd writer
        gear_cmd_type = TypeSupport(new autoware_vehicle_msgs::msg::GearCommandPubSubType());
        gear_cmd_type.register_type(participant);
        gear_cmd_topic = participant->create_topic("rt/control/command/gear_cmd", gear_cmd_type.get_type_name(), TOPIC_QOS_DEFAULT);
        gear_cmd_writer = pub->create_datawriter(gear_cmd_topic, DATAWRITER_QOS_DEFAULT, nullptr);

        // Velocity reader
        velocity_type = TypeSupport(new autoware_vehicle_msgs::msg::VelocityReportPubSubType());
        velocity_type.register_type(participant);
        velocity_topic = participant->create_topic("rt/vehicle/status/velocity_status", velocity_type.get_type_name(), TOPIC_QOS_DEFAULT);
        velocity_reader = sub->create_datareader(velocity_topic, DATAREADER_QOS_DEFAULT, nullptr);

        // Steering reader
        steering_type = TypeSupport(new autoware_vehicle_msgs::msg::SteeringReportPubSubType());
        steering_type.register_type(participant);
        steering_topic = participant->create_topic("rt/vehicle/status/steering_status", steering_type.get_type_name(), TOPIC_QOS_DEFAULT);
        steering_reader = sub->create_datareader(steering_topic, DATAREADER_QOS_DEFAULT, nullptr);

        // GearReport reader
        gear_rep_type = TypeSupport(new autoware_vehicle_msgs::msg::GearReportPubSubType());
        gear_rep_type.register_type(participant);
        gear_rep_topic = participant->create_topic("rt/vehicle/status/gear_status", gear_rep_type.get_type_name(), TOPIC_QOS_DEFAULT);
        gear_rep_reader = sub->create_datareader(gear_rep_topic, DATAREADER_QOS_DEFAULT, nullptr);
    }

    ~MockAutoware() {
        if (participant) {
            participant->delete_contained_entities();
            DomainParticipantFactory::get_instance()->delete_participant(participant);
        }
    }

    void SendControl(double accel, double steer_angle, double velocity = 10.0) {
        autoware_control_msgs::msg::Control msg;
        msg.longitudinal_().acceleration(static_cast<float>(accel));
        msg.longitudinal_().velocity(static_cast<float>(velocity));
        msg.lateral_().steering_tire_angle(static_cast<float>(steer_angle));
        control_writer->write(&msg);
    }

    void SendGear(uint8_t aw_gear) {
        autoware_vehicle_msgs::msg::GearCommand msg;
        msg.command(aw_gear);
        gear_cmd_writer->write(&msg);
    }

    bool PollVelocity(autoware_vehicle_msgs::msg::VelocityReport& out) {
        SampleInfo info;
        while (velocity_reader->take_next_sample(&out, &info) == RETCODE_OK) {
            if (info.valid_data) return true;
        }
        return false;
    }

    bool PollSteering(autoware_vehicle_msgs::msg::SteeringReport& out) {
        SampleInfo info;
        while (steering_reader->take_next_sample(&out, &info) == RETCODE_OK) {
            if (info.valid_data) return true;
        }
        return false;
    }

    bool PollGear(autoware_vehicle_msgs::msg::GearReport& out) {
        SampleInfo info;
        while (gear_rep_reader->take_next_sample(&out, &info) == RETCODE_OK) {
            if (info.valid_data) return true;
        }
        return false;
    }
};

// Helper: Mock Morai Simulator
struct MockMoraiSim {
    int domain_id;
    DomainParticipant* participant = nullptr;
    Publisher* pub = nullptr;
    Subscriber* sub = nullptr;

    TypeSupport ego_type;
    Topic* ego_topic = nullptr;
    DataWriter* ego_writer = nullptr;

    TypeSupport ctrl_type;
    Topic* ctrl_topic = nullptr;
    DataReader* ctrl_reader = nullptr;

    explicit MockMoraiSim(int dom) : domain_id(dom) {
        DomainParticipantQos pqos = DomainParticipantFactory::get_instance()->get_default_participant_qos();
        pqos.name("mock_morai_sim");
        participant = DomainParticipantFactory::get_instance()->create_participant(domain_id, pqos);
        assert(participant != nullptr);

        pub = participant->create_publisher(PUBLISHER_QOS_DEFAULT, nullptr);
        sub = participant->create_subscriber(SUBSCRIBER_QOS_DEFAULT, nullptr);

        ego_type = TypeSupport(new morai_msgs::msg::EgoVehicleStatusPubSubType());
        ego_type.register_type(participant);
        ego_topic = participant->create_topic("rt/Ego_topic", ego_type.get_type_name(), TOPIC_QOS_DEFAULT);
        ego_writer = pub->create_datawriter(ego_topic, DATAWRITER_QOS_DEFAULT, nullptr);

        ctrl_type = TypeSupport(new morai_msgs::msg::CtrlCmdPubSubType());
        ctrl_type.register_type(participant);
        ctrl_topic = participant->create_topic("rt/ctrl_cmd", ctrl_type.get_type_name(), TOPIC_QOS_DEFAULT);
        ctrl_reader = sub->create_datareader(ctrl_topic, DATAREADER_QOS_DEFAULT, nullptr);
    }

    ~MockMoraiSim() {
        if (participant) {
            participant->delete_contained_entities();
            DomainParticipantFactory::get_instance()->delete_participant(participant);
        }
    }

    void SendEgoStatus(double speed_kmh, double wheel_angle_deg, double heading_deg) {
        morai_msgs::msg::EgoVehicleStatus msg;
        msg.velocity().x(static_cast<float>(speed_kmh));
        msg.front_steer(static_cast<float>(wheel_angle_deg));
        msg.heading(static_cast<float>(heading_deg));
        ego_writer->write(&msg);
    }

    bool PollCtrlCmd(morai_msgs::msg::CtrlCmd& out) {
        SampleInfo info;
        while (ctrl_reader->take_next_sample(&out, &info) == RETCODE_OK) {
            if (info.valid_data) return true;
        }
        return false;
    }
};

// Helper: Mock Carla Simulator
struct MockCarlaSim {
    int domain_id;
    DomainParticipant* participant = nullptr;
    Publisher* pub = nullptr;
    Subscriber* sub = nullptr;

    TypeSupport status_type;
    Topic* status_topic = nullptr;
    DataWriter* status_writer = nullptr;

    TypeSupport ctrl_type;
    Topic* ctrl_topic = nullptr;
    DataReader* ctrl_reader = nullptr;

    explicit MockCarlaSim(int dom) : domain_id(dom) {
        DomainParticipantQos pqos = DomainParticipantFactory::get_instance()->get_default_participant_qos();
        pqos.name("mock_carla_sim");
        participant = DomainParticipantFactory::get_instance()->create_participant(domain_id, pqos);
        assert(participant != nullptr);

        pub = participant->create_publisher(PUBLISHER_QOS_DEFAULT, nullptr);
        sub = participant->create_subscriber(SUBSCRIBER_QOS_DEFAULT, nullptr);

        status_type = TypeSupport(new carla_msgs::msg::CarlaEgoVehicleStatusPubSubType());
        status_type.register_type(participant);
        status_topic = participant->create_topic("rt/carla/ego_vehicle/vehicle_status", status_type.get_type_name(), TOPIC_QOS_DEFAULT);
        status_writer = pub->create_datawriter(status_topic, DATAWRITER_QOS_DEFAULT, nullptr);

        ctrl_type = TypeSupport(new carla_msgs::msg::CarlaEgoVehicleControlPubSubType());
        ctrl_type.register_type(participant);
        ctrl_topic = participant->create_topic("rt/carla/ego_vehicle/vehicle_control_cmd", ctrl_type.get_type_name(), TOPIC_QOS_DEFAULT);
        ctrl_reader = sub->create_datareader(ctrl_topic, DATAREADER_QOS_DEFAULT, nullptr);
    }

    ~MockCarlaSim() {
        if (participant) {
            participant->delete_contained_entities();
            DomainParticipantFactory::get_instance()->delete_participant(participant);
        }
    }

    void SendStatus(float velocity_ms, float steer_norm) {
        carla_msgs::msg::CarlaEgoVehicleStatus msg;
        msg.velocity(velocity_ms);
        msg.control().steer(steer_norm);
        status_writer->write(&msg);
    }

    bool PollControl(carla_msgs::msg::CarlaEgoVehicleControl& out) {
        SampleInfo info;
        while (ctrl_reader->take_next_sample(&out, &info) == RETCODE_OK) {
            if (info.valid_data) return true;
        }
        return false;
    }
};

void TestScenarioInProcess(int domain_id) {
    std::cout << "\n--- Scenario 1: InProcess Plant Backend Closed-Loop ---" << std::endl;
    MockAutoware autoware(domain_id);

    sils::AutowarePortConfig aw_cfg;
    aw_cfg.domain_id = domain_id;
    sils::AutowareFastDdsAdapter aw_port(aw_cfg);
    std::string err;
    CHECK(aw_port.Initialize(err), "AutowareFastDdsAdapter initialization on domain " + std::to_string(domain_id));

    sils::VehicleInterfaceConfig vi_cfg;
    sils::VehicleInterfaceCore core(vi_cfg);
    sils::backends::InProcessPlantBackend plant;
    CHECK(plant.Initialize(err), "InProcessPlantBackend initialization");

    // Wait for discovery
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    // 1. Autoware sends Control & Gear
    // steer=0.05 rad is within rate limit (1.5 rad/s * 0.05s = 0.075 rad)
    autoware.SendControl(1.5, 0.05, 12.0);
    autoware.SendGear(2); // DRIVE

    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    // 2. vECU Step
    int64_t now_ns = 1'000'000'000LL;
    int64_t dt_ns = 50'000'000LL; // 50ms tick

    auto cmd_in = aw_port.PollCommands(now_ns);
    CHECK(cmd_in.has_control, "vECU received Autoware Control command");
    CHECK_NEAR(cmd_in.acceleration, 1.5, 1e-4, "Received acceleration matches");
    CHECK_NEAR(cmd_in.steering_tire_angle, 0.05, 1e-4, "Received steering angle matches");

    auto states = plant.PollStates(dt_ns);
    CHECK(!states.empty(), "InProcess plant generated initial state");
    core.UpdateEgoState(states.front());

    auto res = core.Step(now_ns, dt_ns, cmd_in);
    CHECK_NEAR(res.actuation.acceleration, 1.5, 1e-3, "Actuation acceleration nominal");
    CHECK_NEAR(res.actuation.steering_tire_angle, 0.05, 1e-3, "Actuation steering angle nominal");
    CHECK(!res.watchdog_triggered, "Watchdog NOT triggered under active command");

    plant.SendActuation(res.actuation);

    // 3. Status published back to Autoware
    aw_port.PublishStatus(states.front(), res.actuation, true, now_ns);

    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    autoware_vehicle_msgs::msg::VelocityReport vel_rep;
    bool got_vel = autoware.PollVelocity(vel_rep);
    CHECK(got_vel, "Mock Autoware received VelocityReport from vECU");

    autoware_vehicle_msgs::msg::SteeringReport steer_rep;
    bool got_steer = autoware.PollSteering(steer_rep);
    CHECK(got_steer, "Mock Autoware received SteeringReport from vECU");
}

void TestScenarioMorai(int domain_id) {
    std::cout << "\n--- Scenario 2: MORAI Plant Backend Closed-Loop ---" << std::endl;
    MockAutoware autoware(domain_id);
    MockMoraiSim morai_sim(domain_id);

    sils::AutowarePortConfig aw_cfg;
    aw_cfg.domain_id = domain_id;
    sils::AutowareFastDdsAdapter aw_port(aw_cfg);
    std::string err;
    CHECK(aw_port.Initialize(err), "Autoware adapter init for Morai scenario");

    sils::backends::MoraiConfig m_cfg;
    m_cfg.longl_cmd_type = 3; // Acceleration mode
    m_cfg.normalize_steer = false; // radian
    m_cfg.ego_velocity_in_kmh = true; // 36 km/h -> 10 m/s
    sils::backends::MoraiBackend morai_backend(m_cfg, domain_id);
    CHECK(morai_backend.Initialize(err), "MoraiBackend init");

    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    // 1. Morai sends EgoVehicleStatus: 36 km/h (=10 m/s), 10 deg steer, 45 deg heading
    morai_sim.SendEgoStatus(36.0, 10.0, 45.0);

    // 2. Autoware sends Control Command: accel=2.0 m/s^2, steer=0.05 rad
    autoware.SendControl(2.0, 0.05, 15.0);

    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    int64_t now_ns = 2'000'000'000LL;
    int64_t dt_ns = 50'000'000LL;

    // 3. vECU polls state & cmd
    auto states = morai_backend.PollStates(dt_ns);
    CHECK(!states.empty(), "MoraiBackend polled ego state");
    if (!states.empty()) {
        CHECK_NEAR(states.front().vx, 10.0, 1e-2, "Morai 36 km/h -> 10 m/s conversion");
        CHECK_NEAR(states.front().steering_angle, 10.0 * M_PI / 180.0, 1e-3, "Morai 10 deg -> rad conversion");
    }

    auto cmd_in = aw_port.PollCommands(now_ns);
    CHECK(cmd_in.has_control, "vECU polled Autoware control cmd");

    sils::VehicleInterfaceConfig vi_cfg;
    sils::VehicleInterfaceCore core(vi_cfg);
    if (!states.empty()) core.UpdateEgoState(states.front());

    auto res = core.Step(now_ns, dt_ns, cmd_in);
    morai_backend.SendActuation(res.actuation);

    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    // 4. Mock Morai Sim checks received CtrlCmd
    morai_msgs::msg::CtrlCmd ctrl_cmd;
    bool got_ctrl = morai_sim.PollCtrlCmd(ctrl_cmd);
    CHECK(got_ctrl, "Mock Morai received CtrlCmd from MoraiBackend");
    if (got_ctrl) {
        CHECK(ctrl_cmd.longl_cmd_type() == 3, "Morai CtrlCmd is acceleration mode (type 3)");
        CHECK_NEAR(ctrl_cmd.acceleration(), 2.0, 1e-3, "Morai CtrlCmd accel matches requested");
        CHECK_NEAR(ctrl_cmd.front_steer(), 0.05, 1e-3, "Morai CtrlCmd front_steer in rad matches");
    }
}

void TestScenarioCarla(int domain_id) {
    std::cout << "\n--- Scenario 3: CARLA Plant Backend Closed-Loop ---" << std::endl;
    MockAutoware autoware(domain_id);
    MockCarlaSim carla_sim(domain_id);

    sils::AutowarePortConfig aw_cfg;
    aw_cfg.domain_id = domain_id;
    sils::AutowareFastDdsAdapter aw_port(aw_cfg);
    std::string err;
    CHECK(aw_port.Initialize(err), "Autoware adapter init for Carla scenario");

    sils::backends::CarlaConfig c_cfg;
    c_cfg.role_name = "ego_vehicle";
    c_cfg.max_steer_deg = 40.107; // ~0.70 rad
    sils::backends::CarlaBackend carla_backend(c_cfg, domain_id);
    CHECK(carla_backend.Initialize(err), "CarlaBackend init");

    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    // 1. CARLA Sim sends Status: 15 m/s, steer = -0.5 (Autoware right = CARLA left sign flip)
    carla_sim.SendStatus(15.0f, -0.5f);

    // 2. Autoware sends Control: accel=1.0 m/s^2, steer=0.05 rad (normalized = -0.05 / 0.70 = -0.071428)
    autoware.SendControl(1.0, 0.05, 16.0);

    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    int64_t now_ns = 3'000'000'000LL;
    int64_t dt_ns = 50'000'000LL;

    auto states = carla_backend.PollStates(dt_ns);
    CHECK(!states.empty(), "CarlaBackend polled status");
    if (!states.empty()) {
        CHECK_NEAR(states.front().vx, 15.0, 1e-2, "CARLA velocity 15 m/s matched");
        // Carla steer = -0.5 * 0.70 = -0.35. Sign flipped -> +0.35 rad
        CHECK_NEAR(states.front().steering_angle, 0.35, 1e-2, "CARLA steer sign inversion verified");
    }

    auto cmd_in = aw_port.PollCommands(now_ns);
    CHECK(cmd_in.has_control, "vECU polled Autoware control cmd");

    sils::VehicleInterfaceConfig vi_cfg;
    sils::VehicleInterfaceCore core(vi_cfg);
    if (!states.empty()) core.UpdateEgoState(states.front());

    auto res = core.Step(now_ns, dt_ns, cmd_in);
    carla_backend.SendActuation(res.actuation);

    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    // 4. Mock Carla Sim checks received CarlaEgoVehicleControl
    carla_msgs::msg::CarlaEgoVehicleControl carla_ctrl;
    bool got_ctrl = carla_sim.PollControl(carla_ctrl);
    CHECK(got_ctrl, "Mock CARLA received CarlaEgoVehicleControl from CarlaBackend");
    if (got_ctrl) {
        // Autoware steer = 0.05 rad -> CARLA steer = - (0.05 / 0.70) = -0.07142857
        float expected_norm_steer = static_cast<float>(-(0.05 / (40.107 * M_PI / 180.0)));
        CHECK_NEAR(carla_ctrl.steer(), expected_norm_steer, 1e-2, "CARLA control steer sign inversion verified");
        CHECK(carla_ctrl.throttle() > 0.0f, "CARLA throttle applied for positive acceleration");
        CHECK_NEAR(carla_ctrl.brake(), 0.0f, 1e-4, "CARLA brake zero during acceleration");
    }
}

void TestScenarioDomainAndLockstepTeardown(int domain_id) {
    std::cout << "\n--- Scenario 4: Domain Priority & Lockstep Teardown ---" << std::endl;

    struct EnvGuard {
        std::vector<std::pair<std::string, std::pair<bool, std::string>>> saved;
        explicit EnvGuard(const std::vector<const char*>& keys) {
            for (const char* k : keys) {
                const char* v = std::getenv(k);
                saved.push_back({k, {v != nullptr, v ? std::string(v) : ""}});
                ::unsetenv(k);
            }
        }
        ~EnvGuard() {
            for (const auto& kv : saved) {
                if (kv.second.first) {
                    ::setenv(kv.first.c_str(), kv.second.second.c_str(), 1);
                } else {
                    ::unsetenv(kv.first.c_str());
                }
            }
        }
    } guard({"SILS_DOMAIN_ID", "VISS_DDS_DOMAIN_ID", "DDS_DOMAIN_ID", "ROS_DOMAIN_ID",
             "SILS_PERIOD_MS", "SILS_VECU_INSTANCE_ID"});

    CHECK(sils::ResolveDomainId() == 0, "ResolveDomainId defaults to 0 when unset");
    ::setenv("VISS_DDS_DOMAIN_ID", "33", 1);
    CHECK(sils::ResolveDomainId() == 0, "ResolveDomainId ignores legacy VISS_DDS_DOMAIN_ID when others unset");
    ::setenv("ROS_DOMAIN_ID", "11", 1);
    CHECK(sils::ResolveDomainId() == 11, "ResolveDomainId picks ROS_DOMAIN_ID=11 over VISS_DDS_DOMAIN_ID");
    ::setenv("DDS_DOMAIN_ID", "22", 1);
    CHECK(sils::ResolveDomainId() == 22, "ResolveDomainId prioritizes DDS_DOMAIN_ID over ROS_DOMAIN_ID");
    ::setenv("SILS_DOMAIN_ID", "44", 1);
    CHECK(sils::ResolveDomainId() == 44, "ResolveDomainId prioritizes SILS_DOMAIN_ID=44");
    ::setenv("SILS_DOMAIN_ID", "invalid_dom", 1);
    CHECK(sils::ResolveDomainId() == 22, "ResolveDomainId falls back to DDS_DOMAIN_ID on invalid SILS_DOMAIN_ID");
    ::setenv("SILS_DOMAIN_ID", "12abc", 1);
    CHECK(sils::ResolveDomainId() == 22, "ResolveDomainId rejects trailing garbage and falls back");

    {
        const sils::VecuConfig def_cfg = sils::ConfigFromEnv();
        CHECK(def_cfg.period_ms == 500, "ConfigFromEnv defaults SILS_PERIOD_MS to 500");
        CHECK(def_cfg.domain_id == 22, "ConfigFromEnv resolves 3-tier domain_id=22");
        CHECK(def_cfg.instance_id == "vehicle_interface", "ConfigFromEnv defaults instance_id to vehicle_interface");
        ::setenv("SILS_PERIOD_MS", "50", 1);
        CHECK(sils::ConfigFromEnv().period_ms == 50, "ConfigFromEnv parses SILS_PERIOD_MS=50");
        ::setenv("SILS_PERIOD_MS", "bad", 1);
        CHECK(sils::ConfigFromEnv().period_ms == 500, "ConfigFromEnv falls back to 500 on invalid SILS_PERIOD_MS");
        ::setenv("SILS_PERIOD_MS", "-5", 1);
        CHECK(sils::ConfigFromEnv().period_ms == 500, "ConfigFromEnv falls back to 500 on non-positive SILS_PERIOD_MS");
    }

    sils::AutowarePortConfig aw_cfg;
    aw_cfg.domain_id = domain_id;
    sils::AutowareFastDdsAdapter aw_port(aw_cfg);
    std::string err;
    CHECK(aw_port.Initialize(err), "AutowareFastDdsAdapter init for Lockstep teardown");
    CHECK(aw_port.participant() != nullptr, "Shared DomainParticipant created");

    std::atomic<bool> stop_flag{false};
    sils::LockstepClockSource clock(aw_port.participant(), "test_run", "vehicle_interface", &stop_flag);
    clock.Shutdown();
    clock.Shutdown(); // Idempotent second call
    aw_port.Shutdown();
    CHECK(aw_port.participant() == nullptr, "Shared DomainParticipant cleanly deleted after clock.Shutdown()");
}

int main() {
    std::cout << "============================================================" << std::endl;
    std::cout << " FAST DDS CLOSED-LOOP INTEGRATION TEST (SINGLE vECU)        " << std::endl;
    std::cout << "============================================================" << std::endl;

    // Use isolated DDS domain ID 97 to avoid crosstalk with other services
    const int test_domain = 97;

    TestScenarioInProcess(test_domain);
    TestScenarioMorai(test_domain);
    TestScenarioCarla(test_domain);
    TestScenarioDomainAndLockstepTeardown(test_domain);

    std::cout << "\n============================================================" << std::endl;
    std::cout << "Total checks: " << g_checks << ", Failures: " << g_failures << std::endl;
    std::cout << "============================================================" << std::endl;

    return g_failures == 0 ? 0 : 1;
}
