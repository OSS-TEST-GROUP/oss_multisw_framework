// domain_agent 의 DDS 경로 — Initialize, 상태 토픽 발행, 요청 토픽 수신.
//
// 원격 rosbridge 대신 **에이전트 자신의 participant** 에 테스트용 reader/writer 를 붙인다.
// 같은 participant 안의 매칭은 네트워크 discovery 를 거치지 않으므로 유닛 레인에서도
// 결정적이다(다른 프로세스·호스트와 섞이지 않게 도메인도 따로 쓴다).
#include <gtest/gtest.h>

#include <fastdds/dds/domain/DomainParticipantFactory.hpp>
#include <fastdds/dds/subscriber/SampleInfo.hpp>
#include <fastdds/dds/topic/TopicDescription.hpp>
#include <fastdds/dds/xtypes/dynamic_types/DynamicData.hpp>
#include <fastdds/dds/xtypes/dynamic_types/DynamicDataFactory.hpp>

#include <chrono>
#include <thread>
#include <vector>

#include "TestUtil.h"
#include "domain_agent.h"

using namespace eprosima::fastdds::dds;
using domain_agent_test::EnvGuard;
using domain_agent_test::FakeDocker;
using domain_agent_test::ReadAll;
using domain_agent_test::TempDir;
using domain_agent_test::WriteAll;

namespace {

// 다른 유닛/통합 테스트(137 등)·실 스택(42)과 겹치지 않는 도메인
constexpr const char* kTestRosDomain = "211";

/** [pred] 가 참이 될 때까지 최대 [timeout] 동안 기다린다. */
template <typename Pred>
bool WaitUntil(Pred pred, std::chrono::milliseconds timeout = std::chrono::milliseconds(5000)) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return pred();
}

}  // namespace

class DomainAgentDdsTest : public ::testing::Test {
  protected:
    void TearDown() override {
        // DomainAgent 는 소멸자에서 DDS 엔티티를 정리하지 않는다(프로세스 수명 데몬) — 테스트가 치운다
        if (agent_.participant_) {
            agent_.participant_->delete_contained_entities();
            DomainParticipantFactory::get_instance()->delete_participant(agent_.participant_);
            agent_.participant_ = nullptr;
        }
    }

    /** 에이전트 participant 에 붙인 상태 토픽 reader 로 latch 된 마지막 상태를 읽는다. */
    std::string TakeState() {
        auto* desc = agent_.participant_->lookup_topicdescription("rt/mmf/domain/state");
        DataReaderQos qos = DATAREADER_QOS_DEFAULT;
        qos.reliability().kind = RELIABLE_RELIABILITY_QOS;
        qos.durability().kind = TRANSIENT_LOCAL_DURABILITY_QOS;
        DataReader* reader = agent_.subscriber_->create_datareader(desc, qos);
        std::string body;
        WaitUntil([&] {
            DynamicData::_ref_type data = DynamicDataFactory::get_instance()->create_data(agent_.string_type_);
            SampleInfo info;
            if (reader->take_next_sample(&data, &info) != RETCODE_OK || !info.valid_data) return false;
            data->get_string_value(body, data->get_member_id_by_name("data"));
            return true;
        });
        agent_.subscriber_->delete_datareader(reader);
        return body;
    }

    /** rosbridge 처럼 요청 토픽에 문자열 하나를 쓴다. */
    void SendRequest(const std::string& payload) {
        auto* topic = dynamic_cast<Topic*>(agent_.participant_->lookup_topicdescription("rt/mmf/domain/set"));
        ASSERT_NE(topic, nullptr);
        DataWriterQos qos = DATAWRITER_QOS_DEFAULT;
        qos.reliability().kind = RELIABLE_RELIABILITY_QOS;
        qos.durability().kind = TRANSIENT_LOCAL_DURABILITY_QOS;
        DataWriter* writer = agent_.publisher_->create_datawriter(topic, qos);
        ASSERT_NE(writer, nullptr);
        DynamicData::_ref_type data = DynamicDataFactory::get_instance()->create_data(agent_.string_type_);
        data->set_string_value(data->get_member_id_by_name("data"), payload);
        ASSERT_EQ(writer->write(&data), RETCODE_OK);
        writes_.push_back(writer);
    }

    TempDir dir_;
    FakeDocker docker_;
    EnvGuard ros_{"ROS_DOMAIN_ID", std::string(kTestRosDomain)};
    EnvGuard dds_{"MMF_DDS_DOMAIN_ID", std::string("5")};
    EnvGuard workload_{"MMF_WORKLOAD_ENV_FILE", std::nullopt};
    DomainAgent agent_;
    std::vector<DataWriter*> writes_;
};

TEST_F(DomainAgentDdsTest, BadIdlRootFailsInitialize) {
    EXPECT_FALSE(agent_.Initialize(dir_.File("no-idl"), dir_.File("domain.env")));
    EXPECT_EQ(agent_.state_writer_, nullptr);
    // 상태를 발행할 수 없을 때도 PublishState 는 조용히 돌아온다
    agent_.PublishState("ignored");
}

TEST_F(DomainAgentDdsTest, InitializePublishesStartedStateWithFileAndRunningDomain) {
    WriteAll(dir_.File("domain.env"), "DDS_DOMAIN_ID=5\nROS_DOMAIN_ID=211\nOSS_WORKLOAD_MODE=k3s\n");
    ASSERT_TRUE(agent_.Initialize(DOMAIN_AGENT_TEST_IDL_ROOT, dir_.File("domain.env")));
    EXPECT_EQ(agent_.participant_->get_domain_id(), 211u);
    // 옛 모드 파일은 도메인 파일 옆 workload.env
    EXPECT_EQ(agent_.workload_path_, dir_.File("workload.env"));
    EXPECT_EQ(TakeState(),
              "file_dds=5;file_ros=211;file_mode=k3s;running_dds=5;running_ros=211;note=started");
}

TEST_F(DomainAgentDdsTest, RequestTopicIsAppliedAndStateReportsIt) {
    WriteAll(dir_.File("domain.env"), "DDS_DOMAIN_ID=5\nROS_DOMAIN_ID=211\nOSS_WORKLOAD_MODE=k3s\n");
    ASSERT_TRUE(agent_.Initialize(DOMAIN_AGENT_TEST_IDL_ROOT, dir_.File("domain.env")));

    SendRequest("DDS_DOMAIN_ID=9 ROS_DOMAIN_ID=10");
    ASSERT_TRUE(WaitUntil([&] {
        return SummarizeConfigFiles(ReadAll(dir_.File("domain.env")), "") ==
               "file_dds=9;file_ros=10;file_mode=k3s";
    }));
    // 파일은 바뀌었지만 이 프로세스는 아직 옛 도메인으로 돈다 → 재생성 필요
    EXPECT_EQ(TakeState(),
              "file_dds=9;file_ros=10;file_mode=k3s;running_dds=5;running_ros=211;"
              "note=applied(direct): needs container recreate");
}

TEST_F(DomainAgentDdsTest, RejectedAndModeRequestsAreReportedOnStateTopic) {
    WriteAll(dir_.File("domain.env"), "DDS_DOMAIN_ID=5\nROS_DOMAIN_ID=211\n");
    ASSERT_TRUE(agent_.Initialize(DOMAIN_AGENT_TEST_IDL_ROOT, dir_.File("domain.env")));

    agent_.HandleRequest("OSS_WORKLOAD_MODE=podman");
    EXPECT_NE(TakeState().find(";note=rejected: OSS_WORKLOAD_MODE"), std::string::npos);

    agent_.HandleRequest("OSS_WORKLOAD_MODE=docker");
    EXPECT_NE(TakeState().find("file_mode=docker;running_dds=5;running_ros=211;"
                               "note=applied(direct): workload mode docker"),
              std::string::npos);

    // 사람이 파일을 직접 고치면 주기 확인이 다시 알린다
    WriteAll(dir_.File("domain.env"), "DDS_DOMAIN_ID=5\nROS_DOMAIN_ID=211\nOSS_WORKLOAD_MODE=k3s\n");
    EXPECT_TRUE(agent_.RepublishIfFilesChanged());
    EXPECT_NE(TakeState().find("file_mode=k3s;running_dds=5;running_ros=211;note=file-changed"),
              std::string::npos);
}

TEST_F(DomainAgentDdsTest, WriteFailureAndUnknownRunningDomainAreReported) {
    EnvGuard no_mmf("MMF_DDS_DOMAIN_ID", std::nullopt);
    EnvGuard no_dds("DDS_DOMAIN_ID", std::nullopt);
    // 파일 이름만 주면(디렉터리 없음) 옛 모드 파일은 현재 디렉터리 기준
    ASSERT_TRUE(agent_.Initialize(DOMAIN_AGENT_TEST_IDL_ROOT, "domain.env"));
    EXPECT_EQ(agent_.workload_path_, "./workload.env");
    agent_.env_path_ = dir_.File("not-mounted/domain.env");  // 직접·docker 모두 실패하게

    agent_.HandleRequest("DDS_DOMAIN_ID=1 ROS_DOMAIN_ID=2");
    const std::string state = TakeState();
    EXPECT_NE(state.find("file_dds=?;file_ros=?;file_mode=?;running_dds=?;running_ros=211;"
                         "note=write-failed: direct="),
              std::string::npos)
        << state;
}

TEST_F(DomainAgentDdsTest, LegacyModeFilePathFromEnvAndDdsDomainFallback) {
    EnvGuard workload("MMF_WORKLOAD_ENV_FILE", dir_.File("legacy.env"));
    EnvGuard no_mmf("MMF_DDS_DOMAIN_ID", std::nullopt);
    EnvGuard dds("DDS_DOMAIN_ID", std::string("6"));
    EnvGuard no_ros("ROS_DOMAIN_ID", std::nullopt);  // 없으면 도메인 0
    WriteAll(dir_.File("domain.env"), "DDS_DOMAIN_ID=6\nROS_DOMAIN_ID=0\n");
    WriteAll(dir_.File("legacy.env"), "OSS_WORKLOAD_MODE=docker\n");
    ASSERT_TRUE(agent_.Initialize(DOMAIN_AGENT_TEST_IDL_ROOT, dir_.File("domain.env")));
    EXPECT_EQ(agent_.participant_->get_domain_id(), 0u);
    EXPECT_EQ(agent_.workload_path_, dir_.File("legacy.env"));
    EXPECT_EQ(TakeState(),
              "file_dds=6;file_ros=0;file_mode=docker;running_dds=6;running_ros=?;note=started");
}
