#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>

#include <fastdds/dds/domain/DomainParticipant.hpp>
#include <fastdds/dds/domain/DomainParticipantFactory.hpp>
#include <fastdds/dds/publisher/DataWriter.hpp>
#include <fastdds/dds/publisher/Publisher.hpp>
#include <fastdds/dds/publisher/qos/DataWriterQos.hpp>
#include <fastdds/dds/topic/Topic.hpp>
#include <fastdds/dds/topic/TypeSupport.hpp>

#include "sils_participant_qos.hpp"
#include "autoware_control_msgs/msg/ControlPubSubTypes.hpp"
#include "autoware_vehicle_msgs/msg/EngagePubSubTypes.hpp"
#include "autoware_vehicle_msgs/msg/GearCommandPubSubTypes.hpp"
#include "tier4_vehicle_msgs/msg/VehicleEmergencyStampedPubSubTypes.hpp"

int main(int argc, char** argv) {
    using namespace eprosima::fastdds::dds;
    int domain_id = (argc > 1) ? std::atoi(argv[1]) : 78;

    DomainParticipantQos pqos = DomainParticipantFactory::get_instance()->get_default_participant_qos();
    pqos.name("swd6_sils_blackbox_probe");
    sils::ApplySilsParticipantQos(pqos);
    auto* participant = DomainParticipantFactory::get_instance()->create_participant(domain_id, pqos);
    if (!participant) {
        std::cerr << "Failed create_participant on domain " << domain_id << std::endl;
        return 1;
    }

    auto* publisher = participant->create_publisher(PUBLISHER_QOS_DEFAULT);
    DataWriterQos wqos = DATAWRITER_QOS_DEFAULT;
    wqos.reliability().kind = RELIABLE_RELIABILITY_QOS;
    wqos.history().kind = KEEP_LAST_HISTORY_QOS;
    wqos.history().depth = 1;
    wqos.durability().kind = VOLATILE_DURABILITY_QOS;

    TypeSupport ctrl_ts(new autoware_control_msgs::msg::ControlPubSubType());
    TypeSupport gear_ts(new autoware_vehicle_msgs::msg::GearCommandPubSubType());
    TypeSupport emerg_ts(new tier4_vehicle_msgs::msg::VehicleEmergencyStampedPubSubType());
    TypeSupport eng_ts(new autoware_vehicle_msgs::msg::EngagePubSubType());

    ctrl_ts.register_type(participant);
    gear_ts.register_type(participant);
    emerg_ts.register_type(participant);
    eng_ts.register_type(participant);

    auto* t_ctrl = participant->create_topic("rt/control/command/control_cmd", ctrl_ts.get_type_name(), TOPIC_QOS_DEFAULT);
    auto* t_gear = participant->create_topic("rt/control/command/gear_cmd", gear_ts.get_type_name(), TOPIC_QOS_DEFAULT);
    auto* t_emerg = participant->create_topic("rt/control/command/emergency_cmd", emerg_ts.get_type_name(), TOPIC_QOS_DEFAULT);
    auto* t_eng = participant->create_topic("rt/autoware/engage", eng_ts.get_type_name(), TOPIC_QOS_DEFAULT);

    auto* w_ctrl = publisher->create_datawriter(t_ctrl, wqos);
    auto* w_gear = publisher->create_datawriter(t_gear, wqos);
    auto* w_emerg = publisher->create_datawriter(t_emerg, wqos);
    auto* w_eng = publisher->create_datawriter(t_eng, wqos);

    // Wait up to 3s for discovery match with vehicle_interface
    for (int i = 0; i < 60; ++i) {
        PublicationMatchedStatus st{};
        w_ctrl->get_publication_matched_status(st);
        PublicationMatchedStatus sg{};
        w_gear->get_publication_matched_status(sg);
        PublicationMatchedStatus se{};
        w_emerg->get_publication_matched_status(se);
        if (st.current_count >= 1 && sg.current_count >= 1 && se.current_count >= 1) {
            std::cout << "matched after " << (i * 50) << "ms" << std::endl;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    auto send_step = [&](double accel, double vel, double steer, uint8_t gear_cmd, bool emergency, bool engaged) {
        autoware_vehicle_msgs::msg::Engage eng;
        eng.engage(engaged);
        w_eng->write(&eng);

        autoware_vehicle_msgs::msg::GearCommand gear;
        gear.command(gear_cmd);
        w_gear->write(&gear);

        tier4_vehicle_msgs::msg::VehicleEmergencyStamped em;
        em.emergency(emergency);
        w_emerg->write(&em);

        autoware_control_msgs::msg::Control ctrl;
        ctrl.longitudinal_().acceleration(static_cast<float>(accel));
        ctrl.longitudinal_().velocity(static_cast<float>(vel));
        ctrl.lateral_().steering_tire_angle(static_cast<float>(steer));
        w_ctrl->write(&ctrl);
    };

    // Phase 1: Normal drive (DRIVE=2, accel=1.5, steer=0.2) -> accelerate ego vx > 0.1 m/s
    for (int i = 0; i < 24; ++i) {
        send_step(1.5, 6.0, 0.2, 2, false, true);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    // Phase 2: Over-steer (1.5 rad -> clamp +/-0.6 rad) & moving gear reversal (REVERSE=20 -> interlock blocked)
    for (int i = 0; i < 16; ++i) {
        send_step(0.5, 2.0, 1.5, 20, false, true);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    // Phase 3: Emergency braking (emergency=true -> expect SRS -5.0 m/s^2 deceleration)
    for (int i = 0; i < 16; ++i) {
        send_step(0.5, 0.0, 0.1, 2, true, true);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    publisher->delete_datawriter(w_ctrl);
    publisher->delete_datawriter(w_gear);
    publisher->delete_datawriter(w_emerg);
    publisher->delete_datawriter(w_eng);
    participant->delete_topic(t_ctrl);
    participant->delete_topic(t_gear);
    participant->delete_topic(t_emerg);
    participant->delete_topic(t_eng);
    participant->delete_publisher(publisher);
    DomainParticipantFactory::get_instance()->delete_participant(participant);
    return 0;
}
