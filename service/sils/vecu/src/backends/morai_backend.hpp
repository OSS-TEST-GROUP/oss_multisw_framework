#pragma once

#include <cstdint>
#include <exception>
#include <string>
#include <vector>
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
#include "plant_backend.hpp"
#include "morai_mapping.hpp"
#include "morai_msgs/msg/CtrlCmdPubSubTypes.hpp"
#include "morai_msgs/msg/EgoVehicleStatusPubSubTypes.hpp"
#include "morai_msgs/msg/LampsPubSubTypes.hpp"

namespace sils::backends {

class MoraiBackend : public IPlantBackend {
public:
    explicit MoraiBackend(MoraiConfig cfg = {}, int domain_id = 0)
        : cfg_(cfg), domain_id_(domain_id) {
        if (domain_id_ == 0) {
            domain_id_ = ResolveDomainId();
        }
        if (const char* v = std::getenv("SILS_MORAI_MSG_PKG")) cfg_.msg_pkg_name = v;
        if (const char* v = std::getenv("SILS_MORAI_CMD_TOPIC")) cfg_.cmd_topic = v;
        if (const char* v = std::getenv("SILS_MORAI_EGO_TOPIC")) cfg_.ego_topic = v;
        if (const char* v = std::getenv("SILS_MORAI_LAMPS_TOPIC")) cfg_.lamps_topic = v;
        if (const char* v = std::getenv("SILS_MORAI_LONGL_CMD_TYPE"); v != nullptr && v[0] != '\0') {
            try {
                std::size_t idx = 0;
                const std::string s(v);
                const int parsed = std::stoi(s, &idx);
                if (idx == s.size()) {
                    cfg_.longl_cmd_type = parsed;
                } else {
                    std::cerr << "Invalid integer for SILS_MORAI_LONGL_CMD_TYPE=\"" << v
                              << "\", using default " << cfg_.longl_cmd_type << std::endl;
                }
            } catch (const std::exception&) {
                std::cerr << "Invalid integer for SILS_MORAI_LONGL_CMD_TYPE=\"" << v
                          << "\", using default " << cfg_.longl_cmd_type << std::endl;
            }
        }
        if (const char* v = std::getenv("SILS_MORAI_STEER_MODE")) {
            cfg_.normalize_steer = (std::string(v) == "normalized");
        }
    }

    ~MoraiBackend() override {
        Shutdown();
    }

    const char* name() const override { return "morai"; }

    bool Initialize(std::string& error) override {
        using namespace eprosima::fastdds::dds;

        DomainParticipantQos pqos = DomainParticipantFactory::get_instance()->get_default_participant_qos();
        pqos.name("sils_morai_backend");
        ApplySilsParticipantQos(pqos);

        participant_ = DomainParticipantFactory::get_instance()->create_participant(domain_id_, pqos);
        if (!participant_) {
            error = "MoraiBackend: Failed to create DomainParticipant on domain " + std::to_string(domain_id_);
            return false;
        }

        publisher_ = participant_->create_publisher(PUBLISHER_QOS_DEFAULT);
        subscriber_ = participant_->create_subscriber(SUBSCRIBER_QOS_DEFAULT);
        if (!publisher_ || !subscriber_) {
            error = "MoraiBackend: Failed to create Publisher or Subscriber";
            Shutdown();
            return false;
        }

        DataWriterQos wqos = DATAWRITER_QOS_DEFAULT;
        wqos.reliability().kind = RELIABLE_RELIABILITY_QOS;
        wqos.history().kind = KEEP_LAST_HISTORY_QOS;
        wqos.history().depth = 1;

        DataReaderQos rqos = DATAREADER_QOS_DEFAULT;
        rqos.reliability().kind = BEST_EFFORT_RELIABILITY_QOS; // MORAI 시뮬레이터 브로드캐스트 매칭
        rqos.history().kind = KEEP_LAST_HISTORY_QOS;
        rqos.history().depth = 1;

        // 1. CtrlCmd Writer
        std::string cmd_type_name = cfg_.msg_pkg_name + "::msg::dds_::CtrlCmd_";
        TypeSupport ts_cmd(new morai_msgs::msg::CtrlCmdPubSubType());
        ts_cmd.register_type(participant_, cmd_type_name);
        topic_cmd_ = participant_->create_topic(cfg_.cmd_topic, cmd_type_name, TOPIC_QOS_DEFAULT);
        if (topic_cmd_) {
            writer_cmd_ = publisher_->create_datawriter(topic_cmd_, wqos);
        }

        // 2. Lamps Writer
        std::string lamps_type_name = cfg_.msg_pkg_name + "::msg::dds_::Lamps_";
        TypeSupport ts_lamps(new morai_msgs::msg::LampsPubSubType());
        ts_lamps.register_type(participant_, lamps_type_name);
        topic_lamps_ = participant_->create_topic(cfg_.lamps_topic, lamps_type_name, TOPIC_QOS_DEFAULT);
        if (topic_lamps_) {
            writer_lamps_ = publisher_->create_datawriter(topic_lamps_, wqos);
        }

        // 3. EgoVehicleStatus Reader
        std::string ego_type_name = cfg_.msg_pkg_name + "::msg::dds_::EgoVehicleStatus_";
        TypeSupport ts_ego(new morai_msgs::msg::EgoVehicleStatusPubSubType());
        ts_ego.register_type(participant_, ego_type_name);
        topic_ego_ = participant_->create_topic(cfg_.ego_topic, ego_type_name, TOPIC_QOS_DEFAULT);
        if (topic_ego_) {
            reader_ego_ = subscriber_->create_datareader(topic_ego_, rqos);
        }

        if (!writer_cmd_ || !reader_ego_) {
            error = "MoraiBackend: Failed to create CtrlCmd writer or EgoVehicleStatus reader";
            Shutdown();
            return false;
        }
        return true;
    }

    bool SendActuation(const VehicleActuationCommand& cmd) override {
        if (!writer_cmd_) return false;

        auto ctrl_cmd = ToMoraiCtrlCmd(cmd, cfg_);
        writer_cmd_->write(&ctrl_cmd);

        if (writer_lamps_) {
            auto lamps = ToMoraiLamps(cmd);
            writer_lamps_->write(&lamps);
        }
        return true;
    }

    std::vector<EgoStateSample> PollStates(int64_t /*dt_ns*/) override {
        std::vector<EgoStateSample> out;
        if (!reader_ego_) return out;

        using namespace eprosima::fastdds::dds;
        morai_msgs::msg::EgoVehicleStatus sample;
        SampleInfo info;

        while (reader_ego_->take_next_sample(&sample, &info) == RETCODE_OK) {
            if (info.valid_data) {
                out.push_back(FromMoraiEgoStatus(sample, cfg_, ++rx_seq_));
            }
        }
        return out;
    }

    void Shutdown() override {
        if (!participant_) return;

        if (reader_ego_ && subscriber_) subscriber_->delete_datareader(reader_ego_);
        reader_ego_ = nullptr;
        if (writer_cmd_ && publisher_) publisher_->delete_datawriter(writer_cmd_);
        writer_cmd_ = nullptr;
        if (writer_lamps_ && publisher_) publisher_->delete_datawriter(writer_lamps_);
        writer_lamps_ = nullptr;

        if (topic_ego_) participant_->delete_topic(topic_ego_);
        topic_ego_ = nullptr;
        if (topic_cmd_) participant_->delete_topic(topic_cmd_);
        topic_cmd_ = nullptr;
        if (topic_lamps_) participant_->delete_topic(topic_lamps_);
        topic_lamps_ = nullptr;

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
    MoraiConfig cfg_;
    int domain_id_ = 0;
    uint64_t rx_seq_ = 0;

    eprosima::fastdds::dds::DomainParticipant* participant_ = nullptr;
    eprosima::fastdds::dds::Publisher* publisher_ = nullptr;
    eprosima::fastdds::dds::Subscriber* subscriber_ = nullptr;

    eprosima::fastdds::dds::Topic* topic_cmd_ = nullptr;
    eprosima::fastdds::dds::Topic* topic_lamps_ = nullptr;
    eprosima::fastdds::dds::Topic* topic_ego_ = nullptr;

    eprosima::fastdds::dds::DataWriter* writer_cmd_ = nullptr;
    eprosima::fastdds::dds::DataWriter* writer_lamps_ = nullptr;
    eprosima::fastdds::dds::DataReader* reader_ego_ = nullptr;
};

} // namespace sils::backends
