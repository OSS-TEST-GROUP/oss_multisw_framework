// domain_agent 상태 토픽의 파일 요약 계약.
//
// hmi_launcher 는 상태 본문의 file_mode 를 차량 단위 워크로드 모드의 기준으로 삼고
// (WorkloadModeStore.applyRemoteMode), file_dds/file_ros 로 도메인 요청 반영을 확인한다.
// 키 이름·순서·"?" 표기가 어긋나면 런처가 조용히 잘못된 값을 따른다.
#include <gtest/gtest.h>

#include "domain_agent.h"

namespace {

const char* kDomainEnvDocker =
    "# comment\n"
    "DDS_DOMAIN_ID=42\n"
    "ROS_DOMAIN_ID=7\n"
    "OSS_WORKLOAD_MODE=docker\n";

}  // namespace

TEST(SummarizeConfigFilesTest, DomainFileValuesInLauncherOrder) {
    EXPECT_EQ(SummarizeConfigFiles(kDomainEnvDocker, ""),
              "file_dds=42;file_ros=7;file_mode=docker");
}

TEST(SummarizeConfigFilesTest, DomainFileModeWinsOverLegacyWorkloadFile) {
    // 151 실측(2026-12-01): domain.env=docker, workload.env=k3s — adsw_manager 는 docker 를 따른다
    EXPECT_EQ(SummarizeConfigFiles(kDomainEnvDocker, "OSS_WORKLOAD_MODE=k3s\n"),
              "file_dds=42;file_ros=7;file_mode=docker");
}

TEST(SummarizeConfigFilesTest, FallsBackToLegacyWorkloadFileWhenDomainFileHasNoMode) {
    EXPECT_EQ(SummarizeConfigFiles("DDS_DOMAIN_ID=5\nROS_DOMAIN_ID=5\n", "OSS_WORKLOAD_MODE=k3s\n"),
              "file_dds=5;file_ros=5;file_mode=k3s");
}

TEST(SummarizeConfigFilesTest, InvalidModeInDomainFileFallsBackToLegacyFile) {
    EXPECT_EQ(SummarizeConfigFiles("DDS_DOMAIN_ID=5\nROS_DOMAIN_ID=5\nOSS_WORKLOAD_MODE=dokcer\n",
                                   "OSS_WORKLOAD_MODE=k3s\n"),
              "file_dds=5;file_ros=5;file_mode=k3s");
}

TEST(SummarizeConfigFilesTest, UnreadableValuesAreQuestionMarks) {
    EXPECT_EQ(SummarizeConfigFiles("", ""), "file_dds=?;file_ros=?;file_mode=?");
    // 도메인 키가 하나뿐이면 부분 값을 내보내지 않는다(ParseDomainRequest 의 부분 갱신 거부와 같다)
    EXPECT_EQ(SummarizeConfigFiles("DDS_DOMAIN_ID=5\nOSS_WORKLOAD_MODE=k3s\n", ""),
              "file_dds=?;file_ros=?;file_mode=k3s");
}

TEST(SummarizeConfigFilesTest, ChangesWhenOnlyModeChanges) {
    // RepublishIfFilesChanged 는 이 요약이 달라졌을 때만 다시 발행한다 — 모드만 바뀌어도 달라야 한다
    EXPECT_NE(SummarizeConfigFiles("DDS_DOMAIN_ID=42\nROS_DOMAIN_ID=42\nOSS_WORKLOAD_MODE=k3s\n", ""),
              SummarizeConfigFiles("DDS_DOMAIN_ID=42\nROS_DOMAIN_ID=42\nOSS_WORKLOAD_MODE=docker\n", ""));
}

TEST(ParseWorkloadModeRequestTest, AcceptsOnlyK3sOrDocker) {
    EXPECT_TRUE(ParseWorkloadModeRequest("OSS_WORKLOAD_MODE=k3s").ok);
    EXPECT_TRUE(ParseWorkloadModeRequest("OSS_WORKLOAD_MODE=docker\n").ok);
    const WorkloadModeRequest bad = ParseWorkloadModeRequest("OSS_WORKLOAD_MODE=dokcer");
    EXPECT_TRUE(bad.present);
    EXPECT_FALSE(bad.ok);
    EXPECT_FALSE(ParseWorkloadModeRequest("DDS_DOMAIN_ID=42").present);
}

TEST(ParseDomainRequestTest, RequiresBothKeysInRange) {
    const DomainRequest ok = ParseDomainRequest("DDS_DOMAIN_ID=5 ROS_DOMAIN_ID=232");
    EXPECT_TRUE(ok.ok);
    EXPECT_EQ(ok.dds, 5);
    EXPECT_EQ(ok.ros, 232);
    EXPECT_FALSE(ParseDomainRequest("DDS_DOMAIN_ID=5").ok);
    EXPECT_FALSE(ParseDomainRequest("DDS_DOMAIN_ID=233\nROS_DOMAIN_ID=5").ok);
    EXPECT_FALSE(ParseDomainRequest("DDS_DOMAIN_ID=abc\nROS_DOMAIN_ID=5").ok);
}
