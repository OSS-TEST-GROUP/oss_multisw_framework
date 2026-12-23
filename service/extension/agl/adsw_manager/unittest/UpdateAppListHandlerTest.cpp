#include <gtest/gtest.h>
#include <thread>
#include <chrono>
#include <atomic>
#include <gmock/gmock.h>
#include "TestPrinter.hpp"

#define private public
#include "UpdateAppListHandler.hpp"
#undef private

#include <fastdds/dds/domain/DomainParticipant.hpp>
#include <fastdds/dds/domain/DomainParticipantFactory.hpp>
#include <fastdds/dds/publisher/Publisher.hpp>
#include <fastdds/dds/subscriber/Subscriber.hpp>

#include "lifecycle/UpdateServiceListRequestPubSubTypes.hpp"
#include "../common/AppUtils.hpp"

using namespace adsw_manager::agl;
using namespace eprosima::fastdds::dds;

class UpdateAppListHandlerTest : public ::testing::Test {
protected:
    static DomainParticipant* participant_;
    static Publisher*        publisher_;
    static Subscriber*       subscriber_;

    UpdateAppListHandler test_handler;
    UpdateAppListHandler::RequestCallback cb =
        [](const lifecyclemgr::UpdateServiceListResponse&) {};

    static void SetUpTestSuite() {
        DomainParticipantQos qos;
        participant_ = DomainParticipantFactory::get_instance()->create_participant(0, qos);
        ASSERT_NE(nullptr, participant_);

        publisher_  = participant_->create_publisher(PUBLISHER_QOS_DEFAULT, nullptr);
        ASSERT_NE(nullptr, publisher_);
        subscriber_ = participant_->create_subscriber(SUBSCRIBER_QOS_DEFAULT, nullptr);
        ASSERT_NE(nullptr, subscriber_);
    }

    static void TearDownTestSuite() {
        if (participant_) {
            if (publisher_)  { participant_->delete_publisher(publisher_);  publisher_  = nullptr; }
            if (subscriber_) { participant_->delete_subscriber(subscriber_); subscriber_ = nullptr; }
            DomainParticipantFactory::get_instance()->delete_participant(participant_);
            participant_ = nullptr;
        }
    }
};

DomainParticipant* UpdateAppListHandlerTest::participant_ = nullptr;
Publisher*        UpdateAppListHandlerTest::publisher_   = nullptr;
Subscriber*       UpdateAppListHandlerTest::subscriber_  = nullptr;

// ----------------------------- Initialize: 성공 경로 -----------------------------

TEST_F(UpdateAppListHandlerTest, Initialize_Succeeds_WithValidArgs) {
    EXPECT_TRUE(test_handler.Initialize(participant_, publisher_, subscriber_, cb));
}

// ----------------------------- Initialize: 실패 경로들 -----------------------------

TEST_F(UpdateAppListHandlerTest, Initialize_Fails_WhenParticipantIsNull) {
    UpdateAppListHandler handler;
    EXPECT_FALSE(handler.Initialize(nullptr, publisher_, subscriber_, cb));
}

TEST_F(UpdateAppListHandlerTest, Initialize_Fails_WhenPublisherIsNull) {
    UpdateAppListHandler handler;
    EXPECT_FALSE(handler.Initialize(participant_, nullptr, subscriber_, cb));
}

TEST_F(UpdateAppListHandlerTest, Initialize_Fails_WhenSubscriberIsNull) {
    UpdateAppListHandler handler;
    EXPECT_FALSE(handler.Initialize(participant_, publisher_, nullptr, cb));
}

TEST_F(UpdateAppListHandlerTest, Initialize_Fails_WhenCallbackIsEmpty) {
    UpdateAppListHandler handler;
    UpdateAppListHandler::RequestCallback empty_cb;  // 비어있는 std::function

    EXPECT_FALSE(handler.Initialize(participant_, publisher_, subscriber_, empty_cb));
}

// ----------------------------- Publish: 성공 경로 -----------------------------

TEST_F(UpdateAppListHandlerTest, Publish_Succeeds_AfterInitialize) {
    ASSERT_TRUE(test_handler.Initialize(participant_, publisher_, subscriber_, cb))
        << "Initialize failed -> writer_가 nullptr일 가능성 큼";

    lifecyclemgr::UpdateServiceListRequest req;

    lifecyclemgr::Service s;
    s.name("adsw_monitor");
    req.service_list().push_back(s);

    EXPECT_TRUE(test_handler.Publish(req));
}

// ----------------------------- Destructor: null 포인터 브랜치 -----------------------------

TEST_F(UpdateAppListHandlerTest, Destructor_WhenNoReaderWriterOrTopics_DoesNotCrash) {
    UpdateAppListHandler handler;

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
// 리스너는 UpdateAppListHandler.hpp 의 private 중첩 클래스다. Initialize() 가 DataReader 에 물려
// 두지만, 어떤 테스트도 샘플을 실제로 흘려보내지 않아 on_data_available 본문
// 6 줄이 통째로 미커버였다(UpdateAppListHandler.hpp 라인 커버리지 25%).
//
// ⚠ 이 핸들러만 방향이 반대다. 나머지 셋은 Request 를 구독하고 Response 를 발행하는데,
//    UpdateAppListHandler 는 Request 를 **발행**하고 Response 를 **구독**한다
//    (reader_ 가 res_topic_ 에 붙는다). 그래서 콜백 인자도 Response 다.
TEST_F(UpdateAppListHandlerTest, RequestListener_DeliversSampleToCallback) {
    std::atomic<int> hits{0};
    UpdateAppListHandler::RequestCallback counting =
        [&hits](const lifecyclemgr::UpdateServiceListResponse&) { ++hits; };

    ASSERT_TRUE(test_handler.Initialize(participant_, publisher_, subscriber_, counting));
    ASSERT_NE(nullptr, test_handler.res_topic_);

    // 핸들러가 만든 그 토픽에 그대로 붙는다(타입·이름 불일치 여지를 없앤다).
    DataWriter* writer =
        publisher_->create_datawriter(test_handler.res_topic_, DATAWRITER_QOS_DEFAULT, nullptr);
    ASSERT_NE(nullptr, writer);

    std::this_thread::sleep_for(std::chrono::milliseconds(300));   // 디스커버리

    lifecyclemgr::UpdateServiceListResponse resp;
    ASSERT_EQ(RETCODE_OK, writer->write(static_cast<void*>(&resp)));

    for (int i = 0; i < 100 && hits.load() == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_GT(hits.load(), 0) << "리스너가 샘플을 전달하지 못했다";

    publisher_->delete_datawriter(writer);
}
