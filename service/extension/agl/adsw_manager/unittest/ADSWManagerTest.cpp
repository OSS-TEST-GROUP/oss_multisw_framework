#include <gtest/gtest.h>
#include <gmock/gmock.h>
#include "TestPrinter.hpp"

#define private   public
#define protected public
#include "ADSWManager.hpp"
#undef protected
#undef private

#include "mock/MockServiceRegistry.hpp"
#include "mock/MockServiceController.hpp"
#include "mock/MockAppController.hpp"
#include "mock/MockMessageTransmitter.hpp"
#include "mock/MockServiceMonitor.hpp"
#include "mock/MockDDSManager.hpp"

#include <fastdds/dds/domain/DomainParticipantFactory.hpp>

using namespace testing;
using namespace adsw_manager::agl;
using namespace lifecyclemgr;

class ADSWManagerTestFixture : public ::testing::Test {
protected:
    // ADSWManager manager;

    eprosima::fastdds::dds::DomainParticipant* participant = nullptr;
    
    std::shared_ptr<NiceMock<MockServiceRegistry>> mock_registry;
    std::shared_ptr<NiceMock<MockAppController>> mock_app_controller;
    std::shared_ptr<NiceMock<MockServiceController>> mock_controller;
    std::shared_ptr<NiceMock<MockDDSManager>> mock_ddsmanager;
    std::shared_ptr<NiceMock<MockMessageTransmitter>> mock_transmitter;
    std::shared_ptr<NiceMock<MockServiceMonitor>> mock_monitor;

    void SetUp() override {

        eprosima::fastdds::dds::DomainParticipantQos qos;
        qos.name("adsw_manager_unittest_participant");
        participant = eprosima::fastdds::dds::DomainParticipantFactory::get_instance()->create_participant(0, qos);
        ASSERT_NE(participant, nullptr);

        mock_registry = std::make_shared<NiceMock<MockServiceRegistry>>();
        mock_app_controller = std::make_shared<NiceMock<MockAppController>>();
        mock_controller = std::make_shared<NiceMock<MockServiceController>>(mock_app_controller.get());
        mock_ddsmanager = std::make_shared<NiceMock<MockDDSManager>>();
        mock_transmitter = std::make_shared<NiceMock<MockMessageTransmitter>>(mock_registry, mock_controller, mock_ddsmanager);
        mock_monitor = std::make_shared<NiceMock<MockServiceMonitor>>();

        // ON_CALL(*mock_registry, Initialize(_)).WillByDefault(Return(true));
        // ON_CALL(*mock_controller, Initialize()).WillByDefault(Return(true));
        // ON_CALL(*mock_transmitter, Initialize(_)).WillByDefault(Return(true));
        // ON_CALL(*mock_monitor, Initialize(_,_,_,_)).WillByDefault(Return(true));
    }

    void TearDown() override {
        if (participant) {
            eprosima::fastdds::dds::DomainParticipantFactory::get_instance()
                ->delete_participant(participant);
            participant = nullptr;
        }
    }
};

static Service MakeService(const std::string& name) {
    Service svc;
    svc.name(name);
    return svc;
}

// ----------------------------- Initialize -----------------------------

TEST_F(ADSWManagerTestFixture, Initialize_NullParticipant) {
    EXPECT_CALL(*mock_registry, Initialize(_)).Times(0);
    EXPECT_CALL(*mock_controller, Initialize()).Times(0);
    EXPECT_CALL(*mock_transmitter, Initialize(_)).Times(0);
    EXPECT_CALL(*mock_monitor, Initialize(_,_,_,_)).Times(0);
    
    ADSWManager manager(nullptr, mock_registry, mock_app_controller, 
        mock_controller, mock_ddsmanager, mock_transmitter, mock_monitor);
    EXPECT_FALSE(manager.Initialize());
}

TEST_F(ADSWManagerTestFixture, Initialize_NullRegistry) {
    EXPECT_CALL(*mock_registry, Initialize(_)).Times(0);
    EXPECT_CALL(*mock_controller, Initialize()).Times(0);
    EXPECT_CALL(*mock_transmitter, Initialize(_)).Times(0);
    EXPECT_CALL(*mock_monitor, Initialize(_,_,_,_)).Times(0);

    ADSWManager manager(participant, nullptr, mock_app_controller, 
        mock_controller, mock_ddsmanager, mock_transmitter, mock_monitor);
    EXPECT_FALSE(manager.Initialize());
}

TEST_F(ADSWManagerTestFixture, Initialize_NullAppController) {
    EXPECT_CALL(*mock_registry, Initialize(_)).Times(0);
    EXPECT_CALL(*mock_controller, Initialize()).Times(0);
    EXPECT_CALL(*mock_transmitter, Initialize(_)).Times(0);
    EXPECT_CALL(*mock_monitor, Initialize(_,_,_,_)).Times(0);

    ADSWManager manager(participant, mock_registry, nullptr, 
        mock_controller, mock_ddsmanager, mock_transmitter, mock_monitor);
    EXPECT_FALSE(manager.Initialize());
}

TEST_F(ADSWManagerTestFixture, Initialize_NullServiceController) {
    EXPECT_CALL(*mock_registry, Initialize(_)).Times(0);
    EXPECT_CALL(*mock_controller, Initialize()).Times(0);
    EXPECT_CALL(*mock_transmitter, Initialize(_)).Times(0);
    EXPECT_CALL(*mock_monitor, Initialize(_,_,_,_)).Times(0);

    ADSWManager manager(participant, mock_registry, mock_app_controller, 
        nullptr, mock_ddsmanager, mock_transmitter, mock_monitor);
    EXPECT_FALSE(manager.Initialize());
}

TEST_F(ADSWManagerTestFixture, Initialize_NullDDSManager) {
    EXPECT_CALL(*mock_registry, Initialize(_)).Times(0);
    EXPECT_CALL(*mock_controller, Initialize()).Times(0);
    EXPECT_CALL(*mock_transmitter, Initialize(_)).Times(0);
    EXPECT_CALL(*mock_monitor, Initialize(_,_,_,_)).Times(0);

    ADSWManager manager(participant, mock_registry, mock_app_controller, 
        mock_controller, nullptr, mock_transmitter, mock_monitor);
    EXPECT_FALSE(manager.Initialize());
}

TEST_F(ADSWManagerTestFixture, Initialize_NullTransmitter) {
    EXPECT_CALL(*mock_registry, Initialize(_)).Times(0);
    EXPECT_CALL(*mock_controller, Initialize()).Times(0);
    EXPECT_CALL(*mock_transmitter, Initialize(_)).Times(0);
    EXPECT_CALL(*mock_monitor, Initialize(_,_,_,_)).Times(0);

    ADSWManager manager(participant, mock_registry, mock_app_controller, 
        mock_controller, mock_ddsmanager, nullptr, mock_monitor);
    EXPECT_FALSE(manager.Initialize());
}

TEST_F(ADSWManagerTestFixture, Initialize_NullMonitor) {
    EXPECT_CALL(*mock_registry, Initialize(_)).Times(0);
    EXPECT_CALL(*mock_controller, Initialize()).Times(0);
    EXPECT_CALL(*mock_transmitter, Initialize(_)).Times(0);
    EXPECT_CALL(*mock_monitor, Initialize(_,_,_,_)).Times(0);

    ADSWManager manager(participant, mock_registry, mock_app_controller, 
        mock_controller, mock_ddsmanager, mock_transmitter, nullptr);
    EXPECT_FALSE(manager.Initialize());
}

TEST_F(ADSWManagerTestFixture, Initialize_Success_WiresEverythingInOrder) {
    ADSWManager manager(participant, mock_registry, mock_app_controller, 
        mock_controller, mock_ddsmanager, mock_transmitter, mock_monitor);

    InSequence seq; // 호출 순서 강제

    EXPECT_CALL(*mock_registry, Initialize(_))
        .Times(1)
        .WillOnce(Return(true));

    EXPECT_CALL(*mock_controller, Initialize())
        .Times(1)
        .WillOnce(Return(true));

    // participant가 동일하게 두 군데로 전달되는지 캡처
    eprosima::fastdds::dds::DomainParticipant* p_to_tx  = nullptr;
    eprosima::fastdds::dds::DomainParticipant* p_to_mon = nullptr;

    EXPECT_CALL(*mock_transmitter, Initialize(_))
        .Times(1)
        .WillOnce(DoAll(SaveArg<0>(&p_to_tx), Return(true)));

    std::shared_ptr<ServiceRegistry> passed_reg;
    std::shared_ptr<MessageTransmitter> passed_tx;

    EXPECT_CALL(*mock_monitor, Initialize(_, _, _, _))
        .Times(1)
        .WillOnce(DoAll(SaveArg<0>(&p_to_mon),
                        SaveArg<1>(&passed_reg),
                        SaveArg<2>(&passed_tx),
                        Return(true)));

    EXPECT_TRUE(manager.Initialize());

    // 생성/전달값 검증
    ASSERT_NE(manager.participant_, nullptr);
    ASSERT_NE(p_to_tx, nullptr);
    ASSERT_NE(p_to_mon, nullptr);
    EXPECT_EQ(p_to_tx,  manager.participant_);
    EXPECT_EQ(p_to_mon, manager.participant_);

    EXPECT_EQ(passed_reg.get(), mock_registry.get());
    EXPECT_EQ(passed_tx.get(),  mock_transmitter.get());
}

TEST_F(ADSWManagerTestFixture, Initialize_Fails_WhenServiceRegistryInitFails) {

    ADSWManager manager(participant, mock_registry, mock_app_controller, 
        mock_controller, mock_ddsmanager, mock_transmitter, mock_monitor);

    EXPECT_CALL(*mock_registry, Initialize(_)).WillOnce(Return(false));

    EXPECT_CALL(*mock_controller, Initialize()).Times(0);
    EXPECT_CALL(*mock_transmitter, Initialize(_)).Times(0);
    EXPECT_CALL(*mock_monitor, Initialize(_,_,_,_)).Times(0);

    EXPECT_FALSE(manager.Initialize());
}

TEST_F(ADSWManagerTestFixture, Initialize_Fails_WhenServiceControllerInitFails) {

    ADSWManager manager(participant, mock_registry, mock_app_controller, 
        mock_controller, mock_ddsmanager, mock_transmitter, mock_monitor);

    InSequence seq;
    EXPECT_CALL(*mock_registry, Initialize(_)).WillOnce(Return(true));
    EXPECT_CALL(*mock_controller, Initialize()).WillOnce(Return(false));

    EXPECT_CALL(*mock_transmitter, Initialize(_)).Times(0);
    EXPECT_CALL(*mock_monitor, Initialize(_,_,_,_)).Times(0);

    EXPECT_FALSE(manager.Initialize());
}

TEST_F(ADSWManagerTestFixture, Initialize_Fails_WhenMessageTransmitterInitFails) {

    ADSWManager manager(participant, mock_registry, mock_app_controller, 
        mock_controller, mock_ddsmanager, mock_transmitter, mock_monitor);

    InSequence seq;
    EXPECT_CALL(*mock_registry, Initialize(_)).WillOnce(Return(true));
    EXPECT_CALL(*mock_controller, Initialize()).WillOnce(Return(true));
    EXPECT_CALL(*mock_transmitter, Initialize(_)).WillOnce(Return(false));

    EXPECT_CALL(*mock_monitor, Initialize(_,_,_,_)).Times(0);

    EXPECT_FALSE(manager.Initialize());
}

TEST_F(ADSWManagerTestFixture, Initialize_Fails_WhenServiceMonitorInitFails) {

    ADSWManager manager(participant, mock_registry, mock_app_controller, 
        mock_controller, mock_ddsmanager, mock_transmitter, mock_monitor);

    InSequence seq;
    EXPECT_CALL(*mock_registry, Initialize(_)).WillOnce(Return(true));
    EXPECT_CALL(*mock_controller, Initialize()).WillOnce(Return(true));
    EXPECT_CALL(*mock_transmitter, Initialize(_)).WillOnce(Return(true));
    EXPECT_CALL(*mock_monitor, Initialize(_,_,_,_)).WillOnce(Return(false));

    EXPECT_FALSE(manager.Initialize());
}

// ----------------------------- StartService -----------------------------

TEST_F(ADSWManagerTestFixture, StartService_PublishesAppList_Then_StartsMonitoring) {
    ADSWManager manager(participant, mock_registry, mock_app_controller, 
        mock_controller, mock_ddsmanager, mock_transmitter, mock_monitor);

    std::vector<Service> apps{MakeService("adsw_monitor"), MakeService("hmi_launcher")};

    InSequence seq;
    EXPECT_CALL(*mock_registry, GetAppList()).WillOnce(Return(apps));
    EXPECT_CALL(*mock_app_controller, CanControlApp("adsw_monitor")).WillOnce(Return(false));
    EXPECT_CALL(*mock_app_controller, CanControlApp("hmi_launcher")).WillOnce(Return(true));
    EXPECT_CALL(*mock_controller, StartService("hmi_launcher")).WillOnce(Return(true));
    EXPECT_CALL(*mock_transmitter, PublishAppList()).Times(1);
    EXPECT_CALL(*mock_monitor, StartMonitoring()).Times(1);

    EXPECT_TRUE(manager.StartService());
}

TEST_F(ADSWManagerTestFixture, StartService_Fails_WhenDockerBackedServiceStartFails) {
    ADSWManager manager(participant, mock_registry, mock_app_controller,
        mock_controller, mock_ddsmanager, mock_transmitter, mock_monitor);

    std::vector<Service> apps{MakeService("hmi_launcher")};

    EXPECT_CALL(*mock_registry, GetAppList()).WillOnce(Return(apps));
    EXPECT_CALL(*mock_app_controller, CanControlApp("hmi_launcher")).WillOnce(Return(true));
    EXPECT_CALL(*mock_controller, StartService("hmi_launcher")).WillOnce(Return(false));
    EXPECT_CALL(*mock_transmitter, PublishAppList()).Times(0);
    EXPECT_CALL(*mock_monitor, StartMonitoring()).Times(0);

    EXPECT_FALSE(manager.StartService());
}

// ----------------------------- StopService -----------------------------

TEST_F(ADSWManagerTestFixture, StopService_CallsStopMonitoring) {

    ADSWManager manager(participant, mock_registry, mock_app_controller, 
        mock_controller, mock_ddsmanager, mock_transmitter, mock_monitor);

    EXPECT_CALL(*mock_monitor, StopMonitoring()).Times(1);
    EXPECT_TRUE(manager.StopService());
}

// ============================================================================
// ConfirmUpdateServiceList / Process — 상태 기계와 재발행 주기
// ============================================================================
//
// 두 함수 모두 호출하는 테스트가 없어 ADSWManager.cpp 의 펑션 커버리지가
// 5/8(62.5%), 라인이 72.4% 에 묶여 있었다. 미커버 21줄 중 19줄이 이 둘이다.
//
// 상태 전이 규칙(코드가 정본):
//   ADSW_STARTED  + UpdateServiceList 확인 수신 → ADSW_RUNNING
//   ADSW_STARTED  + 3초 경과  → PublishAppList 재시도 (아직 확인 못 받음)
//   ADSW_RUNNING  + 10초 경과 → PublishAppList 재동기화
// 주기가 다른 이유: STARTED 는 "응답을 기다리는 중"이라 촘촘히, RUNNING 은
// 정상 운영 중이라 느슨하게 재동기화한다.

namespace {

// Process() 판정이 last_publish_time_ 기준 경과시간이므로 과거로 밀어 준다.
void BackdateLastPublish(ADSWManager& m, std::chrono::seconds ago) {
    m.last_publish_time_ = std::chrono::steady_clock::now() - ago;
}

}  // namespace

// ----------------------------- ConfirmUpdateServiceList -----------------------------

TEST_F(ADSWManagerTestFixture, ConfirmUpdateServiceList_FromStarted_MovesToRunning) {
    ADSWManager manager(participant, mock_registry, mock_app_controller,
        mock_controller, mock_ddsmanager, mock_transmitter, mock_monitor);

    manager.state_ = AdswState::ADSW_STARTED;
    BackdateLastPublish(manager, std::chrono::seconds(30));
    const auto before = manager.last_publish_time_;

    manager.ConfirmUpdateServiceList();

    EXPECT_EQ(AdswState::ADSW_RUNNING, manager.state_);
    EXPECT_GT(manager.last_publish_time_, before) << "확인 시점으로 타이머가 갱신돼야 한다";
}

// STARTED 가 아닌 상태에서 온 확인은 무시한다(상태를 되돌리지 않는다).
TEST_F(ADSWManagerTestFixture, ConfirmUpdateServiceList_FromOtherStates_NoTransition) {
    for (auto s : {AdswState::ADSW_INIT, AdswState::ADSW_RUNNING, AdswState::ADSW_TERMINATE}) {
        ADSWManager manager(participant, mock_registry, mock_app_controller,
            mock_controller, mock_ddsmanager, mock_transmitter, mock_monitor);

        manager.state_ = s;
        manager.ConfirmUpdateServiceList();

        EXPECT_EQ(s, manager.state_);
    }
}

// ----------------------------- Process: ADSW_STARTED -----------------------------

TEST_F(ADSWManagerTestFixture, Process_Started_AfterThreeSeconds_Republishes) {
    ADSWManager manager(participant, mock_registry, mock_app_controller,
        mock_controller, mock_ddsmanager, mock_transmitter, mock_monitor);

    EXPECT_CALL(*mock_transmitter, PublishAppList()).Times(1);

    manager.state_ = AdswState::ADSW_STARTED;
    BackdateLastPublish(manager, std::chrono::seconds(5));
    const auto before = manager.last_publish_time_;

    manager.Process();

    EXPECT_GT(manager.last_publish_time_, before);
    EXPECT_EQ(AdswState::ADSW_STARTED, manager.state_) << "재발행이 상태를 바꾸지는 않는다";
}

TEST_F(ADSWManagerTestFixture, Process_Started_WithinThreeSeconds_DoesNotRepublish) {
    ADSWManager manager(participant, mock_registry, mock_app_controller,
        mock_controller, mock_ddsmanager, mock_transmitter, mock_monitor);

    EXPECT_CALL(*mock_transmitter, PublishAppList()).Times(0);

    manager.state_ = AdswState::ADSW_STARTED;
    BackdateLastPublish(manager, std::chrono::seconds(1));
    const auto before = manager.last_publish_time_;

    manager.Process();

    EXPECT_EQ(before, manager.last_publish_time_);
}

// ----------------------------- Process: ADSW_RUNNING -----------------------------

TEST_F(ADSWManagerTestFixture, Process_Running_AfterTenSeconds_Resyncs) {
    ADSWManager manager(participant, mock_registry, mock_app_controller,
        mock_controller, mock_ddsmanager, mock_transmitter, mock_monitor);

    EXPECT_CALL(*mock_transmitter, PublishAppList()).Times(1);

    manager.state_ = AdswState::ADSW_RUNNING;
    BackdateLastPublish(manager, std::chrono::seconds(15));
    const auto before = manager.last_publish_time_;

    manager.Process();

    EXPECT_GT(manager.last_publish_time_, before);
}

// RUNNING 의 주기는 10초다 — STARTED 기준(3초)을 넘겼어도 아직 발행하지 않는다.
TEST_F(ADSWManagerTestFixture, Process_Running_WithinTenSeconds_DoesNotResync) {
    ADSWManager manager(participant, mock_registry, mock_app_controller,
        mock_controller, mock_ddsmanager, mock_transmitter, mock_monitor);

    EXPECT_CALL(*mock_transmitter, PublishAppList()).Times(0);

    manager.state_ = AdswState::ADSW_RUNNING;
    BackdateLastPublish(manager, std::chrono::seconds(5));
    const auto before = manager.last_publish_time_;

    manager.Process();

    EXPECT_EQ(before, manager.last_publish_time_);
}

// ----------------------------- Process: 그 외 상태 -----------------------------

TEST_F(ADSWManagerTestFixture, Process_InitOrTerminate_DoesNothing) {
    for (auto s : {AdswState::ADSW_INIT, AdswState::ADSW_TERMINATE}) {
        ADSWManager manager(participant, mock_registry, mock_app_controller,
            mock_controller, mock_ddsmanager, mock_transmitter, mock_monitor);

        EXPECT_CALL(*mock_transmitter, PublishAppList()).Times(0);

        manager.state_ = s;
        BackdateLastPublish(manager, std::chrono::seconds(60));
        const auto before = manager.last_publish_time_;

        manager.Process();

        EXPECT_EQ(before, manager.last_publish_time_);
        EXPECT_EQ(s, manager.state_);
        ::testing::Mock::VerifyAndClearExpectations(mock_transmitter.get());
    }
}

// ----------------------------- Initialize 가 심는 콜백 -----------------------------
//
// Initialize() 는 transmitter 에 "UpdateServiceList 확인" 콜백을 등록한다.
// 그 람다(ADSWManager.cpp 56-58행)가 미커버였다 — 등록만 되고 호출된 적이 없다.
// 여기서는 등록된 콜백을 직접 불러 ConfirmUpdateServiceList 로 이어지는지 본다.
TEST_F(ADSWManagerTestFixture, Initialize_RegistersConfirmCallback_RoutesToStateTransition) {
    ADSWManager manager(participant, mock_registry, mock_app_controller,
        mock_controller, mock_ddsmanager, mock_transmitter, mock_monitor);

    ON_CALL(*mock_registry,    Initialize(_)).WillByDefault(Return(true));
    ON_CALL(*mock_controller,  Initialize()).WillByDefault(Return(true));
    ON_CALL(*mock_transmitter, Initialize(_)).WillByDefault(Return(true));
    ON_CALL(*mock_monitor,     Initialize(_, _, _, _)).WillByDefault(Return(true));

    ASSERT_TRUE(manager.Initialize());

    // SetOnUpdateListConfirm 은 가상이 아니라 실물이 돈다 — 콜백이 실제로 저장된다.
    ASSERT_TRUE(static_cast<bool>(mock_transmitter->on_update_list_confirm_));

    manager.state_ = AdswState::ADSW_STARTED;
    mock_transmitter->on_update_list_confirm_();

    EXPECT_EQ(AdswState::ADSW_RUNNING, manager.state_);
}
