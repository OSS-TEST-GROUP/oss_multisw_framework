#include <gtest/gtest.h>

#include "diagnostic/DiagnosticPublisher.cpp"
#include "diagnostic/DiagInfoRegistry.cpp"
#include "diagnostic/DiagInfo.cpp"
#include "diagnostic/VariantData.cpp"
#include "transmitter/request_msg/IncomingMessageBase.cpp"
#include "transmitter/Message.cpp"
#include "executor/RequestBase.cpp"

#include "mock/MessageTransmitter_mock.hpp"
#include "mock/ServiceExecutor_mock.hpp"
#include "mock/MockLogger.hpp"

using ::testing::Return;
using ::testing::_;
using ::testing::A;
using ::testing::SaveArg;
using ::testing::DoAll;

using namespace diagnostic_manager;
using namespace std::chrono_literals;

class DiagnosticPublisherTest : public ::testing::Test {
protected:
    virtual void SetUp() {
        service_executor_mock_ = std::make_shared<ServiceExecutorMock>();
        Mock_ServiceExecutorMock = service_executor_mock_.get();
        Mock_MessageTransmitterMock = new MessageTransmitterMock;
        diag_info_registry_ = std::make_shared<DiagInfoRegistry>();
        message_transmitter_ = std::make_shared<MessageTransmitter>(service_executor_mock_);
        ins = new DiagnosticPublisher(service_executor_mock_, message_transmitter_, diag_info_registry_);
        Mock_Logger = new MockLogger();
    }

    virtual void TearDown() {
        delete ins;
        ins = nullptr;
        service_executor_mock_.reset();
        Mock_ServiceExecutorMock = nullptr;
        message_transmitter_.reset();
        diag_info_registry_.reset();
        delete Mock_MessageTransmitterMock;
        Mock_MessageTransmitterMock = nullptr;
        delete Mock_Logger;
        Mock_Logger = nullptr;
    }

    std::shared_ptr<ServiceExecutorMock> service_executor_mock_;
    std::shared_ptr<MessageTransmitter> message_transmitter_;
    std::shared_ptr<DiagInfoRegistry> diag_info_registry_;
    DiagnosticPublisher* ins;
};

// Test Initialize success
TEST_F(DiagnosticPublisherTest, Initialize_Success) {
    EXPECT_CALL(*Mock_MessageTransmitterMock, AddSubscriber("DiagnosticPublisher", _, _))
        .WillOnce(Return(1));
    EXPECT_CALL(*Mock_MessageTransmitterMock, SubscribeMessage(1, "mmf/diagnosticmgr/DiagnosticInfoRequest", MessageProtocolType::DDS, true))
        .WillOnce(Return(true));
    EXPECT_CALL(*Mock_MessageTransmitterMock, SubscribeMessage(1, "mmf/diagnosticmgr/DiagnosticInfoListRequest", MessageProtocolType::DDS, true))
        .WillOnce(Return(true));
    EXPECT_CALL(*Mock_ServiceExecutorMock, AddTaskInterval("DiagnosticAnalyzerRequest", _, _))
        .WillOnce(Return(10));

    EXPECT_TRUE(ins->Initialize());
    ins->PublishUpdatedInfo();
}

// Test Initialize when AddSubscriber fails
TEST_F(DiagnosticPublisherTest, Initialize_AddSubscriber_Fail) {
    EXPECT_CALL(*Mock_MessageTransmitterMock, AddSubscriber("DiagnosticPublisher", _, _))
        .WillOnce(Return(-1));

    EXPECT_FALSE(ins->Initialize());
}

// Test Initialize when AddTaskInterval fails
TEST_F(DiagnosticPublisherTest, Initialize_AddTaskInterval_Fail) {
    EXPECT_CALL(*Mock_MessageTransmitterMock, AddSubscriber("DiagnosticPublisher", _, _))
        .WillOnce(Return(1));
    EXPECT_CALL(*Mock_MessageTransmitterMock, SubscribeMessage(1, _, _, _))
        .Times(2)
        .WillRepeatedly(Return(true));
    EXPECT_CALL(*Mock_ServiceExecutorMock, AddTaskInterval("DiagnosticAnalyzerRequest", _, _))
        .WillOnce(Return(-1));

    EXPECT_TRUE(ins->Initialize());
}

// Test HandleDiagInfoMessage: GetDiagInfo by code, success
TEST_F(DiagnosticPublisherTest, HandleDiagInfoMessage_GetDiagInfo_ByCode_Success) {
    auto diag = std::make_shared<DiagInfo>(100, "EngineTempHigh", DiagInfoStatus::FATAL, "Temperature exceeds threshold");
    diag->SetSourceMessageName("EngineSensor");
    diag->SetRawData("{\"temp\": 105}");
    diag_info_registry_->UpdateDiagInfo(diag);

    auto req_data = std::make_shared<VariantData>();
    req_data->SetValue("diag_code", 100);
    req_data->SetValue("diag_name", std::string("EngineTempHigh"));

    auto msg = std::make_shared<Message>("mmf/diagnosticmgr/DiagnosticInfoRequest", MessageProtocolType::DDS, "DiagReq", req_data);
    auto get_diag_msg = std::make_shared<GetDiagInfoMessage>();
    get_diag_msg->SetMessage(msg);

    std::shared_ptr<Message> published_msg;
    EXPECT_CALL(*Mock_MessageTransmitterMock, PublishMessage(_))
        .WillOnce(DoAll(SaveArg<0>(&published_msg), Return(true)));

    ins->HandleDiagInfoMessage(get_diag_msg);

    ASSERT_NE(nullptr, published_msg);
    EXPECT_EQ("mmf/diagnosticmgr/DiagnosticInfoResponse", published_msg->GetName());
    EXPECT_EQ(MessageProtocolType::DDS, published_msg->GetProtocolType());

    auto resp_data = published_msg->GetData();
    ASSERT_NE(nullptr, resp_data);
    EXPECT_EQ(1, resp_data->GetValue<int32_t>("ret_code"));
    EXPECT_EQ(100, resp_data->GetValue<int32_t>("diag_code"));
    EXPECT_EQ("EngineTempHigh", resp_data->GetValue<std::string>("diag_name"));
    EXPECT_EQ("Temperature exceeds threshold", resp_data->GetValue<std::string>("message"));
    EXPECT_EQ("EngineSensor", resp_data->GetValue<std::string>("source_message_name"));
    EXPECT_EQ("{\"temp\": 105}", resp_data->GetValue<std::string>("raw_data"));
}

// Test HandleDiagInfoMessage: GetDiagInfo by name, success
TEST_F(DiagnosticPublisherTest, HandleDiagInfoMessage_GetDiagInfo_ByName_Success) {
    auto diag = std::make_shared<DiagInfo>(200, "BrakeFluidLow", DiagInfoStatus::WARNING, "Check brake fluid");
    diag_info_registry_->UpdateDiagInfo(diag);

    auto req_data = std::make_shared<VariantData>();
    req_data->SetValue("diag_code", 999); // Not found by code
    req_data->SetValue("diag_name", std::string("BrakeFluidLow"));

    auto msg = std::make_shared<Message>("mmf/diagnosticmgr/DiagnosticInfoRequest", MessageProtocolType::DDS, "DiagReq", req_data);
    auto get_diag_msg = std::make_shared<GetDiagInfoMessage>();
    get_diag_msg->SetMessage(msg);

    std::shared_ptr<Message> published_msg;
    EXPECT_CALL(*Mock_MessageTransmitterMock, PublishMessage(_))
        .WillOnce(DoAll(SaveArg<0>(&published_msg), Return(true)));

    ins->HandleDiagInfoMessage(get_diag_msg);

    ASSERT_NE(nullptr, published_msg);
    auto resp_data = published_msg->GetData();
    ASSERT_NE(nullptr, resp_data);
    EXPECT_EQ(1, resp_data->GetValue<int32_t>("ret_code"));
    EXPECT_EQ(200, resp_data->GetValue<int32_t>("diag_code"));
}

// Test HandleDiagInfoMessage: GetDiagInfo not found
TEST_F(DiagnosticPublisherTest, HandleDiagInfoMessage_GetDiagInfo_NotFound) {
    auto req_data = std::make_shared<VariantData>();
    req_data->SetValue("diag_code", 999);
    req_data->SetValue("diag_name", std::string("NonExistent"));

    auto msg = std::make_shared<Message>("mmf/diagnosticmgr/DiagnosticInfoRequest", MessageProtocolType::DDS, "DiagReq", req_data);
    auto get_diag_msg = std::make_shared<GetDiagInfoMessage>();
    get_diag_msg->SetMessage(msg);

    std::shared_ptr<Message> published_msg;
    EXPECT_CALL(*Mock_MessageTransmitterMock, PublishMessage(_))
        .WillOnce(DoAll(SaveArg<0>(&published_msg), Return(true)));

    ins->HandleDiagInfoMessage(get_diag_msg);

    ASSERT_NE(nullptr, published_msg);
    auto resp_data = published_msg->GetData();
    ASSERT_NE(nullptr, resp_data);
    EXPECT_EQ(2, resp_data->GetValue<int32_t>("ret_code"));
}

// Test HandleDiagInfoMessage: GetDiagInfo with ROS rt/ prefix
TEST_F(DiagnosticPublisherTest, HandleDiagInfoMessage_GetDiagInfo_ROS) {
    auto diag = std::make_shared<DiagInfo>(300, "BatteryVoltageLow", DiagInfoStatus::WARNING, "Low voltage");
    diag_info_registry_->UpdateDiagInfo(diag);

    auto req_data = std::make_shared<VariantData>();
    req_data->SetValue("diag_code", 300);
    req_data->SetValue("diag_name", std::string("BatteryVoltageLow"));

    auto msg = std::make_shared<Message>("rt/mmf/diagnosticmgr/DiagnosticInfoRequest", MessageProtocolType::DDS_ROS, "DiagReq", req_data);
    auto get_diag_msg = std::make_shared<GetDiagInfoMessage>();
    get_diag_msg->SetMessage(msg);

    std::shared_ptr<Message> published_msg;
    EXPECT_CALL(*Mock_MessageTransmitterMock, PublishMessage(_))
        .WillOnce(DoAll(SaveArg<0>(&published_msg), Return(true)));

    ins->HandleDiagInfoMessage(get_diag_msg);

    ASSERT_NE(nullptr, published_msg);
    EXPECT_EQ("rt/mmf/diagnosticmgr/DiagnosticInfoResponse", published_msg->GetName());
    EXPECT_EQ(MessageProtocolType::DDS_ROS, published_msg->GetProtocolType());
}

// Test HandleDiagInfoMessage: GetDiagInfoList
TEST_F(DiagnosticPublisherTest, HandleDiagInfoMessage_GetDiagInfoList) {
    auto diag1 = std::make_shared<DiagInfo>(10, "Code10", DiagInfoStatus::PASS, "OK");
    diag_info_registry_->UpdateDiagInfo(diag1);

    auto diag2 = std::make_shared<DiagInfo>(20, "Code20", DiagInfoStatus::PASS, "OK");
    diag_info_registry_->UpdateDiagInfo(diag2);

    auto req_data = std::make_shared<VariantData>();
    auto msg = std::make_shared<Message>("mmf/diagnosticmgr/DiagnosticInfoListRequest", MessageProtocolType::DDS, "DiagListReq", req_data);
    auto get_diag_msg = std::make_shared<GetDiagInfoMessage>();
    get_diag_msg->SetMessage(msg);

    std::shared_ptr<Message> published_msg;
    EXPECT_CALL(*Mock_MessageTransmitterMock, PublishMessage(_))
        .WillOnce(DoAll(SaveArg<0>(&published_msg), Return(true)));

    ins->HandleDiagInfoMessage(get_diag_msg);

    ASSERT_NE(nullptr, published_msg);
    EXPECT_EQ("mmf/diagnosticmgr/DiagnosticInfoListResponse", published_msg->GetName());
    EXPECT_EQ(MessageProtocolType::DDS, published_msg->GetProtocolType());

    auto resp_data = published_msg->GetData();
    ASSERT_NE(nullptr, resp_data);
    EXPECT_EQ(1, resp_data->GetValue<int32_t>("ret_code"));
    auto codes = resp_data->GetValue<std::vector<int32_t>>("diag_codes");
    EXPECT_EQ(2, codes.size());
}

// Test HandleDiagInfoMessage: GetDiagInfoList with ROS rt/ prefix
TEST_F(DiagnosticPublisherTest, HandleDiagInfoMessage_GetDiagInfoList_ROS) {
    auto req_data = std::make_shared<VariantData>();
    auto msg = std::make_shared<Message>("rt/mmf/diagnosticmgr/DiagnosticInfoListRequest", MessageProtocolType::DDS_ROS, "DiagListReq", req_data);
    auto get_diag_msg = std::make_shared<GetDiagInfoMessage>();
    get_diag_msg->SetMessage(msg);

    std::shared_ptr<Message> published_msg;
    EXPECT_CALL(*Mock_MessageTransmitterMock, PublishMessage(_))
        .WillOnce(DoAll(SaveArg<0>(&published_msg), Return(true)));

    ins->HandleDiagInfoMessage(get_diag_msg);

    ASSERT_NE(nullptr, published_msg);
    EXPECT_EQ("rt/mmf/diagnosticmgr/DiagnosticInfoListResponse", published_msg->GetName());
    EXPECT_EQ(MessageProtocolType::DDS_ROS, published_msg->GetProtocolType());
}

// Test HandleDiagInfoMessage: Unsupported message
TEST_F(DiagnosticPublisherTest, HandleDiagInfoMessage_Unsupported) {
    auto req_data = std::make_shared<VariantData>();
    auto msg = std::make_shared<Message>("unknown/unsupported/message", MessageProtocolType::DDS, "UnknownReq", req_data);
    auto get_diag_msg = std::make_shared<GetDiagInfoMessage>();
    get_diag_msg->SetMessage(msg);

    EXPECT_CALL(*Mock_MessageTransmitterMock, PublishMessage(_)).Times(0);

    ins->HandleDiagInfoMessage(get_diag_msg);
}

// Test HandlePublicationProcess
TEST_F(DiagnosticPublisherTest, HandlePublicationProcess) {
    auto diag = std::make_shared<DiagInfo>(500, "PeriodicDiag", DiagInfoStatus::FATAL, "Fatal error detected");
    diag->SetSourceMessageName("SourceSensor");
    diag->SetRawData("{\"raw\": 1}");
    diag_info_registry_->UpdateDiagInfo(diag);

    std::shared_ptr<Message> published_msg;
    EXPECT_CALL(*Mock_MessageTransmitterMock, PublishMessage(_))
        .WillOnce(DoAll(SaveArg<0>(&published_msg), Return(true)));

    // First call should publish the updated info
    ins->HandlePublicationProcess(nullptr);

    ASSERT_NE(nullptr, published_msg);
    EXPECT_EQ("rt/mmf/diagnosticmgr/DiagnosticNotification", published_msg->GetName());
    EXPECT_EQ(MessageProtocolType::DDS, published_msg->GetProtocolType());

    auto resp_data = published_msg->GetData();
    ASSERT_NE(nullptr, resp_data);
    EXPECT_EQ(500, resp_data->GetValue<int32_t>("diag_code"));
    EXPECT_EQ("PeriodicDiag", resp_data->GetValue<std::string>("diag_name"));

    // Second call immediately after should NOT publish anything because update time is not updated
    EXPECT_CALL(*Mock_MessageTransmitterMock, PublishMessage(_)).Times(0);
    ins->HandlePublicationProcess(nullptr);
}

int main(int argc, char* argv[]) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

