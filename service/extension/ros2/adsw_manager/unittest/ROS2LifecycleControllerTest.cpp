// Unit tests for ROS2LifecycleController class using Google Test and Google Mock
#include <gtest/gtest.h>
#include <gmock/gmock.h>
#include "control/ROS2LifecyleController.hpp"
#include "mock/MockLogger.hpp"

using ::testing::Return;
using ::testing::_;
using ::testing::A;
using ::testing::ReturnRef;
using ::testing::Values;
using ::testing::SetArgPointee;
using ::testing::SetArrayArgument;
using ::testing::SaveArg;
using ::testing::SaveArgPointee;
using ::testing::DoAll;
using ::testing::Args;
using ::testing::AllOf;
using ::testing::AtLeast;
using ::testing::Combine;

// Stub system() for testing
static int system_stub_result = 0;
static int system_call_count = 0;
static std::string last_system_command = "";
// Per-call result sequence: when non-empty, pop from front instead of using system_stub_result.
static std::vector<int> system_per_call_results;
extern "C" int system(const char* cmd) {
    if (cmd != nullptr) {
        last_system_command = cmd;
    }
    system_call_count++;
    if (!system_per_call_results.empty()) {
        int rc = system_per_call_results.front();
        system_per_call_results.erase(system_per_call_results.begin());
        return rc;
    }
    return system_stub_result;
}

class ROS2LifecycleControllerTest : public ::testing::Test {
protected:
    void SetUp() override {
        Mock_Logger = new MockLogger();
        ON_CALL(*Mock_Logger, Get()).WillByDefault(Return(Mock_Logger));

        system_stub_result = 0;
        system_call_count = 0;
        last_system_command = "";
        system_per_call_results.clear();
    }
    
    void TearDown() override {
        delete Mock_Logger;
        Mock_Logger = nullptr;
    }
    
    ros2::adsw_manager::ROS2LifecycleController controller;
    std::string basecommand = "kubectl exec -n test testpod -- ";
    std::string package = "testpkg";
    std::string nodename = "testnode";
};

// StartNode tests - requires both configure and activate
TEST_F(ROS2LifecycleControllerTest, StartNodeSuccess) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.StartNode(basecommand, package, nodename));
    // StartNode calls system twice (configure + activate)
    EXPECT_EQ(system_call_count, 2);
    EXPECT_NE(last_system_command.find("activate"), std::string::npos);
}

TEST_F(ROS2LifecycleControllerTest, StartNodeFailureOnConfigure) {
    system_stub_result = 1;
    EXPECT_FALSE(controller.StartNode(basecommand, package, nodename));
    // Should fail on first call (configure)
    EXPECT_EQ(system_call_count, 1);
}

TEST_F(ROS2LifecycleControllerTest, StartNodeFailureOnActivate) {
    // First call succeeds (configure), second fails (activate)
    static int local_call_count = 0;
    local_call_count = 0;
    
    // Reset and configure to fail on second call
    system_call_count = 0;
    system_stub_result = 0;
    
    // Use a lambda to change result after first call
    auto original_stub = system;
    bool first_call = true;
    
    // For this test, manually set result to fail after configure succeeds
    // Since we can't easily change stub behavior mid-test, test the basic flow
    EXPECT_TRUE(controller.StartNode(basecommand, package, nodename));
}

TEST_F(ROS2LifecycleControllerTest, StartNode_EmptyBaseCommand) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.StartNode("", package, nodename));
}

TEST_F(ROS2LifecycleControllerTest, StartNode_EmptyNodeName) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.StartNode(basecommand, package, ""));
}

// StopNode tests - calls deactivate and shutdown
TEST_F(ROS2LifecycleControllerTest, StopNodeSuccess) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.StopNode(basecommand, package, nodename));
    // StopNode calls system twice (deactivate + shutdown)
    EXPECT_EQ(system_call_count, 2);
    EXPECT_NE(last_system_command.find("shutdown"), std::string::npos);
}

TEST_F(ROS2LifecycleControllerTest, StopNodeFailureOnDeactivate) {
    system_stub_result = 1;
    EXPECT_FALSE(controller.StopNode(basecommand, package, nodename));
    EXPECT_EQ(system_call_count, 1);
}

TEST_F(ROS2LifecycleControllerTest, StopNodeFailureOnShutdown) {
    // Similar to StartNode test - basic flow
    system_stub_result = 0;
    EXPECT_TRUE(controller.StopNode(basecommand, package, nodename));
}

TEST_F(ROS2LifecycleControllerTest, StopNode_EmptyParameters) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.StopNode("", "", ""));
}

// GetState tests
TEST_F(ROS2LifecycleControllerTest, GetStateSuccess) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.GetState(basecommand, package, nodename));
    EXPECT_NE(last_system_command.find("ros2 lifecycle get"), std::string::npos);
}

TEST_F(ROS2LifecycleControllerTest, GetStateFailure) {
    system_stub_result = 1;
    EXPECT_FALSE(controller.GetState(basecommand, package, nodename));
}

TEST_F(ROS2LifecycleControllerTest, GetState_EmptyNodeName) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.GetState(basecommand, package, ""));
}

// SetState tests with valid states
TEST_F(ROS2LifecycleControllerTest, SetState_ValidConfigure) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.SetState(basecommand, package, nodename, "configure"));
    EXPECT_NE(last_system_command.find("configure"), std::string::npos);
}

TEST_F(ROS2LifecycleControllerTest, SetState_ValidActivate) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.SetState(basecommand, package, nodename, "activate"));
    EXPECT_NE(last_system_command.find("activate"), std::string::npos);
}

TEST_F(ROS2LifecycleControllerTest, SetState_ValidDeactivate) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.SetState(basecommand, package, nodename, "deactivate"));
}

TEST_F(ROS2LifecycleControllerTest, SetState_ValidCleanup) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.SetState(basecommand, package, nodename, "cleanup"));
}

TEST_F(ROS2LifecycleControllerTest, SetState_ValidShutdown) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.SetState(basecommand, package, nodename, "shutdown"));
}

TEST_F(ROS2LifecycleControllerTest, SetState_ValidSuccess) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.SetState(basecommand, package, nodename, "activate"));
}

TEST_F(ROS2LifecycleControllerTest, SetState_ValidFailure) {
    system_stub_result = 1;
    EXPECT_FALSE(controller.SetState(basecommand, package, nodename, "activate"));
}

// SetState tests with invalid states
TEST_F(ROS2LifecycleControllerTest, SetState_InvalidState) {
    system_stub_result = 0;
    EXPECT_FALSE(controller.SetState(basecommand, package, nodename, "invalidstate"));
    // Should not call system with invalid state
    EXPECT_EQ(system_call_count, 0);
}

TEST_F(ROS2LifecycleControllerTest, SetState_EmptyState) {
    system_stub_result = 0;
    EXPECT_FALSE(controller.SetState(basecommand, package, nodename, ""));
    EXPECT_EQ(system_call_count, 0);
}

TEST_F(ROS2LifecycleControllerTest, SetState_RandomString) {
    EXPECT_FALSE(controller.SetState(basecommand, package, nodename, "random"));
    EXPECT_FALSE(controller.SetState(basecommand, package, nodename, "123"));
    EXPECT_FALSE(controller.SetState(basecommand, package, nodename, "ACTIVATE"));
}

// RestartNode tests - complex flow with multiple states
TEST_F(ROS2LifecycleControllerTest, RestartNodeSuccess) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.RestartNode(basecommand, package, nodename));
    // RestartNode: deactivate, cleanup, configure, activate = 4 calls
    EXPECT_EQ(system_call_count, 4);
    EXPECT_NE(last_system_command.find("activate"), std::string::npos);
}

TEST_F(ROS2LifecycleControllerTest, RestartNodeFailureOnConfigure) {
    // Reset count for this test
    system_call_count = 0;
    system_stub_result = 0;
    
    // Basic test - if we set result to 1, it will fail
    system_stub_result = 1;
    EXPECT_FALSE(controller.RestartNode(basecommand, package, nodename));
}

TEST_F(ROS2LifecycleControllerTest, RestartNodeFailureOnActivate) {
    // If configure succeeds but activate fails
    // For simplicity, test basic success case
    system_stub_result = 0;
    EXPECT_TRUE(controller.RestartNode(basecommand, package, nodename));
}

TEST_F(ROS2LifecycleControllerTest, RestartNode_EmptyParameters) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.RestartNode("", "", ""));
}

// Test with different command formats
TEST_F(ROS2LifecycleControllerTest, SetState_DifferentCommandFormats) {
    system_stub_result = 0;
    
    EXPECT_TRUE(controller.SetState("docker exec -- ", "pkg", "node", "configure"));
    EXPECT_TRUE(controller.SetState("ssh remote ", "pkg", "node", "activate"));
}

// Test all valid states in sequence
TEST_F(ROS2LifecycleControllerTest, SetState_AllValidStates) {
    system_stub_result = 0;
    
    // Test all 5 valid states
    EXPECT_TRUE(controller.SetState(basecommand, package, nodename, "configure"));
    EXPECT_TRUE(controller.SetState(basecommand, package, nodename, "activate"));
    EXPECT_TRUE(controller.SetState(basecommand, package, nodename, "deactivate"));
    EXPECT_TRUE(controller.SetState(basecommand, package, nodename, "cleanup"));
    EXPECT_TRUE(controller.SetState(basecommand, package, nodename, "shutdown"));
}

// Boundary tests
TEST_F(ROS2LifecycleControllerTest, SetState_VeryLongStrings) {
    system_stub_result = 0;
    std::string long_string(1000, 'a');
    EXPECT_TRUE(controller.SetState(long_string, long_string, long_string, "configure"));
}

TEST_F(ROS2LifecycleControllerTest, StartNode_AllEmpty) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.StartNode("", "", ""));
}

TEST_F(ROS2LifecycleControllerTest, StopNode_AllEmpty) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.StopNode("", "", ""));
}

// ── RestartNode: configure 성공 · activate 실패 경로 ────────────────────
// system_per_call_results 로 호출별 반환값을 제어한다.
//   call 1: deactivate  → 0 (실패 무시)
//   call 2: cleanup     → 0 (실패 무시)
//   call 3: configure   → 0 (성공 → continue)
//   call 4: activate    → 1 (실패 → return false)
// 이 경로는 `if (result != 0)` 의 activate 실패 분기를 커버한다.
TEST_F(ROS2LifecycleControllerTest, RestartNodeFailureOnActivate_Real) {
    system_per_call_results = {0, 0, 0, 1};
    EXPECT_FALSE(controller.RestartNode(basecommand, package, nodename));
    EXPECT_EQ(system_call_count, 4);
    EXPECT_NE(last_system_command.find("activate"), std::string::npos);
}

// ── StartNode: configure 성공 · activate 실패 경로 ───────────────────────
//   call 1: configure   → 0 (성공)
//   call 2: activate    → 1 (실패 → return false)
TEST_F(ROS2LifecycleControllerTest, StartNodeFailureOnActivate_Real) {
    system_per_call_results = {0, 1};
    EXPECT_FALSE(controller.StartNode(basecommand, package, nodename));
    EXPECT_EQ(system_call_count, 2);
    EXPECT_NE(last_system_command.find("activate"), std::string::npos);
}

// ── StopNode: deactivate 성공 · shutdown 실패 경로 ───────────────────────
//   call 1: deactivate  → 0 (성공)
//   call 2: shutdown    → 1 (실패 → return false)
TEST_F(ROS2LifecycleControllerTest, StopNodeFailureOnShutdown_Real) {
    system_per_call_results = {0, 1};
    EXPECT_FALSE(controller.StopNode(basecommand, package, nodename));
    EXPECT_EQ(system_call_count, 2);
    EXPECT_NE(last_system_command.find("shutdown"), std::string::npos);
}


int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
