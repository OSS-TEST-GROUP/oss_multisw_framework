#include <gtest/gtest.h>

#include "DiagnosticManager.cpp"
#include "diagnostic/DiagnosticPublisher.cpp"
#include "diagnostic/DiagInfoRegistry.cpp"
#include "diagnostic/DiagInfo.cpp"
#include "diagnostic/VariantData.cpp"
#include "diagnostic_analyzer/DiagnosticAnalyzer.cpp"
#include "diagnostic_analyzer/ConditionEvaluator.cpp"
#include "diagnostic_analyzer/PolicyManager.cpp"
#include "diagnostic_analyzer/DiagPolicy.cpp"
#include "diagnostic_analyzer/DiagPolicyRule.cpp"
#include "diagnostic_analyzer/ReferenceMessage.cpp"
#include "diagnostic_analyzer/DataManager.cpp"
#include "transmitter/request_msg/IncomingMessageBase.cpp"
#include "transmitter/Message.cpp"
#include "transmitter/MessageTransmitter.cpp"
#include "transmitter/MessageProtocol.cpp"
#include "transmitter/dds/DDSProtocol.cpp"
#include "transmitter/dds/DDSDynamicIDLParser.cpp"
#include "executor/ServiceExecutor.cpp"
#include "executor/ServiceTask.cpp"
#include "executor/RequestBase.cpp"
#include "logger/Logger.cpp"

using namespace diagnostic_manager;

namespace {

class FailingServiceExecutor : public ServiceExecutor {
public:
    bool fail_init{false};
    bool fail_start{false};
    bool Initialize() override {
        if (fail_init) return false;
        return ServiceExecutor::Initialize();
    }
    bool Start() override {
        if (fail_start) return false;
        return ServiceExecutor::Start();
    }
};

class FailingMessageTransmitter : public MessageTransmitter {
public:
    explicit FailingMessageTransmitter(std::shared_ptr<ServiceExecutor> executor)
        : MessageTransmitter(executor) {}
    bool Initialize() override {
        return false;
    }
};

class FailingDiagnosticAnalyzer : public DiagnosticAnalyzer {
public:
    FailingDiagnosticAnalyzer(std::shared_ptr<ServiceExecutor> exec,
                              std::shared_ptr<MessageTransmitter> trans,
                              std::shared_ptr<DiagInfoRegistry> reg)
        : DiagnosticAnalyzer(exec, trans, reg) {}
    bool Initialize() override {
        return false;
    }
};

class FailingDiagnosticPublisher : public DiagnosticPublisher {
public:
    FailingDiagnosticPublisher(std::shared_ptr<ServiceExecutor> exec,
                                std::shared_ptr<MessageTransmitter> trans,
                                std::shared_ptr<DiagInfoRegistry> reg)
        : DiagnosticPublisher(exec, trans, reg) {}
    bool Initialize() override {
        return false;
    }
};

} // namespace

class DiagnosticManagerTest : public ::testing::Test {
protected:
    virtual void SetUp() {
        ins = new DiagnosticManager();
    }

    virtual void TearDown() {
        if (ins) {
            ins->Stop();
            delete ins;
            ins = nullptr;
        }
    }

    DiagnosticManager* ins;
};

TEST_F(DiagnosticManagerTest, Initialize_Success) {
    EXPECT_TRUE(ins->Initialize());
    EXPECT_TRUE(ins->Start());
    ins->Stop();
}

TEST_F(DiagnosticManagerTest, Initialize_Fail_ServiceExecutor) {
    auto failing_executor = std::make_shared<FailingServiceExecutor>();
    failing_executor->fail_init = true;
    DiagnosticManager mgr(failing_executor, nullptr, nullptr, nullptr, nullptr);
    EXPECT_FALSE(mgr.Initialize());
}

TEST_F(DiagnosticManagerTest, Initialize_Fail_MessageTransmitter) {
    auto exec = std::make_shared<ServiceExecutor>();
    auto failing_trans = std::make_shared<FailingMessageTransmitter>(exec);
    DiagnosticManager mgr(exec, failing_trans, nullptr, nullptr, nullptr);
    EXPECT_FALSE(mgr.Initialize());
}

TEST_F(DiagnosticManagerTest, Initialize_Fail_DiagnosticAnalyzer) {
    auto exec = std::make_shared<ServiceExecutor>();
    auto trans = std::make_shared<MessageTransmitter>(exec);
    auto reg = std::make_shared<DiagInfoRegistry>();
    auto failing_analyzer = std::make_shared<FailingDiagnosticAnalyzer>(exec, trans, reg);
    DiagnosticManager mgr(exec, trans, reg, failing_analyzer, nullptr);
    EXPECT_TRUE(mgr.Initialize()); // DiagnosticAnalyzer init failure logs error but does not abort Initialize()
    mgr.Stop();
}

TEST_F(DiagnosticManagerTest, Initialize_Fail_DiagnosticPublisher) {
    auto exec = std::make_shared<ServiceExecutor>();
    auto trans = std::make_shared<MessageTransmitter>(exec);
    auto reg = std::make_shared<DiagInfoRegistry>();
    auto failing_pub = std::make_shared<FailingDiagnosticPublisher>(exec, trans, reg);
    DiagnosticManager mgr(exec, trans, reg, nullptr, failing_pub);
    EXPECT_TRUE(mgr.Initialize()); // DiagnosticPublisher init failure logs error but does not abort Initialize()
    mgr.Stop();
}

TEST_F(DiagnosticManagerTest, Start_Fail_NoExecutor) {
    DiagnosticManager mgr(nullptr, nullptr, nullptr, nullptr, nullptr);
    EXPECT_FALSE(mgr.Start());
    mgr.Stop();
}

TEST_F(DiagnosticManagerTest, Start_Fail_ExecutorStartFail) {
    auto failing_executor = std::make_shared<FailingServiceExecutor>();
    failing_executor->fail_start = true;
    DiagnosticManager mgr(failing_executor, nullptr, nullptr, nullptr, nullptr);
    EXPECT_FALSE(mgr.Start());
    mgr.Stop();
}

TEST_F(DiagnosticManagerTest, Stop_Without_Init) {
    DiagnosticManager mgr;
    mgr.Stop(); // Null-safe stop
}

int main(int argc, char* argv[]) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
