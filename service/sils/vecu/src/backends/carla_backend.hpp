#pragma once

#include <cstdint>
#include <exception>
#include <iostream>
#include <string>
#include <vector>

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
#include "plant_backend.hpp"
#include "carla_mapping.hpp"
#include "carla_msgs/msg/CarlaEgoVehicleControlPubSubTypes.hpp"
#include "carla_msgs/msg/CarlaEgoVehicleStatusPubSubTypes.hpp"

namespace sils::backends {

class CarlaBackend : public IPlantBackend {
public:
    explicit CarlaBackend(CarlaConfig cfg = {}, int domain_id = 0)
        : cfg_(cfg), domain_id_(domain_id) {
        if (domain_id_ == 0) {
            domain_id_ = ResolveDomainId();
        }
        if (const char* v = std::getenv("SILS_CARLA_ROLE_NAME")) cfg_.role_name = v;
        if (cfg_.cmd_topic.empty()) {
            cfg_.cmd_topic = "rt/carla/" + cfg_.role_name + "/vehicle_control_cmd";
        }
        if (cfg_.status_topic.empty()) {
            cfg_.status_topic = "rt/carla/" + cfg_.role_name + "/vehicle_status";
        }
        if (const char* v = std::getenv("SILS_CARLA_CMD_TOPIC")) cfg_.cmd_topic = v;
        if (const char* v = std::getenv("SILS_CARLA_STATUS_TOPIC")) cfg_.status_topic = v;
        if (const char* v = std::getenv("SILS_CARLA_MAX_STEER_DEG"); v != nullptr && v[0] != '\0') {
            try {
                std::size_t idx = 0;
                const std::string s(v);
                const double parsed = std::stod(s, &idx);
                if (idx == s.size()) {
                    cfg_.max_steer_deg = parsed;
                } else {
                    std::cerr << "Invalid number for SILS_CARLA_MAX_STEER_DEG=\"" << v
                              << "\", using default " << cfg_.max_steer_deg << std::endl;
                }
            } catch (const std::exception&) {
                std::cerr << "Invalid number for SILS_CARLA_MAX_STEER_DEG=\"" << v
                          << "\", using default " << cfg_.max_steer_deg << std::endl;
            }
        }
    }

    ~CarlaBackend() override {
        Shutdown();
    }

    const char* name() const override { return "carla"; }

    bool Initialize(std::string& error) override {
        using namespace eprosima::fastdds::dds;

        DomainParticipantQos pqos = DomainParticipantFactory::get_instance()->get_default_participant_qos();
        pqos.name("sils_carla_backend");
        ApplySilsParticipantQos(pqos);

        participant_ = DomainParticipantFactory::get_instance()->create_participant(domain_id_, pqos);
        if (!participant_) {
            error = "CarlaBackend: Failed to create DomainParticipant on domain " + std::to_string(domain_id_);
            return false;
        }

        publisher_ = participant_->create_publisher(PUBLISHER_QOS_DEFAULT);
        subscriber_ = participant_->create_subscriber(SUBSCRIBER_QOS_DEFAULT);
        if (!publisher_ || !subscriber_) {
            error = "CarlaBackend: Failed to create Publisher or Subscriber";
            Shutdown();
            return false;
        }

        DataWriterQos wqos = DATAWRITER_QOS_DEFAULT;
        wqos.reliability().kind = RELIABLE_RELIABILITY_QOS;
        wqos.history().kind = KEEP_LAST_HISTORY_QOS;
        wqos.history().depth = 1;

        DataReaderQos rqos = DATAREADER_QOS_DEFAULT;
        rqos.reliability().kind = BEST_EFFORT_RELIABILITY_QOS; // CARLA 시뮬레이터 브로드캐스트 매칭
        rqos.history().kind = KEEP_LAST_HISTORY_QOS;
        rqos.history().depth = 1;

        // 1. Control Command Writer
        TypeSupport ts_cmd(new carla_msgs::msg::CarlaEgoVehicleControlPubSubType());
        ts_cmd.register_type(participant_);
        topic_cmd_ = participant_->create_topic(cfg_.cmd_topic, ts_cmd.get_type_name(), TOPIC_QOS_DEFAULT);
        if (topic_cmd_) {
            writer_cmd_ = publisher_->create_datawriter(topic_cmd_, wqos);
        }

        // 2. Status Reader
        TypeSupport ts_status(new carla_msgs::msg::CarlaEgoVehicleStatusPubSubType());
        ts_status.register_type(participant_);
        topic_status_ = participant_->create_topic(cfg_.status_topic, ts_status.get_type_name(), TOPIC_QOS_DEFAULT);
        if (topic_status_) {
            reader_status_ = subscriber_->create_datareader(topic_status_, rqos);
        }

        if (!writer_cmd_ || !reader_status_) {
            error = "CarlaBackend: Failed to create Control writer or Status reader";
            Shutdown();
            return false;
        }
        return true;
    }

    bool SendActuation(const VehicleActuationCommand& cmd) override {
        if (!writer_cmd_) return false;
        auto carla_cmd = ToCarlaControl(cmd, cfg_);
        writer_cmd_->write(&carla_cmd);
        return true;
    }

    std::vector<EgoStateSample> PollStates(int64_t /*dt_ns*/) override {
        std::vector<EgoStateSample> out;
        if (!reader_status_) return out;

        using namespace eprosima::fastdds::dds;
        carla_msgs::msg::CarlaEgoVehicleStatus sample;
        SampleInfo info;

        while (reader_status_->take_next_sample(&sample, &info) == RETCODE_OK) {
            if (info.valid_data) {
                out.push_back(FromCarlaStatus(sample, cfg_, ++rx_seq_));
            }
        }
        return out;
    }

    void Shutdown() override {
        if (!participant_) return;

        if (reader_status_ && subscriber_) subscriber_->delete_datareader(reader_status_);
        reader_status_ = nullptr;
        if (writer_cmd_ && publisher_) publisher_->delete_datawriter(writer_cmd_);
        writer_cmd_ = nullptr;

        if (topic_status_) participant_->delete_topic(topic_status_);
        topic_status_ = nullptr;
        if (topic_cmd_) participant_->delete_topic(topic_cmd_);
        topic_cmd_ = nullptr;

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
    CarlaConfig cfg_;
    int domain_id_ = 0;
    uint64_t rx_seq_ = 0;

    eprosima::fastdds::dds::DomainParticipant* participant_ = nullptr;
    eprosima::fastdds::dds::Publisher* publisher_ = nullptr;
    eprosima::fastdds::dds::Subscriber* subscriber_ = nullptr;

    eprosima::fastdds::dds::Topic* topic_cmd_ = nullptr;
    eprosima::fastdds::dds::Topic* topic_status_ = nullptr;

    eprosima::fastdds::dds::DataWriter* writer_cmd_ = nullptr;
    eprosima::fastdds::dds::DataReader* reader_status_ = nullptr;
};

} // namespace sils::backends
