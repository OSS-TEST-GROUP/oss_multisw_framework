// QA(docs/qa): OtamServerService 의 HTTP-API 경로를 MockOtamServerApiClient 로 커버.
//
// server_service 는 ArgoCD REST API 를 호출하므로 실 유닛에서는 2.5% 만 커버됐다.
// OtamServerApiClient(추상 인터페이스)를 mock 으로 주입(InjectApiClientForTest)하고
// state/session 을 seam 으로 세팅해, 실 HTTP 없이 GetOtaSettings/SetOtaSettings/
// RunOtaUpdate/GetOtaUpdateState 의 엔드포인트 구성·응답 파싱 로직을 검증한다.

#include "otam_server_service/otam_server_service.h"

#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include "mock/mock_otam_server_api_client.h"
#include "mock/mock_otam_diagnostic_service.h"

#include <memory>
#include <string>
#include <fstream>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>
#include <nlohmann/json.hpp>

using ::testing::_;
using ::testing::NiceMock;
using ::testing::Return;

namespace {

// mock 을 주입하고 STARTED + 세션토큰을 세팅한 서비스를 만든다.
// 반환된 raw 포인터로 EXPECT_CALL 을 건다(소유권은 서비스로 이동).
MockOtamServerApiClient* PrepareWithMock(OtamServerService& svc) {
  auto mock = std::make_unique<NiceMock<MockOtamServerApiClient>>();
  MockOtamServerApiClient* raw = mock.get();
  svc.InjectApiClientForTest(std::move(mock));
  svc.ForceStartedForTest();
  svc.SetSessionIdForTest("test-argocd-token");
  return raw;
}

}  // namespace

// ── 준비 안 됨(미기동) → 모든 API 가 FAIL 조기 반환 ─────────────────────────
TEST(OtamServerServiceApi, NotStarted_GetSetRun_ReturnFail) {
  OtamServerService svc;  // state_ = UNINITIALIZED, api_client_ = null
  EXPECT_EQ(svc.GetOtaSettings("app").ret_code, ReturnValue::FAIL);
  EXPECT_EQ(svc.SetOtaSettings("app", "{}"), ReturnValue::FAIL);
  EXPECT_EQ(svc.RunOtaUpdate("app"), ReturnValue::FAIL);
}

// ── STARTED + api_client 있음, 그러나 세션 토큰 없음 → FAIL 조기 반환 ────────
TEST(OtamServerServiceApi, NoSession_ReturnsFail) {
  OtamServerService svc;
  auto mock = std::make_unique<NiceMock<MockOtamServerApiClient>>();
  svc.InjectApiClientForTest(std::move(mock));
  svc.ForceStartedForTest();  // session_id_ 는 비어 있음
  EXPECT_EQ(svc.GetOtaSettings("app").ret_code, ReturnValue::FAIL);
  EXPECT_EQ(svc.SetOtaSettings("app", "{}"), ReturnValue::FAIL);
  EXPECT_EQ(svc.RunOtaUpdate("app"), ReturnValue::FAIL);
}

// ── GetOtaSettings: automated 정책이 있는 응답 → SUCCESS + 파싱된 settings ──
TEST(OtamServerServiceApi, GetOtaSettings_AutomatedPresent_Success) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  const std::string resp =
      R"({"spec":{"syncPolicy":{"automated":{"prune":true,"selfHeal":true}}}})";
  EXPECT_CALL(*mock, Get(::testing::HasSubstr("/api/v1/applications/app1"), _))
      .WillOnce(Return(resp));

  AppSettingsResult r = svc.GetOtaSettings("app1");
  EXPECT_EQ(r.ret_code, ReturnValue::SUCCESS);
  EXPECT_NE(r.app_settings.find("prune"), std::string::npos);
}

// ── GetOtaSettings: automated 없음 → app_settings "{}" (SUCCESS 아님) ───────
TEST(OtamServerServiceApi, GetOtaSettings_NoAutomated_EmptyObject) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  EXPECT_CALL(*mock, Get(_, _)).WillOnce(Return(R"({"spec":{"syncPolicy":{}}})"));

  AppSettingsResult r = svc.GetOtaSettings("app2");
  EXPECT_EQ(r.app_settings, "{}");
  EXPECT_NE(r.ret_code, ReturnValue::SUCCESS);
}

// ── GetOtaSettings: 잘못된 JSON → 예외 catch → "{}" (크래시 없음) ────────────
TEST(OtamServerServiceApi, GetOtaSettings_InvalidJson_HandledGracefully) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  EXPECT_CALL(*mock, Get(_, _)).WillOnce(Return("<<not json>>"));

  AppSettingsResult r = svc.GetOtaSettings("app3");
  EXPECT_EQ(r.app_settings, "{}");
}

// ── SetOtaSettings: mock 주입 상태에서 try 경로 실행(크래시 없음) ────────────
TEST(OtamServerServiceApi, SetOtaSettings_WithMock_NoThrow) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  ON_CALL(*mock, Patch(_, _)).WillByDefault(Return("{}"));
  ON_CALL(*mock, Put(_, _)).WillByDefault(Return("{}"));
  ON_CALL(*mock, Post(_, _)).WillByDefault(Return("{}"));
  EXPECT_NO_THROW(svc.SetOtaSettings("app4", R"({"automated":{"prune":true}})"));
}

// ── RunOtaUpdate: mock 주입 상태에서 sync 엔드포인트 경로 실행 ───────────────
TEST(OtamServerServiceApi, RunOtaUpdate_WithMock_NoThrow) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  ON_CALL(*mock, Post(_, _)).WillByDefault(Return(R"({"status":"ok"})"));
  EXPECT_NO_THROW(svc.RunOtaUpdate("app5"));
}

// ── GetOtaUpdateState: mock 주입 상태에서 경로 실행 ─────────────────────────
TEST(OtamServerServiceApi, GetOtaUpdateState_WithMock_NoThrow) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  ON_CALL(*mock, Get(_, _)).WillByDefault(Return(R"({"status":{"sync":{"status":"Synced"}}})"));
  EXPECT_NO_THROW(svc.GetOtaUpdateState("app6"));
}

// ── CreateOtaSession: mock POST(ArgoCD 세션) 경로 실행 ──
TEST(OtamServerServiceApi, CreateOtaSession_WithMock_NoThrow) {
  OtamServerService svc;
  auto mock = std::make_unique<NiceMock<MockOtamServerApiClient>>();
  ON_CALL(*mock, Post(_, _)).WillByDefault(Return(R"({"token":"abc.def.ghi"})"));
  svc.InjectApiClientForTest(std::move(mock));
  svc.ForceStartedForTest();
  EXPECT_NO_THROW(svc.CreateOtaSession());
}

// ── CreateOtaSession: 미기동이면 FAIL 조기 반환 ──
TEST(OtamServerServiceApi, CreateOtaSession_NotStarted_Fail) {
  OtamServerService svc;
  EXPECT_EQ(svc.CreateOtaSession().ret_code, ReturnValue::FAIL);
}

// ── DestroyOtaSession: 미지원 스텁 → SUCCESS ──
TEST(OtamServerServiceApi, DestroyOtaSession_ReturnsSuccess) {
  OtamServerService svc;
  EXPECT_EQ(svc.DestroyOtaSession(), ReturnValue::SUCCESS);
}

// ── SetOtamDiagnosticService: setter (nullptr 허용) ──
TEST(OtamServerServiceApi, SetOtamDiagnosticService_NoThrow) {
  OtamServerService svc;
  EXPECT_NO_THROW(svc.SetOtamDiagnosticService(nullptr));
}

// ── ServiceStateToString: 전 enum 값 (otam_service.h 공용) ──
TEST(OtamServiceCommon, ServiceStateToString_AllValues) {
  EXPECT_EQ(ServiceStateToString(ServiceState::UNINITIALIZED), "UNINITIALIZED");
  EXPECT_EQ(ServiceStateToString(ServiceState::INITIALIZED), "INITIALIZED");
  EXPECT_EQ(ServiceStateToString(ServiceState::STARTED), "STARTED");
  EXPECT_EQ(ServiceStateToString(ServiceState::STOPPED), "STOPPED");
  EXPECT_EQ(ServiceStateToString(ServiceState::ERROR), "ERROR");
}

// ===== 응답 파싱 브랜치 커버 =====

// SetOtaSettings("on") → automated patch 브랜치.
TEST(OtamServerServiceApi, SetOtaSettings_On_PatchBranch) {
  OtamServerService svc; auto* mock = PrepareWithMock(svc);
  ON_CALL(*mock, Patch(_, _)).WillByDefault(Return(R"({"spec":{}})"));
  EXPECT_NO_THROW(svc.SetOtaSettings("app", "on"));
}

// SetOtaSettings("off") → syncPolicy null patch 브랜치.
TEST(OtamServerServiceApi, SetOtaSettings_Off_PatchBranch) {
  OtamServerService svc; auto* mock = PrepareWithMock(svc);
  ON_CALL(*mock, Patch(_, _)).WillByDefault(Return(R"({"spec":{}})"));
  EXPECT_NO_THROW(svc.SetOtaSettings("app", "off"));
}

// SetOtaSettings(잘못된 값) → 'on'/'off' 아님 → FAIL 브랜치.
TEST(OtamServerServiceApi, SetOtaSettings_Invalid_ReturnsFail) {
  OtamServerService svc; PrepareWithMock(svc);
  EXPECT_EQ(svc.SetOtaSettings("app", "garbage"), ReturnValue::FAIL);
}

// RunOtaUpdate: status/message 없음 → FAIL 브랜치.
TEST(OtamServerServiceApi, RunOtaUpdate_NoStatus_ReturnsFail) {
  OtamServerService svc; auto* mock = PrepareWithMock(svc);
  ON_CALL(*mock, Post(_, _)).WillByDefault(Return("{}"));
  EXPECT_EQ(svc.RunOtaUpdate("app"), ReturnValue::FAIL);
}

// RunOtaUpdate: sync 요청은 prune 을 켠다 — kustomize 해시 ConfigMap 의 옛 버전이 남아
// OutOfSync 로 고정되지 않게 (223 실측 2026-12-14).
TEST(OtamServerServiceApi, RunOtaUpdate_SendsPruneTrue) {
  OtamServerService svc; auto* mock = PrepareWithMock(svc);
  ON_CALL(*mock, LastHttpCode()).WillByDefault(Return(200));
  EXPECT_CALL(*mock, Post("/api/v1/applications/app/sync", R"({"prune":true})"))
      .WillOnce(Return(R"({"status":"Progressing"})"));
  EXPECT_EQ(svc.RunOtaUpdate("app"), ReturnValue::SUCCESS);
}

// RunOtaUpdate: status 있음 → SUCCESS 브랜치.
TEST(OtamServerServiceApi, RunOtaUpdate_WithStatus_Success) {
  OtamServerService svc; auto* mock = PrepareWithMock(svc);
  ON_CALL(*mock, Post(_, _)).WillByDefault(Return(R"({"status":"Progressing"})"));
  // sync 성공 판정은 HTTP 2xx 다 — 본문에 status 가 있어도 4xx/5xx 면 실패다
  // (ArgoCD 에러 봉투에도 status/message 가 들어온다).
  ON_CALL(*mock, LastHttpCode()).WillByDefault(Return(200));
  EXPECT_EQ(svc.RunOtaUpdate("app"), ReturnValue::SUCCESS);
}

// GetOtaUpdateState: revision + operationState 포함 응답 → 파싱 브랜치.
TEST(OtamServerServiceApi, GetOtaUpdateState_FullResponse_NoThrow) {
  OtamServerService svc; auto* mock = PrepareWithMock(svc);
  ON_CALL(*mock, Get(_, _)).WillByDefault(Return(
      R"({"status":{"sync":{"status":"Synced","revision":"abc123"},)"
      R"("operationState":{"phase":"Succeeded"}}})"));
  EXPECT_NO_THROW(svc.GetOtaUpdateState("app"));
}

// GetOtaSettings: automated 없이 spec.syncPolicy 만 → "{}" (다른 분기).
TEST(OtamServerServiceApi, GetOtaSettings_SyncPolicyNoAutomated) {
  OtamServerService svc; auto* mock = PrepareWithMock(svc);
  EXPECT_CALL(*mock, Get(_, _)).WillOnce(Return(R"({"spec":{}})"));
  EXPECT_EQ(svc.GetOtaSettings("app").app_settings, "{}");
}

// GetOtaSettings: 잘못된 JSON (invalid) → catch → "{}" (에러 분기, 명시적).
TEST(OtamServerServiceApi, GetOtaSettings_EmptyResp_Graceful) {
  OtamServerService svc; auto* mock = PrepareWithMock(svc);
  EXPECT_CALL(*mock, Get(_, _)).WillOnce(Return(""));
  EXPECT_EQ(svc.GetOtaSettings("app").app_settings, "{}");
}

// CreateOtaSession: 토큰 없는 응답 → 세션 미생성 경로.
TEST(OtamServerServiceApi, CreateOtaSession_NoToken_NoThrow) {
  OtamServerService svc; auto* mock = PrepareWithMock(svc);
  ON_CALL(*mock, Post(_, _)).WillByDefault(Return("{}"));
  EXPECT_NO_THROW(svc.CreateOtaSession());
}

// CreateOtaSession: 잘못된 JSON → catch 경로.
TEST(OtamServerServiceApi, CreateOtaSession_InvalidJson_NoThrow) {
  OtamServerService svc; auto* mock = PrepareWithMock(svc);
  ON_CALL(*mock, Post(_, _)).WillByDefault(Return("<bad>"));
  EXPECT_NO_THROW(svc.CreateOtaSession());
}

// RunOtaUpdate: 잘못된 JSON → catch → FAIL.
TEST(OtamServerServiceApi, RunOtaUpdate_InvalidJson_Fail) {
  OtamServerService svc; auto* mock = PrepareWithMock(svc);
  ON_CALL(*mock, Post(_, _)).WillByDefault(Return("<bad>"));
  EXPECT_EQ(svc.RunOtaUpdate("app"), ReturnValue::FAIL);
}

// GetOtaUpdateState: status 없는 응답 → 대체 분기.
TEST(OtamServerServiceApi, GetOtaUpdateState_NoStatus_NoThrow) {
  OtamServerService svc; auto* mock = PrepareWithMock(svc);
  ON_CALL(*mock, Get(_, _)).WillByDefault(Return("{}"));
  EXPECT_NO_THROW(svc.GetOtaUpdateState("app"));
}

// SetOtaSettings: 잘못된 JSON 응답에도 크래시 없음(Patch catch 경로).
TEST(OtamServerServiceApi, SetOtaSettings_On_InvalidResp_NoThrow) {
  OtamServerService svc; auto* mock = PrepareWithMock(svc);
  ON_CALL(*mock, Patch(_, _)).WillByDefault(Return("<bad>"));
  EXPECT_NO_THROW(svc.SetOtaSettings("app", "on"));
}

TEST(OtamServerServiceApi, GetOtaUpdateState_NotReady_ReturnsFail) {
  OtamServerService svc;
  EXPECT_EQ(svc.GetOtaUpdateState("app").ret_code, ReturnValue::FAIL);
}

TEST(OtamServerServiceApi, GetOtaUpdateState_NoSession_ReturnsFail) {
  OtamServerService svc;
  auto mock = std::make_unique<NiceMock<MockOtamServerApiClient>>();
  svc.InjectApiClientForTest(std::move(mock));
  svc.ForceStartedForTest();
  EXPECT_EQ(svc.GetOtaUpdateState("app").ret_code, ReturnValue::FAIL);
}

TEST(OtamServerServiceApi, GetOtaUpdateState_Exception_HandledGracefully) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  EXPECT_CALL(*mock, Get(_, _)).WillOnce(::testing::Throw(std::runtime_error("network error")));
  auto res = svc.GetOtaUpdateState("app");
  EXPECT_NE(res.app_state_info.find("error"), std::string::npos);
}

TEST(OtamServerServiceApi, Lifecycle_Initialize_Start_Stop) {
  OtamServerService svc;
  svc.Initialize();
  // Double initialize early return
  svc.Initialize();

  auto mock = std::make_unique<NiceMock<MockOtamServerApiClient>>();
  EXPECT_CALL(*mock, Post("/api/v1/session", _))
      .WillOnce(Return("{\"token\":\"fake-token\"}"));
  svc.InjectApiClientForTest(std::move(mock));

  svc.Start();
  EXPECT_EQ(svc.State(), ServiceState::STARTED);

  // Double start early return
  svc.Start();

  svc.Stop();
  EXPECT_EQ(svc.State(), ServiceState::UNINITIALIZED);
}

TEST(OtamServerServiceApi, Start_CreateOtaSession_Fails) {
  OtamServerService svc;
  auto mock = std::make_unique<NiceMock<MockOtamServerApiClient>>();
  EXPECT_CALL(*mock, Post("/api/v1/session", _))
      .WillOnce(Return("{\"error\":\"unauthorized\"}"));
  svc.InjectApiClientForTest(std::move(mock));

  svc.Start();
  EXPECT_EQ(svc.State(), ServiceState::UNINITIALIZED);
}

TEST(OtamServerServiceApi, LoadConfigFromFile_ViaInitialize) {
  std::string tmp_path = "/tmp/test_otam_server_cfg.json";
  std::ofstream ofs(tmp_path);
  ofs << R"({
    "server": {
      "url": "http://127.0.0.1:8080",
      "username": "admin",
      "password": "password"
    },
    "vehicle_info_enabled": true,
    "lifecycle_enabled": true,
    "battery_threshold_percent": 25.5,
    "lifecycle_timeout_sec": 15,
    "viss_timeout_sec": 5
  })";
  ofs.close();

  setenv("OTAM_CONFIG", tmp_path.c_str(), 1);
  OtamServerService svc;
  svc.Initialize();
  unsetenv("OTAM_CONFIG");

  EXPECT_TRUE(svc.IsVehicleInfoEnabled());
  EXPECT_TRUE(svc.IsLifecycleEnabled());
  EXPECT_DOUBLE_EQ(svc.GetBatteryThresholdPercent(), 25.5);
  EXPECT_EQ(svc.GetLifecycleTimeoutSec(), 15);
  EXPECT_EQ(svc.GetVissTimeoutSec(), 5);

  std::remove(tmp_path.c_str());
}

// ===========================================================================
// 인증 모드 · 런타임 설정 · 401 재인증 · HTTP 상태 판정
//
// 위 테스트는 "크래시 없음" 위주라 HTTP 상태(LastHttpCode)를 모델링하지 않아,
// 실패 판정·재인증·API 토큰 모드·SetServerConfig 경로가 전혀 실행되지 않았다.
// 아래는 각 경로의 결과(반환값·호출 여부·파일 내용)를 검증한다.
// ===========================================================================
namespace {

// 테스트마다 독립된 임시 디렉터리. 설정 파일 경로를 여기에 두면
// RuntimeConfigPath() (= <dir>/otam_server_runtime.json) 도 여기로 간다.
class TempDir {
 public:
  TempDir() {
    char tmpl[] = "/tmp/otam_srv_test_XXXXXX";
    const char* p = mkdtemp(tmpl);
    path_ = p ? p : "/tmp";
  }
  ~TempDir() {
    std::remove(RuntimeFile().c_str());
    std::remove(ConfigFile().c_str());
    rmdir(path_.c_str());
  }
  std::string ConfigFile() const { return path_ + "/otam_config.json"; }
  std::string RuntimeFile() const { return path_ + "/otam_server_runtime.json"; }

 private:
  std::string path_;
};

void WriteFile(const std::string& path, const std::string& text) {
  std::ofstream ofs(path, std::ios::trunc);
  ofs << text;
}

std::string ReadFile(const std::string& path) {
  std::ifstream ifs(path);
  return std::string(std::istreambuf_iterator<char>(ifs), {});
}

// 환경변수를 설정하고 소멸 시 원복한다 (다른 테스트로 새지 않게).
class ScopedEnv {
 public:
  ScopedEnv(const char* key, const char* value) : key_(key) {
    if (const char* old = std::getenv(key)) { had_ = true; old_ = old; }
    setenv(key, value, 1);
  }
  ~ScopedEnv() {
    if (had_) setenv(key_.c_str(), old_.c_str(), 1);
    else unsetenv(key_.c_str());
  }

 private:
  std::string key_;
  std::string old_;
  bool had_{false};
};

// cfg 파일로 Initialize 한 뒤 mock 을 주입하고 STARTED 로 만든다.
MockOtamServerApiClient* InitWithConfig(OtamServerService& svc, const TempDir& dir,
                                        const std::string& cfg_json) {
  WriteFile(dir.ConfigFile(), cfg_json);
  ScopedEnv env("OTAM_CONFIG", dir.ConfigFile().c_str());
  svc.Initialize();
  auto mock = std::make_unique<NiceMock<MockOtamServerApiClient>>();
  MockOtamServerApiClient* raw = mock.get();
  svc.InjectApiClientForTest(std::move(mock));
  svc.ForceStartedForTest();
  return raw;
}

}  // namespace

using ::testing::HasSubstr;
using ::testing::InSequence;
using ::testing::Throw;

// ── API 토큰 모드: 로그인(POST /api/v1/session) 없이 토큰을 그대로 bearer 로 ──
TEST(OtamServerServiceAuth, ApiTokenFromConfig_SkipsSessionLogin) {
  TempDir dir;
  OtamServerService svc;
  auto* mock = InitWithConfig(svc, dir,
      R"({"server":{"url":"https://argo.example","token":"cfg-token"}})");

  EXPECT_CALL(*mock, Post(_, _)).Times(0);
  EXPECT_CALL(*mock, SetAuthToken("cfg-token")).Times(1);

  SessionResult r = svc.CreateOtaSession();
  EXPECT_EQ(r.ret_code, ReturnValue::SUCCESS);
  EXPECT_EQ(r.session_id, "cfg-token");
}

// ── 세션 로그인 성공: 받은 토큰을 Authorization 으로 세팅, Content-Type 은 원복 ──
TEST(OtamServerServiceAuth, SessionLogin_Success_SetsBearer) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  EXPECT_CALL(*mock, Post("/api/v1/session", HasSubstr("username")))
      .WillOnce(Return(R"({"token":"sess-1"})"));
  EXPECT_CALL(*mock, SetAuthToken("sess-1")).Times(1);
  EXPECT_CALL(*mock, RemoveHeader("Content-Type")).Times(1);

  SessionResult r = svc.CreateOtaSession();
  EXPECT_EQ(r.ret_code, ReturnValue::SUCCESS);
  EXPECT_EQ(r.session_id, "sess-1");
}

// ── 환경변수가 설정 파일보다 우선 (배포 시 credential 주입) ──
TEST(OtamServerServiceConfig, EnvOverridesConfigFile) {
  TempDir dir;
  ScopedEnv url("OTAM_SERVER_URL", "https://env.example");
  ScopedEnv tok("OTAM_SERVER_TOKEN", "env-token");
  ScopedEnv usr("OTAM_SERVER_USERNAME", "env-user");
  ScopedEnv pwd("OTAM_SERVER_PASSWORD", "env-pass");
  ScopedEnv tls("OTAM_SERVER_TLS_VERIFY", "false");

  OtamServerService svc;
  auto* mock = InitWithConfig(svc, dir,
      R"({"server":{"url":"https://file.example","token":"file-token"}})");

  EXPECT_CALL(*mock, SetAuthToken("env-token")).Times(1);
  EXPECT_EQ(svc.CreateOtaSession().session_id, "env-token");
}

// ── TLS_VERIFY 가 거짓 값이 아니면 검증 유지 (분기 커버, 크래시 없음) ──
TEST(OtamServerServiceConfig, EnvTlsVerifyTrueValue_Accepted) {
  TempDir dir;
  ScopedEnv tls("OTAM_SERVER_TLS_VERIFY", "1");
  OtamServerService svc;
  EXPECT_NO_THROW(InitWithConfig(svc, dir, R"({"server":{}})"));
}

// ── 런타임 저장값(SetServerConfig 결과)이 설정 파일·환경변수보다 우선 ──
TEST(OtamServerServiceConfig, RuntimeFileOverridesEnvAndConfig) {
  TempDir dir;
  ScopedEnv tok("OTAM_SERVER_TOKEN", "env-token");
  WriteFile(dir.RuntimeFile(),
            R"({"url":"https://runtime.example","token":"runtime-token"})");

  OtamServerService svc;
  auto* mock = InitWithConfig(svc, dir, R"({"server":{"token":"file-token"}})");

  EXPECT_CALL(*mock, SetAuthToken("runtime-token")).Times(1);
  EXPECT_EQ(svc.CreateOtaSession().session_id, "runtime-token");
}

// ── 런타임 파일의 빈 값은 무시 (기존 값 유지) ──
TEST(OtamServerServiceConfig, RuntimeFileEmptyValues_Ignored) {
  TempDir dir;
  WriteFile(dir.RuntimeFile(), R"({"url":"","token":""})");

  OtamServerService svc;
  auto* mock = InitWithConfig(svc, dir, R"({"server":{"token":"file-token"}})");

  EXPECT_CALL(*mock, SetAuthToken("file-token")).Times(1);
  EXPECT_EQ(svc.CreateOtaSession().session_id, "file-token");
}

// ── 손상된 런타임 파일은 기동을 막지 않는다 (설정 파일 값으로 폴백) ──
TEST(OtamServerServiceConfig, RuntimeFileCorrupt_FallsBackToConfig) {
  TempDir dir;
  WriteFile(dir.RuntimeFile(), "{ not json");

  OtamServerService svc;
  auto* mock = InitWithConfig(svc, dir, R"({"server":{"token":"file-token"}})");

  EXPECT_CALL(*mock, SetAuthToken("file-token")).Times(1);
  EXPECT_EQ(svc.CreateOtaSession().ret_code, ReturnValue::SUCCESS);
}

// ── SetServerConfig: 입력 검증 ──
TEST(OtamServerServiceSetServerConfig, BothEmpty_Fail) {
  OtamServerService svc;
  EXPECT_EQ(svc.SetServerConfig("", ""), ReturnValue::FAIL);
}

TEST(OtamServerServiceSetServerConfig, HttpUrl_Rejected) {
  TempDir dir;
  OtamServerService svc;
  svc.SetConfigPath(dir.ConfigFile());
  EXPECT_EQ(svc.SetServerConfig("http://argo.example", "t"), ReturnValue::FAIL);
  // 거부된 값은 저장되지 않는다.
  EXPECT_FALSE(std::ifstream(dir.RuntimeFile()).good());
}

// ── 미기동 상태: 인증 없이 저장만 하고 SUCCESS, 파일은 0600 ──
TEST(OtamServerServiceSetServerConfig, NotStarted_PersistsOwnerOnly) {
  TempDir dir;
  OtamServerService svc;
  svc.SetConfigPath(dir.ConfigFile());
  // api_client 가 없으므로 실 클라이언트를 만든다 (생성만 — 네트워크 호출 없음).
  EXPECT_EQ(svc.SetServerConfig("https://new.example", "new-token"),
            ReturnValue::SUCCESS);

  const std::string saved = ReadFile(dir.RuntimeFile());
  EXPECT_NE(saved.find("https://new.example"), std::string::npos);
  EXPECT_NE(saved.find("new-token"), std::string::npos);

  struct stat st {};
  ASSERT_EQ(stat(dir.RuntimeFile().c_str(), &st), 0);
  EXPECT_EQ(st.st_mode & 0777, static_cast<mode_t>(0600));
}

// ── 저장 경로에 쓸 수 없어도 SetServerConfig 자체는 계속 진행 ──
TEST(OtamServerServiceSetServerConfig, PersistFails_StillAppliesInMemory) {
  OtamServerService svc;
  svc.SetConfigPath("/nonexistent_dir_for_otam_test/otam_config.json");
  auto mock = std::make_unique<NiceMock<MockOtamServerApiClient>>();
  svc.InjectApiClientForTest(std::move(mock));
  EXPECT_EQ(svc.SetServerConfig("", "only-token"), ReturnValue::SUCCESS);
}

// ── 기동 상태 + 토큰 교체: 즉시 재인증 (API 토큰 모드) ──
TEST(OtamServerServiceSetServerConfig, Started_TokenRotation_Reauthenticates) {
  TempDir dir;
  OtamServerService svc;
  svc.SetConfigPath(dir.ConfigFile());
  auto* mock = PrepareWithMock(svc);
  EXPECT_CALL(*mock, SetAuthToken("rotated")).Times(1);
  EXPECT_CALL(*mock, Post(_, _)).Times(0);

  EXPECT_EQ(svc.SetServerConfig("", "rotated"), ReturnValue::SUCCESS);
}

// ── 기동 상태 + 인증 실패: FAIL + 진단 이벤트 발행 (그래도 저장은 한다) ──
TEST(OtamServerServiceSetServerConfig, Started_AuthRejected_FailAndDiagnostic) {
  TempDir dir;
  OtamServerService svc;
  // 토큰 없이 세션 로그인 모드, url 은 기존과 같게 → 클라이언트 유지(mock).
  auto* mock = InitWithConfig(svc, dir,
      R"({"server":{"url":"https://argo.example","username":"u","password":"p"}})");
  NiceMock<MockOtamDiagnosticService> diag;
  svc.SetOtamDiagnosticService(&diag);

  EXPECT_CALL(*mock, Post("/api/v1/session", _)).WillOnce(Return(R"({"error":"denied"})"));
  EXPECT_CALL(diag, PublishOtaMgrInfo(_, HasSubstr("credential rejected"))).Times(1);

  EXPECT_EQ(svc.SetServerConfig("https://argo.example", ""), ReturnValue::FAIL);
  EXPECT_TRUE(std::ifstream(dir.RuntimeFile()).good());
}

// ── 401 → 세션 재로그인 후 같은 요청을 한 번 재전송 ──
TEST(OtamServerServiceReauth, Session401_RelogsInAndReplays) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  {
    InSequence seq;
    EXPECT_CALL(*mock, Get(HasSubstr("/api/v1/applications/app"), _))
        .WillOnce(Return(R"({"error":"token expired"})"));
    EXPECT_CALL(*mock, LastHttpCode()).WillOnce(Return(401));
    EXPECT_CALL(*mock, Post("/api/v1/session", _)).WillOnce(Return(R"({"token":"fresh"})"));
    EXPECT_CALL(*mock, SetAuthToken("fresh"));
    EXPECT_CALL(*mock, Get(HasSubstr("/api/v1/applications/app"), _))
        .WillOnce(Return(R"({"spec":{"syncPolicy":{"automated":{"prune":true}}}})"));
  }
  EXPECT_EQ(svc.GetOtaSettings("app").ret_code, ReturnValue::SUCCESS);
}

// ── 401 → 재로그인도 실패하면 재전송 없이 원래 응답(실패)으로 끝난다 ──
TEST(OtamServerServiceReauth, Session401_ReloginFails_NoReplay) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  EXPECT_CALL(*mock, Get(_, _)).Times(1).WillOnce(Return(R"({"error":"expired"})"));
  EXPECT_CALL(*mock, LastHttpCode()).WillRepeatedly(Return(401));
  EXPECT_CALL(*mock, Post("/api/v1/session", _)).WillOnce(Return("{}"));

  EXPECT_EQ(svc.GetOtaSettings("app").ret_code, ReturnValue::FAIL);
}

// ── API 토큰 모드의 401 은 갱신 불가 → 재로그인 시도 없이 실패 ──
TEST(OtamServerServiceReauth, ApiToken401_NoRelogin) {
  TempDir dir;
  OtamServerService svc;
  auto* mock = InitWithConfig(svc, dir, R"({"server":{"token":"static"}})");
  ASSERT_EQ(svc.CreateOtaSession().ret_code, ReturnValue::SUCCESS);

  EXPECT_CALL(*mock, Get(_, _)).Times(1).WillOnce(Return(R"({"message":"unauthorized"})"));
  EXPECT_CALL(*mock, LastHttpCode()).WillRepeatedly(Return(401));
  EXPECT_CALL(*mock, Post(_, _)).Times(0);

  EXPECT_EQ(svc.GetOtaSettings("app").ret_code, ReturnValue::FAIL);
}

// ── GetOtaSettings: 2xx 인데 automated 없음 = 자동동기화 꺼짐 (정상 응답) ──
TEST(OtamServerServiceApi, GetOtaSettings_2xxWithoutAutomated_SuccessEmpty) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  EXPECT_CALL(*mock, Get(_, _)).WillOnce(Return(R"({"spec":{"syncPolicy":{}}})"));
  ON_CALL(*mock, LastHttpCode()).WillByDefault(Return(200));

  AppSettingsResult r = svc.GetOtaSettings("app");
  EXPECT_EQ(r.ret_code, ReturnValue::SUCCESS);
  EXPECT_EQ(r.app_settings, "{}");
}

// ── GetOtaSettings: 404 (ArgoCD 에러 봉투) → FAIL ──
TEST(OtamServerServiceApi, GetOtaSettings_404_Fail) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  EXPECT_CALL(*mock, Get(_, _))
      .WillOnce(Return(R"({"error":"app not found","code":5,"message":"app not found"})"));
  ON_CALL(*mock, LastHttpCode()).WillByDefault(Return(404));
  EXPECT_EQ(svc.GetOtaSettings("nope").ret_code, ReturnValue::FAIL);
}

// ── GetOtaSettings: 전송 예외 → FAIL + "{}" ──
TEST(OtamServerServiceApi, GetOtaSettings_TransportThrows_Fail) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  EXPECT_CALL(*mock, Get(_, _)).WillOnce(Throw(std::runtime_error("down")));
  AppSettingsResult r = svc.GetOtaSettings("app");
  EXPECT_EQ(r.ret_code, ReturnValue::FAIL);
  EXPECT_EQ(r.app_settings, "{}");
}

// ── GetOtaUpdateState: 파싱 결과 JSON 의 필드 값 확인 ──
TEST(OtamServerServiceApi, GetOtaUpdateState_ParsesStatusRevisionPhase) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  ON_CALL(*mock, Get(_, _)).WillByDefault(Return(
      R"({"status":{"sync":{"status":"OutOfSync","revision":"r1"},)"
      R"("operationState":{"phase":"Running"}}})"));
  AppUpdateStateResult r = svc.GetOtaUpdateState("app");
  EXPECT_EQ(r.ret_code, ReturnValue::SUCCESS);
  EXPECT_EQ(r.app_state_info,
            R"({"operationState":"Running","revision":"r1","status":"OutOfSync"})");
}

// ── RunOtaUpdate: 4xx 는 본문에 status/message 가 있어도 실패 + 진단 발행 ──
TEST(OtamServerServiceApi, RunOtaUpdate_403_FailWithArgoError) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  NiceMock<MockOtamDiagnosticService> diag;
  svc.SetOtamDiagnosticService(&diag);
  EXPECT_CALL(*mock, Post(HasSubstr("/api/v1/applications/app/sync"), R"({"prune":true})"))
      .WillOnce(Return(R"({"error":"permission denied","code":7,"message":"x"})"));
  ON_CALL(*mock, LastHttpCode()).WillByDefault(Return(403));
  EXPECT_CALL(diag, PublishOtaMgrInfo(_, HasSubstr("permission denied"))).Times(1);

  EXPECT_EQ(svc.RunOtaUpdate("app"), ReturnValue::FAIL);
}

// ── RunOtaUpdate: error 없이 message 만 있는 봉투 → message 를 사유로 ──
TEST(OtamServerServiceApi, RunOtaUpdate_500_MessageOnly) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  NiceMock<MockOtamDiagnosticService> diag;
  svc.SetOtamDiagnosticService(&diag);
  ON_CALL(*mock, Post(_, _)).WillByDefault(Return(R"({"message":"internal boom"})"));
  ON_CALL(*mock, LastHttpCode()).WillByDefault(Return(500));
  EXPECT_CALL(diag, PublishOtaMgrInfo(_, HasSubstr("internal boom"))).Times(1);

  EXPECT_EQ(svc.RunOtaUpdate("app"), ReturnValue::FAIL);
}

// ── RunOtaUpdate: 2xx 지만 Application 객체가 아님 (프록시 응답 등) → 실패 ──
TEST(OtamServerServiceApi, RunOtaUpdate_2xxUnexpectedBody_Fail) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  ON_CALL(*mock, Post(_, _)).WillByDefault(Return(R"({"hello":"proxy"})"));
  ON_CALL(*mock, LastHttpCode()).WillByDefault(Return(200));
  EXPECT_EQ(svc.RunOtaUpdate("app"), ReturnValue::FAIL);
}

// ── RunOtaUpdate: 전송 예외 → FAIL, Content-Type 정리 ──
TEST(OtamServerServiceApi, RunOtaUpdate_TransportThrows_Fail) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  EXPECT_CALL(*mock, Post(_, _)).WillOnce(Throw(std::runtime_error("down")));
  EXPECT_CALL(*mock, RemoveHeader("Content-Type")).Times(::testing::AtLeast(1));
  EXPECT_EQ(svc.RunOtaUpdate("app"), ReturnValue::FAIL);
}

// ── SetOtaSettings: 2xx → SUCCESS, PATCH 본문은 merge patch ──
TEST(OtamServerServiceApi, SetOtaSettings_On_200_Success) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  EXPECT_CALL(*mock, Patch("/api/v1/applications/app", HasSubstr("merge")))
      .WillOnce(Return(R"({"metadata":{}})"));
  ON_CALL(*mock, LastHttpCode()).WillByDefault(Return(200));
  EXPECT_EQ(svc.SetOtaSettings("app", "true"), ReturnValue::SUCCESS);
}

// ── SetOtaSettings: 403 → FAIL + 진단 발행 (예전엔 무조건 SUCCESS 였다) ──
TEST(OtamServerServiceApi, SetOtaSettings_Off_403_FailWithDiagnostic) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  NiceMock<MockOtamDiagnosticService> diag;
  svc.SetOtamDiagnosticService(&diag);
  ON_CALL(*mock, Patch(_, _)).WillByDefault(Return("<html>forbidden</html>"));
  ON_CALL(*mock, LastHttpCode()).WillByDefault(Return(403));
  EXPECT_CALL(diag, PublishOtaMgrInfo(_, HasSubstr("HTTP 403"))).Times(1);
  EXPECT_EQ(svc.SetOtaSettings("app", "false"), ReturnValue::FAIL);
}

// ── SetOtaSettings: 전송 예외 → FAIL ──
TEST(OtamServerServiceApi, SetOtaSettings_TransportThrows_Fail) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  EXPECT_CALL(*mock, Patch(_, _)).WillOnce(Throw(std::runtime_error("down")));
  EXPECT_EQ(svc.SetOtaSettings("app", "on"), ReturnValue::FAIL);
}





// ── SetOtaSettings: GetOtaSettings 와 같은 모양의 JSON 도 받는다 (2026-12-15) ──
// OTA Monitor 의 "app_settings (JSON)" 칸에 JSON 을 넣으면 예전에는 on/off 가 아니라서 FAIL 이었다.
TEST(OtamServerServiceApi, SetOtaSettings_JsonAutomated_PatchesThoseFlags) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  std::string sent;
  EXPECT_CALL(*mock, Patch("/api/v1/applications/app", _))
      .WillOnce(::testing::DoAll(::testing::SaveArg<1>(&sent), Return(R"({"metadata":{}})")));
  ON_CALL(*mock, LastHttpCode()).WillByDefault(Return(200));
  EXPECT_EQ(svc.SetOtaSettings("app", R"({"prune": true, "selfHeal": false})"), ReturnValue::SUCCESS);
  const auto body = nlohmann::json::parse(sent);
  const auto patch = nlohmann::json::parse(body["patch"].get<std::string>());
  EXPECT_EQ(body["patchType"], "merge");
  EXPECT_EQ(patch["spec"]["syncPolicy"]["automated"]["prune"], true);
  EXPECT_EQ(patch["spec"]["syncPolicy"]["automated"]["selfHeal"], false);
}

TEST(OtamServerServiceApi, SetOtaSettings_EmptyJsonObject_TurnsAutoSyncOff) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  std::string sent;
  EXPECT_CALL(*mock, Patch(_, _))
      .WillOnce(::testing::DoAll(::testing::SaveArg<1>(&sent), Return(R"({"metadata":{}})")));
  ON_CALL(*mock, LastHttpCode()).WillByDefault(Return(200));
  EXPECT_EQ(svc.SetOtaSettings("app", "{}"), ReturnValue::SUCCESS);
  const auto patch = nlohmann::json::parse(nlohmann::json::parse(sent)["patch"].get<std::string>());
  // syncPolicy 전체가 아니라 automated 만 지운다 — syncOptions(CreateNamespace=true)는 남아야 한다
  ASSERT_TRUE(patch["spec"]["syncPolicy"].is_object());
  EXPECT_TRUE(patch["spec"]["syncPolicy"]["automated"].is_null());
  EXPECT_FALSE(patch["spec"]["syncPolicy"].contains("syncOptions"));
}

// "off" 도 같은 패치 — 예전에는 {"spec":{"syncPolicy":null}} 로 syncOptions 까지 지웠다(223 실측 2026-12-15).
TEST(OtamServerServiceApi, SetOtaSettings_Off_RemovesOnlyAutomated) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  std::string sent;
  EXPECT_CALL(*mock, Patch(_, _))
      .WillOnce(::testing::DoAll(::testing::SaveArg<1>(&sent), Return(R"({"metadata":{}})")));
  ON_CALL(*mock, LastHttpCode()).WillByDefault(Return(200));
  EXPECT_EQ(svc.SetOtaSettings("app", "off"), ReturnValue::SUCCESS);
  const auto patch = nlohmann::json::parse(nlohmann::json::parse(sent)["patch"].get<std::string>());
  EXPECT_EQ(patch, nlohmann::json::parse(R"({"spec":{"syncPolicy":{"automated":null}}})"));
}

// 보낸 키만 켜지고 빠진 키는 false — merge patch 라 채우지 않으면 이전 selfHeal:true 가 남는다
TEST(OtamServerServiceApi, SetOtaSettings_JsonMissingFlagsBecomeFalse) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  std::string sent;
  EXPECT_CALL(*mock, Patch(_, _))
      .WillOnce(::testing::DoAll(::testing::SaveArg<1>(&sent), Return(R"({"metadata":{}})")));
  ON_CALL(*mock, LastHttpCode()).WillByDefault(Return(200));
  EXPECT_EQ(svc.SetOtaSettings("app", R"({"prune":true})"), ReturnValue::SUCCESS);
  const auto automated = nlohmann::json::parse(
      nlohmann::json::parse(sent)["patch"].get<std::string>())["spec"]["syncPolicy"]["automated"];
  EXPECT_EQ(automated, nlohmann::json::parse(R"({"prune":true,"selfHeal":false,"allowEmpty":false})"));
}

TEST(OtamServerServiceApi, SetOtaSettings_BadJson_FailsWithoutPatch) {
  OtamServerService svc;
  auto* mock = PrepareWithMock(svc);
  EXPECT_CALL(*mock, Patch(_, _)).Times(0);
  EXPECT_EQ(svc.SetOtaSettings("app", R"({"selfheal": true})"), ReturnValue::FAIL);      // 오타 키
  EXPECT_EQ(svc.SetOtaSettings("app", R"({"prune": "yes"})"), ReturnValue::FAIL);        // 불리언 아님
  EXPECT_EQ(svc.SetOtaSettings("app", R"({"automated":{"prune":true}})"), ReturnValue::FAIL);  // 한 단계 더 감쌈
  EXPECT_EQ(svc.SetOtaSettings("app", "[true]"), ReturnValue::FAIL);
  EXPECT_EQ(svc.SetOtaSettings("app", "{prune:true"), ReturnValue::FAIL);
}
