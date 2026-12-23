#pragma once

#include <cstdint>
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
#include "vehicle_wire.hpp"

namespace sils::backends {

class CanonicalDdsBackend : public IPlantBackend {
public:
    explicit CanonicalDdsBackend(int domain_id = 0,
                                 std::string in_topic = "sils/ego/state",
                                 std::string out_topic = "sils/ego/cmd")
        : domain_id_(domain_id), in_topic_(std::move(in_topic)), out_topic_(std::move(out_topic)),
          codec_("canonical_backend") {
        if (domain_id_ == 0) {
            domain_id_ = ResolveDomainId();
        }
        if (const char* v = std::getenv("SILS_CANONICAL_IN_TOPIC")) in_topic_ = v;
        if (const char* v = std::getenv("SILS_CANONICAL_OUT_TOPIC")) out_topic_ = v;
    }

    ~CanonicalDdsBackend() override {
        Shutdown();
    }

    const char* name() const override { return "canonical"; }

    bool Initialize(std::string& error) override {
        using namespace eprosima::fastdds::dds;

        DomainParticipantQos pqos = DomainParticipantFactory::get_instance()->get_default_participant_qos();
        pqos.name("sils_canonical_backend");
        ApplySilsParticipantQos(pqos);

        participant_ = DomainParticipantFactory::get_instance()->create_participant(domain_id_, pqos);
        if (!participant_) {
            error = "CanonicalDdsBackend: Failed to create DomainParticipant on domain " + std::to_string(domain_id_);
            return false;
        }

        codec_.RegisterTypes(participant_);

        publisher_ = participant_->create_publisher(PUBLISHER_QOS_DEFAULT);
        subscriber_ = participant_->create_subscriber(SUBSCRIBER_QOS_DEFAULT);
        if (!publisher_ || !subscriber_) {
            error = "CanonicalDdsBackend: Failed to create Publisher or Subscriber";
            Shutdown();
            return false;
        }

        DataWriterQos wqos = DATAWRITER_QOS_DEFAULT;
        wqos.reliability().kind = RELIABLE_RELIABILITY_QOS;
        wqos.history().kind = KEEP_LAST_HISTORY_QOS;
        wqos.history().depth = 1;

        DataReaderQos rqos = DATAREADER_QOS_DEFAULT;
        rqos.reliability().kind = BEST_EFFORT_RELIABILITY_QOS;
        rqos.history().kind = KEEP_LAST_HISTORY_QOS;
        rqos.history().depth = 1;

        topic_out_ = participant_->create_topic(out_topic_, codec_.control_type_name(), TOPIC_QOS_DEFAULT);
        if (topic_out_) {
            writer_out_ = publisher_->create_datawriter(topic_out_, wqos);
        }

        topic_in_ = participant_->create_topic(in_topic_, codec_.state_type_name(), TOPIC_QOS_DEFAULT);
        if (topic_in_) {
            reader_in_ = subscriber_->create_datareader(topic_in_, rqos);
        }

        if (!writer_out_ || !reader_in_) {
            error = "CanonicalDdsBackend: Failed to create VehicleControl writer or EgoState reader";
            Shutdown();
            return false;
        }
        return true;
    }

    bool SendActuation(const VehicleActuationCommand& cmd) override {
        if (!writer_out_) return false;
        VehicleControlSample sample;
        sample.seq = cmd.seq;
        sample.stamp_ns = cmd.stamp_ns;
        sample.steering_angle = cmd.steering_tire_angle;
        sample.acceleration = cmd.acceleration;
        sample.gear = cmd.gear;

        codec_.PublishControl(writer_out_, sample);
        return true;
    }

    std::vector<EgoStateSample> PollStates(int64_t /*dt_ns*/) override {
        if (!reader_in_) return {};
        return codec_.TakeState(reader_in_);
    }

    void Shutdown() override {
        if (!participant_) return;

        if (reader_in_ && subscriber_) subscriber_->delete_datareader(reader_in_);
        reader_in_ = nullptr;
        if (writer_out_ && publisher_) publisher_->delete_datawriter(writer_out_);
        writer_out_ = nullptr;

        if (topic_in_) participant_->delete_topic(topic_in_);
        topic_in_ = nullptr;
        if (topic_out_) participant_->delete_topic(topic_out_);
        topic_out_ = nullptr;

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
    int domain_id_ = 0;
    std::string in_topic_;
    std::string out_topic_;
    VehicleWireCodec codec_;

    eprosima::fastdds::dds::DomainParticipant* participant_ = nullptr;
    eprosima::fastdds::dds::Publisher* publisher_ = nullptr;
    eprosima::fastdds::dds::Subscriber* subscriber_ = nullptr;

    eprosima::fastdds::dds::Topic* topic_in_ = nullptr;
    eprosima::fastdds::dds::Topic* topic_out_ = nullptr;

    eprosima::fastdds::dds::DataReader* reader_in_ = nullptr;
    eprosima::fastdds::dds::DataWriter* writer_out_ = nullptr;
};

} // namespace sils::backends
