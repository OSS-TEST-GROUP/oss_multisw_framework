#include <gtest/gtest.h>
#include <thread>
#include <chrono>
#include <atomic>
#include <gmock/gmock.h>
#include "TestPrinter.hpp"

#define private public
#include "AppStateHandler.hpp"
#undef private

#include <fastdds/dds/domain/DomainParticipant.hpp>
#include <fastdds/dds/domain/DomainParticipantFactory.hpp>
#include <fastdds/dds/publisher/Publisher.hpp>
#include <fastdds/dds/subscriber/Subscriber.hpp>

#include "lifecycle/GetServiceStateRequestPubSubTypes.hpp"

#include "../common/AppUtils.hpp"

using namespace adsw_manager::agl;
using namespace eprosima::fastdds::dds;

class AppStateHandlerTest : public ::testing::Test {
protected:
    static DomainParticipant* participant_;
    static Publisher* publisher_;
    static Subscriber* subscriber_;

    AppStateHandler test_handler;
    AppStateHandler::RequestCallback cb = [](const lifecyclemgr::GetServiceStateRequest&){};

    static void SetUpTestSuite() {
        DomainParticipantQos qos;
        participant_ = DomainParticipantFactory::get_instance()->create_participant(0, qos);
        ASSERT_NE(nullptr, participant_);

        publisher_   = participant_->create_publisher(PUBLISHER_QOS_DEFAULT, nullptr);
        ASSERT_NE(nullptr, publisher_);
        subscriber_  = participant_->create_subscriber(SUBSCRIBER_QOS_DEFAULT, nullptr);
        ASSERT_NE(nullptr, subscriber_);
    }

    static void TearDownTestSuite() {
        if (participant_) {
            if (publisher_) { participant_->delete_publisher(publisher_); publisher_ = nullptr; }
            if (subscriber_) { participant_->delete_subscriber(subscriber_); subscriber_ = nullptr; }
            DomainParticipantFactory::get_instance()->delete_participant(participant_);
            participant_ = nullptr;
        }
    }
};

DomainParticipant* AppStateHandlerTest::participant_ = nullptr;
Publisher* AppStateHandlerTest::publisher_ = nullptr;
Subscriber* AppStateHandlerTest::subscriber_ = nullptr;

// ----------------------------- Initialize -----------------------------

TEST_F(AppStateHandlerTest, AppStateHandler_Initialize) {

    EXPECT_TRUE(test_handler.Initialize(participant_, publisher_, subscriber_, cb));

}

// ----------------------------- PublishResponse -----------------------------

TEST_F(AppStateHandlerTest, AppStateHandler_Publish) {

    ASSERT_TRUE(test_handler.Initialize(participant_, publisher_, subscriber_, cb))
        << "Initialize failed -> writer_가 nullptr일 가능성 큼";

    lifecyclemgr::GetServiceStateResponse res;
    res.service_list().push_back("test");
    res.service_state_list().push_back(lifecyclemgr::ServiceState::RUNNING);

    EXPECT_TRUE(test_handler.PublishResponse(res));

}

TEST_F(AppStateHandlerTest, Destructor_WhenReaderAndWriterAreNull_DoesNotCrash) {
    AppStateHandler handler;
    
    handler.participant_ = participant_;
    handler.publisher_   = publisher_;
    handler.subscriber_  = subscriber_;

    handler.req_topic_ = nullptr;
    handler.res_topic_ = nullptr;
    handler.reader_    = nullptr;
    handler.writer_    = nullptr;
}

// ============================================================================
// RequestListener::on_data_available — 실제 수신 경로
// ============================================================================
//
// 리스너는 AppStateHandler.hpp 의 private 중첩 클래스다. Initialize() 가 DataReader 에 물려
// 두지만, 어떤 테스트도 샘플을 실제로 흘려보내지 않아 on_data_available 본문
// 6 줄이 통째로 미커버였다(AppStateHandler.hpp 라인 커버리지 25%).
// 여기서는 핸들러가 만든 요청 토픽에 writer 를 붙여 샘플 1 건을 써 넣고,
// 콜백이 호출되는지 확인한다 — take_next_sample → valid_data → callback_ 까지.
TEST_F(AppStateHandlerTest, RequestListener_DeliversSampleToCallback) {
    std::atomic<int> hits{0};
    AppStateHandler::RequestCallback counting =
        [&hits](const lifecyclemgr::GetServiceStateRequest&) { ++hits; };

    ASSERT_TRUE(test_handler.Initialize(participant_, publisher_, subscriber_, counting));
    ASSERT_NE(nullptr, test_handler.req_topic_);

    // 핸들러가 만든 그 토픽에 그대로 붙는다(타입·이름 불일치 여지를 없앤다).
    DataWriter* writer =
        publisher_->create_datawriter(test_handler.req_topic_, DATAWRITER_QOS_DEFAULT, nullptr);
    ASSERT_NE(nullptr, writer);

    std::this_thread::sleep_for(std::chrono::milliseconds(300));   // 디스커버리

    lifecyclemgr::GetServiceStateRequest req;
    ASSERT_EQ(RETCODE_OK, writer->write(static_cast<void*>(&req)));

    for (int i = 0; i < 100 && hits.load() == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_GT(hits.load(), 0) << "리스너가 샘플을 전달하지 못했다";

    publisher_->delete_datawriter(writer);
}
