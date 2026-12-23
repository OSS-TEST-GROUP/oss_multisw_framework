#ifndef OTAM_SERVER_SERVICE_H_
#define OTAM_SERVER_SERVICE_H_

#include <memory>
#include <map>
#include <string>
#include "otam_common/otam_service.h"
#include "otam_server_api_client.h"
#include "otam_app_settings.h"
#include "otam_server_result_types.h"

class OtamServerApiClientImpl;
class OtamDiagnosticService;

struct OtamServerConfig {
    std::string config_path;
    std::string server_url{"http://localhost:8080"};
    std::string username;
    std::string password;
    // ArgoCD API token (account/project token). Preferred over username or
    // password: it carries only the RBAC the OTA flow needs and can be issued
    // with a long expiry, so no vehicle has to hold the admin credentials.
    // When set, the /api/v1/session login is skipped entirely.
    std::string token;
    // Verify the server's TLS certificate. Opt-out only for lab servers with a
    // self-signed cert — see OtamHttpOptions.
    bool tls_verify{true};
    int  connect_timeout_sec{10};
    int  request_timeout_sec{30};
    std::map<std::string, std::string> headers;
    // Whether to query vehicle state from vehicle_info_mgr (default: disabled)
    bool vehicle_info_enabled{false};
    // Whether to request OTA_MODE via Lifecycle Manager before update (default: enabled)
    bool lifecycle_enabled{true};
    // Minimum battery State-of-Charge (%) required to permit an OTA update
    double battery_threshold_percent{20.0};
    // Max seconds to wait for Lifecycle Manager's SetServiceModeResponse
    int lifecycle_timeout_sec{5};
    // Max seconds to wait for VISS signals after RequestVehicleInfo
    int viss_timeout_sec{3};
};

class OtamServerService : public OtamService {
public:
    OtamServerService() = default;
    ~OtamServerService() override = default;

    void Initialize() override;
    void Start() override;
    void Stop() override;

    void SetConfigPath(std::string path);
    void SetOtamDiagnosticService(OtamDiagnosticService* svc);

    virtual bool   IsVehicleInfoEnabled()      const { return config_.vehicle_info_enabled; }
    virtual bool   IsLifecycleEnabled()        const { return config_.lifecycle_enabled; }
    virtual double GetBatteryThresholdPercent() const { return config_.battery_threshold_percent; }
    virtual int    GetLifecycleTimeoutSec()     const { return config_.lifecycle_timeout_sec; }
    virtual int    GetVissTimeoutSec()          const { return config_.viss_timeout_sec; }

    // === ArgoCD Token Management ===
    SessionResult CreateOtaSession(); // now calls ArgoCD API
    ReturnValue    DestroyOtaSession();

    // Inject endpoint/credential at runtime (from ota_monitor via DDS) so an
    // expired API token can be rotated without redeploying. Empty string means
    // "leave unchanged". Persists to an owner-only file and re-authenticates.
    virtual ReturnValue SetServerConfig(const std::string& url,
                                        const std::string& token);

    // virtual: 테스트에서 Mock 으로 오버라이드해 actor 의 server-available 경로를 커버.
    virtual AppSettingsResult    GetOtaSettings(const std::string& app_name);
    virtual AppUpdateStateResult GetOtaUpdateState(const std::string& app_name);
    virtual ReturnValue  RunOtaUpdate(const std::string& app_name);
    virtual ReturnValue          SetOtaSettings(const std::string& app_name, const std::string& app_settings_json);

    // ---------------------------------------------------------------------------
    // 유닛테스트 전용 seam (QA/docs/qa) — 실 HTTP(ArgoCD) 없이 API 클라이언트를
    // MockOtamServerApiClient 로 주입해 GetOtaSettings/SetOtaSettings/RunOtaUpdate
    // 로직(엔드포인트 구성·응답 파싱)을 검증한다. 프로덕션 흐름에서는 쓰이지 않는다.
    // ---------------------------------------------------------------------------
    void ForceStartedForTest() { state_ = ServiceState::STARTED; }
    void SetSessionIdForTest(const std::string& id) { session_id_ = id; }
    void InjectApiClientForTest(std::unique_ptr<OtamServerApiClient> c) {
        api_client_ = std::move(c);
    }

private:
    // SetOtaSettings 의 JSON 입력 → ArgoCD merge patch 문자열. 받을 수 없는 입력이면 false.
    static bool BuildAutomatedPatch(const std::string& settings_json, std::string& patch);
    OtamServerConfig LoadConfigFromFile(const std::string& path);
    // Environment wins over the config file so real credentials are injected at
    // deploy time instead of being committed to the repo.
    void ApplyEnvOverrides(OtamServerConfig& cfg);
    // Runtime-injected values (SetServerConfig) outrank both: they are the most
    // recent deliberate operator action, so a token rotated from ota_monitor is
    // not silently undone by a stale value in the deploy environment.
    void ApplyRuntimeOverrides(OtamServerConfig& cfg);
    bool PersistRuntimeConfig() const;
    // Secret store path — sits next to the config but is never committed.
    std::string RuntimeConfigPath() const;
    // Acquire the bearer credential: static API token if configured, otherwise
    // an ArgoCD session login. Shared by Start() and the 401 retry path.
    bool Authenticate();
    // Send a request, and if the server answers 401 (session token expired),
    // re-authenticate once and replay it. Without this a long-running vehicle
    // keeps failing until the process restarts.
    std::string SendWithReauth(const std::string& method,
                               const std::string& endpoint,
                               const std::string& body,
                               bool json_body);
    
private:
    std::string                          session_id_;
    std::shared_ptr<OtamAppSettings>     app_settings_;
    std::unique_ptr<OtamServerApiClient>           api_client_;
    std::string                          config_path_{"config/otam_config.json"};
    OtamServerConfig                     config_;
    OtamDiagnosticService*               diagnostic_service_{nullptr};
};

#endif //OTAM_SERVER_SERVICE_H_