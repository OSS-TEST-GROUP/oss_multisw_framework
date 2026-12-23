// Unit tests for ROS2NodeController class using Google Test and Google Mock
#include <gtest/gtest.h>
#include <gmock/gmock.h>
#include "control/ROS2NodeController.hpp"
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

class ROS2NodeControllerTest : public ::testing::Test {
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
    
    ros2::adsw_manager::ROS2NodeController controller;
    std::string basecommand = "kubectl exec -n test testpod -- ";
    std::string package = "testpkg";
    std::string nodename = "testnode";
};

// StartNode tests
TEST_F(ROS2NodeControllerTest, StartNodeSuccess) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.StartNode(basecommand, package, nodename));
    EXPECT_NE(last_system_command.find("ros2 run"), std::string::npos);
}

TEST_F(ROS2NodeControllerTest, StartNodeFailure) {
    system_stub_result = 1;
    EXPECT_FALSE(controller.StartNode(basecommand, package, nodename));
}

TEST_F(ROS2NodeControllerTest, StartNode_EmptyBaseCommand) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.StartNode("", package, nodename));
}

TEST_F(ROS2NodeControllerTest, StartNode_EmptyPackage) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.StartNode(basecommand, "", nodename));
}

TEST_F(ROS2NodeControllerTest, StartNode_EmptyNodeName) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.StartNode(basecommand, package, ""));
}

TEST_F(ROS2NodeControllerTest, StartNode_AllEmpty) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.StartNode("", "", ""));
}

// StopNode tests
TEST_F(ROS2NodeControllerTest, StopNodeSuccess) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.StopNode(basecommand, package, nodename));
    EXPECT_NE(last_system_command.find("kill"), std::string::npos);
}

TEST_F(ROS2NodeControllerTest, StopNodeFailure) {
    system_stub_result = 1;
    EXPECT_FALSE(controller.StopNode(basecommand, package, nodename));
}

TEST_F(ROS2NodeControllerTest, StopNode_EmptyBaseCommand) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.StopNode("", package, nodename));
}

TEST_F(ROS2NodeControllerTest, StopNode_EmptyAll) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.StopNode("", "", ""));
}

// GetState tests
TEST_F(ROS2NodeControllerTest, GetStateSuccess) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.GetState(basecommand, package, nodename));
    EXPECT_NE(last_system_command.find("ros2 node list"), std::string::npos);
}

TEST_F(ROS2NodeControllerTest, GetStateFailure) {
    system_stub_result = 1;
    EXPECT_FALSE(controller.GetState(basecommand, package, nodename));
}

TEST_F(ROS2NodeControllerTest, GetState_EmptyNodeName) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.GetState(basecommand, package, ""));
}

// SetState tests - should always return false (not supported)
TEST_F(ROS2NodeControllerTest, SetState_AlwaysFalse) {
    system_stub_result = 0;
    EXPECT_FALSE(controller.SetState(basecommand, package, nodename, "activate"));
}

TEST_F(ROS2NodeControllerTest, SetState_DifferentStates) {
    EXPECT_FALSE(controller.SetState(basecommand, package, nodename, "configure"));
    EXPECT_FALSE(controller.SetState(basecommand, package, nodename, "deactivate"));
    EXPECT_FALSE(controller.SetState(basecommand, package, nodename, "shutdown"));
    EXPECT_FALSE(controller.SetState(basecommand, package, nodename, ""));
}

TEST_F(ROS2NodeControllerTest, SetState_EmptyAll) {
    EXPECT_FALSE(controller.SetState("", "", "", ""));
}

// RestartNode tests
TEST_F(ROS2NodeControllerTest, RestartNodeSuccess) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.RestartNode(basecommand, package, nodename));
}

TEST_F(ROS2NodeControllerTest, RestartNodeFailureOnStop) {
    system_stub_result = 1;
    EXPECT_FALSE(controller.RestartNode(basecommand, package, nodename));
}

TEST_F(ROS2NodeControllerTest, RestartNodeFailureOnStart) {
    // First call (StopNode) succeeds, second call (StartNode) fails
    static int call_count = 0;
    call_count = 0;
    
    // Create a new stub that alternates results
    auto old_stub = system_stub_result;
    system_stub_result = 0; // Stop succeeds
    
    // This test is tricky - we need to make StopNode succeed and StartNode fail
    // Since the stub doesn't track state, we'll just test the basic failure path
    system_stub_result = 1;
    bool result = controller.RestartNode(basecommand, package, nodename);
    // Should fail because StopNode fails first
    EXPECT_FALSE(result);
}

TEST_F(ROS2NodeControllerTest, RestartNode_EmptyParameters) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.RestartNode("", "", ""));
}

// Test with different command formats
TEST_F(ROS2NodeControllerTest, StartNode_DifferentCommandFormats) {
    system_stub_result = 0;
    
    EXPECT_TRUE(controller.StartNode("docker exec container -- ", "pkg", "node"));
    EXPECT_TRUE(controller.StartNode("ssh remote ", "pkg", "node"));
    EXPECT_TRUE(controller.StartNode("/usr/bin/env ", "pkg", "node"));
}

// Test boundary conditions
TEST_F(ROS2NodeControllerTest, StartNode_VeryLongStrings) {
    system_stub_result = 0;
    std::string long_string(1000, 'a');
    EXPECT_TRUE(controller.StartNode(long_string, long_string, long_string));
}

TEST_F(ROS2NodeControllerTest, StopNode_VeryLongStrings) {
    system_stub_result = 0;
    std::string long_string(1000, 'b');
    EXPECT_TRUE(controller.StopNode(long_string, long_string, long_string));
}

// ── RestartNode: StopNode 성공 · StartNode 실패 경로 ────────────────────
// system_per_call_results 로 호출별 반환값을 제어한다.
//   call 1: StopNode(kill)   → 0 (성공)
//   call 2: StartNode(run)   → 1 (실패 → return false)
// 이 경로는 `if (!StartNode(...))` 의 true 분기를 커버한다.
TEST_F(ROS2NodeControllerTest, RestartNodeFailureOnStart_Real) {
    system_per_call_results = {0, 1};
    EXPECT_FALSE(controller.RestartNode(basecommand, package, nodename));
    EXPECT_EQ(system_call_count, 2);
}

// ── GetState 명령 확인 ──────────────────────────────────────────────────
TEST_F(ROS2NodeControllerTest, GetState_CommandContainsNodeName) {
    system_stub_result = 0;
    EXPECT_TRUE(controller.GetState(basecommand, package, nodename));
    EXPECT_NE(last_system_command.find(nodename), std::string::npos);
}


int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
