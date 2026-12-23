#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include "TestPrinter.hpp"

#define private public
#include "NotifyAppStateWriter.hpp"
#undef private

#include <fastdds/dds/domain/DomainParticipant.hpp>
#include <fastdds/dds/domain/DomainParticipantFactory.hpp>
#include <fastdds/dds/publisher/Publisher.hpp>
#include <fastdds/dds/subscriber/Subscriber.hpp>

#include "lifecycle/NotifyServiceStatePubSubTypes.hpp"

#include "../common/AppUtils.hpp"

using namespace adsw_manager::agl;
using namespace eprosima::fastdds::dds;

class NotifyAppStateWriterTest : public ::testing::Test {
protected:
    NotifyAppStateWriter test_writer;
    static DomainParticipant* participant_;
    static Publisher* publisher_;

    static void SetUpTestSuite() {
        DomainParticipantQos qos;
        participant_ = DomainParticipantFactory::get_instance()->create_participant(0, qos);
        ASSERT_NE(nullptr, participant_);

        publisher_   = participant_->create_publisher(PUBLISHER_QOS_DEFAULT, nullptr);
        ASSERT_NE(nullptr, publisher_);
    }

    static void TearDownTestSuite() {
        if (participant_) {
            if (publisher_) { participant_->delete_publisher(publisher_); publisher_ = nullptr; }
            DomainParticipantFactory::get_instance()->delete_participant(participant_);
            participant_ = nullptr;
        }
    }
};

DomainParticipant* NotifyAppStateWriterTest::participant_ = nullptr;
Publisher* NotifyAppStateWriterTest::publisher_ = nullptr;

// ----------------------------- Initialize -----------------------------

TEST_F(NotifyAppStateWriterTest, NotifyAppStateWriter_Initialize) {

    EXPECT_TRUE(test_writer.Initialize(publisher_, participant_));

}

// ----------------------------- Publish -----------------------------

TEST_F(NotifyAppStateWriterTest, NotifyAppStateWriter_Publish) {

    ASSERT_TRUE(test_writer.Initialize(publisher_, participant_))
        << "Initialize failed -> writer_가 nullptr일 가능성 큼";

    lifecyclemgr::NotifyServiceState msg;
    msg.service_list().push_back("hello");
    msg.service_state_list().push_back(lifecyclemgr::ServiceState::NOT_RUNNING);

    EXPECT_TRUE(test_writer.Publish(msg));

}

// ----------------------------- Initialize (failure: null args) -----------------------------

TEST_F(NotifyAppStateWriterTest, Initialize_Fails_WhenParticipantIsNull) {
    NotifyAppStateWriter writer;

    EXPECT_FALSE(writer.Initialize(publisher_, nullptr));
}

TEST_F(NotifyAppStateWriterTest, Initialize_Fails_WhenPublisherIsNull) {
    NotifyAppStateWriter writer;

    EXPECT_FALSE(writer.Initialize(nullptr, participant_));
}

// ----------------------------- Destructor branches -----------------------------

TEST_F(NotifyAppStateWriterTest, Destructor_WhenTopicAndWriterAreNull_DoesNotCrash) {
    NotifyAppStateWriter writer;

    writer.participant_ = participant_;
    writer.publisher_   = publisher_;
    writer.topic_       = nullptr;
    writer.writer_      = nullptr;

}
// ============================================================================
// NotifyContainerStateWriter
// ============================================================================
//
// 이 클래스에는 전용 테스트가 없어 Publish() 가 통째로 미커버였고,
// Initialize() 의 인자 검증 갈래도 실행되지 않았다
// (NotifyContainerStateWriter.cpp 라인 커버리지 57%).
// 같은 participant/publisher 를 재사용하므로 여기에 둔다.

#define private public
#include "NotifyContainerStateWriter.hpp"
#undef private

class NotifyContainerStateWriterTest : public NotifyAppStateWriterTest {
protected:
    NotifyContainerStateWriter container_writer;
};

TEST_F(NotifyContainerStateWriterTest, Initialize_NullParticipant_ReturnsFalse) {
    EXPECT_FALSE(container_writer.Initialize(publisher_, nullptr));
}

TEST_F(NotifyContainerStateWriterTest, Initialize_NullPublisher_ReturnsFalse) {
    EXPECT_FALSE(container_writer.Initialize(nullptr, participant_));
}

TEST_F(NotifyContainerStateWriterTest, Initialize_BothNull_ReturnsFalse) {
    EXPECT_FALSE(container_writer.Initialize(nullptr, nullptr));
}

TEST_F(NotifyContainerStateWriterTest, Initialize_ValidArgs_CreatesTopicAndWriter) {
    ASSERT_TRUE(container_writer.Initialize(publisher_, participant_));

    EXPECT_NE(nullptr, container_writer.topic_);
    EXPECT_NE(nullptr, container_writer.writer_);
}

// Publish 성공 경로 — write() 가 RETCODE_OK 를 돌려주는 정상 흐름.
TEST_F(NotifyContainerStateWriterTest, Publish_AfterInitialize_Succeeds) {
    ASSERT_TRUE(container_writer.Initialize(publisher_, participant_));

    lifecyclemgr::NotifyContainerState msg;
    EXPECT_TRUE(container_writer.Publish(msg));
}

TEST_F(NotifyContainerStateWriterTest, Publish_MultipleTimes_AllSucceed) {
    ASSERT_TRUE(container_writer.Initialize(publisher_, participant_));

    for (int i = 0; i < 3; ++i) {
        lifecyclemgr::NotifyContainerState msg;
        EXPECT_TRUE(container_writer.Publish(msg));
    }
}
