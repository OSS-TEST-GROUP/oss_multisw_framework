// k3s 우선 · docker 대체 (Container::HasDockerFallback) 단위 테스트.
//
// docker 호출은 FakeCmdContainerController 가 가로챈다. k3s Pod 의 claim 은 테스트 프로세스가
// 같은 파일에 배타 flock 을 걸어 흉내 낸다 — flock 은 열린 파일 단위라 같은 프로세스 안에서도
// 다른 fd 끼리는 충돌한다.

#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <memory>
#include <string>
#include <sys/file.h>
#include <unistd.h>

#include "mock/FakeCmdContainerController.hpp"
#include "mock/MockLogger.hpp"
#include "service/Container.hpp"

using ::testing::Return;
using ros2::adsw_manager::Container;
using ros2::adsw_manager::ContainerType;
using ros2::adsw_manager::testing_support::FakeCmdContainerController;

namespace {

bool AnyContains(const std::vector<std::string>& cmds, const std::string& needle) {
    for (const auto& c : cmds) {
        if (c.find(needle) != std::string::npos) return true;
    }
    return false;
}

class ContainerFallbackTest : public ::testing::Test {
  protected:
    void SetUp() override {
        Mock_Logger = new MockLogger();
        ON_CALL(*Mock_Logger, Get()).WillByDefault(Return(Mock_Logger));
        dir_ = "container_fallback_test";
        std::system(("rm -rf " + dir_ + " && mkdir -p " + dir_).c_str());
        ::setenv("OSS_WORKLOAD_DIR", dir_.c_str(), 1);
        ::unsetenv("OSS_WORKLOAD_MODE");
        // Settings 모드 = 도메인 파일 (+ 옛 workload.env) — 시험이 쓰기 전에는 없다
        // (보드의 /mmf-config 를 읽지 않게)
        mode_env_ = dir_ + "/domain.env";
        legacy_env_ = dir_ + "/workload.env";
        ::setenv("MMF_DOMAIN_ENV_FILE", mode_env_.c_str(), 1);
        ::setenv("MMF_WORKLOAD_ENV_FILE", legacy_env_.c_str(), 1);

        ctl = std::make_unique<FakeCmdContainerController>();
        container = std::make_shared<Container>(
            "autoware-control", "ghcr.io/oss-test-group/autoware-partition:adsw-control",
            "", "adsw", ContainerType::K3S);
        container->SetObserveOnly(true);
        container->SetDockerFallback(true);
        container->SetFallbackGraceSec(0);
        container->SetEntrypoint("/ros_entrypoint.sh");
        container->SetWorkloadMode("k3s");  // 기본은 docker — 대체 시험은 k3s 모드에서
        container->SetExtraArgs({"--network", "host", "--restart", "unless-stopped",
                                 "-v", "${AUTOWARE_MAP_ROOT:-/home/beyhpc/autoware_map}:/autoware_map:ro"});
        container->SetCommandArgs({"bash", dir_ + "/autoware-control.start.sh"});
        ASSERT_TRUE(ctl->AddContainer(container));
        // 기본: docker 대체는 안 돌고, 이미지 동기화 태그도 없다
        ctl->capture_by_substr["{{.State.Running}}' autoware-control"] = "false\n";
    }

    void TearDown() override {
        if (claim_fd_ >= 0) ::close(claim_fd_);
        if (pod_fd_ >= 0) ::close(pod_fd_);
        ::unsetenv("OSS_WORKLOAD_DIR");
        ::unsetenv("OSS_WORKLOAD_MODE");
        ::unsetenv("MMF_DOMAIN_ENV_FILE");
        ::unsetenv("MMF_WORKLOAD_ENV_FILE");
        ctl.reset();
        delete Mock_Logger;
        Mock_Logger = nullptr;
    }

    void HoldClaim() {
        claim_fd_ = ::open((dir_ + "/autoware-control.claim").c_str(), O_RDWR | O_CREAT, 0644);
        ASSERT_GE(claim_fd_, 0);
        ASSERT_EQ(::flock(claim_fd_, LOCK_EX | LOCK_NB), 0);
    }

    // Pod 의 guard.sh 가 사는 동안 쥐는 <W>.pod — 정지 표식을 보고 기다리는 Pod 를 흉내 낸다
    void HoldPodLock() {
        pod_fd_ = ::open((dir_ + "/autoware-control.pod").c_str(), O_RDWR | O_CREAT, 0644);
        ASSERT_GE(pod_fd_, 0);
        ASSERT_EQ(::flock(pod_fd_, LOCK_EX | LOCK_NB), 0);
    }

    void ReleaseClaim() {
        if (claim_fd_ >= 0) ::close(claim_fd_);
        claim_fd_ = -1;
    }

    bool HoldFileExists() const {
        return ::access((dir_ + "/autoware-control.hold").c_str(), F_OK) == 0;
    }

    void FallbackRunning() {
        ctl->capture_by_substr["{{.State.Running}}' autoware-control"] = "true\n";
    }

    // hmi_launcher Settings(원격은 domain_agent)가 쓰는 도메인 파일을 흉내 낸다 — 도메인 줄과 함께 있다
    void WriteModeFile(const std::string& body) {
        std::ofstream(mode_env_, std::ios::trunc) << "DDS_DOMAIN_ID=42\nROS_DOMAIN_ID=42\n" << body;
    }

    void WriteLegacyModeFile(const std::string& body) {
        std::ofstream(legacy_env_, std::ios::trunc) << body;
    }

    std::string dir_, mode_env_, legacy_env_;
    int claim_fd_ = -1;
    int pod_fd_ = -1;
    std::unique_ptr<FakeCmdContainerController> ctl;
    std::shared_ptr<Container> container;
};

}  // namespace

TEST_F(ContainerFallbackTest, FallbackOnlyAppliesToK3sContainers) {
    auto docker = std::make_shared<Container>("plain", "img", "", "", ContainerType::DOCKER);
    docker->SetDockerFallback(true);
    EXPECT_FALSE(docker->HasDockerFallback());
    EXPECT_TRUE(container->HasDockerFallback());
}

TEST_F(ContainerFallbackTest, ClaimHeldReportsRunningWithoutTouchingDocker) {
    // Given: k3s Pod 가 claim 을 쥐고 있다 (API 가 죽어 있어도 로컬 잠금은 참이다)
    HoldClaim();
    // Then: 돌고 있다고 보고하고, Start 해도 docker 로 띄우지 않는다
    EXPECT_TRUE(ctl->IsContainerRunning("autoware-control"));
    ctl->ReconcileFallback("autoware-control");
    EXPECT_TRUE(ctl->StartContainer("autoware-control"));
    EXPECT_FALSE(AnyContains(ctl->run_cmds, "docker run"));
}

TEST_F(ContainerFallbackTest, NoClaimWithinGraceWaits) {
    container->SetFallbackGraceSec(3600);
    ctl->ReconcileFallback("autoware-control");
    EXPECT_FALSE(AnyContains(ctl->run_cmds, "docker run"));
}

TEST_F(ContainerFallbackTest, NoClaimPastGraceStartsGuardedFallback) {
    ctl->PushRc({1});  // 첫 RunCommand = docker image inspect <동기화 태그> → 없음 → yaml 이미지
    ctl->ReconcileFallback("autoware-control");

    ASSERT_TRUE(AnyContains(ctl->run_cmds, "docker run -d --rm --init --log-opt max-size=50m --log-opt max-file=5 --name autoware-control"));
    std::string run;
    for (const auto& c : ctl->run_cmds) {
        if (c.find("docker run") != std::string::npos) run = c;
    }
    EXPECT_NE(run.find("-v " + dir_ + ":" + dir_), std::string::npos);
    EXPECT_NE(run.find("-e OSS_WORKLOAD=autoware-control"), std::string::npos);
    // yaml 인자는 셸 확장을 위해 그대로, 가드는 따옴표로 감싸 넘긴다
    EXPECT_NE(run.find("${AUTOWARE_MAP_ROOT:-/home/beyhpc/autoware_map}:/autoware_map:ro"),
              std::string::npos);
    EXPECT_NE(run.find("--entrypoint /bin/bash ghcr.io/oss-test-group/autoware-partition:adsw-control -c '"),
              std::string::npos);
    EXPECT_NE(run.find("' oss-fallback /ros_entrypoint.sh bash " + dir_ + "/autoware-control.start.sh"),
              std::string::npos);
    // 부팅 때 docker 가 스스로 되살리면 k3s Pod 와 경합한다
    EXPECT_EQ(run.find("--restart"), std::string::npos);
}

TEST_F(ContainerFallbackTest, GuardIsSafelyQuotedForTheShell) {
    ctl->ReconcileFallback("autoware-control");
    std::string run;
    for (const auto& c : ctl->run_cmds) {
        if (c.find("docker run") != std::string::npos) run = c;
    }
    // 가드 안의 $OSS_WORKLOAD 가 바깥 셸(system)에서 확장되면 안 된다
    EXPECT_NE(run.find("\"$OSS_WORKLOAD_DIR/$OSS_WORKLOAD.run\""), std::string::npos);
    EXPECT_NE(run.find("exec \"$@\"'"), std::string::npos);
}

TEST_F(ContainerFallbackTest, UsesSyncedImageWhenPresent) {
    // docker image inspect oss-fallback/... 가 성공하면 그 태그로 띄운다
    ctl->ReconcileFallback("autoware-control");  // rc 기본 0 → 태그가 있는 것으로 본다
    EXPECT_TRUE(AnyContains(ctl->run_cmds, "--entrypoint /bin/bash oss-fallback/autoware-control:current -c"));
}

TEST_F(ContainerFallbackTest, ClaimAppearingStopsRunningFallback) {
    FallbackRunning();
    HoldClaim();
    ctl->ReconcileFallback("autoware-control");
    EXPECT_TRUE(AnyContains(ctl->run_cmds, "docker stop -t 10 autoware-control"));
}

TEST_F(ContainerFallbackTest, OperatorStopSuppressesAutoFallbackUntilStart) {
    FallbackRunning();
    EXPECT_TRUE(ctl->StopContainer("autoware-control"));
    ctl->capture_by_substr["{{.State.Running}}' autoware-control"] = "false\n";
    ctl->run_cmds.clear();

    ctl->ReconcileFallback("autoware-control");
    EXPECT_FALSE(AnyContains(ctl->run_cmds, "docker run"));

    container->SetFallbackGraceSec(3600);
    EXPECT_TRUE(ctl->StartContainer("autoware-control"));  // Start 는 grace 와 무관하다
    EXPECT_TRUE(AnyContains(ctl->run_cmds, "docker run -d --rm --init --log-opt max-size=50m --log-opt max-file=5 --name autoware-control"));
}

TEST_F(ContainerFallbackTest, K3sStopLeavesHoldForThePodGuard) {
    // Given: k3s Pod 가 워크로드를 돌린다
    HoldPodLock();
    HoldClaim();
    // When: 운영자 Stop — Pod 를 지우지 않고 정지 표식만 남긴다(guard.sh 가 워크로드를 내린다)
    EXPECT_TRUE(ctl->StopContainer("autoware-control"));
    EXPECT_TRUE(HoldFileExists());
    EXPECT_FALSE(AnyContains(ctl->run_cmds, "kubectl"));
    // guard 가 내리기 전에는 아직 돈다
    EXPECT_EQ(ctl->GetContainerStatusStr("autoware-control"), "running");
    // Then: guard 가 claim 을 놓으면 STOPPED 로 보고한다 — Deployment 가 Ready 여도
    ReleaseClaim();
    EXPECT_EQ(ctl->GetContainerStatusStr("autoware-control"), "exited");
    EXPECT_FALSE(AnyContains(ctl->capture_cmds, "kubectl"));
    // 그리고 claim 이 비어도 docker 대체를 띄우지 않는다
    ctl->ReconcileFallback("autoware-control");
    EXPECT_FALSE(AnyContains(ctl->run_cmds, "docker run"));
}

TEST_F(ContainerFallbackTest, K3sStartReleasesHoldToTheWaitingPod) {
    HoldPodLock();
    ASSERT_TRUE(ctl->StopContainer("autoware-control"));
    ctl->run_cmds.clear();
    // When: 운영자 Start — Pod 가 기다리고 있으면 표식만 지운다(guard.sh 가 넘겨받는다)
    EXPECT_TRUE(ctl->StartContainer("autoware-control"));
    EXPECT_FALSE(HoldFileExists());
    EXPECT_FALSE(AnyContains(ctl->run_cmds, "docker run"));
}

TEST_F(ContainerFallbackTest, K3sStartReportsRunningOnlyOnceThePodClaims) {
    // Given: 운영자가 멈춰서 Pod 가 기다린다 — Deployment 는 그래도 Ready 다
    HoldPodLock();
    ctl->capture_by_substr["kubectl get deploy autoware-control"] = "'1/1'";
    ASSERT_TRUE(ctl->StopContainer("autoware-control"));
    ASSERT_EQ(ctl->GetContainerStatusStr("autoware-control"), "exited");
    // When: Start — 표식은 지워졌지만 guard.sh 가 아직 claim 을 잡지 않았다
    ASSERT_TRUE(ctl->StartContainer("autoware-control"));
    // Then: 워크로드가 뜨기 전에는 RUNNING 이 아니다
    EXPECT_EQ(ctl->GetContainerStatusStr("autoware-control"), "pending");
    EXPECT_FALSE(ctl->IsContainerRunning("autoware-control"));
    // guard.sh 가 claim 을 잡으면 RUNNING
    HoldClaim();
    EXPECT_EQ(ctl->GetContainerStatusStr("autoware-control"), "running");
}

TEST_F(ContainerFallbackTest, K3sStartWithoutPodStartsDockerRightAway) {
    // Pod 가 없다(server 다운) — 표식을 지우고 grace 를 기다리지 않고 docker 로 띄운다
    container->SetFallbackGraceSec(3600);
    ASSERT_TRUE(ctl->StopContainer("autoware-control"));
    EXPECT_TRUE(ctl->StartContainer("autoware-control"));
    EXPECT_FALSE(HoldFileExists());
    EXPECT_TRUE(AnyContains(ctl->run_cmds, "docker run -d --rm --init --log-opt max-size=50m --log-opt max-file=5 --name autoware-control"));
}

TEST_F(ContainerFallbackTest, HoldSurvivesAdswManagerRestart) {
    // Stop 은 디스크에 남는다 — 새 컨트롤러(adsw_manager 재시작)도 자동 대체를 띄우지 않는다
    ASSERT_TRUE(ctl->StopContainer("autoware-control"));
    auto fresh = std::make_unique<FakeCmdContainerController>();
    ASSERT_TRUE(fresh->AddContainer(container));
    fresh->capture_by_substr["{{.State.Running}}' autoware-control"] = "false\n";
    fresh->ReconcileFallback("autoware-control");
    EXPECT_FALSE(AnyContains(fresh->run_cmds, "docker run"));
    EXPECT_EQ(fresh->GetContainerStatusStr("autoware-control"), "exited");
}

TEST_F(ContainerFallbackTest, ClaimedPodImageIsSyncedOnce) {
    HoldClaim();
    std::ofstream(dir_ + "/autoware-control.image")
        << "ghcr.io/oss-test-group/autoware-partition:adsw-control@sha256:abc\n";

    ctl->ReconcileFallback("autoware-control");
    ASSERT_TRUE(AnyContains(ctl->run_cmds,
        "(docker pull 'ghcr.io/oss-test-group/autoware-partition:adsw-control@sha256:abc' && "
        "docker tag 'ghcr.io/oss-test-group/autoware-partition:adsw-control@sha256:abc' "
        "oss-fallback/autoware-control:current"));

    // 같은 이미지로는 재시도 간격 안에 다시 pull 하지 않는다
    ctl->run_cmds.clear();
    ctl->ReconcileFallback("autoware-control");
    EXPECT_FALSE(AnyContains(ctl->run_cmds, "docker pull"));

    // 동기화가 끝난 표시가 있으면 아무것도 하지 않는다
    std::ofstream(dir_ + "/autoware-control.synced")
        << "ghcr.io/oss-test-group/autoware-partition:adsw-control@sha256:abc\n";
    ctl->ReconcileFallback("autoware-control");
    EXPECT_FALSE(AnyContains(ctl->run_cmds, "docker pull"));
}

TEST_F(ContainerFallbackTest, ContainersWithoutFallbackAreUntouched) {
    auto plain = std::make_shared<Container>("autoware-x", "img", "", "adsw", ContainerType::K3S);
    ASSERT_TRUE(ctl->AddContainer(plain));
    ctl->ReconcileFallback("autoware-x");
    EXPECT_TRUE(ctl->run_cmds.empty());
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

// ── 모드 선택 (workload_mode / OSS_WORKLOAD_MODE) ──────────────────────────────

TEST_F(ContainerFallbackTest, ModeResolvesBoardEnvOverEntryOverDocker) {
    container->SetWorkloadMode("");
    EXPECT_EQ(container->ResolvedWorkloadMode(), "docker");  // 둘 다 없으면 docker
    container->SetWorkloadMode("k3s");
    EXPECT_EQ(container->ResolvedWorkloadMode(), "k3s");
    container->SetWorkloadMode("docker");
    EXPECT_TRUE(container->IsDockerMode());
    ::setenv("OSS_WORKLOAD_MODE", "k3s", 1);
    EXPECT_FALSE(container->IsDockerMode());
    ::setenv("OSS_WORKLOAD_MODE", "docker", 1);
    container->SetWorkloadMode("k3s");
    EXPECT_TRUE(container->IsDockerMode());
    ::setenv("OSS_WORKLOAD_MODE", "dokcer", 1);  // 알 수 없는 값은 docker
    container->SetWorkloadMode("k3s");
    EXPECT_TRUE(container->IsDockerMode());
}

TEST_F(ContainerFallbackTest, DockerModeStartsRightAwayWithListImage) {
    // grace 가 길어도 기다리지 않고, 동기화된 태그가 있어도 목록의 image 로 띄운다
    container->SetWorkloadMode("docker");
    container->SetFallbackGraceSec(3600);
    ctl->ReconcileFallback("autoware-control");
    EXPECT_FALSE(AnyContains(ctl->run_cmds, "docker image inspect"));
    EXPECT_TRUE(AnyContains(ctl->run_cmds,
        "--entrypoint /bin/bash ghcr.io/oss-test-group/autoware-partition:adsw-control -c '"));
}

TEST_F(ContainerFallbackTest, DockerModeLeavesARunningPodAlone) {
    // 모드를 바꾸기 전에 뜬 Pod — 두 벌을 띄우지도, 상태를 거짓으로 보고하지도 않는다
    container->SetWorkloadMode("docker");
    HoldClaim();
    ctl->ReconcileFallback("autoware-control");
    EXPECT_TRUE(ctl->StartContainer("autoware-control"));
    EXPECT_FALSE(AnyContains(ctl->run_cmds, "docker run"));
    EXPECT_TRUE(ctl->IsContainerRunning("autoware-control"));
}

TEST_F(ContainerFallbackTest, DockerModeStatusDoesNotAskKubernetes) {
    container->SetWorkloadMode("docker");
    EXPECT_EQ(ctl->GetContainerStatusStr("autoware-control"), "exited");
    EXPECT_FALSE(AnyContains(ctl->capture_cmds, "kubectl"));
    FallbackRunning();
    EXPECT_EQ(ctl->GetContainerStatusStr("autoware-control"), "running");
}

TEST_F(ContainerFallbackTest, DockerModeOperatorStopHolds) {
    container->SetWorkloadMode("docker");
    FallbackRunning();
    EXPECT_TRUE(ctl->StopContainer("autoware-control"));
    ctl->capture_by_substr["{{.State.Running}}' autoware-control"] = "false\n";
    ctl->run_cmds.clear();
    ctl->ReconcileFallback("autoware-control");
    EXPECT_FALSE(AnyContains(ctl->run_cmds, "docker run"));
    EXPECT_TRUE(ctl->StartContainer("autoware-control"));
    EXPECT_TRUE(AnyContains(ctl->run_cmds, "docker run"));
}

TEST_F(ContainerFallbackTest, ReconcilePublishesModeFileForPodGuard) {
    const std::string mode_file = dir_ + "/autoware-control.mode";
    container->SetFallbackGraceSec(3600);
    ctl->ReconcileFallback("autoware-control");
    std::string line;
    std::ifstream first(mode_file);
    std::getline(first, line);
    EXPECT_EQ(line, "k3s");

    ::setenv("OSS_WORKLOAD_MODE", "docker", 1);
    ctl->ReconcileFallback("autoware-control");
    std::ifstream in(mode_file);
    std::getline(in, line);
    EXPECT_EQ(line, "docker");
}

// ── Settings 모드 = 도메인 파일 (MMF_DOMAIN_ENV_FILE) ──────────────────────────

TEST_F(ContainerFallbackTest, LegacyWorkloadFileIsReadUntilDomainFileHasTheKey) {
    container->SetWorkloadMode("docker");
    // 옛 위치(workload.env)만 있으면 그것을 따른다 — 옮기는 동안 모드가 풀리지 않게
    WriteLegacyModeFile("OSS_WORKLOAD_MODE=k3s\n");
    WriteModeFile("");
    EXPECT_EQ(Container::ReadWorkloadModeFile(), "k3s");
    EXPECT_FALSE(container->IsDockerMode());

    // 도메인 파일에 키가 생기면 도메인 파일이 이긴다
    WriteModeFile("OSS_WORKLOAD_MODE=docker\n");
    EXPECT_EQ(Container::ReadWorkloadModeFile(), "docker");
    EXPECT_TRUE(container->IsDockerMode());
}

TEST_F(ContainerFallbackTest, SettingsModeFileOverridesBoardEnvAndEntry) {
    ::setenv("OSS_WORKLOAD_MODE", "k3s", 1);
    WriteModeFile("# hmi_launcher Settings\nOSS_WORKLOAD_MODE=docker\n");
    EXPECT_EQ(Container::ReadWorkloadModeFile(), "docker");
    EXPECT_TRUE(container->IsDockerMode());

    ::unsetenv("OSS_WORKLOAD_MODE");
    container->SetWorkloadMode("docker");
    WriteModeFile("OSS_WORKLOAD_MODE=k3s  \n");
    EXPECT_FALSE(container->IsDockerMode());

    // 값이 비면 파일은 없는 것과 같다 → 보드 환경 > 항목
    WriteModeFile("OSS_WORKLOAD_MODE=\n");
    EXPECT_TRUE(container->IsDockerMode());
}

TEST_F(ContainerFallbackTest, SettingsSwitchToDockerTakesOverOnceThePodLetsGo) {
    // k3s 모드에서 Pod 가 돈다 → Settings 가 docker 로 바꾼다
    HoldClaim();
    ctl->ReconcileFallback("autoware-control");
    WriteModeFile("OSS_WORKLOAD_MODE=docker\n");
    ctl->ReconcileFallback("autoware-control");
    std::string line;
    std::ifstream(dir_ + "/autoware-control.mode") >> line;
    EXPECT_EQ(line, "docker");  // guard.sh 가 이걸 보고 워크로드를 내린다
    EXPECT_FALSE(AnyContains(ctl->run_cmds, "docker run"));  // 아직 Pod 가 쥐고 있다 — 두 벌 금지

    // Pod 가 내려가 claim 이 풀리면 다음 reconcile 에서 바로 docker 로 띄운다(grace 없음)
    ::close(claim_fd_);
    claim_fd_ = -1;
    container->SetFallbackGraceSec(3600);
    ctl->ReconcileFallback("autoware-control");
    EXPECT_TRUE(AnyContains(ctl->run_cmds, "docker run"));
}

// ── SetHeld failure path in StopContainer ────────────────────────────────
//
// StopContainer 는 HasDockerFallback() = true の場合, SetHeld(*container, true) 를 먼저
// 호출한다. 쓰기 디렉토리가 없으면 ofstream 이 실패하고 SetHeld 는 false 를 반환한다.
// ContainerController::StopContainer 는 그 경우 false 를 반환해야 한다.

TEST_F(ContainerFallbackTest, Stop_SetHeldFails_ReturnsFalse) {
    // OSS_WORKLOAD_DIR 을 존재하지 않는 경로로 덮어써서 SetHeld 가 실패하게 만든다.
    // container 는 K3S + docker_fallback=true 이므로 HasDockerFallback()=true.
    // StopContainer 는 SetHeld(*container, true) 를 먼저 시도하고, 실패하면 false 반환.
    ::setenv("OSS_WORKLOAD_DIR", "/nonexistent_dir_for_test", 1);
    bool result = ctl->StopContainer("autoware-control");
    EXPECT_FALSE(result);
    // SetHeld 가 실패한 직후 반환하므로 docker stop/rm 명령이 없어야 한다.
    EXPECT_TRUE(ctl->run_cmds.empty());
    // 테스트가 끝나면 원래 dir_ 로 복원한다 (TearDown 에서 unsetenv 하지만 중간 상태 보정).
    ::setenv("OSS_WORKLOAD_DIR", dir_.c_str(), 1);
}
