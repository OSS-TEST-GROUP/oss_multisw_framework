// k3s 우선 · docker 대체 (AppDockerInfo::k3s_workload) 단위 테스트.
//
// 실제 docker 대신 helpers/docker 스텁을 PATH 앞에 둔다(AppControllerTest 와 같은 방식).
// k3s Pod 의 claim 은 테스트 프로세스가 같은 파일에 배타 flock 을 걸어 흉내 낸다 —
// flock 은 열린 파일 단위라 같은 프로세스 안에서도 다른 fd 끼리는 충돌한다.

#include <gtest/gtest.h>

#define private public
#include "AppController.hpp"
#undef private

#include <chrono>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/file.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace adsw_manager::agl {
namespace {

std::string ReadAll(const std::string& path)
{
    std::ifstream in(path);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

void Touch(const std::string& path) { std::ofstream(path, std::ios::app); }

class K3sFallbackTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        const char* cur = ::getenv("PATH");
        saved_path_ = cur ? cur : "";
#ifdef ADSW_HELPERS_DIR
        const std::string helpers = ADSW_HELPERS_DIR;
#else
        const std::string helpers = std::string(__FILE__).substr(0, std::string(__FILE__).rfind('/')) + "/helpers";
#endif
        ::chmod((helpers + "/docker").c_str(), 0755);
        ::setenv("PATH", (helpers + ":" + saved_path_).c_str(), 1);

        root_ = "k3s_fallback_test";
        std::system(("rm -rf " + root_ + " && mkdir -p " + root_ + "/state " + root_ + "/workload").c_str());
        state_ = root_ + "/state";
        workload_dir_ = root_ + "/workload";
        log_ = root_ + "/docker.log";
        ::setenv("ADSW_TEST_DOCKER_STATE_DIR", state_.c_str(), 1);
        ::setenv("ADSW_TEST_DOCKER_LOG", log_.c_str(), 1);
        ::setenv("OSS_WORKLOAD_DIR", workload_dir_.c_str(), 1);
        ::unsetenv("ADSW_TEST_DOCKER_FAIL");
        ::unsetenv("OSS_WORKLOAD_MODE");
        // Settings 모드 = 도메인 파일 (+ 옛 workload.env) — 시험이 쓰기 전에는 없다
        // (보드의 /mmf-config 를 읽지 않게)
        mode_env_ = root_ + "/domain.env";
        legacy_env_ = root_ + "/workload.env";
        ::setenv("MMF_DOMAIN_ENV_FILE", mode_env_.c_str(), 1);
        ::setenv("MMF_WORKLOAD_ENV_FILE", legacy_env_.c_str(), 1);

        WriteRegistry(0);
    }

    void TearDown() override
    {
        ReleaseClaim();
        ::unsetenv("OSS_WORKLOAD_DIR");
        ::unsetenv("OSS_WORKLOAD_MODE");
        ::unsetenv("MMF_DOMAIN_ENV_FILE");
        ::unsetenv("MMF_WORKLOAD_ENV_FILE");
        ::unsetenv("ADSW_TEST_DOCKER_STATE_DIR");
        ::unsetenv("ADSW_TEST_DOCKER_LOG");
        ::setenv("PATH", saved_path_.c_str(), 1);
    }

    // hmi_launcher 를 k3s 워크로드 hmi-launcher 의 대체로 등록한다.
    // 대체 시험은 k3s 모드에서 한다. mode 가 비면 workload_mode 줄을 쓰지 않는다(기본 docker).
    void WriteRegistry(int grace_sec, const std::string& workload = "hmi-launcher",
                       const std::string& mode = "k3s")
    {
        const std::string path = root_ + "/service-list.yaml";
        std::ofstream yaml(path);
        yaml << "services:\n"
             << "- name: hmi_launcher\n"
             << "  recovery_policy: ALWAYS\n"
             << "  image: registry.obigo.com/oss/oss-hmi-launcher:latest\n"
             << "  k3s_workload: " << workload << "\n"
             << "  k3s_grace_sec: " << grace_sec << "\n"
             << (mode.empty() ? "" : "  workload_mode: " + mode + "\n")
             << "  entrypoint: /usr/local/bin/agl-run.sh\n"
             << "  extra_args:\n"
             << "  - --net=host\n"
             << "  - --restart\n"
             << "  - unless-stopped\n"
             << "  command_args:\n"
             << "  - hmi_launcher\n"
             << "- name: ota_monitor\n"
             << "  image: registry.obigo.com/oss/oss-hmi-ota-monitor:latest\n";
        yaml.close();
        ASSERT_TRUE(registry_.Initialize(path));
        controller_.SetServiceRegistry(&registry_);
    }

    void HoldClaim()
    {
        const std::string path = workload_dir_ + "/hmi-launcher.claim";
        claim_fd_ = ::open(path.c_str(), O_RDWR | O_CREAT, 0644);
        ASSERT_GE(claim_fd_, 0);
        ASSERT_EQ(::flock(claim_fd_, LOCK_EX | LOCK_NB), 0);
    }

    void ReleaseClaim()
    {
        if (claim_fd_ >= 0) {
            ::close(claim_fd_);
            claim_fd_ = -1;
        }
        if (pod_fd_ >= 0) {
            ::close(pod_fd_);
            pod_fd_ = -1;
        }
    }

    // Pod 의 guard.sh 가 살아 있다(기다리는 중) — <W>.pod 배타 잠금
    void HoldPod()
    {
        const std::string path = workload_dir_ + "/hmi-launcher.pod";
        pod_fd_ = ::open(path.c_str(), O_RDWR | O_CREAT, 0644);
        ASSERT_GE(pod_fd_, 0);
        ASSERT_EQ(::flock(pod_fd_, LOCK_EX | LOCK_NB), 0);
    }

    void FallbackRunning()
    {
        Touch(state_ + "/exists_hmi_launcher");
        Touch(state_ + "/running_hmi_launcher");
    }

    bool FallbackIsRunning() const
    {
        return ::access((state_ + "/running_hmi_launcher").c_str(), F_OK) == 0;
    }

    // hmi_launcher Settings 가 쓰는 도메인 파일을 흉내 낸다 — 도메인 줄과 함께 있다
    void WriteModeFile(const std::string& body)
    {
        std::ofstream(mode_env_, std::ios::trunc) << "DDS_DOMAIN_ID=42\nROS_DOMAIN_ID=42\n" << body;
    }

    void WriteLegacyModeFile(const std::string& body)
    {
        std::ofstream(legacy_env_, std::ios::trunc) << body;
    }

    std::string root_, state_, workload_dir_, log_, saved_path_, mode_env_, legacy_env_;
    int claim_fd_ = -1;
    int pod_fd_ = -1;
    ServiceRegistry registry_;
    AppController controller_;
};

TEST_F(K3sFallbackTest, RegistryParsesK3sFieldsAndOtherAppsStayPlainDocker)
{
    EXPECT_TRUE(controller_.IsK3sPreferred("hmi_launcher"));
    EXPECT_FALSE(controller_.IsK3sPreferred("ota_monitor"));
    const auto info = registry_.GetDockerInfo("hmi_launcher");
    ASSERT_TRUE(info.has_value());
    EXPECT_EQ(info->k3s_workload, "hmi-launcher");
    EXPECT_EQ(info->entrypoint, "/usr/local/bin/agl-run.sh");
}

TEST_F(K3sFallbackTest, EmptyWorkloadFromUnsetEnvKeepsLegacyDockerPath)
{
    // k3s_workload 가 비면(`${VAR:-}` 미정의) 모드와 무관하게 종전 동작
    ::unsetenv("OSS_K3S_HMI_TEST");
    WriteRegistry(0, "${OSS_K3S_HMI_TEST:-}");
    EXPECT_FALSE(controller_.IsK3sPreferred("hmi_launcher"));
}

TEST_F(K3sFallbackTest, ClaimHeldMeansRunningAndNoDockerRun)
{
    // Given: k3s Pod 가 claim 을 쥐고 있다
    HoldClaim();

    // Then: 앱은 돌고 있고, Start 해도 docker 로 띄우지 않는다
    EXPECT_TRUE(controller_.IsAppRunning("hmi_launcher"));
    EXPECT_TRUE(controller_.ReconcileK3sPreferred("hmi_launcher"));
    EXPECT_TRUE(controller_.LaunchApp("hmi_launcher"));
    EXPECT_EQ(ReadAll(log_).find("docker run"), std::string::npos);
}

TEST_F(K3sFallbackTest, NoClaimWithinGraceDoesNotStartFallback)
{
    WriteRegistry(3600);
    EXPECT_FALSE(controller_.ReconcileK3sPreferred("hmi_launcher"));
    EXPECT_EQ(ReadAll(log_).find("docker run"), std::string::npos);
}

TEST_F(K3sFallbackTest, NoClaimPastGraceStartsGuardedFallback)
{
    // grace 0 → 첫 주기에 바로 대체 기동
    EXPECT_TRUE(controller_.ReconcileK3sPreferred("hmi_launcher"));

    const std::string log = ReadAll(log_);
    EXPECT_NE(log.find("docker run -d --rm --log-opt max-size=50m --log-opt max-file=5 --name hmi_launcher"), std::string::npos);
    EXPECT_NE(log.find("-v " + workload_dir_ + ":" + workload_dir_), std::string::npos);
    EXPECT_NE(log.find("OSS_WORKLOAD=hmi-launcher"), std::string::npos);
    EXPECT_NE(log.find("--entrypoint /bin/bash registry.obigo.com/oss/oss-hmi-launcher:latest -c"),
              std::string::npos);
    EXPECT_NE(log.find("oss-fallback /usr/local/bin/agl-run.sh hmi_launcher"), std::string::npos);
    // docker 가 부팅 때 스스로 되살리면 k3s Pod 와 경합한다 — --restart 는 빠져야 한다
    EXPECT_EQ(log.find("--restart"), std::string::npos);
}

TEST_F(K3sFallbackTest, FallbackUsesSyncedImageWhenPresent)
{
    Touch(state_ + "/image_oss-fallback_hmi-launcher_current");
    EXPECT_TRUE(controller_.ReconcileK3sPreferred("hmi_launcher"));
    EXPECT_NE(ReadAll(log_).find("--entrypoint /bin/bash oss-fallback/hmi-launcher:current -c"),
              std::string::npos);
}

TEST_F(K3sFallbackTest, ClaimAppearingStopsRunningFallback)
{
    // Given: docker 대체가 돌고 있다
    FallbackRunning();
    // When: k3s Pod 가 claim 을 잡는다
    HoldClaim();
    // Then: 대체를 내린다 (Pod 는 run 잠금에서 그걸 기다린다)
    EXPECT_TRUE(controller_.ReconcileK3sPreferred("hmi_launcher"));
    EXPECT_FALSE(FallbackIsRunning());
    EXPECT_NE(ReadAll(log_).find("docker stop -t 10 hmi_launcher"), std::string::npos);
}

TEST_F(K3sFallbackTest, ManualStopSuppressesAutoFallbackUntilStart)
{
    FallbackRunning();
    EXPECT_TRUE(controller_.TerminateApp("hmi_launcher"));
    EXPECT_FALSE(FallbackIsRunning());

    // 운영자가 멈췄으면 grace 가 지나도 되살리지 않는다
    std::remove(log_.c_str());
    EXPECT_FALSE(controller_.ReconcileK3sPreferred("hmi_launcher"));
    EXPECT_EQ(ReadAll(log_).find("docker run"), std::string::npos);

    // Start 하면 grace 와 무관하게 바로 띄운다
    WriteRegistry(3600);
    EXPECT_TRUE(controller_.LaunchApp("hmi_launcher"));
    EXPECT_NE(ReadAll(log_).find("docker run -d --rm --log-opt max-size=50m --log-opt max-file=5 --name hmi_launcher"), std::string::npos);
}

TEST_F(K3sFallbackTest, RecoveryStartWithinGraceIsDeferredToK3s)
{
    // lifecycle_mgr 의 복구 Start(운영자 Stop 이 앞서지 않음) — 부팅 직후·OTA 교체 중
    WriteRegistry(3600);
    EXPECT_TRUE(controller_.LaunchApp("hmi_launcher"));  // 받아들이되
    EXPECT_EQ(ReadAll(log_).find("docker run"), std::string::npos);  // 띄우지 않는다
}

TEST_F(K3sFallbackTest, RecoveryStartPastGraceStartsFallback)
{
    // grace 0 — 기다릴 것이 없으면 Start 가 바로 대체를 띄운다
    EXPECT_TRUE(controller_.LaunchApp("hmi_launcher"));
    EXPECT_NE(ReadAll(log_).find("docker run -d --rm --log-opt max-size=50m --log-opt max-file=5 --name hmi_launcher"), std::string::npos);
}

TEST_F(K3sFallbackTest, StopIsRefusedWhileK3sOwnsIt)
{
    HoldClaim();
    EXPECT_FALSE(controller_.TerminateApp("hmi_launcher"));
}

// 63 실측 2026-12-15: 남아 있던 <W>.hold 때문에 Pod 가 기다리기만 했고, AGL 에는 지울 수단이 없었다.
TEST_F(K3sFallbackTest, StartReleasesHoldAndHandsOffToWaitingPod)
{
    // Given: 운영자 정지 표식이 남아 있고, Pod 는 그 때문에 기다리고 있다(.pod 만 쥠)
    const std::string hold = workload_dir_ + "/hmi-launcher.hold";
    Touch(hold);
    HoldPod();

    // When: Start
    EXPECT_TRUE(controller_.LaunchApp("hmi_launcher"));

    // Then: 표식은 지워지고, 곧 넘겨받을 Pod 와 겹치지 않게 대체는 띄우지 않는다
    EXPECT_NE(::access(hold.c_str(), F_OK), 0);
    EXPECT_EQ(ReadAll(log_).find("docker run"), std::string::npos);
}

TEST_F(K3sFallbackTest, StartReleasesHoldWithoutPodAndStartsFallback)
{
    // Pod 가 없으면(server 다운) 표식만 지우고 종전처럼 대체를 띄운다 (grace 0)
    const std::string hold = workload_dir_ + "/hmi-launcher.hold";
    Touch(hold);
    EXPECT_TRUE(controller_.LaunchApp("hmi_launcher"));
    EXPECT_NE(::access(hold.c_str(), F_OK), 0);
    EXPECT_NE(ReadAll(log_).find("docker run -d --rm --log-opt max-size=50m --log-opt max-file=5 --name hmi_launcher"), std::string::npos);
}

TEST_F(K3sFallbackTest, StartWhileFallbackRunsStillReleasesHold)
{
    // 대체가 돌고 있어도(lfc_monitor 에 Start 로 보이는 상태) Start 는 표식을 지운다 —
    // 그러면 Pod 가 claim 하고, 모니터가 대체를 내린다(ClaimAppearingStopsRunningFallback)
    const std::string hold = workload_dir_ + "/hmi-launcher.hold";
    Touch(hold);
    FallbackRunning();
    EXPECT_TRUE(controller_.LaunchApp("hmi_launcher"));
    EXPECT_NE(::access(hold.c_str(), F_OK), 0);
}

TEST_F(K3sFallbackTest, DockerModeStartAlsoReleasesHold)
{
    // 두 모드 공통 — docker 모드에서 Start 해도 표식이 남지 않아야 k3s 로 돌아왔을 때 Pod 가 넘겨받는다
    WriteRegistry(0, "hmi-launcher", "docker");
    const std::string hold = workload_dir_ + "/hmi-launcher.hold";
    Touch(hold);
    EXPECT_TRUE(controller_.LaunchApp("hmi_launcher"));
    EXPECT_NE(::access(hold.c_str(), F_OK), 0);
}

TEST_F(K3sFallbackTest, StaleStoppedContainerIsRemovedBeforeRun)
{
    // --rm 이전 방식으로 만든 같은 이름의 멈춘 컨테이너
    Touch(state_ + "/exists_hmi_launcher");
    EXPECT_TRUE(controller_.ReconcileK3sPreferred("hmi_launcher"));
    const std::string log = ReadAll(log_);
    const auto rm = log.find("docker rm -f hmi_launcher");
    const auto run = log.find("docker run -d --rm");
    ASSERT_NE(rm, std::string::npos);
    ASSERT_NE(run, std::string::npos);
    EXPECT_LT(rm, run);
}

TEST_F(K3sFallbackTest, ClaimedPodImageIsSyncedOnceInBackground)
{
    HoldClaim();
    const std::string ref = "registry.obigo.com/oss/oss-hmi-launcher@sha256:abc";
    std::ofstream(workload_dir_ + "/hmi-launcher.image") << ref << "\n";

    EXPECT_TRUE(controller_.ReconcileK3sPreferred("hmi_launcher"));

    // 백그라운드 pull+tag 가 끝나면 .synced 에 같은 이미지가 남는다
    const std::string marker = workload_dir_ + "/hmi-launcher.synced";
    for (int i = 0; i < 50 && ReadAll(marker).empty(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    EXPECT_EQ(ReadAll(marker), ref + "\n");
    EXPECT_EQ(::access((state_ + "/image_oss-fallback_hmi-launcher_current").c_str(), F_OK), 0);

    // 같은 이미지면 다시 pull 하지 않는다
    std::remove(log_.c_str());
    EXPECT_TRUE(controller_.ReconcileK3sPreferred("hmi_launcher"));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    EXPECT_EQ(ReadAll(log_).find("docker pull"), std::string::npos);
}

// ── 모드 선택 (workload_mode / OSS_WORKLOAD_MODE) ──────────────────────────────

TEST_F(K3sFallbackTest, DockerModeStartsGuardedRunRightAway)
{
    // grace 가 길어도 docker 모드는 기다리지 않는다. k3s 워크로드가 있는 앱이라 대체와 같은
    // 경로(--rm·잠금 가드)로 띄운다 — 받아 둔 이미지가 없으면 yaml 이미지다
    WriteRegistry(3600, "hmi-launcher", "docker");
    EXPECT_FALSE(controller_.IsK3sPreferred("hmi_launcher"));
    EXPECT_TRUE(controller_.LaunchApp("hmi_launcher"));
    const std::string log = ReadAll(log_);
    EXPECT_NE(log.find("docker run -d --rm --log-opt max-size=50m --log-opt max-file=5 --name hmi_launcher"), std::string::npos);
    EXPECT_NE(log.find("--entrypoint /bin/bash registry.obigo.com/oss/oss-hmi-launcher:latest -c"),
              std::string::npos);
    EXPECT_EQ(log.find("--restart"), std::string::npos);
    EXPECT_EQ(log.find("docker start"), std::string::npos);

    // Stop 은 그냥 docker stop 이다
    EXPECT_TRUE(controller_.TerminateApp("hmi_launcher"));
    EXPECT_NE(ReadAll(log_).find("docker stop hmi_launcher"), std::string::npos);
}

TEST_F(K3sFallbackTest, DockerModeUsesImageK3sLastRan)
{
    // k3s(OTA)로 올린 버전이 받아져 있으면 docker 모드도 그 버전으로 뜬다 —
    // yaml 의 옛 이미지로 뜨면 모드 동기화가 없는 옛 launcher 가 돌아 k3s 로 돌아오지 못한다
    WriteRegistry(0, "hmi-launcher", "docker");
    Touch(state_ + "/image_oss-fallback_hmi-launcher_current");
    EXPECT_TRUE(controller_.LaunchApp("hmi_launcher"));
    EXPECT_NE(ReadAll(log_).find("--entrypoint /bin/bash oss-fallback/hmi-launcher:current -c"),
              std::string::npos);
}

TEST_F(K3sFallbackTest, DockerModeReplacesStoppedOldContainer)
{
    // 예전 docker 모드가 만든 멈춘 컨테이너(옛 이미지·옛 인자) — docker start 로 되살리지 않는다
    WriteRegistry(0, "hmi-launcher", "docker");
    Touch(state_ + "/exists_hmi_launcher");
    EXPECT_TRUE(controller_.LaunchApp("hmi_launcher"));
    const std::string log = ReadAll(log_);
    EXPECT_EQ(log.find("docker start"), std::string::npos);
    const auto rm = log.find("docker rm -f hmi_launcher");
    const auto run = log.find("docker run -d --rm --log-opt max-size=50m --log-opt max-file=5 --name hmi_launcher");
    ASSERT_NE(rm, std::string::npos);
    ASSERT_NE(run, std::string::npos);
    EXPECT_LT(rm, run);
}

TEST_F(K3sFallbackTest, DockerModeStartWhileRunningLeavesContainerAlone)
{
    // 이미 도는 launcher 에 Start 가 또 와도 갈아 끼우지 않는다 (종전 docker start 와 같다)
    WriteRegistry(0, "hmi-launcher", "docker");
    FallbackRunning();
    EXPECT_TRUE(controller_.LaunchApp("hmi_launcher"));
    const std::string log = ReadAll(log_);
    EXPECT_EQ(log.find("docker rm"), std::string::npos);
    EXPECT_EQ(log.find("docker run"), std::string::npos);
    EXPECT_TRUE(FallbackIsRunning());
}

TEST_F(K3sFallbackTest, DockerModeManualStopSuppressesAutoRestartUntilStart)
{
    WriteRegistry(0, "hmi-launcher", "docker");
    FallbackRunning();
    EXPECT_TRUE(controller_.TerminateApp("hmi_launcher"));
    EXPECT_FALSE(controller_.ShouldAutoRestartApp("hmi_launcher"));

    EXPECT_TRUE(controller_.LaunchApp("hmi_launcher"));
    EXPECT_TRUE(controller_.ShouldAutoRestartApp("hmi_launcher"));
}

TEST_F(K3sFallbackTest, DockerModeWithoutWorkloadKeepsPlainDockerRun)
{
    // k3s 워크로드가 아닌 앱은 종전대로 yaml 인자 그대로 docker run 한다
    ::unsetenv("OSS_K3S_HMI_TEST");
    WriteRegistry(0, "${OSS_K3S_HMI_TEST:-}", "docker");
    EXPECT_TRUE(controller_.LaunchApp("hmi_launcher"));
    const std::string log = ReadAll(log_);
    EXPECT_NE(log.find("docker run -d --log-opt max-size=50m --log-opt max-file=5 --name hmi_launcher --net=host --restart unless-stopped "
                       "registry.obigo.com/oss/oss-hmi-launcher:latest hmi_launcher"),
              std::string::npos);
    EXPECT_EQ(log.find("--rm"), std::string::npos);
}

TEST_F(K3sFallbackTest, BoardEnvOverridesEntryMode)
{
    WriteRegistry(0, "hmi-launcher", "docker");
    ::setenv("OSS_WORKLOAD_MODE", "k3s", 1);
    EXPECT_TRUE(controller_.IsK3sPreferred("hmi_launcher"));

    WriteRegistry(0, "hmi-launcher", "k3s");
    ::setenv("OSS_WORKLOAD_MODE", "docker", 1);
    EXPECT_FALSE(controller_.IsK3sPreferred("hmi_launcher"));

    // 알 수 없는 값은 docker (경고)
    ::setenv("OSS_WORKLOAD_MODE", "dokcer", 1);
    EXPECT_FALSE(controller_.IsK3sPreferred("hmi_launcher"));
}

TEST_F(K3sFallbackTest, NoEnvNoEntryModeDefaultsToDocker)
{
    WriteRegistry(0, "hmi-launcher", "");
    EXPECT_FALSE(controller_.IsK3sPreferred("hmi_launcher"));
    controller_.PublishWorkloadMode("hmi_launcher");
    EXPECT_EQ(ReadAll(workload_dir_ + "/hmi-launcher.mode"), "docker\n");
}

TEST_F(K3sFallbackTest, DockerModeDoesNotStartSecondCopyWhilePodRuns)
{
    // 모드를 docker 로 바꾸기 전에 뜬 Pod 가 아직 claim 을 쥐고 있다
    WriteRegistry(0, "hmi-launcher", "docker");
    HoldClaim();
    EXPECT_TRUE(controller_.IsAppRunning("hmi_launcher"));
    EXPECT_TRUE(controller_.LaunchApp("hmi_launcher"));
    EXPECT_EQ(ReadAll(log_).find("docker run"), std::string::npos);
}

TEST_F(K3sFallbackTest, PublishWorkloadModeWritesModeFileForPodGuard)
{
    const std::string mode_file = workload_dir_ + "/hmi-launcher.mode";
    WriteRegistry(0, "hmi-launcher", "docker");
    controller_.PublishWorkloadMode("hmi_launcher");
    EXPECT_EQ(ReadAll(mode_file), "docker\n");

    WriteRegistry(0);
    controller_.PublishWorkloadMode("hmi_launcher");
    EXPECT_EQ(ReadAll(mode_file), "k3s\n");

    // k3s 워크로드가 아닌 앱은 아무것도 남기지 않는다
    controller_.PublishWorkloadMode("ota_monitor");
    EXPECT_NE(::access((workload_dir_ + "/ota_monitor.mode").c_str(), F_OK), 0);
}

// ── Settings 모드 = 도메인 파일 (MMF_DOMAIN_ENV_FILE) ──────────────────────────

TEST_F(K3sFallbackTest, LegacyWorkloadFileIsReadUntilDomainFileHasTheKey)
{
    WriteRegistry(0, "hmi-launcher", "docker");
    // 옛 위치(workload.env)만 있으면 그것을 따른다 — 옮기는 동안 모드가 풀리지 않게
    WriteLegacyModeFile("OSS_WORKLOAD_MODE=k3s\n");
    WriteModeFile("");
    EXPECT_EQ(ReadWorkloadModeFile(), "k3s");
    EXPECT_TRUE(controller_.IsK3sPreferred("hmi_launcher"));

    // 도메인 파일에 키가 생기면 도메인 파일이 이긴다
    WriteModeFile("OSS_WORKLOAD_MODE=docker\n");
    EXPECT_EQ(ReadWorkloadModeFile(), "docker");
    EXPECT_FALSE(controller_.IsK3sPreferred("hmi_launcher"));
}

TEST_F(K3sFallbackTest, SettingsModeFileOverridesBoardEnvAndEntry)
{
    WriteRegistry(0, "hmi-launcher", "k3s");
    ::setenv("OSS_WORKLOAD_MODE", "k3s", 1);
    WriteModeFile("# hmi_launcher Settings\nOSS_WORKLOAD_MODE=docker\n");
    EXPECT_EQ(ReadWorkloadModeFile(), "docker");
    EXPECT_FALSE(controller_.IsK3sPreferred("hmi_launcher"));

    WriteRegistry(0, "hmi-launcher", "docker");
    ::unsetenv("OSS_WORKLOAD_MODE");
    WriteModeFile("OSS_WORKLOAD_MODE=k3s  \n");
    EXPECT_TRUE(controller_.IsK3sPreferred("hmi_launcher"));

    // 키가 없거나 값이 비면 파일은 없는 것과 같다 → 보드 환경 > 항목
    WriteModeFile("OSS_WORKLOAD_MODE=\n");
    EXPECT_FALSE(controller_.IsK3sPreferred("hmi_launcher"));
    ::setenv("OSS_WORKLOAD_MODE", "k3s", 1);
    EXPECT_TRUE(controller_.IsK3sPreferred("hmi_launcher"));
}

TEST_F(K3sFallbackTest, SettingsModeChangeIsPublishedWithoutRestart)
{
    // 운영 중에 Settings 가 모드를 바꾸면 다음 주기의 PublishWorkloadMode 가 Pod 에 알린다
    const std::string mode_file = workload_dir_ + "/hmi-launcher.mode";
    WriteRegistry(0, "hmi-launcher", "k3s");
    controller_.PublishWorkloadMode("hmi_launcher");
    EXPECT_EQ(ReadAll(mode_file), "k3s\n");

    WriteModeFile("OSS_WORKLOAD_MODE=docker\n");
    controller_.PublishWorkloadMode("hmi_launcher");
    EXPECT_EQ(ReadAll(mode_file), "docker\n");

    // 같은 값이면 다시 쓰지 않지만, 누가 지웠으면 되살린다
    ::unlink(mode_file.c_str());
    controller_.PublishWorkloadMode("hmi_launcher");
    EXPECT_EQ(ReadAll(mode_file), "docker\n");
}

}  // namespace
}  // namespace adsw_manager::agl
