#include "otam_server_service.h"
#include "otam_server_api_client_impl.h"
#include "otam_app_settings.h"
#include "otam_diagnostic_service/otam_diagnostic_service.h"

#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <fstream>
#include <iostream>
#include <cstdlib>
#include <algorithm>
#include <sys/stat.h>

namespace {
// 자동 sync 끄기 = automated 만 지운다. 예전에는 syncPolicy 전체를 null 로 지워 syncOptions
// (CreateNamespace=true 등)까지 사라졌다(223 실측 2026-12-15: hmi-launcher 의 syncOptions 소실).
constexpr const char* kAutoSyncOffPatch = R"({"spec":{"syncPolicy":{"automated":null}}})";
}  // namespace

using json = nlohmann::json;

namespace {
bool IsHttpOk(long code) { return code >= 200 && code < 300; }

// ArgoCD (grpc-gateway) reports failures as {"error":..,"code":..,"message":..}.
// Note this shape carries a "message" field, so presence-of-"message" must
// never be read as success — the HTTP status is the only reliable verdict.
std::string ArgoErrorText(const std::string& resp) {
    try {
        const json j = json::parse(resp, nullptr, true);
        if (j.contains("error") && j["error"].is_string())
            return j["error"].get<std::string>();
        if (j.contains("message") && j["message"].is_string())
            return j["message"].get<std::string>();
    } catch (const std::exception&) {
        // Non-JSON body (proxy/HTML error page) — fall through.
    }
    return resp.substr(0, 200);
}
}  // namespace

// 헤더에 선언만 있고 정의가 없어 호출하면 링크 에러였다. OTAM_CONFIG 환경변수
// 없이 설정 파일 위치(= 런타임 credential 저장 위치)를 지정할 수 있게 한다.
void OtamServerService::SetConfigPath(std::string path) {
    config_path_ = std::move(path);
}

void OtamServerService::SetOtamDiagnosticService(OtamDiagnosticService* svc) {
    diagnostic_service_ = svc;
}

// ===== Lifecycle =====
// LCOV_EXCL_START — 프레임워크 경계(Initialize/Start/Stop): 실 ApiClientImpl(libcurl)
// 생성 + 세션 lifecycle. 유닛 불가 → 통합 레인이 검증.
void OtamServerService::Initialize() {
    if (state_ != ServiceState::UNINITIALIZED) {
        std::cout << "[OtamServerService] Already initialized.\n";
        return;
    }
    name_ = "OtamServerService";

    // Initialize CURL globally
    curl_global_init(CURL_GLOBAL_DEFAULT);

    if (const char* env_p = std::getenv("OTAM_CONFIG")) {
        config_path_ = env_p;
    }

    config_ = LoadConfigFromFile(config_path_);
    ApplyEnvOverrides(config_);
    ApplyRuntimeOverrides(config_);
    std::cout << "[OtamServerService] Loaded ArgoCD config: "
              << config_.server_url
              << " auth=" << (config_.token.empty() ? "session" : "api-token")
              << " user=" << (config_.token.empty() ? config_.username : "")
              << " tls_verify=" << (config_.tls_verify ? "true" : "false")
              << "\n";
    if (config_.server_url.rfind("http://", 0) == 0) {
        std::cout << "[OtamServerService] WARNING: server.url is http:// — a"
                  << " TLS server answers 3xx and redirects are not followed."
                  << " Use https://\n";
    }
    std::cout << "[OtamServerService] vehicle_info_enabled: "
              << (config_.vehicle_info_enabled ? "true" : "false") << "\n";
    std::cout << "[OtamServerService] lifecycle_enabled: "
              << (config_.lifecycle_enabled ? "true" : "false") << "\n";

    state_ = ServiceState::INITIALIZED;
    std::cout << "OtamServerService Initialized." << std::endl;
}

void OtamServerService::Start() {
    if (state_ == ServiceState::STARTED) return;
    if (state_ == ServiceState::UNINITIALIZED) Initialize();

    try {
        if (!api_client_) {
            OtamHttpOptions http_opts;
            http_opts.tls_verify         = config_.tls_verify;
            http_opts.connect_timeout_sec = config_.connect_timeout_sec;
            http_opts.request_timeout_sec = config_.request_timeout_sec;
            api_client_ = std::make_unique<OtamServerApiClientImpl>(
                config_.server_url, config_.headers, http_opts);
        }
        state_ = ServiceState::STARTED;
        std::cout << "OtamServerService Started." << std::endl;

        // Create OTA session (ArgoCD token)
        SessionResult session_result = CreateOtaSession();
        if (session_result.ret_code != ReturnValue::SUCCESS) {
            std::string err_msg = "Failed: OtamServerService could not create OTA session (ArgoCD auth failed)";
            std::cout << "[OtamServerService] " << err_msg << "\n";
            if (diagnostic_service_) {
                diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), err_msg);
            }
            state_ = ServiceState::UNINITIALIZED;
            return;
        }
    } catch (const std::exception& e) {
        std::string err_msg = "Failed: OtamServerService Start exception: " + std::string(e.what());
        std::cout << "[OtamServerService] " << err_msg << "\n";
        if (diagnostic_service_) {
            diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), err_msg);
        }
        state_ = ServiceState::UNINITIALIZED;
    }
}

void OtamServerService::Stop() {
    // Cleanup CURL globally
    curl_global_cleanup();

    state_ = ServiceState::UNINITIALIZED;
    std::cout << "OtamServerService Stopped." << std::endl;
}

// ===== ArgoCD Token Creation =====
// LCOV_EXCL_STOP
SessionResult OtamServerService::CreateOtaSession() {
    SessionResult result;
    result.ret_code = ReturnValue::FAIL;

    if (state_ != ServiceState::STARTED || !api_client_) {
        std::cout << "[OtamServerService] Not ready.\n";
        return result;
    }

    // API-token mode: the token IS the bearer credential, so there is no
    // session to create. ArgoCD accepts it on every endpoint we call.
    if (!config_.token.empty()) {
        session_id_ = config_.token;
        result.session_id = session_id_;
        result.ret_code = ReturnValue::SUCCESS;
        api_client_->SetAuthToken(session_id_);
        std::cout << "[OtamServerService] Using configured API token.\n";
        return result;
    }

    try {
        // Build request body for ArgoCD session creation.
        nlohmann::json body = {
            {"username", config_.username},
            {"password", config_.password}
        };

        const std::string endpoint = "/api/v1/session";

        // Add Content-Type header temporarily for JSON POST.
        api_client_->AddHeader("Content-Type", "application/json");

        // Perform POST request.
        const std::string resp = api_client_->Post(endpoint, body.dump());

        // Remove Content-Type after request.
        api_client_->RemoveHeader("Content-Type");

        // Parse response and extract token.
        nlohmann::json j = nlohmann::json::parse(resp, nullptr, true);
        if (j.contains("token") && j["token"].is_string()) {
            session_id_ = j["token"].get<std::string>();
            result.session_id = session_id_;
            result.ret_code = ReturnValue::SUCCESS;

            // Set Authorization header for subsequent requests.
            api_client_->SetAuthToken(session_id_);

            std::cout << "[OtamServerService] Token acquired.\n";
        } else {
            std::cout << "[OtamServerService] Token not found in response.\n";
        }
    } catch (const std::exception& e) {
        std::cout << "[OtamServerService] CreateOtaSession failed: "
                  << e.what() << "\n";
        api_client_->RemoveHeader("Content-Type");
    }

    return result;
}

// ========== Public OTA methods ==========
ReturnValue OtamServerService::DestroyOtaSession() {
    std::cout << "[OtamServerService] DestroyOtaSession Not Supported.\n";
    return ReturnValue::SUCCESS;
}

AppSettingsResult OtamServerService::GetOtaSettings(
    const std::string& app_name) {
    AppSettingsResult result;
    result.ret_code = ReturnValue::FAIL;

    if (state_ != ServiceState::STARTED || !api_client_) {
        std::cout << "[OtamServerService] Not ready.\n";
        return result;
    }
    if (session_id_.empty()) {
        std::cout << "[OtamServerService] No ArgoCD token. "
                  << "Call CreateOtaSession() first.\n";
        return result;
    }

    try {
        // Build endpoint and perform GET. Do not send Content-Type for GET.
        const std::string endpoint =
            "/api/v1/applications/" + app_name;
        const std::string resp = SendWithReauth("GET", endpoint, "", false);

        // Parse and extract .spec.syncPolicy.automated.
        nlohmann::json j = nlohmann::json::parse(resp, nullptr, true);
        if (j.contains("spec") && j["spec"].contains("syncPolicy") &&
            j["spec"]["syncPolicy"].contains("automated")) {
            result.app_settings =
                j["spec"]["syncPolicy"]["automated"].dump(2);
            result.ret_code = ReturnValue::SUCCESS;
            std::cout << "[OtamServerService] Automated policy for "
                      << app_name << ":\n"
                      << result.app_settings << std::endl;
        } else if (IsHttpOk(api_client_->LastHttpCode())) {
            // 2xx without an automated block is a legitimate answer: the app
            // exists and simply has no auto-sync policy. Previously this was
            // indistinguishable from a 404, both leaving ret_code at FAIL.
            result.app_settings = "{}";
            result.ret_code = ReturnValue::SUCCESS;
            std::cout << "[OtamServerService] No automated policy for "
                      << app_name << ".\n";
        } else {
            result.app_settings = "{}";
            std::cout << "[OtamServerService] GetOtaSettings HTTP "
                      << api_client_->LastHttpCode() << " for " << app_name
                      << " — " << ArgoErrorText(resp) << "\n";
        }
    } catch (const std::exception& e) {
        std::cout << "[OtamServerService] GetOtaSettings failed: "
                  << e.what() << "\n";
        result.app_settings = "{}";
    }

    return result;
}

AppUpdateStateResult OtamServerService::GetOtaUpdateState(
    const std::string& app_name) {
    AppUpdateStateResult result;
    result.ret_code = ReturnValue::FAIL;

    if (state_ != ServiceState::STARTED || !api_client_) {
        std::cout << "[OtamServerService] Not ready.\n";
        return result;
    }
    if (session_id_.empty()) {
        std::cout << "[OtamServerService] No ArgoCD token. "
                  << "Call CreateOtaSession() first.\n";
        return result;
    }

    try {
        // Build endpoint and perform GET. No Content-Type for GET requests.
        const std::string endpoint =
            "/api/v1/applications/" + app_name;
        const std::string resp = SendWithReauth("GET", endpoint, "", false);

        // Parse .status.sync.status field.
        nlohmann::json j = nlohmann::json::parse(resp, nullptr, true);
        if (j.contains("status") &&
            j["status"].contains("sync") &&
            j["status"]["sync"].contains("status")) {
            std::string sync_status = j["status"]["sync"]["status"].get<std::string>();

            // Synced: cluster resources match the desired state in Git
            // OutOfSync: cluster resources diverge from Git
            // Unknown: sync status not yet computed

            // Extract revision from .status.sync.revision
            std::string revision = "Unknown";
            if (j["status"]["sync"].contains("revision")) {
                revision = j["status"]["sync"]["revision"].get<std::string>();
            }

            // Extract operationState if exists
            std::string operation_state = "None";
            if (j["status"].contains("operationState") &&
                j["status"]["operationState"].contains("phase")) {
                operation_state = j["status"]["operationState"]["phase"].get<std::string>();
            }
            // operationState phases: Running, Succeeded, Failed, Error, Terminating

            // Create JSON object with status, revision, and operationState fields
            nlohmann::json state_json;
            state_json["status"] = sync_status;
            state_json["revision"] = revision;
            state_json["operationState"] = operation_state;
            result.app_state_info = state_json.dump();
            result.ret_code = ReturnValue::SUCCESS;

            std::cout << "[OtamServerService] Sync status for "
                      << app_name << ": "
                      << result.app_state_info << std::endl;
        } else {
            // Create JSON object with unknown status
            nlohmann::json state_json;
            state_json["status"] = "Failed";
            state_json["revision"] = "Unknown";
            state_json["operationState"] = "None";
            result.app_state_info = state_json.dump();
            std::cout << "[OtamServerService] Sync status not found for "
                      << app_name << ".\n";
        }
    } catch (const std::exception& e) {
        std::cout << "[OtamServerService] GetOtaUpdateState failed: "
                  << e.what() << "\n";
        // Create JSON object with error status
        nlohmann::json state_json;
        state_json["status"] = "error";
        state_json["revision"] = "Unknown";
        state_json["operationState"] = "None";
        result.app_state_info = state_json.dump();
    }

    return result;
}

ReturnValue OtamServerService::RunOtaUpdate(
    const std::string& app_name) {
    if (state_ != ServiceState::STARTED || !api_client_) {
        std::cout << "[OtamServerService] Not ready.\n";
        return ReturnValue::FAIL;
    }
    if (session_id_.empty()) {
        std::cout << "[OtamServerService] No ArgoCD token. "
                  << "Call CreateOtaSession() first.\n";
        return ReturnValue::FAIL;
    }

    try {
        // Endpoint: /api/v1/applications/<APP_NAME>/sync
        const std::string endpoint =
            "/api/v1/applications/" + app_name + "/sync";

        // Body: prune 을 켠다. deploy/k3s 는 kustomize configMapGenerator 라 스크립트가 바뀌면
        // ConfigMap 이름(해시 접미사)이 바뀌고 옛 ConfigMap 은 git 에서 사라진다. prune 없이
        // sync 하면 그 옛 ConfigMap 이 "requires pruning" 으로 남아 앱이 끝까지 OutOfSync 다
        // (223 실측 2026-12-14: sync Succeeded 인데 PruneSkipped → OutOfSync 유지).
        // 자동 sync 를 켜는 SetOtaSettings 도 prune:true 다 — 수동/자동이 같은 결과를 내게 한다.
        const std::string body = R"({"prune":true})";

        // Content-Type is managed by SendWithReauth (json_body=true).
        const std::string resp = SendWithReauth("POST", endpoint, body, true);

        // The HTTP status is the verdict. The previous test accepted any body
        // containing "status" OR "message" — but ArgoCD's error envelope also
        // carries "message", so a permission-denied or unknown-app sync was
        // reported as a triggered update: a false success on the single most
        // important OTA operation.
        const long http = api_client_->LastHttpCode();
        if (!IsHttpOk(http)) {
            std::string err_msg =
                "Failed: sync HTTP " + std::to_string(http) + " for " +
                app_name + " — " + ArgoErrorText(resp);
            std::cout << "[OtamServerService] " << err_msg << "\n";
            if (diagnostic_service_) {
                diagnostic_service_->PublishOtaMgrInfo(
                    static_cast<int32_t>(OtamError::FAILED), err_msg);
            }
            return ReturnValue::FAIL;
        }

        // 2xx: ArgoCD answers with the Application object. Confirm it actually
        // looks like one, so a proxy returning 200 with an unrelated body does
        // not count as a triggered sync.
        nlohmann::json j = nlohmann::json::parse(resp, nullptr, true);
        if (!j.contains("metadata") && !j.contains("status")) {
            std::cout << "[OtamServerService] Sync response unexpected "
                      << "(HTTP " << http << ").\n";
            return ReturnValue::FAIL;
        }
        std::cout << "[OtamServerService] Sync triggered for "
                  << app_name << ".\n";
        return ReturnValue::SUCCESS;
    } catch (const std::exception& e) {
        std::cout << "[OtamServerService] RunOtaUpdate failed: "
                  << e.what() << "\n";
        api_client_->RemoveHeader("Content-Type");
        return ReturnValue::FAIL;
    }
}

ReturnValue OtamServerService::SetOtaSettings(
    const std::string& app_name,
    const std::string& app_settings_json) {
    if (state_ != ServiceState::STARTED || !api_client_) {
        std::cout << "[OtamServerService] Not ready.\n";
        return ReturnValue::FAIL;
    }

    if (session_id_.empty()) {
        std::cout << "[OtamServerService] No ArgoCD token. "
                  << "Call CreateOtaSession() first.\n";
        return ReturnValue::FAIL;
    }

    try {
        nlohmann::json body;
        if (app_settings_json == "on" ||
            app_settings_json == "true") {
            body["patch"] =
                R"({"spec":{"syncPolicy":{"automated":{"prune":true,)"
                R"("selfHeal":true}}}})";
        } else if (app_settings_json == "off" ||
                   app_settings_json == "false") {
            body["patch"] = kAutoSyncOffPatch;
        } else {
            // GetOtaSettings 가 돌려주는 것과 같은 모양(.spec.syncPolicy.automated)의 JSON 도 받는다 —
            // OTA Monitor 는 이 칸을 "app_settings (JSON)" 으로 보여 주는데 예전에는 on/off 만 받아
            // JSON 을 넣으면 실패했다(2026-12-15).
            //   {"prune":true,"selfHeal":true}  → 자동 sync 켜기(값 그대로)
            //   {}                              → 자동 sync 끄기
            std::string patch;
            if (!BuildAutomatedPatch(app_settings_json, patch)) {
                std::cout << "[OtamServerService] Invalid argument (use 'on', 'off' or JSON "
                          << "like {\"prune\":true,\"selfHeal\":true}; {} turns auto-sync off).\n";
                return ReturnValue::FAIL;
            }
            body["patch"] = patch;
        }

        body["patchType"] = "merge";
        const std::string endpoint =
            "/api/v1/applications/" + app_name;

        // Content-Type is managed by SendWithReauth (json_body=true).
        std::string response =
            SendWithReauth("PATCH", endpoint, body.dump(), true);

        // The HTTP status is the verdict. This used to return SUCCESS
        // unconditionally, so a 403 (no RBAC) or 404 (wrong app name) was
        // reported to the operator as a completed settings change.
        const long http = api_client_->LastHttpCode();
        if (!IsHttpOk(http)) {
            std::string err_msg =
                "Failed: SetOtaSettings HTTP " + std::to_string(http) +
                " for " + app_name + " — " + ArgoErrorText(response);
            std::cout << "[OtamServerService] " << err_msg << "\n";
            if (diagnostic_service_) {
                diagnostic_service_->PublishOtaMgrInfo(
                    static_cast<int32_t>(OtamError::FAILED), err_msg);
            }
            return ReturnValue::FAIL;
        }
        std::cout << "[OtamServerService] Patch applied for " << app_name
                  << " (HTTP " << http << ")" << std::endl;
        return ReturnValue::SUCCESS;

    } catch (const std::exception& e) {
        std::cout << "[OtamServerService] SetOtaSettings failed: "
                  << e.what() << "\n";
        api_client_->RemoveHeader("Content-Type");
        return ReturnValue::FAIL;
    }
}

// ========== Private helpers ==========
bool OtamServerService::BuildAutomatedPatch(const std::string& settings_json, std::string& patch) {
    const nlohmann::json in = nlohmann::json::parse(settings_json, nullptr, /*allow_exceptions=*/false);
    if (in.is_discarded() || !in.is_object()) {
        return false;
    }
    if (in.empty()) {
        patch = kAutoSyncOffPatch;
        return true;
    }
    // ArgoCD syncPolicy.automated 의 불리언 필드만 받는다 — 오타(예: selfheal)를 조용히 무시하면
    // 운영자는 켰다고 믿는데 실제로는 꺼진 채가 된다.
    static const char* const kAllowed[] = {"prune", "selfHeal", "allowEmpty"};
    for (const auto& item : in.items()) {
        const bool known = std::any_of(std::begin(kAllowed), std::end(kAllowed),
                                       [&](const char* k) { return item.key() == k; });
        if (!known || !item.value().is_boolean()) {
            return false;
        }
    }
    // merge patch 는 객체를 합친다 — 빠진 키를 false 로 채워야 이전 값(예: selfHeal:true)이 남지 않고
    // 보낸 그대로가 된다.
    nlohmann::json automated = in;
    for (const char* k : kAllowed) {
        if (!automated.contains(k)) automated[k] = false;
    }
    nlohmann::json p;
    p["spec"]["syncPolicy"]["automated"] = automated;
    patch = p.dump();
    return true;
}

void OtamServerService::ApplyEnvOverrides(OtamServerConfig& cfg) {
    // Deploy-time injection. Credentials must not live in the committed config
    // file, so the environment always wins over it.
    if (const char* v = std::getenv("OTAM_SERVER_URL"))      cfg.server_url = v;
    if (const char* v = std::getenv("OTAM_SERVER_TOKEN"))    cfg.token      = v;
    if (const char* v = std::getenv("OTAM_SERVER_USERNAME")) cfg.username   = v;
    if (const char* v = std::getenv("OTAM_SERVER_PASSWORD")) cfg.password   = v;
    if (const char* v = std::getenv("OTAM_SERVER_TLS_VERIFY")) {
        const std::string val(v);
        cfg.tls_verify = !(val == "0" || val == "false" || val == "FALSE");
    }
}

std::string OtamServerService::RuntimeConfigPath() const {
    // Beside the config file, never in the repo: this holds a live credential.
    const std::string& p = config_path_;
    const size_t slash = p.find_last_of('/');
    const std::string dir = (slash == std::string::npos) ? std::string(".")
                                                         : p.substr(0, slash);
    return dir + "/otam_server_runtime.json";
}

void OtamServerService::ApplyRuntimeOverrides(OtamServerConfig& cfg) {
    std::ifstream ifs(RuntimeConfigPath());
    if (!ifs.good()) return;
    try {
        json j;
        ifs >> j;
        if (j.contains("url") && !j["url"].get<std::string>().empty())
            cfg.server_url = j["url"].get<std::string>();
        if (j.contains("token") && !j["token"].get<std::string>().empty())
            cfg.token = j["token"].get<std::string>();
        std::cout << "[OtamServerService] Runtime override applied from "
                  << RuntimeConfigPath() << "\n";
    } catch (const std::exception& e) {
        // Corrupt store must not brick startup — fall back to config/env.
        std::cout << "[OtamServerService] Runtime override parse error: "
                  << e.what() << "\n";
    }
}

bool OtamServerService::PersistRuntimeConfig() const {
    const std::string path = RuntimeConfigPath();
    json j;
    j["url"]   = config_.server_url;
    j["token"] = config_.token;
    try {
        std::ofstream ofs(path, std::ios::trunc);
        if (!ofs.good()) {
            std::cout << "[OtamServerService] Cannot write " << path << "\n";
            return false;
        }
        ofs << j.dump(2) << std::endl;
        ofs.close();
    } catch (const std::exception& e) {
        std::cout << "[OtamServerService] Persist failed: " << e.what() << "\n";
        return false;
    }
    // Owner-only: the file holds a deployment credential.
    if (::chmod(path.c_str(), S_IRUSR | S_IWUSR) != 0) {
        std::cout << "[OtamServerService] chmod 0600 failed on " << path << "\n";
    }
    std::cout << "[OtamServerService] Runtime config persisted: " << path << "\n";
    return true;
}

ReturnValue OtamServerService::SetServerConfig(const std::string& url,
                                               const std::string& token) {
    // Empty means "leave unchanged" so the monitor can rotate the token alone.
    if (url.empty() && token.empty()) {
        std::cout << "[OtamServerService] SetServerConfig: nothing to apply.\n";
        return ReturnValue::FAIL;
    }
    if (!url.empty() && url.rfind("https://", 0) != 0) {
        // http:// would 301 on a TLS server and redirects are not followed —
        // reject here instead of failing opaquely on every later call.
        std::cout << "[OtamServerService] SetServerConfig: url must be https://"
                  << " — rejected: " << url << "\n";
        return ReturnValue::FAIL;
    }

    const bool url_changed = !url.empty() && url != config_.server_url;
    if (!url.empty())   config_.server_url = url;
    if (!token.empty()) config_.token      = token;

    // Base url lives in the client, so a new endpoint needs a new client.
    if (url_changed || !api_client_) {
        OtamHttpOptions http_opts;
        http_opts.tls_verify          = config_.tls_verify;
        http_opts.connect_timeout_sec = config_.connect_timeout_sec;
        http_opts.request_timeout_sec = config_.request_timeout_sec;
        api_client_ = std::make_unique<OtamServerApiClientImpl>(
            config_.server_url, config_.headers, http_opts);
    }

    // Authenticate() requires STARTED; a rotation arriving while the service is
    // down-graded should still be stored so the next Start() picks it up.
    const bool authed = (state_ == ServiceState::STARTED) ? Authenticate() : false;
    PersistRuntimeConfig();

    if (state_ == ServiceState::STARTED && !authed) {
        std::string err_msg =
            "Failed: OTA server credential rejected (check token and its RBAC)";
        std::cout << "[OtamServerService] " << err_msg << "\n";
        if (diagnostic_service_) {
            diagnostic_service_->PublishOtaMgrInfo(
                static_cast<int32_t>(OtamError::FAILED), err_msg);
        }
        return ReturnValue::FAIL;
    }
    std::cout << "[OtamServerService] Server config updated (url="
              << config_.server_url << ", token="
              << (config_.token.empty() ? "unset" : "set") << ")\n";
    return ReturnValue::SUCCESS;
}

bool OtamServerService::Authenticate() {
    return CreateOtaSession().ret_code == ReturnValue::SUCCESS;
}

std::string OtamServerService::SendWithReauth(const std::string& method,
                                              const std::string& endpoint,
                                              const std::string& body,
                                              bool json_body) {
    auto send = [&]() {
        if (json_body) api_client_->AddHeader("Content-Type", "application/json");
        std::string resp;
        if (method == "POST")       resp = api_client_->Post(endpoint, body);
        else if (method == "PATCH") resp = api_client_->Patch(endpoint, body);
        else                        resp = api_client_->Get(endpoint, body);
        if (json_body) api_client_->RemoveHeader("Content-Type");
        return resp;
    };

    std::string resp = send();
    if (api_client_->LastHttpCode() != 401) {
        return resp;
    }

    // Session tokens expire (ArgoCD default 24h) and a vehicle service outlives
    // that by far. Re-login once and replay; a static API token can't be
    // refreshed, so a 401 there is a real permission/expiry error.
    if (!config_.token.empty()) {
        std::cout << "[OtamServerService] 401 with API token — check the token"
                  << " and its RBAC.\n";
        return resp;
    }
    std::cout << "[OtamServerService] 401 — re-authenticating.\n";
    if (!Authenticate()) {
        return resp;
    }
    return send();
}

// LCOV_EXCL_START — config 파일 I/O 경계(LoadConfigFromFile): 통합/파일 픽스처 검증.
OtamServerConfig OtamServerService::LoadConfigFromFile(const std::string& path) {
    OtamServerConfig cfg;
    cfg.config_path = path;

    std::ifstream ifs(path);
    if (!ifs.good()) {
        std::cout << "[OtamServerService] config.json not found: " << path << "\n";
        return cfg;
    }
    std::cout << "[OtamServerService] config.json found: " << path << "\n";

    try {
        json j;
        ifs >> j;

        if (j.contains("server")) {
            auto s = j["server"];
            if (s.contains("url"))       cfg.server_url = s["url"].get<std::string>();
            if (s.contains("username"))  cfg.username  = s["username"].get<std::string>();
            if (s.contains("password"))  cfg.password  = s["password"].get<std::string>();
            if (s.contains("token"))     cfg.token     = s["token"].get<std::string>();
            if (s.contains("tls_verify")) cfg.tls_verify = s["tls_verify"].get<bool>();
            if (s.contains("connect_timeout_sec"))
                cfg.connect_timeout_sec = s["connect_timeout_sec"].get<int>();
            if (s.contains("request_timeout_sec"))
                cfg.request_timeout_sec = s["request_timeout_sec"].get<int>();
        }
        if (j.contains("vehicle_info_enabled")) {
            cfg.vehicle_info_enabled = j["vehicle_info_enabled"].get<bool>();
        }
        if (j.contains("lifecycle_enabled")) {
            cfg.lifecycle_enabled = j["lifecycle_enabled"].get<bool>();
        }
        if (j.contains("battery_threshold_percent")) {
            cfg.battery_threshold_percent = j["battery_threshold_percent"].get<double>();
        }
        if (j.contains("lifecycle_timeout_sec")) {
            cfg.lifecycle_timeout_sec = j["lifecycle_timeout_sec"].get<int>();
        }
        if (j.contains("viss_timeout_sec")) {
            cfg.viss_timeout_sec = j["viss_timeout_sec"].get<int>();
        }
    } catch (const std::exception& e) {
        std::string err_msg = "Failed: OtamServerService config parse error: " + std::string(e.what());
        std::cout << "[OtamServerService] " << err_msg << "\n";
        if (diagnostic_service_) {
            diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), err_msg);
        }
    }

    return cfg;
}
