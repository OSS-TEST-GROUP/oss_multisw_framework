#include <gtest/gtest.h>
#include <gmock/gmock.h>
#include "otam_main/otam_main.h"        // SUT (System Under Test)
#include "mock_service.h"     // Our separated mocks
#include "otam_common/otam_dds_impl.h"  // For OtamDdsParticipant::Shutdown

#include <stdexcept> // For std::runtime_error
#include <cstdlib>
#include <iostream>
#include <string>
#include <unistd.h>

// Global environment: tear down the shared FastDDS DomainParticipant after
// RUN_ALL_TESTS() returns but before static destructors fire. This avoids a
// SIGSEGV at program exit caused by undefined destruction order between the
// participant singleton and DDS impls still held by other test suites.
class DdsShutdownEnv : public ::testing::Environment {
 public:
  ~DdsShutdownEnv() override = default;
  void SetUp() override {}
  void TearDown() override {
    OtamDdsParticipant::GetInstance().Shutdown();
  }
};

// Test fixture for OtamMain
class OtamMainTest : public ::testing::Test {
 protected:
  std::shared_ptr<MockService> mock_service_1;
  std::shared_ptr<MockService> mock_service_2;
  std::shared_ptr<MockDiagnosticService> mock_diagnostic_service;
  std::vector<std::shared_ptr<OtamService>> mock_services_vector;

  void SetUp() override {
    mock_service_1 = std::make_shared<MockService>();
    mock_service_2 = std::make_shared<MockService>();
    mock_diagnostic_service = std::make_shared<MockDiagnosticService>();

    mock_services_vector.push_back(mock_service_1);
    mock_services_vector.push_back(mock_service_2);
    mock_services_vector.push_back(mock_diagnostic_service); // Add diagnostic service to the list
  }
};

// Test case for Initialize method
TEST_F(OtamMainTest, InitializeCallsInitializeOnAllUnits) {
  OtamMain otam_main(mock_services_vector);

  // Expect Initialize to be called on all mock services
  EXPECT_CALL(*mock_service_1, Initialize()).Times(1);
  EXPECT_CALL(*mock_service_2, Initialize()).Times(1);
  EXPECT_CALL(*mock_diagnostic_service, Initialize()).Times(1);

  otam_main.Initialize();
}

// Test case for Start method
TEST_F(OtamMainTest, StartCallsStartOnAllUnits) {
  OtamMain otam_main(mock_services_vector);

  // Expect Start to be called on all mock services
  EXPECT_CALL(*mock_service_1, Start()).Times(1);
  EXPECT_CALL(*mock_service_2, Start()).Times(1);
  EXPECT_CALL(*mock_diagnostic_service, Start()).Times(1);

  otam_main.Start();
}

// Test case for Stop method
TEST_F(OtamMainTest, StopCallsStopOnAllUnits) {
  OtamMain otam_main(mock_services_vector);

  // Expect Stop to be called on all mock services
  EXPECT_CALL(*mock_service_1, Stop()).Times(1);
  EXPECT_CALL(*mock_service_2, Stop()).Times(1);
  EXPECT_CALL(*mock_diagnostic_service, Stop()).Times(1);

  otam_main.Stop();
}

// Test case for error handling during initialization
// TEST_F(OtamMainTest, InitializeHandlesErrorAndReportsToDiagnosticService) {
//   // Simulate an error during initialization of mock_service_1
//   EXPECT_CALL(*mock_service_1, Initialize())
//       .WillOnce(::testing::Throw(std::runtime_error("Simulated Init Error")));
//   EXPECT_CALL(*mock_service_2, Initialize()).Times(1);
//   EXPECT_CALL(*mock_diagnostic_service, Initialize()).Times(1);
//   // Expect UpdateErrorStatus to be called on the diagnostic service
//   EXPECT_CALL(*mock_diagnostic_service, UpdateErrorStatus(::testing::HasSubstr("Simulated Init Error")))
//       .Times(1);

//   OtamMain otam_main(mock_services_vector);
//   otam_main.Initialize();
// }

// // Test case for error handling during start
// TEST_F(OtamMainTest, StartHandlesErrorAndReportsToDiagnosticService) {
//   // Ensure initialization passes before testing start errors
//   EXPECT_CALL(*mock_service_1, Initialize()).Times(1);
//   EXPECT_CALL(*mock_service_2, Initialize()).Times(1);
//   EXPECT_CALL(*mock_diagnostic_service, Initialize()).Times(1);
  
//   // Simulate an error during start of mock_service_2
//   EXPECT_CALL(*mock_service_1, Start()).Times(1);
//   EXPECT_CALL(*mock_service_2, Start())
//       .WillOnce(::testing::Throw(std::runtime_error("Simulated Start Error")));
//   EXPECT_CALL(*mock_diagnostic_service, Start()).Times(1);
//   // Expect UpdateErrorStatus to be called on the diagnostic service
//   EXPECT_CALL(*mock_diagnostic_service, UpdateErrorStatus(::testing::HasSubstr("Simulated Start Error")))
//       .Times(1);

//   OtamMain otam_main(mock_services_vector);
//   otam_main.Initialize(); // Necessary for Start to be called on all services
//   otam_main.Start();
// }

// Test case for error handling during stop (should not report to diagnostic service for stop)
TEST_F(OtamMainTest, StopHandlesErrorButDoesNotReportToDiagnosticService) {
  // Ensure initialization and start pass before testing stop errors
  EXPECT_CALL(*mock_service_1, Initialize()).Times(1);
  EXPECT_CALL(*mock_service_2, Initialize()).Times(1);
  EXPECT_CALL(*mock_diagnostic_service, Initialize()).Times(1);
  EXPECT_CALL(*mock_service_1, Start()).Times(1);
  EXPECT_CALL(*mock_service_2, Start()).Times(1);
  EXPECT_CALL(*mock_diagnostic_service, Start()).Times(1);

  // Simulate an error during stop of mock_service_1
  EXPECT_CALL(*mock_service_1, Stop())
      .WillOnce(::testing::Throw(std::runtime_error("Simulated Stop Error")));
  EXPECT_CALL(*mock_service_2, Stop()).Times(1);
  EXPECT_CALL(*mock_diagnostic_service, Stop()).Times(1);
  // Expect UpdateErrorStatus NOT to be called on the diagnostic service for stop errors
  EXPECT_CALL(*mock_diagnostic_service, UpdateErrorStatus(::testing::_)).Times(0);

  OtamMain otam_main(mock_services_vector);
  otam_main.Initialize();
  otam_main.Start();
  otam_main.Stop();
}

// 시험용 DDS 도메인으로 격리한다 (2026-12-15).
// 기본 도메인 0 에는 개발 PC·CI 에이전트에서 돌고 있는 실제 MMF(lifecycle_mgr·OtaManager)가 있을 수
// 있다. 같은 네트워크(docker bridge 포함)의 진짜 lifecycle_mgr 가 시험이 보낸 SetServiceModeRequest 에
// 응답해, 시험이 직접 넣는 응답보다 먼저 pending 요청을 가져가 F013_*/F010_*/QA_* 가 0ms 로 간헐
// 실패했다(25 회 중 7 회 → 네트워크 격리 시 0 회). 명시한 값(MMF_DDS_DOMAIN_ID / DDS_DOMAIN_ID)은 존중.
// pid 를 섞어 같은 호스트에서 동시에 도는 시험끼리도 덜 겹치게 한다. 도메인 상한 232.
static void IsolateDdsDomainForTests() {
  if (std::getenv("MMF_DDS_DOMAIN_ID") != nullptr || std::getenv("DDS_DOMAIN_ID") != nullptr) {
    return;
  }
  const std::string domain = std::to_string(150 + (::getpid() % 80));
  ::setenv("DDS_DOMAIN_ID", domain.c_str(), 0);
  std::cout << "[otam_main_tests] DDS_DOMAIN_ID=" << domain << " (test isolation)" << std::endl;
}

int main(int argc, char **argv) {
  IsolateDdsDomainForTests();  // participant 가 처음 만들어지기 전에
  ::testing::InitGoogleMock(&argc, argv);
  // GTest takes ownership of the Environment pointer.
  ::testing::AddGlobalTestEnvironment(new DdsShutdownEnv());
  return RUN_ALL_TESTS();
}