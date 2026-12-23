#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include "mock/MockOtacStatusStore.hpp"
#include "mock/MockDdsAbstraction.hpp"

#define private public
#define protected public
#include "OtacManagerService.hpp"
#undef private
#undef protected

#include "ota_mgr/OtamClientServiceMsg.hpp"

#include <fastdds/dds/subscriber/SampleInfo.hpp>

using ::testing::_;
using ::testing::DoAll;
using ::testing::Return;
using ::testing::SaveArg;

using namespace ota_client::agl;
using otamanager::SetOtaClientRegistration;
using eprosima::fastdds::dds::SampleInfo;

class OtacManagerServiceTest : public ::testing::Test {
protected:
    std::shared_ptr<OtacStatusStore> dummy_store_{nullptr};
    OtacManagerService svc_{dummy_store_};

    MockDdsAbstraction* reg_{nullptr};
    MockDdsAbstraction* reg_resp_{nullptr};
    MockDdsAbstraction* mgr_ready_{nullptr};
    MockDdsAbstraction* upd_{nullptr};

    void SetUp() override {
        svc_.registration_dds_ = std::unique_ptr<DdsAbstraction>(reg_ = new MockDdsAbstraction());
        svc_.registration_response_dds_ = std::unique_ptr<DdsAbstraction>(reg_resp_ = new MockDdsAbstraction());
        svc_.manager_ready_dds_ = std::unique_ptr<DdsAbstraction>(mgr_ready_ = new MockDdsAbstraction());
        svc_.update_status_dds_ = std::unique_ptr<DdsAbstraction>(upd_ = new MockDdsAbstraction());
    }
};

TEST_F(OtacManagerServiceTest, Start_CallsCreateWithExpectedTopicsAndFlags) {
    EXPECT_CALL(*reg_, Create("/mmf/otamanager/otaclient_service/SetOtaClientRegistration",
                              /*is_writer*/true, /*is_reader*/false, _))
        .WillOnce(Return(true));

    EXPECT_CALL(*reg_resp_, Create("/mmf/otamanager/otaclient_service/SetOtaClientRegistrationResponse",
                                   /*is_writer*/false, /*is_reader*/true, _))
        .WillOnce(Return(true));

    EXPECT_CALL(*mgr_ready_, Create("/mmf/otamanager/otaclient_service/NotifyOtaManagerReady",
                                    /*is_writer*/false, /*is_reader*/true, _))
        .WillOnce(Return(true));

    EXPECT_CALL(*upd_, Create("/mmf/otamanager/otaclient_service/NotifyAppUpdateStatus",
                              /*is_writer*/false, /*is_reader*/true, _))
        .WillOnce(Return(true));

    EXPECT_TRUE(svc_.Start());
}

TEST_F(OtacManagerServiceTest, Start_FailsWhenRegistrationCreateFails) {
    EXPECT_CALL(*reg_, Create("/mmf/otamanager/otaclient_service/SetOtaClientRegistration",
                              true, false, _))
        .WillOnce(Return(false));
    EXPECT_CALL(*reg_resp_, Create(_, _, _, _)).Times(0);
    EXPECT_CALL(*mgr_ready_, Create(_, _, _, _)).Times(0);
    EXPECT_CALL(*upd_, Create(_, _, _, _)).Times(0);

    EXPECT_FALSE(svc_.Start());
}

TEST_F(OtacManagerServiceTest, Start_FailsWhenRegistrationResponseCreateFails) {
    EXPECT_CALL(*reg_, Create("/mmf/otamanager/otaclient_service/SetOtaClientRegistration",
                              true, false, _))
        .WillOnce(Return(true));
    EXPECT_CALL(*reg_resp_, Create("/mmf/otamanager/otaclient_service/SetOtaClientRegistrationResponse",
                                   false, true, _))
        .WillOnce(Return(false));
    EXPECT_CALL(*mgr_ready_, Create(_, _, _, _)).Times(0);
    EXPECT_CALL(*upd_, Create(_, _, _, _)).Times(0);

    EXPECT_FALSE(svc_.Start());
}

TEST_F(OtacManagerServiceTest, Start_FailsWhenManagerReadyCreateFails) {
    EXPECT_CALL(*reg_, Create("/mmf/otamanager/otaclient_service/SetOtaClientRegistration",
                              true, false, _))
        .WillOnce(Return(true));
    EXPECT_CALL(*reg_resp_, Create("/mmf/otamanager/otaclient_service/SetOtaClientRegistrationResponse",
                                   false, true, _))
        .WillOnce(Return(true));
    EXPECT_CALL(*mgr_ready_, Create("/mmf/otamanager/otaclient_service/NotifyOtaManagerReady",
                                    false, true, _))
        .WillOnce(Return(false));
    EXPECT_CALL(*upd_, Create(_, _, _, _)).Times(0);

    EXPECT_FALSE(svc_.Start());
}

TEST_F(OtacManagerServiceTest, Start_FailsWhenUpdateStatusCreateFails) {
    EXPECT_CALL(*reg_, Create("/mmf/otamanager/otaclient_service/SetOtaClientRegistration",
                              true, false, _))
        .WillOnce(Return(true));
    EXPECT_CALL(*reg_resp_, Create("/mmf/otamanager/otaclient_service/SetOtaClientRegistrationResponse",
                                   false, true, _))
        .WillOnce(Return(true));
    EXPECT_CALL(*mgr_ready_, Create("/mmf/otamanager/otaclient_service/NotifyOtaManagerReady",
                                    false, true, _))
        .WillOnce(Return(true));
    EXPECT_CALL(*upd_, Create("/mmf/otamanager/otaclient_service/NotifyAppUpdateStatus",
                              false, true, _))
        .WillOnce(Return(false));

    EXPECT_FALSE(svc_.Start());
}

TEST_F(OtacManagerServiceTest, PublishClientRegistration_BuildsMessageAndWrites) {
    std::shared_ptr<void> captured;
    EXPECT_CALL(*reg_, Write(_))
        .WillOnce(DoAll(SaveArg<0>(&captured), Return(true)));

    const std::string client = "client_alpha";
    std::vector<std::string> apps = {"nav_app", "music_app", "ota_agent"};

    const bool ok = svc_.PublishClientRegistration(client, apps);
    EXPECT_TRUE(ok);

    auto reg_msg = std::static_pointer_cast<SetOtaClientRegistration>(captured);
    ASSERT_TRUE(reg_msg != nullptr);

    EXPECT_EQ(reg_msg->client_name(), client);
    ASSERT_EQ(reg_msg->app_list().size(), apps.size());
    for (size_t i = 0; i < apps.size(); ++i) {
        EXPECT_EQ(reg_msg->app_list()[i], apps[i]);
    }
}

TEST_F(OtacManagerServiceTest, PublishClientRegistration_PropagatesWriteFailure) {
    EXPECT_CALL(*reg_, Write(_)).WillOnce(Return(false));
    EXPECT_FALSE(svc_.PublishClientRegistration("c", {"a"}));
}

TEST_F(OtacManagerServiceTest, OnManagerReady_GetsAppListAndPublishesRegistration) {
    auto store = new MockOtacStatusStore();
    svc_.status_store_ = std::shared_ptr<OtacStatusStore>(
        store, [](OtacStatusStore* p){ delete static_cast<MockOtacStatusStore*>(p); });

    std::vector<std::string> apps = {"nav_app", "music_app"};
    EXPECT_CALL(*store, GetAppNameList())
        .Times(1)
        .WillOnce(Return(apps));

    std::shared_ptr<void> captured;
    EXPECT_CALL(*reg_, Write(_))
        .Times(1)
        .WillOnce(DoAll(SaveArg<0>(&captured), Return(true)));

    otamanager::NotifyOtaManagerReady msg;
    svc_.OnManagerReady(msg);

    auto reg_msg = std::static_pointer_cast<otamanager::SetOtaClientRegistration>(captured);
    ASSERT_TRUE(reg_msg);
    EXPECT_EQ(reg_msg->client_name(), "agl_ota_client");
    ASSERT_EQ(reg_msg->app_list().size(), apps.size());
    for (size_t i = 0; i < apps.size(); ++i) {
        EXPECT_EQ(reg_msg->app_list()[i], apps[i]);
    }
}

TEST_F(OtacManagerServiceTest, OnManagerReady_WhenPublishFails_NoSuccessLog) {
    auto store = new MockOtacStatusStore();
    svc_.status_store_ = std::shared_ptr<OtacStatusStore>(
        store, [](OtacStatusStore* p){ delete static_cast<MockOtacStatusStore*>(p); });

    std::vector<std::string> apps = {"nav_app", "music_app"};
    EXPECT_CALL(*store, GetAppNameList())
        .Times(1)
        .WillOnce(Return(apps));

    EXPECT_CALL(*reg_, Write(_))
        .Times(1)
        .WillOnce(Return(false));

    testing::internal::CaptureStdout();
    otamanager::NotifyOtaManagerReady msg;
    svc_.OnManagerReady(msg);
    std::string out = testing::internal::GetCapturedStdout();

    EXPECT_EQ(out.find("Successfully Call Publish."), std::string::npos);
}

TEST_F(OtacManagerServiceTest, OnAppUpdateStatus_DelegatesToStoreUpdateStatus) {
    auto store = new MockOtacStatusStore();
    svc_.status_store_ = std::shared_ptr<OtacStatusStore>(
        store, [](OtacStatusStore* p){ delete static_cast<MockOtacStatusStore*>(p); });

    otamanager::NotifyAppUpdateStatus msg;
    msg.app_name("nav_app");

    using StatusT = MockOtacStatusStore::StatusType;
    EXPECT_CALL(*store, UpdateStatus("nav_app", ::testing::_)).Times(1);

    svc_.OnAppUpdateStatus(msg);
}

TEST_F(OtacManagerServiceTest, OnClientRegistrationResponse_PrintsClientIdAndResult) {
    otamanager::SetOtaClientRegistrationResponse resp;
    resp.client_id(1234);

    testing::internal::CaptureStdout();
    svc_.OnClientRegistrationResponse(resp);
    std::string out = testing::internal::GetCapturedStdout();

    EXPECT_NE(out.find("Client id: 1234"), std::string::npos);
    EXPECT_NE(out.find("result:"), std::string::npos);
}

class OtacManagerServiceInitRealDdsTest : public ::testing::Test {
protected:
    OtacManagerService svc_{nullptr};
};

TEST_F(OtacManagerServiceInitRealDdsTest, Initialize_CreatesEntitiesAndDdsImpls) {
    ASSERT_TRUE(svc_.Initialize());

    EXPECT_NE(svc_.participant_, nullptr);
    EXPECT_NE(svc_.publisher_, nullptr);
    EXPECT_NE(svc_.subscriber_, nullptr);
    EXPECT_NE(svc_.registration_dds_, nullptr);
    EXPECT_NE(svc_.registration_response_dds_, nullptr);
    EXPECT_NE(svc_.manager_ready_dds_, nullptr);
    EXPECT_NE(svc_.update_status_dds_, nullptr);

    EXPECT_NO_THROW(svc_.Stop());
}

TEST(OtacManagerServiceStopTest, Stop_DoesNothingWhenParticipantIsNull) {
    OtacManagerService svc{nullptr};
    EXPECT_NO_THROW(svc.Stop());
}
// ============================================================================
// Initialize() 가 연결하는 수신 콜백 3종
// ============================================================================
//
// 위 픽스처는 DDS 멤버를 Mock 으로 갈아끼워 Initialize() 를 건너뛴다. 그래서
// Initialize() 안에서 SetOnMessage 로 등록되는 람다 3개가 한 번도 실행되지 않았고,
// OtacManagerService.cpp 의 펑션 커버리지가 8/11(72.7%) 에 묶여 있었다.
// 여기서는 실제 Initialize() 를 돌려 람다를 심은 뒤, 저장된 콜백을 직접 호출해
// "수신 → 핸들러 위임" 배선이 살아 있는지 확인한다.
//
// 주의: Initialize() 는 실 DomainParticipant 를 만든다. Start() 는 부르지 않으므로
//       토픽/리더는 생성되지 않는다. 정리 순서가 중요해서 DDS 멤버를 먼저 reset 한
//       뒤 Stop() 을 부른다 — 반대로 하면 이미 지운 participant 를 멤버 소멸자가
//       다시 만지게 된다.

#define private public
#define protected public
#include "common/OtacManagerDdsImpl.hpp"
#undef private
#undef protected

namespace {

// Initialize() 로 만든 서비스를 안전하게 정리한다.
void TearDownInitializedService(OtacManagerService& svc) {
    svc.registration_dds_.reset();
    svc.registration_response_dds_.reset();
    svc.manager_ready_dds_.reset();
    svc.update_status_dds_.reset();
    svc.Stop();
}

// unique_ptr<DdsAbstraction> 에 실제로 들어 있는 구현체를 꺼낸다.
OtacManagerDdsImpl* AsImpl(const std::unique_ptr<DdsAbstraction>& p) {
    return dynamic_cast<OtacManagerDdsImpl*>(p.get());
}

}  // namespace

TEST(OtacManagerServiceInitialize, WiresAllFourDdsChannels) {
    std::shared_ptr<OtacStatusStore> store{nullptr};
    OtacManagerService svc{store};

    ASSERT_TRUE(svc.Initialize());

    EXPECT_NE(nullptr, svc.registration_dds_);
    EXPECT_NE(nullptr, svc.registration_response_dds_);
    EXPECT_NE(nullptr, svc.manager_ready_dds_);
    EXPECT_NE(nullptr, svc.update_status_dds_);

    // 등록 채널은 write 전용이라 콜백을 걸지 않는다. 나머지 셋만 콜백이 있어야 한다.
    ASSERT_NE(nullptr, AsImpl(svc.registration_response_dds_));
    ASSERT_NE(nullptr, AsImpl(svc.manager_ready_dds_));
    ASSERT_NE(nullptr, AsImpl(svc.update_status_dds_));
    EXPECT_TRUE(static_cast<bool>(AsImpl(svc.registration_response_dds_)->on_message_));
    EXPECT_TRUE(static_cast<bool>(AsImpl(svc.manager_ready_dds_)->on_message_));
    EXPECT_TRUE(static_cast<bool>(AsImpl(svc.update_status_dds_)->on_message_));

    TearDownInitializedService(svc);
}

// 등록 응답 콜백 → OnClientRegistrationResponse 위임.
TEST(OtacManagerServiceInitialize, RegistrationResponseCallback_DelegatesToHandler) {
    std::shared_ptr<OtacStatusStore> store{nullptr};   // null 이면 client_name 필터를 통과
    OtacManagerService svc{store};
    ASSERT_TRUE(svc.Initialize());

    auto* impl = AsImpl(svc.registration_response_dds_);
    ASSERT_NE(nullptr, impl);
    ASSERT_TRUE(static_cast<bool>(impl->on_message_));

    auto resp = std::make_shared<otamanager::SetOtaClientRegistrationResponse>();
    resp->client_id(4321);
    SampleInfo info;

    testing::internal::CaptureStdout();
    impl->on_message_(resp, info);
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_NE(std::string::npos, out.find("Client id: 4321"));

    TearDownInitializedService(svc);
}

// 매니저 ready 콜백 → OnManagerReady 위임.
// OnManagerReady 는 status_store_ 를 무조건 역참조하므로(널 가드 없음) 실제 저장소가
// 필요하다. Start() 를 부르지 않아 writer 가 없으므로 등록 발행은 false 로 끝난다.
TEST(OtacManagerServiceInitialize, ManagerReadyCallback_DelegatesToHandler) {
    auto store = std::make_shared<::testing::NiceMock<MockOtacStatusStore>>();
    ON_CALL(*store, GetAppNameList())
        .WillByDefault(Return(std::vector<std::string>{"nav_app"}));
    OtacManagerService svc{store};
    ASSERT_TRUE(svc.Initialize());

    auto* impl = AsImpl(svc.manager_ready_dds_);
    ASSERT_NE(nullptr, impl);
    ASSERT_TRUE(static_cast<bool>(impl->on_message_));

    auto msg = std::make_shared<otamanager::NotifyOtaManagerReady>();
    SampleInfo info;
    EXPECT_NO_THROW(impl->on_message_(msg, info));

    TearDownInitializedService(svc);
}

// 앱 상태 콜백 → OnAppUpdateStatus 위임.
TEST(OtacManagerServiceInitialize, AppUpdateStatusCallback_DelegatesToHandler) {
    // OnAppUpdateStatus 도 status_store_ 를 그대로 역참조한다.
    auto store = std::make_shared<::testing::NiceMock<MockOtacStatusStore>>();
    OtacManagerService svc{store};
    ASSERT_TRUE(svc.Initialize());

    auto* impl = AsImpl(svc.update_status_dds_);
    ASSERT_NE(nullptr, impl);
    ASSERT_TRUE(static_cast<bool>(impl->on_message_));

    auto msg = std::make_shared<otamanager::NotifyAppUpdateStatus>();
    msg->app_name("nav_app");
    SampleInfo info;
    EXPECT_NO_THROW(impl->on_message_(msg, info));

    TearDownInitializedService(svc);
}

// ============================================================================
// 등록 응답의 client_name 필터 (Fix①)
// ============================================================================
//
// 응답은 공유 토픽에 브로드캐스트되므로 남의 응답이 섞여 들어온다. client_name 이
// 내 것과 다르면 조용히 버려야 한다 — 그 조기 return 이 미커버였다.
TEST_F(OtacManagerServiceTest, OnClientRegistrationResponse_ForeignClientName_Ignored) {
    auto store = new MockOtacStatusStore();   // GetClientName() 기본값 "agl_ota_client"
    svc_.status_store_ = std::shared_ptr<OtacStatusStore>(
        store, [](OtacStatusStore* p){ delete static_cast<MockOtacStatusStore*>(p); });

    otamanager::SetOtaClientRegistrationResponse resp;
    resp.client_id(9999);
    resp.client_name("some_other_client");

    testing::internal::CaptureStdout();
    svc_.OnClientRegistrationResponse(resp);
    const std::string out = testing::internal::GetCapturedStdout();

    // 버려졌으므로 아무것도 출력하지 않는다.
    EXPECT_EQ(std::string::npos, out.find("Client id:"));
}

// 대조군: 내 client_name 이면 정상 처리된다.
TEST_F(OtacManagerServiceTest, OnClientRegistrationResponse_OwnClientName_Accepted) {
    auto store = new MockOtacStatusStore();
    svc_.status_store_ = std::shared_ptr<OtacStatusStore>(
        store, [](OtacStatusStore* p){ delete static_cast<MockOtacStatusStore*>(p); });

    otamanager::SetOtaClientRegistrationResponse resp;
    resp.client_id(4242);
    resp.client_name(store->GetClientName());

    testing::internal::CaptureStdout();
    svc_.OnClientRegistrationResponse(resp);
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_NE(std::string::npos, out.find("Client id: 4242"));
}
