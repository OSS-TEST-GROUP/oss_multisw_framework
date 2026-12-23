#pragma once

#include <cstdint>
#include <cstdlib>
#include <exception>
#include <string>
#include <vector>
#include <mutex>
#include <iostream>

#include <fastdds/dds/domain/DomainParticipantFactory.hpp>
#include <fastdds/dds/domain/DomainParticipant.hpp>
#include <fastdds/dds/publisher/Publisher.hpp>
#include <fastdds/dds/publisher/DataWriter.hpp>
#include <fastdds/dds/subscriber/Subscriber.hpp>
#include <fastdds/dds/subscriber/DataReader.hpp>
#include <fastdds/dds/subscriber/SampleInfo.hpp>
#include <fastdds/dds/topic/Topic.hpp>
#include <fastdds/dds/topic/TypeSupport.hpp>

#include "sils_participant_qos.hpp"
#include "autoware_mapping.hpp"
#include "plant_backend.hpp"

// ROS 2 Autoware Generated PubSubTypes
#include "autoware_control_msgs/msg/ControlPubSubTypes.hpp"
#include "autoware_vehicle_msgs/msg/GearCommandPubSubTypes.hpp"
#include "autoware_vehicle_msgs/msg/TurnIndicatorsCommandPubSubTypes.hpp"
#include "autoware_vehicle_msgs/msg/HazardLightsCommandPubSubTypes.hpp"
#include "autoware_vehicle_msgs/msg/EngagePubSubTypes.hpp"
#include "tier4_vehicle_msgs/msg/VehicleEmergencyStampedPubSubTypes.hpp"
#include "tier4_vehicle_msgs/msg/ActuationCommandStampedPubSubTypes.hpp"

#include "autoware_vehicle_msgs/msg/VelocityReportPubSubTypes.hpp"
#include "autoware_vehicle_msgs/msg/SteeringReportPubSubTypes.hpp"
#include "autoware_vehicle_msgs/msg/GearReportPubSubTypes.hpp"
#include "autoware_vehicle_msgs/msg/ControlModeReportPubSubTypes.hpp"
#include "autoware_vehicle_msgs/msg/TurnIndicatorsReportPubSubTypes.hpp"
#include "autoware_vehicle_msgs/msg/HazardLightsReportPubSubTypes.hpp"
#include "tier4_vehicle_msgs/msg/ActuationStatusStampedPubSubTypes.hpp"

namespace sils {

struct AutowarePortConfig {
    int domain_id = 0;
    std::string topic_prefix = "rt";
    bool transient_local_cmd_sub = false;
};

class AutowareFastDdsAdapter {
public:
    explicit AutowareFastDdsAdapter(AutowarePortConfig cfg = {})
        : cfg_(cfg) {
        if (cfg_.domain_id == 0) {
            cfg_.domain_id = ResolveDomainId();
        }
    }

    ~AutowareFastDdsAdapter() {
        Shutdown();
    }

    eprosima::fastdds::dds::DomainParticipant* participant() const { return participant_; }

    bool Initialize(std::string& error) {
        using namespace eprosima::fastdds::dds;

        DomainParticipantQos pqos = DomainParticipantFactory::get_instance()->get_default_participant_qos();
        pqos.name("sils_vehicle_interface_vecu_aw");
        ApplySilsParticipantQos(pqos);

        participant_ = DomainParticipantFactory::get_instance()->create_participant(cfg_.domain_id, pqos);
        if (!participant_) {
            error = "Failed to create DomainParticipant on domain " + std::to_string(cfg_.domain_id);
            return false;
        }

        subscriber_ = participant_->create_subscriber(SUBSCRIBER_QOS_DEFAULT);
        publisher_ = participant_->create_publisher(PUBLISHER_QOS_DEFAULT);
        if (!subscriber_ || !publisher_) {
            error = "Failed to create Subscriber or Publisher";
            Shutdown();
            return false;
        }

        // QoS 정의
        DataReaderQos rqos = DATAREADER_QOS_DEFAULT;
        rqos.reliability().kind = RELIABLE_RELIABILITY_QOS;
        rqos.history().kind = KEEP_LAST_HISTORY_QOS;
        rqos.history().depth = 1;
        rqos.durability().kind = cfg_.transient_local_cmd_sub ? TRANSIENT_LOCAL_DURABILITY_QOS : VOLATILE_DURABILITY_QOS;

        DataWriterQos wqos = DATAWRITER_QOS_DEFAULT;
        wqos.reliability().kind = RELIABLE_RELIABILITY_QOS;
        wqos.history().kind = KEEP_LAST_HISTORY_QOS;
        wqos.history().depth = 1;
        wqos.durability().kind = VOLATILE_DURABILITY_QOS;

        // Type 등록 및 DataReader 생성 (7종 구독)
        control_reader_ = CreateReader<autoware_control_msgs::msg::ControlPubSubType>(
            cfg_.topic_prefix + "/control/command/control_cmd", rqos);
        gear_reader_ = CreateReader<autoware_vehicle_msgs::msg::GearCommandPubSubType>(
            cfg_.topic_prefix + "/control/command/gear_cmd", rqos);
        turn_reader_ = CreateReader<autoware_vehicle_msgs::msg::TurnIndicatorsCommandPubSubType>(
            cfg_.topic_prefix + "/control/command/turn_indicators_cmd", rqos);
        hazard_reader_ = CreateReader<autoware_vehicle_msgs::msg::HazardLightsCommandPubSubType>(
            cfg_.topic_prefix + "/control/command/hazard_lights_cmd", rqos);
        emergency_reader_ = CreateReader<tier4_vehicle_msgs::msg::VehicleEmergencyStampedPubSubType>(
            cfg_.topic_prefix + "/control/command/emergency_cmd", rqos);
        engage_reader_ = CreateReader<autoware_vehicle_msgs::msg::EngagePubSubType>(
            cfg_.topic_prefix + "/autoware/engage", rqos);
        actuation_reader_ = CreateReader<tier4_vehicle_msgs::msg::ActuationCommandStampedPubSubType>(
            cfg_.topic_prefix + "/control/command/actuation_cmd", rqos);

        // Type 등록 및 DataWriter 생성 (7종 발행)
        velocity_writer_ = CreateWriter<autoware_vehicle_msgs::msg::VelocityReportPubSubType>(
            cfg_.topic_prefix + "/vehicle/status/velocity_status", wqos);
        steering_writer_ = CreateWriter<autoware_vehicle_msgs::msg::SteeringReportPubSubType>(
            cfg_.topic_prefix + "/vehicle/status/steering_status", wqos);
        gear_writer_ = CreateWriter<autoware_vehicle_msgs::msg::GearReportPubSubType>(
            cfg_.topic_prefix + "/vehicle/status/gear_status", wqos);
        control_mode_writer_ = CreateWriter<autoware_vehicle_msgs::msg::ControlModeReportPubSubType>(
            cfg_.topic_prefix + "/vehicle/status/control_mode", wqos);
        turn_writer_ = CreateWriter<autoware_vehicle_msgs::msg::TurnIndicatorsReportPubSubType>(
            cfg_.topic_prefix + "/vehicle/status/turn_indicators_status", wqos);
        hazard_writer_ = CreateWriter<autoware_vehicle_msgs::msg::HazardLightsReportPubSubType>(
            cfg_.topic_prefix + "/vehicle/status/hazard_lights_status", wqos);
        actuation_status_writer_ = CreateWriter<tier4_vehicle_msgs::msg::ActuationStatusStampedPubSubType>(
            cfg_.topic_prefix + "/vehicle/status/actuation_status", wqos);

        if (!control_reader_ || !gear_reader_ || !turn_reader_ || !hazard_reader_ ||
            !emergency_reader_ || !engage_reader_ || !actuation_reader_ ||
            !velocity_writer_ || !steering_writer_ || !gear_writer_ ||
            !control_mode_writer_ || !turn_writer_ || !hazard_writer_ ||
            !actuation_status_writer_) {
            error = "Failed to create one or more Autoware DDS DataReader/DataWriter endpoints";
            Shutdown();
            return false;
        }

        return true;
    }

    autoware::AutowareCommandInput PollCommands(int64_t now_ns) {
        std::lock_guard<std::mutex> lock(mutex_);
        using namespace eprosima::fastdds::dds;

        // 1. Control
        if (control_reader_) {
            autoware_control_msgs::msg::Control sample;
            SampleInfo info;
            while (control_reader_->take_next_sample(&sample, &info) == RETCODE_OK) {
                if (info.valid_data) {
                    latest_input_.has_control = true;
                    latest_input_.last_control_rx_ns = now_ns;
                    latest_input_.steering_tire_angle = sample.lateral_().steering_tire_angle();
                    latest_input_.steering_tire_rotation_rate = sample.lateral_().steering_tire_rotation_rate();
                    latest_input_.velocity = sample.longitudinal_().velocity();
                    latest_input_.acceleration = sample.longitudinal_().acceleration();
                }
            }
        }

        // 2. GearCommand
        if (gear_reader_) {
            autoware_vehicle_msgs::msg::GearCommand sample;
            SampleInfo info;
            while (gear_reader_->take_next_sample(&sample, &info) == RETCODE_OK) {
                if (info.valid_data) {
                    latest_input_.aw_gear_cmd = sample.command();
                }
            }
        }

        // 3. TurnIndicators
        if (turn_reader_) {
            autoware_vehicle_msgs::msg::TurnIndicatorsCommand sample;
            SampleInfo info;
            while (turn_reader_->take_next_sample(&sample, &info) == RETCODE_OK) {
                if (info.valid_data) {
                    latest_input_.turn_indicators_cmd = sample.command();
                }
            }
        }

        // 4. HazardLights
        if (hazard_reader_) {
            autoware_vehicle_msgs::msg::HazardLightsCommand sample;
            SampleInfo info;
            while (hazard_reader_->take_next_sample(&sample, &info) == RETCODE_OK) {
                if (info.valid_data) {
                    latest_input_.hazard_lights_cmd = sample.command();
                }
            }
        }

        // 5. Emergency
        if (emergency_reader_) {
            tier4_vehicle_msgs::msg::VehicleEmergencyStamped sample;
            SampleInfo info;
            while (emergency_reader_->take_next_sample(&sample, &info) == RETCODE_OK) {
                if (info.valid_data) {
                    latest_input_.emergency = sample.emergency();
                }
            }
        }

        // 6. Engage
        if (engage_reader_) {
            autoware_vehicle_msgs::msg::Engage sample;
            SampleInfo info;
            while (engage_reader_->take_next_sample(&sample, &info) == RETCODE_OK) {
                if (info.valid_data) {
                    latest_input_.engaged = sample.engage();
                }
            }
        }

        // 7. ActuationCommandStamped
        if (actuation_reader_) {
            tier4_vehicle_msgs::msg::ActuationCommandStamped sample;
            SampleInfo info;
            while (actuation_reader_->take_next_sample(&sample, &info) == RETCODE_OK) {
                if (info.valid_data) {
                    latest_input_.has_actuation = true;
                    latest_input_.accel_pedal = sample.actuation().accel_cmd();
                    latest_input_.brake_pedal = sample.actuation().brake_cmd();
                    latest_input_.steer_cmd_raw = sample.actuation().steer_cmd();
                }
            }
        }

        return latest_input_;
    }

    bool PublishStatus(
        const EgoStateSample& ego,
        const VehicleActuationCommand& cmd,
        bool engaged,
        int64_t wall_now_ns) {

        if (!participant_) return false;

        auto reports = autoware::BuildAutowareStatusReports(
            ego, cmd.gear, cmd.turn_signal, cmd.hazard_signal, engaged,
            cmd.accel_pedal, cmd.brake_pedal, cmd.steering_tire_angle,
            stamp_anchor_, wall_now_ns);

        if (velocity_writer_) velocity_writer_->write(&reports.velocity_report);
        if (steering_writer_) steering_writer_->write(&reports.steering_report);
        if (gear_writer_) gear_writer_->write(&reports.gear_report);
        if (control_mode_writer_) control_mode_writer_->write(&reports.control_mode_report);
        if (turn_writer_) turn_writer_->write(&reports.turn_indicators_report);
        if (hazard_writer_) hazard_writer_->write(&reports.hazard_lights_report);
        if (actuation_status_writer_) actuation_status_writer_->write(&reports.actuation_status);

        return true;
    }

    void Shutdown() {
        if (!participant_) return;

        for (auto* reader : readers_) {
            if (subscriber_ && reader) subscriber_->delete_datareader(reader);
        }
        readers_.clear();
        control_reader_ = nullptr;
        gear_reader_ = nullptr;
        turn_reader_ = nullptr;
        hazard_reader_ = nullptr;
        emergency_reader_ = nullptr;
        engage_reader_ = nullptr;
        actuation_reader_ = nullptr;

        for (auto* writer : writers_) {
            if (publisher_ && writer) publisher_->delete_datawriter(writer);
        }
        writers_.clear();
        velocity_writer_ = nullptr;
        steering_writer_ = nullptr;
        gear_writer_ = nullptr;
        control_mode_writer_ = nullptr;
        turn_writer_ = nullptr;
        hazard_writer_ = nullptr;
        actuation_status_writer_ = nullptr;

        for (auto* topic : topics_) {
            if (participant_ && topic) participant_->delete_topic(topic);
        }
        topics_.clear();

        if (subscriber_) {
            participant_->delete_subscriber(subscriber_);
            subscriber_ = nullptr;
        }
        if (publisher_) {
            participant_->delete_publisher(publisher_);
            publisher_ = nullptr;
        }

        eprosima::fastdds::dds::DomainParticipantFactory::get_instance()->delete_participant(participant_);
        participant_ = nullptr;
    }

private:
    template<typename TPubSubType>
    eprosima::fastdds::dds::DataReader* CreateReader(
        const std::string& topic_name,
        const eprosima::fastdds::dds::DataReaderQos& qos) {
        using namespace eprosima::fastdds::dds;

        TypeSupport ts(new TPubSubType());
        ts.register_type(participant_);

        Topic* topic = participant_->create_topic(topic_name, ts.get_type_name(), TOPIC_QOS_DEFAULT);
        if (!topic) return nullptr;
        topics_.push_back(topic);

        DataReader* reader = subscriber_->create_datareader(topic, qos);
        if (reader) readers_.push_back(reader);
        return reader;
    }

    template<typename TPubSubType>
    eprosima::fastdds::dds::DataWriter* CreateWriter(
        const std::string& topic_name,
        const eprosima::fastdds::dds::DataWriterQos& qos) {
        using namespace eprosima::fastdds::dds;

        TypeSupport ts(new TPubSubType());
        ts.register_type(participant_);

        Topic* topic = participant_->create_topic(topic_name, ts.get_type_name(), TOPIC_QOS_DEFAULT);
        if (!topic) return nullptr;
        topics_.push_back(topic);

        DataWriter* writer = publisher_->create_datawriter(topic, qos);
        if (writer) writers_.push_back(writer);
        return writer;
    }

    AutowarePortConfig cfg_;
    eprosima::fastdds::dds::DomainParticipant* participant_ = nullptr;
    eprosima::fastdds::dds::Subscriber* subscriber_ = nullptr;
    eprosima::fastdds::dds::Publisher* publisher_ = nullptr;

    std::vector<eprosima::fastdds::dds::Topic*> topics_;
    std::vector<eprosima::fastdds::dds::DataReader*> readers_;
    std::vector<eprosima::fastdds::dds::DataWriter*> writers_;

    eprosima::fastdds::dds::DataReader* control_reader_ = nullptr;
    eprosima::fastdds::dds::DataReader* gear_reader_ = nullptr;
    eprosima::fastdds::dds::DataReader* turn_reader_ = nullptr;
    eprosima::fastdds::dds::DataReader* hazard_reader_ = nullptr;
    eprosima::fastdds::dds::DataReader* emergency_reader_ = nullptr;
    eprosima::fastdds::dds::DataReader* engage_reader_ = nullptr;
    eprosima::fastdds::dds::DataReader* actuation_reader_ = nullptr;

    eprosima::fastdds::dds::DataWriter* velocity_writer_ = nullptr;
    eprosima::fastdds::dds::DataWriter* steering_writer_ = nullptr;
    eprosima::fastdds::dds::DataWriter* gear_writer_ = nullptr;
    eprosima::fastdds::dds::DataWriter* control_mode_writer_ = nullptr;
    eprosima::fastdds::dds::DataWriter* turn_writer_ = nullptr;
    eprosima::fastdds::dds::DataWriter* hazard_writer_ = nullptr;
    eprosima::fastdds::dds::DataWriter* actuation_status_writer_ = nullptr;

    std::mutex mutex_;
    autoware::AutowareCommandInput latest_input_{};
    autoware::StampAnchor stamp_anchor_{};
};

} // namespace sils
