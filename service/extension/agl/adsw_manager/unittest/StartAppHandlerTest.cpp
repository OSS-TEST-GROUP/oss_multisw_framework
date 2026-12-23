#include <gtest/gtest.h>
#include <sstream>
#include <thread>
#include <chrono>
#include <atomic>
#include <gmock/gmock.h>
#include "TestPrinter.hpp"

#define private public
#include "StartAppHandler.hpp"
#undef private

#include <fastdds/dds/domain/DomainParticipant.hpp>
#include <fastdds/dds/domain/DomainParticipantFactory.hpp>
#include <fastdds/dds/publisher/Publisher.hpp>
#include <fastdds/dds/subscriber/Subscriber.hpp>

#include "lifecycle/StartServiceRequestPubSubTypes.hpp"
#include "../common/AppUtils.hpp"

using namespace adsw_manager::agl;
using namespace eprosima::fastdds::dds;

class StartAppHandlerTest : public ::testing::Test {
protected:
    static DomainParticipant* participant_;
    static Publisher* publisher_;
    static Subscriber* subscriber_;

    StartAppHandler test_handler;
    StartAppHandler::RequestCallback cb = [](const lifecyclemgr::StartServiceRequest&) {};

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

DomainParticipant* StartAppHandlerTest::participant_ = nullptr;
Publisher*        StartAppHandlerTest::publisher_   = nullptr;
Subscriber*       StartAppHandlerTest::subscriber_  = nullptr;

// ----------------------------- Initialize: success 경로 -----------------------------

TEST_F(StartAppHandlerTest, StartAppHandler_Initialize_Succeeds_WithValidArgs) {
    EXPECT_TRUE(test_handler.Initialize(participant_, publisher_, subscriber_, cb));
}

// ----------------------------- Initialize: 실패 경로들 -----------------------------

TEST_F(StartAppHandlerTest, Initialize_Fails_WhenParticipantIsNull) {
    StartAppHandler handler;
    EXPECT_FALSE(handler.Initialize(nullptr, publisher_, subscriber_, cb));
}

TEST_F(StartAppHandlerTest, Initialize_Fails_WhenPublisherIsNull) {
    StartAppHandler handler;
    EXPECT_FALSE(handler.Initialize(participant_, nullptr, subscriber_, cb));
}

TEST_F(StartAppHandlerTest, Initialize_Fails_WhenSubscriberIsNull) {
    StartAppHandler handler;
    EXPECT_FALSE(handler.Initialize(participant_, publisher_, nullptr, cb));
}

TEST_F(StartAppHandlerTest, Initialize_Fails_WhenCallbackIsEmpty) {
    StartAppHandler handler;
    StartAppHandler::RequestCallback empty_cb;  // std::function 비어 있는 상태

    EXPECT_FALSE(handler.Initialize(participant_, publisher_, subscriber_, empty_cb));
}

// ----------------------------- PublishResponse: 성공 경로 -----------------------------

TEST_F(StartAppHandlerTest, StartAppHandler_PublishResponse_Succeeds_AfterInitialize) {
    ASSERT_TRUE(test_handler.Initialize(participant_, publisher_, subscriber_, cb))
        << "Initialize failed -> writer_가 nullptr일 가능성 큼";

    lifecyclemgr::StartServiceResponse res;
    res.ret_code(lifecyclemgr::ReturnCode::SUCCESS);

    EXPECT_TRUE(test_handler.PublishResponse(res));
}

// ----------------------------- Destructor: null 포인터 브랜치 -----------------------------

TEST_F(StartAppHandlerTest, Destructor_WhenNoReaderWriterOrTopics_DoesNotCrash) {
    StartAppHandler handler;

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
// 리스너는 StartAppHandler.hpp 의 private 중첩 클래스다. Initialize() 가 DataReader 에 물려
// 두지만, 어떤 테스트도 샘플을 실제로 흘려보내지 않아 on_data_available 본문
// 6 줄이 통째로 미커버였다(StartAppHandler.hpp 라인 커버리지 25%).
// 여기서는 핸들러가 만든 요청 토픽에 writer 를 붙여 샘플 1 건을 써 넣고,
// 콜백이 호출되는지 확인한다 — take_next_sample → valid_data → callback_ 까지.
TEST_F(StartAppHandlerTest, RequestListener_DeliversSampleToCallback) {
    std::atomic<int> hits{0};
    StartAppHandler::RequestCallback counting =
        [&hits](const lifecyclemgr::StartServiceRequest&) { ++hits; };

    ASSERT_TRUE(test_handler.Initialize(participant_, publisher_, subscriber_, counting));
    ASSERT_NE(nullptr, test_handler.req_topic_);

    // 핸들러가 만든 그 토픽에 그대로 붙는다(타입·이름 불일치 여지를 없앤다).
    DataWriter* writer =
        publisher_->create_datawriter(test_handler.req_topic_, DATAWRITER_QOS_DEFAULT, nullptr);
    ASSERT_NE(nullptr, writer);

    std::this_thread::sleep_for(std::chrono::milliseconds(300));   // 디스커버리

    lifecyclemgr::StartServiceRequest req;
    ASSERT_EQ(RETCODE_OK, writer->write(static_cast<void*>(&req)));

    for (int i = 0; i < 100 && hits.load() == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_GT(hits.load(), 0) << "리스너가 샘플을 전달하지 못했다";

    publisher_->delete_datawriter(writer);
}

// ============================================================================
// common/AppUtils.hpp — 로그용 스트림 연산자
// ============================================================================
//
// ServiceState 의 operator<< 는 NOT_RUNNING / RUNNING 두 갈래만 실행되고 있었다
// (AppUtils.hpp 라인 커버리지 47.8%). 나머지 상태와 default 갈래를 태운다.
// 로그 문자열은 장애 분석 때 읽는 값이라 문자열 자체를 고정해 둔다.

namespace {

std::string ToStr(lifecyclemgr::ServiceState s) {
    std::ostringstream os;
    os << s;
    return os.str();
}

std::string ToStr(lifecyclemgr::ReturnCode c) {
    std::ostringstream os;
    os << c;
    return os.str();
}

}  // namespace

TEST(AppUtilsStreamOperators, ServiceState_AllEnumerators) {
    EXPECT_EQ("NOT_RUNNING",         ToStr(lifecyclemgr::ServiceState::NOT_RUNNING));
    EXPECT_EQ("INITIALIZING",        ToStr(lifecyclemgr::ServiceState::INITIALIZING));
    EXPECT_EQ("RUNNING",             ToStr(lifecyclemgr::ServiceState::RUNNING));
    EXPECT_EQ("RUNNING_NO_RESPONSE", ToStr(lifecyclemgr::ServiceState::RUNNING_NO_RESPONSE));
    EXPECT_EQ("TERMINATING",         ToStr(lifecyclemgr::ServiceState::TERMINATING));
}

TEST(AppUtilsStreamOperators, ServiceState_UnknownEnumerator_FallsToDefault) {
    // 열거형 범위 밖 — 방어 갈래(default)를 타는 유일한 방법.
    EXPECT_EQ("INVALID_STATE", ToStr(static_cast<lifecyclemgr::ServiceState>(0x7F)));
}

TEST(AppUtilsStreamOperators, ReturnCode_AllEnumeratorsAndDefault) {
    EXPECT_EQ("SUCCESS",      ToStr(lifecyclemgr::ReturnCode::SUCCESS));
    EXPECT_EQ("FAILED",       ToStr(lifecyclemgr::ReturnCode::FAILED));
    EXPECT_EQ("UNKNOWN_CODE", ToStr(static_cast<lifecyclemgr::ReturnCode>(0x7F)));
}

// lifecyclemgr::operator< (Service 정렬용) — std::set/sort 에서 쓰인다.
TEST(AppUtilsStreamOperators, ServiceLessThan_OrdersByName) {
    lifecyclemgr::Service a;
    lifecyclemgr::Service b;
    a.name("aaa");
    b.name("bbb");

    EXPECT_TRUE(a < b);
    EXPECT_FALSE(b < a);
}
