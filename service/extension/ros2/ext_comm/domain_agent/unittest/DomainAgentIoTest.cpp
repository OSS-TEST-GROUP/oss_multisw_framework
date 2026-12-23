// domain_agent 의 파싱·파일 쓰기·docker 헬퍼·요청 처리 경로.
//
// DDS 없이 검증한다: DomainAgent 를 Initialize 하지 않으면 state_writer_ 가 없어
// PublishState 가 곧바로 돌아오므로, HandleRequest 의 판단(무엇을 어디에 쓰는가)만 남는다.
// env_path_/workload_path_ 는 -fno-access-control 로 직접 넣는다(Initialize 는 DDS 를 만든다).
#include <gtest/gtest.h>

#include <filesystem>

#include "TestUtil.h"
#include "domain_agent.h"

using domain_agent_test::EnvGuard;
using domain_agent_test::FakeDocker;
using domain_agent_test::ReadAll;
using domain_agent_test::TempDir;
using domain_agent_test::WriteAll;

// ── ParseDomainRequest ────────────────────────────────────────────────

TEST(ParseDomainRequestTest, AcceptsLenientSeparatorsAndComments) {
    // ros2 topic pub 은 개행을 공백으로 접는다 — `;` `,` 탭도 같은 구분자로 받는다
    const DomainRequest r =
        ParseDomainRequest("# 헤더\nfoo DDS_DOMAIN_ID=0;ROS_DOMAIN_ID=1 # 꼬리 주석\r\n");
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.dds, 0);
    EXPECT_EQ(r.ros, 1);
    EXPECT_TRUE(ParseDomainRequest("DDS_DOMAIN_ID=3,\tROS_DOMAIN_ID=4").ok);
}

TEST(ParseDomainRequestTest, RejectsMalformedValues) {
    // 부호·자릿수 초과·빈 값은 0 으로 조용히 읽지 않고 거부한다
    for (const char* bad : {"DDS_DOMAIN_ID=+5 ROS_DOMAIN_ID=5", "DDS_DOMAIN_ID=0005 ROS_DOMAIN_ID=5",
                            "DDS_DOMAIN_ID= ROS_DOMAIN_ID=5", "DDS_DOMAIN_ID=-1 ROS_DOMAIN_ID=5"}) {
        const DomainRequest r = ParseDomainRequest(bad);
        EXPECT_FALSE(r.ok) << bad;
        EXPECT_NE(r.error.find("DDS_DOMAIN_ID"), std::string::npos) << bad;
    }
    const DomainRequest ros_bad = ParseDomainRequest("DDS_DOMAIN_ID=5 ROS_DOMAIN_ID=999");
    EXPECT_FALSE(ros_bad.ok);
    EXPECT_NE(ros_bad.error.find("ROS_DOMAIN_ID 값"), std::string::npos);
}

TEST(ParseDomainRequestTest, MissingKeyExplainsPartialUpdateIsUnsupported) {
    const DomainRequest r = ParseDomainRequest("ROS_DOMAIN_ID=5");
    EXPECT_FALSE(r.ok);
    EXPECT_NE(r.error.find("부분 갱신"), std::string::npos);
    EXPECT_FALSE(ParseDomainRequest("").ok);
}

// ── ParseWorkloadModeRequest ──────────────────────────────────────────

TEST(ParseWorkloadModeRequestTest, FirstModeKeyDecidesAndValueIsTrimmed) {
    const WorkloadModeRequest r =
        ParseWorkloadModeRequest("DDS_DOMAIN_ID=5\nOSS_WORKLOAD_MODE=k3s\nOSS_WORKLOAD_MODE=bogus\n");
    EXPECT_TRUE(r.present);
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.mode, "k3s");

    const WorkloadModeRequest bad = ParseWorkloadModeRequest("OSS_WORKLOAD_MODE=");
    EXPECT_TRUE(bad.present);
    EXPECT_FALSE(bad.ok);
    EXPECT_NE(bad.error.find("k3s|docker"), std::string::npos);
}

// ── RenderDomainEnv / MergeDomainEnv ──────────────────────────────────

TEST(RenderDomainEnvTest, ModeLineOnlyWhenModeGiven) {
    const std::string with = RenderDomainEnv(1, 2, "docker");
    EXPECT_NE(with.find("\nDDS_DOMAIN_ID=1\nROS_DOMAIN_ID=2\nOSS_WORKLOAD_MODE=docker\n"), std::string::npos);
    const std::string without = RenderDomainEnv(1, 2, "");
    EXPECT_EQ(without.find("\nOSS_WORKLOAD_MODE="), std::string::npos);
    // 렌더 결과는 다시 파싱해 같은 값이 나와야 한다(파일 ↔ 요청 같은 형식)
    const DomainRequest back = ParseDomainRequest(with);
    EXPECT_TRUE(back.ok);
    EXPECT_EQ(back.dds, 1);
    EXPECT_EQ(back.ros, 2);
}

TEST(MergeDomainEnvTest, DomainRequestKeepsCurrentMode) {
    const DomainRequest req = ParseDomainRequest("DDS_DOMAIN_ID=5 ROS_DOMAIN_ID=6");
    const std::string out = MergeDomainEnv(
        "DDS_DOMAIN_ID=42\nROS_DOMAIN_ID=42\nOSS_WORKLOAD_MODE=k3s\nEXTRA=drop-me\n", &req, nullptr, 1, 1);
    EXPECT_EQ(SummarizeConfigFiles(out, ""), "file_dds=5;file_ros=6;file_mode=k3s");
    // 알려진 세 키 밖의 줄은 남기지 않는다
    EXPECT_EQ(out.find("EXTRA"), std::string::npos);
}

TEST(MergeDomainEnvTest, ModeRequestKeepsCurrentDomain) {
    const std::string mode = "docker";
    const std::string out =
        MergeDomainEnv("DDS_DOMAIN_ID=8\nROS_DOMAIN_ID=9\nOSS_WORKLOAD_MODE=k3s\n", nullptr, &mode, 1, 1);
    EXPECT_EQ(SummarizeConfigFiles(out, ""), "file_dds=8;file_ros=9;file_mode=docker");
}

TEST(MergeDomainEnvTest, UnreadableCurrentFallsBackToRunningDomainWithoutMode) {
    const std::string out = MergeDomainEnv("", nullptr, nullptr, 11, 12);
    EXPECT_EQ(SummarizeConfigFiles(out, ""), "file_dds=11;file_ros=12;file_mode=?");
}

// ── WriteFileAtomic ───────────────────────────────────────────────────

TEST(WriteFileAtomicTest, WritesBodyAndLeavesNoTempFile) {
    TempDir dir;
    std::string err;
    ASSERT_TRUE(WriteFileAtomic(dir.File("domain.env"), "A=1\n", &err)) << err;
    EXPECT_EQ(ReadAll(dir.File("domain.env")), "A=1\n");
    int entries = 0;
    for ([[maybe_unused]] const auto& e : std::filesystem::directory_iterator(dir.path())) ++entries;
    EXPECT_EQ(entries, 1);
}

TEST(WriteFileAtomicTest, MissingDirectoryFailsWithReason) {
    TempDir dir;
    std::string err;
    EXPECT_FALSE(WriteFileAtomic(dir.File("no/such/domain.env"), "A=1\n", &err));
    EXPECT_NE(err.find("임시 파일 생성 실패"), std::string::npos);
    EXPECT_FALSE(WriteFileAtomic(dir.File("no/such/domain.env"), "A=1\n", nullptr));
}

TEST(WriteFileAtomicTest, RenameFailureRemovesTempFile) {
    // 대상이 비어 있지 않은 디렉터리면 rename 이 실패한다 — 임시파일을 남기면 안 된다
    TempDir dir;
    std::filesystem::create_directories(dir.File("target/child"));
    std::string err;
    EXPECT_FALSE(WriteFileAtomic(dir.File("target"), "A=1\n", &err));
    EXPECT_NE(err.find("rename 실패"), std::string::npos);
    EXPECT_FALSE(WriteFileAtomic(dir.File("target"), "A=1\n", nullptr));
    int entries = 0;
    for ([[maybe_unused]] const auto& e : std::filesystem::directory_iterator(dir.path())) ++entries;
    EXPECT_EQ(entries, 1);
}

// ── docker 헬퍼 ───────────────────────────────────────────────────────

TEST(WriteFileViaDockerTest, RejectsUnsafeOrRelativeInputsWithoutRunningDocker) {
    FakeDocker docker;
    std::string err;
    EXPECT_FALSE(WriteFileViaDocker("/opt/x;rm -rf", "b", "img", &err));
    EXPECT_NE(err.find("셸 특수문자"), std::string::npos);
    EXPECT_FALSE(WriteFileViaDocker("", "b", "img", &err));
    EXPECT_FALSE(WriteFileViaDocker("/opt/domain.env", "b", "", &err));
    EXPECT_NE(err.find("헬퍼 이미지"), std::string::npos);
    EXPECT_FALSE(WriteFileViaDocker("/opt/domain.env", "b", "img$(id)", &err));
    EXPECT_FALSE(WriteFileViaDocker("domain.env", "b", "img", &err));
    EXPECT_NE(err.find("절대경로가 아님"), std::string::npos);
    EXPECT_FALSE(WriteFileViaDocker("/domain.env", "b", "img", &err));
    // err 를 받지 않는 호출부도 같은 판정
    EXPECT_FALSE(WriteFileViaDocker("/opt/x y", "b", "img", nullptr));
    EXPECT_FALSE(WriteFileViaDocker("/opt/domain.env", "b", "", nullptr));
    EXPECT_FALSE(WriteFileViaDocker("domain.env", "b", "img", nullptr));
    EXPECT_EQ(docker.Args(), "");
}

TEST(WriteFileViaDockerTest, PassesBodyOnStdinAndMountsParentDirectory) {
    FakeDocker docker;
    std::string err;
    ASSERT_TRUE(WriteFileViaDocker("/opt/mmf/config/domain.env", "DDS_DOMAIN_ID=1\n",
                                   "registry.example/oss-mmf-ext-ros2:tag", &err))
        << err;
    EXPECT_EQ(docker.Stdin(), "DDS_DOMAIN_ID=1\n");
    const std::string args = docker.Args();
    EXPECT_NE(args.find("run --rm -i --user 0:0 -v /opt/mmf/config:/t"), std::string::npos) << args;
    EXPECT_NE(args.find("registry.example/oss-mmf-ext-ros2:tag"), std::string::npos) << args;
    // 본문은 명령 문자열에 들어가지 않는다(셸 주입 방지)
    EXPECT_EQ(args.find("DDS_DOMAIN_ID"), std::string::npos) << args;
}

TEST(WriteFileViaDockerTest, NonZeroExitIsReported) {
    FakeDocker docker;
    docker.SetExitCode(3);
    std::string err;
    EXPECT_FALSE(WriteFileViaDocker("/opt/mmf/config/domain.env", "x", "img", &err));
    EXPECT_NE(err.find("0 이 아닌 코드"), std::string::npos);
    EXPECT_FALSE(WriteFileViaDocker("/opt/mmf/config/domain.env", "x", "img", nullptr));
}

TEST(ReadFileViaDockerTest, ReturnsHostFileBodyReadOnly) {
    FakeDocker docker;
    docker.SetReadBody("DDS_DOMAIN_ID=3\nROS_DOMAIN_ID=4\n");
    EXPECT_EQ(ReadFileViaDocker("/opt/mmf/config/domain.env", "img"), "DDS_DOMAIN_ID=3\nROS_DOMAIN_ID=4\n");
    EXPECT_NE(docker.Args().find("-v /opt/mmf/config:/t:ro"), std::string::npos);
}

TEST(ReadFileViaDockerTest, UnsafeOrRelativeInputsReturnEmpty) {
    FakeDocker docker;
    docker.SetReadBody("should-not-be-read");
    EXPECT_EQ(ReadFileViaDocker("/opt/a b", "img"), "");
    EXPECT_EQ(ReadFileViaDocker("/opt/domain.env", "img;x"), "");
    EXPECT_EQ(ReadFileViaDocker("domain.env", "img"), "");
    EXPECT_EQ(ReadFileViaDocker("/domain.env", "img"), "");
    EXPECT_EQ(docker.Args(), "");
}

TEST(DiscoverSelfImageTest, InspectsDefaultContainerName) {
    FakeDocker docker;
    docker.SetImage("registry.example/oss-mmf-ext-ros2:latest");
    EnvGuard name("MMF_SELF_CONTAINER", std::nullopt);
    EXPECT_EQ(DiscoverSelfImage(), "registry.example/oss-mmf-ext-ros2:latest");
    EXPECT_NE(docker.Args().find("inspect -f {{.Config.Image}} oss-mmf-ext-ros2"), std::string::npos)
        << docker.Args();
}

TEST(DiscoverSelfImageTest, HonoursContainerOverrideAndRejectsUnsafeName) {
    FakeDocker docker;
    docker.SetImage("img:1");
    {
        EnvGuard name("MMF_SELF_CONTAINER", std::string("my-ext"));
        EXPECT_EQ(DiscoverSelfImage(), "img:1");
        EXPECT_NE(docker.Args().find(" my-ext"), std::string::npos);
    }
    {
        EnvGuard name("MMF_SELF_CONTAINER", std::string(""));  // 빈 값은 기본 이름
        EXPECT_EQ(DiscoverSelfImage(), "img:1");
    }
    {
        EnvGuard name("MMF_SELF_CONTAINER", std::string("x;reboot"));
        EXPECT_EQ(DiscoverSelfImage(), "");
    }
}

TEST(DiscoverSelfImageTest, NoSuchContainerGivesEmpty) {
    FakeDocker docker;  // 이미지 미설정 → inspect 가 아무것도 출력하지 않는다
    docker.SetExitCode(1);
    EXPECT_EQ(DiscoverSelfImage(), "");
}

// ── DomainAgent (DDS 없이) ────────────────────────────────────────────

class DomainAgentRequestTest : public ::testing::Test {
  protected:
    void SetUp() override {
        agent_.env_path_ = dir_.File("domain.env");
        agent_.workload_path_ = dir_.File("workload.env");
    }

    /** 현재 도메인 파일의 요약 (테스트 판정용). */
    std::string Summary() { return SummarizeConfigFiles(ReadAll(dir_.File("domain.env")), ""); }

    TempDir dir_;
    FakeDocker docker_;  // 진짜 docker 를 부르지 않게 PATH 를 가린다
    EnvGuard dds_{"MMF_DDS_DOMAIN_ID", std::nullopt};
    EnvGuard dds2_{"DDS_DOMAIN_ID", std::nullopt};
    EnvGuard ros_{"ROS_DOMAIN_ID", std::nullopt};
    EnvGuard host_env_{"MMF_DOMAIN_HOST_ENV_FILE", std::nullopt};
    EnvGuard host_workload_{"MMF_WORKLOAD_HOST_ENV_FILE", std::nullopt};
    DomainAgent agent_;
};

TEST_F(DomainAgentRequestTest, DomainRequestRewritesFileAndKeepsMode) {
    WriteAll(dir_.File("domain.env"), "DDS_DOMAIN_ID=42\nROS_DOMAIN_ID=42\nOSS_WORKLOAD_MODE=k3s\n");
    agent_.HandleRequest("DDS_DOMAIN_ID=5 ROS_DOMAIN_ID=6");
    EXPECT_EQ(Summary(), "file_dds=5;file_ros=6;file_mode=k3s");
    EXPECT_EQ(docker_.Args(), "");  // 마운트가 있으면 docker 헬퍼를 쓰지 않는다
}

TEST_F(DomainAgentRequestTest, ModeRequestRewritesFileAndKeepsDomain) {
    WriteAll(dir_.File("domain.env"), "DDS_DOMAIN_ID=7\nROS_DOMAIN_ID=8\n");
    agent_.HandleRequest("OSS_WORKLOAD_MODE=docker");
    EXPECT_EQ(Summary(), "file_dds=7;file_ros=8;file_mode=docker");
}

TEST_F(DomainAgentRequestTest, InvalidRequestsLeaveFileUntouched) {
    const std::string before = "DDS_DOMAIN_ID=7\nROS_DOMAIN_ID=8\nOSS_WORKLOAD_MODE=k3s\n";
    WriteAll(dir_.File("domain.env"), before);
    agent_.HandleRequest("OSS_WORKLOAD_MODE=podman");
    agent_.HandleRequest("DDS_DOMAIN_ID=5");
    agent_.HandleRequest("garbage");
    EXPECT_EQ(ReadAll(dir_.File("domain.env")), before);
}

TEST_F(DomainAgentRequestTest, UnreadableFileUsesRunningDomainOrDefault) {
    // 파일이 없고(마운트 없음) docker 읽기도 빈 값 → 이 프로세스가 도는 도메인으로 채운다.
    // 쓰기는 디렉터리가 있으므로 직접 경로로 성공한다.
    {
        agent_.HandleRequest("OSS_WORKLOAD_MODE=k3s");
        EXPECT_EQ(Summary(), "file_dds=42;file_ros=42;file_mode=k3s");  // 값이 없으면 42
    }
    std::filesystem::remove(dir_.File("domain.env"));
    {
        EnvGuard dds("DDS_DOMAIN_ID", std::string(" 7 "));
        EnvGuard ros("ROS_DOMAIN_ID", std::string("abc"));  // 숫자가 아니면 무시
        agent_.HandleRequest("OSS_WORKLOAD_MODE=docker");
        EXPECT_EQ(Summary(), "file_dds=7;file_ros=42;file_mode=docker");
    }
    std::filesystem::remove(dir_.File("domain.env"));
    {
        EnvGuard mmf("MMF_DDS_DOMAIN_ID", std::string("9"));  // MMF_ 접두가 우선
        EnvGuard dds("DDS_DOMAIN_ID", std::string("7"));
        EnvGuard ros("ROS_DOMAIN_ID", std::string("1234"));  // 자릿수 초과도 무시
        agent_.HandleRequest("OSS_WORKLOAD_MODE=docker");
        EXPECT_EQ(Summary(), "file_dds=9;file_ros=42;file_mode=docker");
    }
}

TEST_F(DomainAgentRequestTest, WithoutMountWritesThroughDockerHelper) {
    agent_.env_path_ = dir_.File("not-mounted/domain.env");  // 직접 쓰기 실패
    docker_.SetImage("img:1");
    docker_.SetReadBody("DDS_DOMAIN_ID=3\nROS_DOMAIN_ID=4\nOSS_WORKLOAD_MODE=k3s\n");
    EnvGuard host("MMF_DOMAIN_HOST_ENV_FILE", std::string("/srv/cfg/domain.env"));

    agent_.HandleRequest("OSS_WORKLOAD_MODE=docker");
    EXPECT_EQ(SummarizeConfigFiles(docker_.Stdin(), ""), "file_dds=3;file_ros=4;file_mode=docker");
    EXPECT_NE(docker_.Args().find("-v /srv/cfg:/t"), std::string::npos) << docker_.Args();

    agent_.HandleRequest("DDS_DOMAIN_ID=10 ROS_DOMAIN_ID=11");
    EXPECT_EQ(SummarizeConfigFiles(docker_.Stdin(), ""), "file_dds=10;file_ros=11;file_mode=k3s");
}

TEST_F(DomainAgentRequestTest, WriteFailureOnBothPathsChangesNothing) {
    agent_.env_path_ = dir_.File("not-mounted/domain.env");
    docker_.SetImage("img:1");
    docker_.SetExitCode(1);  // docker 헬퍼도 실패
    agent_.HandleRequest("OSS_WORKLOAD_MODE=docker");
    agent_.HandleRequest("DDS_DOMAIN_ID=1 ROS_DOMAIN_ID=2");
    // 두 요청 모두 docker 헬퍼까지 시도했지만 실패 — 직접 경로에도 아무것도 생기지 않는다
    const std::string args = docker_.Args();
    size_t runs = 0;
    for (size_t p = args.find("run --rm -i"); p != std::string::npos; p = args.find("run --rm -i", p + 1)) ++runs;
    EXPECT_EQ(runs, 2u) << args;
    EXPECT_FALSE(std::filesystem::exists(agent_.env_path_));
}

TEST_F(DomainAgentRequestTest, WriteConfigReportsBothReasons) {
    agent_.env_path_ = dir_.File("not-mounted/domain.env");  // 이미지도 못 찾음
    std::string err;
    EXPECT_EQ(agent_.WriteConfig(agent_.env_path_, "/srv/domain.env", "x", &err), "");
    EXPECT_NE(err.find("direct=임시 파일 생성 실패"), std::string::npos) << err;
    EXPECT_NE(err.find("; docker=헬퍼 이미지"), std::string::npos) << err;
    EXPECT_EQ(agent_.WriteConfig(agent_.env_path_, "/srv/domain.env", "x", nullptr), "");
}

// ── 파일 요약 / 변경 감지 ─────────────────────────────────────────────

TEST_F(DomainAgentRequestTest, DirectSummaryReadsLegacyModeFileOnlyWhenNeeded) {
    bool ok = true;
    EXPECT_EQ(agent_.ReadFilesSummary(true, &ok), "");
    EXPECT_FALSE(ok);  // 도메인 파일이 없으면 판단하지 않는다

    WriteAll(dir_.File("workload.env"), "OSS_WORKLOAD_MODE=k3s\n");
    WriteAll(dir_.File("domain.env"), "DDS_DOMAIN_ID=1\nROS_DOMAIN_ID=2\n");
    EXPECT_EQ(agent_.ReadFilesSummary(true, &ok), "file_dds=1;file_ros=2;file_mode=k3s");
    EXPECT_TRUE(ok);

    WriteAll(dir_.File("domain.env"), "DDS_DOMAIN_ID=1\nROS_DOMAIN_ID=2\nOSS_WORKLOAD_MODE=docker\n");
    EXPECT_EQ(agent_.ReadFilesSummary(true, &ok), "file_dds=1;file_ros=2;file_mode=docker");
}

TEST_F(DomainAgentRequestTest, FullSummaryFallsBackToDockerForBothFiles) {
    agent_.env_path_ = dir_.File("not-mounted/domain.env");
    agent_.workload_path_ = dir_.File("not-mounted/workload.env");
    docker_.SetImage("img:1");
    docker_.SetReadBody("DDS_DOMAIN_ID=3\nROS_DOMAIN_ID=4\n");  // 두 파일 모두 같은 본문으로 읽힌다
    EnvGuard host_workload("MMF_WORKLOAD_HOST_ENV_FILE", std::string("/srv/cfg/workload.env"));
    bool ok = false;
    EXPECT_EQ(agent_.ReadFilesSummary(false, &ok), "file_dds=3;file_ros=4;file_mode=?");
    EXPECT_TRUE(ok);
    const std::string args = docker_.Args();
    EXPECT_NE(args.find("cat /t/domain.env"), std::string::npos) << args;  // 기본 호스트 경로
    EXPECT_NE(args.find("-v /srv/cfg:/t:ro"), std::string::npos) << args;
}

TEST_F(DomainAgentRequestTest, RepublishOnlyWhenFilesChange) {
    EXPECT_FALSE(agent_.RepublishIfFilesChanged());  // 파일 없음

    WriteAll(dir_.File("domain.env"), "DDS_DOMAIN_ID=1\nROS_DOMAIN_ID=2\nOSS_WORKLOAD_MODE=k3s\n");
    EXPECT_TRUE(agent_.RepublishIfFilesChanged());
    EXPECT_FALSE(agent_.RepublishIfFilesChanged());  // 그대로면 다시 알리지 않는다

    WriteAll(dir_.File("domain.env"), "DDS_DOMAIN_ID=1\nROS_DOMAIN_ID=2\nOSS_WORKLOAD_MODE=docker\n");
    EXPECT_TRUE(agent_.RepublishIfFilesChanged());
    EXPECT_EQ(agent_.last_files_, "file_dds=1;file_ros=2;file_mode=docker");
}
