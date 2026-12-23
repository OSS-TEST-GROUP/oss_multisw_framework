#include "otam_actor_service.h"
#include "otam_server_service/otam_server_service.h"
#include "otam_client_service/otam_client_service.h"
#include "otam_vehicle_service/otam_vehicle_service.h"
#include "otam_diagnostic_service/otam_diagnostic_service.h"

#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>
#include <chrono>
#include <cmath>
#include <nlohmann/json.hpp>

OtamActorService::OtamActorService() {
  std::cout << "OtamActorService: Constructor called" << std::endl;
}

OtamActorService::~OtamActorService() {
  std::cout << "OtamActorService: Destructor called" << std::endl;
  dds_registry_.clear();
}

void OtamActorService::SetOtamServerService(OtamServerService* server_service) {
  otam_server_service_ = server_service;
  std::cout << "OtamActorService: OtamServerService connected" << std::endl;
}

void OtamActorService::SetOtamClientService(OtamClientService* client_service) {
  otam_client_service_ = client_service;
  std::cout << "OtamActorService: OtamClientService connected" << std::endl;
}

void OtamActorService::SetOtamVehicleService(OtamVehicleService* vehicle_service) {
  otam_vehicle_service_ = vehicle_service;
  std::cout << "OtamActorService: OtamVehicleService connected" << std::endl;

  // Register callback for vehicle info responses
  if (otam_vehicle_service_) {
    otam_vehicle_service_->RegisterCallback(
        [this](int32_t request_id, const std::string& name, const std::string& value) {
          this->OnVehicleInfoReceived(request_id, name, value);
        });
  }
}

void OtamActorService::SetOtamDiagnosticService(OtamDiagnosticService* diagnostic_service) {
  otam_diagnostic_service_ = diagnostic_service;
  std::cout << "OtamActorService: OtamDiagnosticService connected" << std::endl;
}

// LCOV_EXCL_START — 프레임워크 경계(Initialize/Start): 실 DomainParticipant/
// DataReader/Writer + 리스너 등록. 유닛 불가 → 통합 레인이 검증.
void OtamActorService::Initialize() {
    if (state_ != ServiceState::UNINITIALIZED) {
      std::cout << "OtamActorService already initialized"
                << std::endl;
      return;
    }
    name_ = "OtamActorService";

    try {

    // Initialize GetAppUpdateSettings (Request)
    auto get_settings_type =
        std::make_shared<otamanager::GetAppUpdateSettingsPubSubType>();
    get_app_update_settings_listener_ = std::make_shared<GetAppUpdateSettingsListener>(this);
    CreateDdsForTopic<otamanager::GetAppUpdateSettings>(kTopicGetAppUpdateSettings,
                      get_settings_type, get_app_update_settings_listener_);
    // Initialize GetAppUpdateSettingsResponse (Response)
    auto get_settings_resp_type =
        std::make_shared<otamanager::GetAppUpdateSettingsResponsePubSubType>();
    CreateDdsForTopic<otamanager::GetAppUpdateSettingsResponse>(kTopicGetAppUpdateSettingsResponse,
                      get_settings_resp_type);
    // Initialize SetOtaServerConfig (Request) — runtime OTA endpoint/credential
    auto set_server_config_type =
        std::make_shared<otamanager::SetOtaServerConfigPubSubType>();
    set_ota_server_config_listener_ =
        std::make_shared<SetOtaServerConfigListener>(this);
    CreateDdsForTopic<otamanager::SetOtaServerConfig>(kTopicSetOtaServerConfig,
                      set_server_config_type, set_ota_server_config_listener_);
    // Initialize SetOtaServerConfigResponse (Response)
    auto set_server_config_resp_type =
        std::make_shared<otamanager::SetOtaServerConfigResponsePubSubType>();
    CreateDdsForTopic<otamanager::SetOtaServerConfigResponse>(
                      kTopicSetOtaServerConfigResponse,
                      set_server_config_resp_type);
    // Initialize SetAppUpdateSettings (Request)
    auto set_settings_type =
        std::make_shared<otamanager::SetAppUpdateSettingsPubSubType>();
    set_app_update_settings_listener_ = std::make_shared<SetAppUpdateSettingsListener>(this);
    CreateDdsForTopic<otamanager::SetAppUpdateSettings>(kTopicSetAppUpdateSettings,
                      set_settings_type, set_app_update_settings_listener_);
    // Initialize SetAppUpdateSettingsResponse (Response)
    auto set_settings_resp_type =
        std::make_shared<otamanager::SetAppUpdateSettingsResponsePubSubType>();
    CreateDdsForTopic<otamanager::SetAppUpdateSettingsResponse>(kTopicSetAppUpdateSettingsResponse,
                      set_settings_resp_type);
    // Initialize GetAppUpdateState (Request)
    auto get_state_type =
        std::make_shared<otamanager::GetAppUpdateStatePubSubType>();
    get_app_update_state_listener_ = std::make_shared<GetAppUpdateStateListener>(this);
    CreateDdsForTopic<otamanager::GetAppUpdateState>(kTopicGetAppUpdateState, get_state_type,
                      get_app_update_state_listener_);
    // Initialize GetAppUpdateStateResponse (Response)
    auto get_state_resp_type =
        std::make_shared<otamanager::GetAppUpdateStateResponsePubSubType>();
    CreateDdsForTopic<otamanager::GetAppUpdateStateResponse>(kTopicGetAppUpdateStateResponse,
                      get_state_resp_type);
    // Initialize SetAppUpdate (Request)
    auto set_update_type =
        std::make_shared<otamanager::SetAppUpdatePubSubType>();
    set_app_update_listener_ = std::make_shared<SetAppUpdateListener>(this);
    CreateDdsForTopic<otamanager::SetAppUpdate>(kTopicSetAppUpdate, set_update_type, set_app_update_listener_);
    // Initialize SetAppUpdateResponse (Response)
    auto set_update_resp_type =
        std::make_shared<otamanager::SetAppUpdateResponsePubSubType>();
    CreateDdsForTopic<otamanager::SetAppUpdateResponse>(kTopicSetAppUpdateResponse,
                      set_update_resp_type);
    // Initialize GetAppList (Request)
    // Relocated from OtamClientService so ota_monitor can talk to
    // otaactor_service exclusively.
    auto get_app_list_type =
        std::make_shared<otamanager::GetAppListPubSubType>();
    get_app_list_listener_ = std::make_shared<GetAppListListener>(this);
    CreateDdsForTopic<otamanager::GetAppList>(kTopicGetAppList,
                      get_app_list_type, get_app_list_listener_);
    // Initialize GetAppListResponse (Response)
    auto get_app_list_resp_type =
        std::make_shared<otamanager::GetAppListResponsePubSubType>();
    CreateDdsForTopic<otamanager::GetAppListResponse>(kTopicGetAppListResponse,
                      get_app_list_resp_type);
    // Initialize DeleteOtaClientRegistration (Request) — operator-driven
    // removal of a registered client and all its apps.
    auto delete_client_reg_type =
        std::make_shared<otamanager::DeleteOtaClientRegistrationPubSubType>();
    delete_client_registration_listener_ =
        std::make_shared<DeleteClientRegistrationListener>(this);
    CreateDdsForTopic<otamanager::DeleteOtaClientRegistration>(
        kTopicDeleteOtaClientRegistration, delete_client_reg_type,
        delete_client_registration_listener_);
    // Initialize DeleteOtaClientRegistrationResponse (Response)
    auto delete_client_reg_resp_type =
        std::make_shared<otamanager::DeleteOtaClientRegistrationResponsePubSubType>();
    CreateDdsForTopic<otamanager::DeleteOtaClientRegistrationResponse>(
        kTopicDeleteOtaClientRegistrationResponse, delete_client_reg_resp_type);
    // Initialize SetServiceModeRequest (Publisher for lifecycle management)
    auto set_service_mode_type =
        std::make_shared<lifecyclemgr::SetServiceModeRequestPubSubType>();
    CreateDdsForTopic<lifecyclemgr::SetServiceModeRequest>(kTopicSetServiceModeRequest,
                      set_service_mode_type);

    // Initialize SetServiceModeResponse (Subscriber for lifecycle management)
    auto set_service_mode_resp_type =
        std::make_shared<lifecyclemgr::SetServiceModeResponsePubSubType>();
    set_service_mode_response_listener_ = std::make_shared<SetServiceModeResponseListener>(this);
    CreateDdsForTopic<lifecyclemgr::SetServiceModeResponse>(kTopicSetServiceModeResponse,
                      set_service_mode_resp_type,
                      set_service_mode_response_listener_);

    std::cout << "OtamActorService: All DDS topics initialized"
              << std::endl;
  } catch (const std::exception& e) {
    std::string err_msg = "OtamActorService: Initialization failed: " + std::string(e.what());
    std::cerr << err_msg << std::endl;
    if (otam_diagnostic_service_) {
      otam_diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), err_msg);
    }
    throw;
  }
  state_ = ServiceState::INITIALIZED;
}

void OtamActorService::Start() {
  state_ = ServiceState::STARTED;
  std::cout << "OtamActorService: Starting OtamActorService." << std::endl;
}

void OtamActorService::WaitForNotifyThreadsForTest() {
    // Move the threads out first: a thread must never be joined while holding
    // the mutex that PublishSetAppUpdateResponse takes to add new threads.
    std::vector<std::thread> threads;
    {
        std::lock_guard<std::mutex> lk(notify_threads_mutex_);
        threads.swap(notify_threads_);
    }
    for (auto& t : threads) {
        if (t.joinable()) t.join();
    }
}

void OtamActorService::Stop() {
    std::cout << "OtamActorService: Stopping OtamActorService." << std::endl;

    // Signal background notification threads to stop, then join them
    stopping_.store(true);
    {
        std::lock_guard<std::mutex> lk(notify_threads_mutex_);
        for (auto& t : notify_threads_) {
            if (t.joinable()) t.join();
        }
        notify_threads_.clear();
    }

    // Destroy all DDS instances
    for (auto& pair : dds_registry_) {
        if (pair.second) {
            std::cout << "OtamActorService: Destroying DDS for topic: " << pair.first << std::endl;
            pair.second->Destroy();
        }
    }
    state_ = ServiceState::UNINITIALIZED;
}

// CreateDdsForTopic is now a template function defined in the header

// ========== Request Handlers ==========

// LCOV_EXCL_STOP
void OtamActorService::OnAppUpdateSettingsRequested(
    const otamanager::GetAppUpdateSettings& msg) {
  std::cout << "OtamActorService: GetAppUpdateSettings received"
            << " - id: " << msg.id()
            << ", app_name: " << msg.app_name() << std::endl;

  // Check if OtamServerService is available
  if (!otam_server_service_) {
    std::cerr << "OtamActorService: OtamServerService not available" << std::endl;
    PublishAppUpdateSettingsResponse(
        msg.id(),
        msg.app_name(),
        "",
        ReturnValue::FAIL);

    // Publish diagnostic info
    if (otam_diagnostic_service_) {
      otam_diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), "Failed: OtamServerService not available");
    }
    return;
  }

  // Call OtamServerService to get OTA settings
  AppSettingsResult result = otam_server_service_->GetOtaSettings(msg.app_name());

  // Convert ReturnValue to ReturnValue
  ReturnValue ret_code;
  int32_t err_code;
  std::string err_msg;

  switch (result.ret_code) {
    case ReturnValue::SUCCESS:
      ret_code = ReturnValue::SUCCESS;
      err_code = 1;
      err_msg = "Success: GetAppUpdateSettings completed";
      break;
    case ReturnValue::FAIL:
      ret_code = ReturnValue::FAIL;
      err_code = 2;
      err_msg = "Failed: GetAppUpdateSettings failed for " + msg.app_name();
      break;
    default:
      ret_code = ReturnValue::UNKNOWN;
      err_code = 0;
      err_msg = "Unknown: GetAppUpdateSettings returned unknown result";
      break;
  }

  // Publish diagnostic info
  if (otam_diagnostic_service_) {
    otam_diagnostic_service_->PublishOtaMgrInfo(err_code, err_msg);
  }

  // Publish the response with settings from OtamServerService
  PublishAppUpdateSettingsResponse(
      msg.id(),
      msg.app_name(),
      result.app_settings,
      ret_code);
}

void OtamActorService::OnSetOtaServerConfigReceived(
    const otamanager::SetOtaServerConfig& msg) {
  // Never log the token — this line is the audit trail, not a secret dump.
  std::cout << "OtamActorService: SetOtaServerConfig received - id: "
            << msg.id() << ", url: "
            << (msg.url().empty() ? "(unchanged)" : msg.url())
            << ", token: " << (msg.token().empty() ? "(unchanged)" : "(set)")
            << std::endl;

  if (!otam_server_service_) {
    std::string err_msg = "Failed: SetOtaServerConfig - server service missing";
    std::cerr << "OtamActorService: " << err_msg << std::endl;
    if (otam_diagnostic_service_) {
      otam_diagnostic_service_->PublishOtaMgrInfo(
          static_cast<int32_t>(OtamError::FAILED), err_msg);
    }
    PublishSetOtaServerConfigResponse(msg.id(), ReturnValue::FAIL);
    return;
  }

  const ReturnValue rc =
      otam_server_service_->SetServerConfig(msg.url(), msg.token());
  PublishSetOtaServerConfigResponse(msg.id(), rc);
}

void OtamActorService::OnSetAppUpdateSettingsReceived(
    const otamanager::SetAppUpdateSettings& msg) {
  std::cout << "OtamActorService: SetAppUpdateSettings received"
            << " - id: " << msg.id()
            << ", app_name: " << msg.app_name()
            << ", settings: " << msg.app_settings() << std::endl;

  // Check if OtamServerService is available
  if (!otam_server_service_) {
    std::cerr << "OtamActorService: OtamServerService not available" << std::endl;
    PublishSetAppUpdateSettingsResponse(
        msg.id(),
        ReturnValue::FAIL);

    // Publish diagnostic info
    if (otam_diagnostic_service_) {
      otam_diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), "Failed: OtamServerService not available");
    }
    return;
  }

  // Call OtamServerService to set OTA settings
  ReturnValue result = otam_server_service_->SetOtaSettings(
      msg.app_name(), msg.app_settings());

  // Convert ReturnValue to ReturnValue
  ReturnValue ret_code;
  int32_t err_code;
  std::string err_msg;

  switch (result) {
    case ReturnValue::SUCCESS:
      ret_code = ReturnValue::SUCCESS;
      err_code = 1;
      err_msg = "Success: SetAppUpdateSettings completed for " + msg.app_name();
      break;
    case ReturnValue::FAIL:
      ret_code = ReturnValue::FAIL;
      err_code = 2;
      err_msg = "Failed: SetAppUpdateSettings failed for " + msg.app_name();
      break;
    default:
      ret_code = ReturnValue::UNKNOWN;
      err_code = 0;
      err_msg = "Unknown: SetAppUpdateSettings returned unknown result";
      break;
  }

  // Publish diagnostic info
  if (otam_diagnostic_service_) {
    otam_diagnostic_service_->PublishOtaMgrInfo(err_code, err_msg);
  }

  // Publish the response with result from OtamServerService
  PublishSetAppUpdateSettingsResponse(msg.id(), ret_code);
}

void OtamActorService::OnAppUpdateStateRequested(
    const otamanager::GetAppUpdateState& msg) {
  std::cout << "OtamActorService: GetAppUpdateState received"
            << " - id: " << msg.id()
            << ", app_name: " << msg.app_name() << std::endl;

  // Check if OtamServerService is available
  if (!otam_server_service_) {
    std::cerr << "OtamActorService: OtamServerService not available" << std::endl;
    PublishAppUpdateStateResponse(
        msg.id(),
        msg.app_name(),
        "",
        ReturnValue::FAIL);

    // Publish diagnostic info
    if (otam_diagnostic_service_) {
      otam_diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), "Failed: OtamServerService not available");
    }
    return;
  }

  // Call OtamServerService to get OTA update status
  AppUpdateStateResult result = otam_server_service_->GetOtaUpdateState(msg.app_name());

  // Parse the app_state_info JSON to extract revision and status
  std::string revision;
  std::string app_state_info;

  if (result.ret_code == ReturnValue::SUCCESS && !result.app_state_info.empty()) {
    app_state_info = result.app_state_info;
  }

  // Convert ReturnValue to ReturnValue
  ReturnValue ret_code;
  int32_t err_code;
  std::string err_msg;

  switch (result.ret_code) {
    case ReturnValue::SUCCESS:
      ret_code = ReturnValue::SUCCESS;
      err_code = 1;
      err_msg = "Success: GetAppUpdateState completed for " + msg.app_name();
      break;
    case ReturnValue::FAIL:
      ret_code = ReturnValue::FAIL;
      err_code = 2;
      err_msg = "Failed: GetAppUpdateState failed for " + msg.app_name();
      break;
    default:
      ret_code = ReturnValue::UNKNOWN;
      err_code = 0;
      err_msg = "Unknown: GetAppUpdateState returned unknown result";
      break;
  }

  // Publish diagnostic info
  if (otam_diagnostic_service_) {
    otam_diagnostic_service_->PublishOtaMgrInfo(err_code, err_msg);
  }

  // Publish the response with status info from OtamServerService
  PublishAppUpdateStateResponse(
      msg.id(),
      msg.app_name(),
      app_state_info,
      ret_code);
}

void OtamActorService::WriteServiceModeRequestInternal(
    int32_t request_id, lifecyclemgr::ServiceMode mode) {
  lifecycle_request_count_.fetch_add(1);

  auto it = dds_registry_.find(kTopicSetServiceModeRequest);
  if (it == dds_registry_.end()) {
    std::string err_msg = std::string("Failed: DDS not found for topic: ") + kTopicSetServiceModeRequest;
    std::cerr << "OtamActorService: " << err_msg << std::endl;
    if (otam_diagnostic_service_) {
      otam_diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), err_msg);
    }
    return;
  }

  auto request = std::make_shared<lifecyclemgr::SetServiceModeRequest>();
  request->mw_type(lifecyclemgr::MwType::ROS2);
  request->service_list(std::vector<std::string>{});
  request->is_group(false);
  request->service_mode(mode);

  try {
    it->second->Write(std::static_pointer_cast<void>(request));
  } catch (const std::exception& e) {
    std::cerr << "OtamActorService: Failed to write SetServiceModeRequest: " << e.what() << std::endl;
    if (otam_diagnostic_service_) {
      otam_diagnostic_service_->PublishOtaMgrInfo(
          static_cast<int32_t>(OtamError::FAILED),
          std::string("Failed to write SetServiceModeRequest: ") + e.what());
    }
  }
}

void OtamActorService::StartLifecycleTimeoutWatcher(int32_t request_id) {
  if (!otam_server_service_) return;
  const int timeout_sec = otam_server_service_->GetLifecycleTimeoutSec();
  if (timeout_sec <= 0) return;

  std::lock_guard<std::mutex> lk(notify_threads_mutex_);
  notify_threads_.emplace_back([this, request_id, timeout_sec]() {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeout_sec);
    while (!stopping_.load() && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      std::lock_guard<std::mutex> l(pending_updates_mutex_);
      auto it = pending_updates_.find(request_id);
      if (it == pending_updates_.end() || !it->second.service_mode_pending) {
        return;  // response already handled; nothing to do
      }
    }
    if (stopping_.load()) return;

    // Timeout fired. Remove pending, notify FAIL, then request NORMAL_MODE restore.
    int32_t msg_id = -1;
    std::string app_name;
    {
      std::lock_guard<std::mutex> l(pending_updates_mutex_);
      auto it = pending_updates_.find(request_id);
      if (it == pending_updates_.end() || !it->second.service_mode_pending) return;
      msg_id = it->second.msg_id;
      app_name = it->second.app_name;
      pending_updates_.erase(it);
    }

    std::cerr << "OtamActorService: Lifecycle Manager response timeout (request_id: "
              << request_id << ")" << std::endl;
    if (otam_diagnostic_service_) {
      otam_diagnostic_service_->PublishOtaMgrInfo(
          static_cast<int32_t>(OtamError::FAILED),
          "Failed: Lifecycle Manager response timeout");
    }
    // PublishSetAppUpdateResponse(FAIL) triggers the F013 NORMAL-mode restore centrally.
    try {
      PublishSetAppUpdateResponse(msg_id, app_name, ReturnValue::FAIL);
    } catch (const std::exception& e) {
      std::cerr << "OtamActorService: Failed to publish timeout FAIL: " << e.what() << std::endl;
    }
  });
}

void OtamActorService::SendSetServiceModeRequest(int32_t request_id) {
  std::cout << "OtamActorService: Sending SetServiceModeRequest (request_id: "
            << request_id << ") to change mode to OTA_MODE" << std::endl;

  WriteServiceModeRequestInternal(request_id, lifecyclemgr::ServiceMode::OTA_MODE);

  if (otam_diagnostic_service_) {
    otam_diagnostic_service_->PublishOtaMgrInfo(
        static_cast<int32_t>(OtamError::SUCCEEDED),
        "Success: SetServiceModeRequest sent to switch to OTA_MODE");
  }

  StartLifecycleTimeoutWatcher(request_id);
}

void OtamActorService::StartVissTimeoutWatcher(int32_t request_id) {
  if (!otam_server_service_) return;
  const int timeout_sec = otam_server_service_->GetVissTimeoutSec();
  if (timeout_sec <= 0) return;

  std::lock_guard<std::mutex> lk(notify_threads_mutex_);
  notify_threads_.emplace_back([this, request_id, timeout_sec]() {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeout_sec);
    while (!stopping_.load() && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      std::lock_guard<std::mutex> l(pending_updates_mutex_);
      auto it = pending_updates_.find(request_id);
      if (it == pending_updates_.end() || it->second.pending_info.empty()) {
        return;  // all info arrived (or request handled); no timeout
      }
    }
    if (stopping_.load()) return;

    int32_t msg_id = -1;
    std::string app_name;
    std::string missing;
    {
      std::lock_guard<std::mutex> l(pending_updates_mutex_);
      auto it = pending_updates_.find(request_id);
      if (it == pending_updates_.end() || it->second.pending_info.empty()) return;
      msg_id = it->second.msg_id;
      app_name = it->second.app_name;
      for (const auto& sig : it->second.pending_info) {
        if (!missing.empty()) missing += ", ";
        missing += sig;
      }
      pending_updates_.erase(it);
    }

    std::cerr << "OtamActorService: VISS response timeout (request_id: " << request_id
              << ", missing: " << missing << ")" << std::endl;
    if (otam_diagnostic_service_) {
      otam_diagnostic_service_->PublishOtaMgrInfo(
          static_cast<int32_t>(OtamError::FAILED),
          "Failed: VISS response timeout (missing: " + missing + ")");
    }
    try {
      PublishSetAppUpdateResponse(msg_id, app_name, ReturnValue::FAIL, false);
    } catch (const std::exception& e) {
      std::cerr << "OtamActorService: Failed to publish VISS timeout FAIL: "
                << e.what() << std::endl;
    }
  });
}

void OtamActorService::OnSetServiceModeResponseReceived(
    const lifecyclemgr::SetServiceModeResponse& msg) {
  std::cout << "OtamActorService: SetServiceModeResponse received - ret_code: "
            << static_cast<int>(msg.ret_code()) << std::endl;

  // Find pending request waiting for SetServiceModeResponse
  // Use unique_lock so we can safely unlock before calling Publish after erase
  std::unique_lock<std::mutex> lock(pending_updates_mutex_);

  int32_t target_key = -1;
  int32_t msg_id = -1;
  std::string app_name;
  bool success = false;

  for (auto& pair : pending_updates_) {
    if (pair.second.service_mode_pending) {
      target_key = pair.first;
      msg_id     = pair.second.msg_id;
      app_name   = pair.second.app_name;
      pair.second.service_mode_pending = false;
      success = (msg.ret_code() == lifecyclemgr::ReturnCode::SUCCESS);
      break;
    }
  }

  if (target_key < 0) return;  // no pending request waiting for this response

  if (success) {
    std::cout << "OtamActorService: SetServiceModeResponse SUCCESS (request_id: "
              << target_key << ")" << std::endl;
    PendingUpdateRequest request_copy = pending_updates_.at(target_key);
    pending_updates_.erase(target_key);
    lock.unlock();

    if (otam_diagnostic_service_) {
      otam_diagnostic_service_->PublishOtaMgrInfo(
          static_cast<int32_t>(OtamError::SUCCEEDED), "Success: Service mode changed to OTA_MODE");
    }

    ProcessPendingUpdate(request_copy);
  } else {
    std::cerr << "OtamActorService: SetServiceModeResponse FAIL (request_id: "
              << target_key << ")" << std::endl;
    pending_updates_.erase(target_key);
    lock.unlock();
    if (otam_diagnostic_service_) {
      otam_diagnostic_service_->PublishOtaMgrInfo(
          static_cast<int32_t>(OtamError::FAILED), "Failed: Service mode change to OTA_MODE failed");
    }
    try {
      PublishSetAppUpdateResponse(msg_id, app_name, ReturnValue::FAIL);
    } catch (const std::exception& e) {
      std::cerr << "OtamActorService: Failed to publish FAIL response: " << e.what() << std::endl;
    }
  }
}

void OtamActorService::OnAppUpdateRequested(
    const otamanager::SetAppUpdate& msg) {
  std::cout << "OtamActorService: SetAppUpdate received"
            << " - id: " << msg.id()
            << ", app_name: " << msg.app_name() << std::endl;

  // Check if OtamServerService is available
  if (!otam_server_service_) {
    std::cerr << "OtamActorService: OtamServerService not available" << std::endl;

    // Publish diagnostic info
    if (otam_diagnostic_service_) {
      otam_diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), "Failed: OtamServerService not available");
    }

    PublishSetAppUpdateResponse(
        msg.id(),
        msg.app_name(),
        ReturnValue::FAIL,
        false);
    return;
  }

  // Check if OtamVehicleService is available (required only when vehicle_info_enabled)
  const bool vehicle_info_enabled =
      otam_server_service_ && otam_server_service_->IsVehicleInfoEnabled();
  if (vehicle_info_enabled && !otam_vehicle_service_) {
    std::cerr << "OtamActorService: OtamVehicleService not available" << std::endl;

    // Publish diagnostic info
    if (otam_diagnostic_service_) {
      otam_diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), "Failed: OtamVehicleService not available");
    }

    PublishSetAppUpdateResponse(
        msg.id(),
        msg.app_name(),
        ReturnValue::FAIL,
        false);
    return;
  }

  const bool lifecycle_enabled = otam_server_service_->IsLifecycleEnabled();

  int32_t request_id;
  {
    std::lock_guard<std::mutex> lock(pending_updates_mutex_);
    request_id = next_request_id_++;
    if (vehicle_info_enabled || lifecycle_enabled) {
      auto res = pending_updates_.emplace(request_id, PendingUpdateRequest(msg.id(), msg.app_name()));
      res.first->second.service_mode_pending = (!vehicle_info_enabled && lifecycle_enabled);
    }
  }

  if (vehicle_info_enabled) {
    // Query VISS vehicle state & SoC BEFORE switching lifecycle into OTA_MODE (SWRS_MMF_ST_004)
    std::cout << "OtamActorService: Created pending request (request_id: "
              << request_id << "), querying vehicle info before OTA_MODE..." << std::endl;
    otam_vehicle_service_->RequestVehicleInfo(request_id, "Vehicle.LowVoltageSystemState");
    otam_vehicle_service_->RequestVehicleInfo(request_id, "Vehicle.Speed");
    otam_vehicle_service_->RequestVehicleInfo(
        request_id, "Vehicle.Powertrain.TractionBattery.StateOfCharge.Current");
    StartVissTimeoutWatcher(request_id);
  } else if (lifecycle_enabled) {
    std::cout << "OtamActorService: Created pending request (request_id: "
              << request_id << "), sending SetServiceModeRequest..." << std::endl;
    SendSetServiceModeRequest(request_id);
  } else {
    PendingUpdateRequest request_copy(msg.id(), msg.app_name());
    std::cout << "OtamActorService: Lifecycle and vehicle info checks disabled (request_id: "
              << request_id << "), proceeding to update" << std::endl;
    ProcessPendingUpdate(request_copy);
  }
}

void OtamActorService::OnVehicleInfoReceived(
    int32_t request_id, const std::string& name, const std::string& value) {
  std::unique_lock<std::mutex> lock(pending_updates_mutex_);

  // Find the pending request
  auto it = pending_updates_.find(request_id);
  if (it == pending_updates_.end()) {
    // No pending request for this ID, ignore
    return;
  }

  PendingUpdateRequest& request = it->second;

  std::cout << "OtamActorService: Vehicle info received for request "
            << request_id << ": " << name << " = " << value << std::endl;

  // Store the received info
  request.vehicle_info[name] = value;
  request.pending_info.erase(name);

  // Check if all required info has been received
  if (request.pending_info.empty()) {
    if (request.service_mode_pending) {
      // Already awaiting SetServiceModeResponse (vehicle_info_enabled=false injection path)
      return;
    }

    std::string err_msg;
    if (!ValidateVehicleConditions(request, err_msg)) {
      const int32_t msg_id = request.msg_id;
      const std::string app_name = request.app_name;
      pending_updates_.erase(it);
      lock.unlock();

      if (otam_diagnostic_service_) {
        otam_diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), err_msg);
      }
      try {
        // Vehicle checks ran before SetServiceMode(OTA_MODE), so do not emit NORMAL restore.
        PublishSetAppUpdateResponse(msg_id, app_name, ReturnValue::FAIL, false);
      } catch (const std::exception& e) {
        std::cerr << "OtamActorService: Failed to publish FAIL response: " << e.what() << std::endl;
      }
      return;
    }

    const bool lifecycle_enabled = otam_server_service_ && otam_server_service_->IsLifecycleEnabled();
    if (lifecycle_enabled) {
      std::cout << "OtamActorService: Vehicle conditions met for request "
                << request_id << ", sending SetServiceModeRequest(OTA_MODE)..." << std::endl;
      request.service_mode_pending = true;
      lock.unlock();
      SendSetServiceModeRequest(request_id);
    } else {
      std::cout << "OtamActorService: All vehicle info collected for request "
                << request_id << ", lifecycle disabled -> processing update..." << std::endl;
      PendingUpdateRequest request_copy = request;
      pending_updates_.erase(it);
      lock.unlock();
      ProcessPendingUpdate(request_copy);
    }
    return;
  } else {
    std::cout << "OtamActorService: Still waiting for vehicle info: ";
    for (const auto& pending : request.pending_info) {
      std::cout << pending << " ";
    }
    std::cout << std::endl;
  }
}

bool OtamActorService::ValidateVehicleConditions(
    const PendingUpdateRequest& request, std::string& err_msg) const {
  const bool vehicle_info_enabled =
      otam_server_service_ && otam_server_service_->IsVehicleInfoEnabled();
  if (!vehicle_info_enabled) {
    return true;
  }

  std::string vehicle_state;
  std::string vehicle_speed;

  auto state_it = request.vehicle_info.find("Vehicle.LowVoltageSystemState");
  if (state_it != request.vehicle_info.end()) {
    vehicle_state = state_it->second;
  }

  auto speed_it = request.vehicle_info.find("Vehicle.Speed");
  if (speed_it != request.vehicle_info.end()) {
    vehicle_speed = speed_it->second;
  }

  std::cout << "OtamActorService: Vehicle state: " << vehicle_state
            << ", Vehicle speed: " << vehicle_speed << std::endl;

  if (vehicle_state == "acc") {
    std::cout << "OtamActorService: Vehicle is in ACC state - OTA update allowed" << std::endl;
  } else if (vehicle_state == "ignition" && vehicle_speed == "0") {
    std::cout << "OtamActorService: Vehicle is in IGNITION state with speed 0 - OTA update allowed" << std::endl;
  } else {
    std::cerr << "OtamActorService: Vehicle condition not met for OTA update"
              << " (state: " << vehicle_state << ", speed: " << vehicle_speed << ")" << std::endl;
    err_msg = "Failed: Vehicle condition not met for OTA update (state: "
              + vehicle_state + ", speed: " + vehicle_speed + ")";
    return false;
  }

  const double threshold = otam_server_service_->GetBatteryThresholdPercent();
  auto soc_it = request.vehicle_info.find("Vehicle.Powertrain.TractionBattery.StateOfCharge.Current");
  const std::string soc_str = (soc_it != request.vehicle_info.end()) ? soc_it->second : "";
  double soc = -1.0;
  try {
    if (!soc_str.empty()) soc = std::stod(soc_str);
  } catch (const std::exception&) {
    soc = -1.0;
  }

  if (!std::isfinite(soc) || soc < threshold) {
    std::cerr << "OtamActorService: Battery SoC below threshold"
              << " (soc: " << soc_str << ", threshold: " << threshold << ")" << std::endl;
    err_msg = "Failed: Battery SoC below threshold (soc: " + soc_str
              + ", threshold: " + std::to_string(threshold) + ")";
    return false;
  }

  return true;
}

void OtamActorService::ProcessPendingUpdate(const PendingUpdateRequest& request) {
  std::cout << "OtamActorService: Processing pending update for app: "
            << request.app_name << std::endl;

  const bool vehicle_info_enabled =
      otam_server_service_ && otam_server_service_->IsVehicleInfoEnabled();

  if (vehicle_info_enabled) {
    std::string err_msg;
    if (!ValidateVehicleConditions(request, err_msg)) {
      if (otam_diagnostic_service_) {
        otam_diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), err_msg);
      }
      try {
        PublishSetAppUpdateResponse(request.msg_id, request.app_name, ReturnValue::FAIL);
      } catch (const std::exception& e) {
        std::cerr << "OtamActorService: Failed to publish FAIL response: " << e.what() << std::endl;
      }
      return;
    }
  } else {
    std::cout << "OtamActorService: Vehicle info check disabled - OTA update allowed without vehicle state check" << std::endl;
  }

  // Call OtamServerService to run OTA update
  ReturnValue result = otam_server_service_->RunOtaUpdate(request.app_name);

  // Convert ReturnValue to ReturnValue
  ReturnValue ret_code;
  int32_t err_code;
  std::string err_msg;

  switch (result) {
    case ReturnValue::SUCCESS:
      ret_code = ReturnValue::SUCCESS;
      err_code = 1;
      err_msg = "Success: OTA update started for " + request.app_name;
      break;
    case ReturnValue::FAIL:
      ret_code = ReturnValue::FAIL;
      err_code = 2;
      err_msg = "Failed: OTA update failed for " + request.app_name;
      break;
    default:
      ret_code = ReturnValue::UNKNOWN;
      err_code = 0;
      err_msg = "Unknown: OTA update returned unknown result for " + request.app_name;
      break;
  }

  // Publish diagnostic info
  if (otam_diagnostic_service_) {
    otam_diagnostic_service_->PublishOtaMgrInfo(err_code, err_msg);
  }

  // Publish the response with result from OtamServerService
  try {
    PublishSetAppUpdateResponse(
        request.msg_id,
        request.app_name,
        ret_code);
  } catch (const std::exception& e) {
    std::cerr << "OtamActorService: Failed to publish update response: " << e.what() << std::endl;
  }
}

// ========== Response Publishers ==========

void OtamActorService::PublishAppUpdateSettingsResponse(
    int32_t id,
    const std::string& app_name,
    const std::string& app_settings,
    ReturnValue code) {
  auto it = dds_registry_.find(kTopicGetAppUpdateSettingsResponse);
  if (it == dds_registry_.end()) {
    std::string err_msg = std::string("Failed: DDS not found for topic: ") + kTopicGetAppUpdateSettingsResponse;
    std::cerr << "OtamActorService: " << err_msg << std::endl;
    if (otam_diagnostic_service_) {
      otam_diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), err_msg);
    }
    return;
  }

  auto response = std::make_shared<otamanager::GetAppUpdateSettingsResponse>();
  response->id(id);
  response->app_name(app_name);
  response->app_settings(app_settings);
  response->ret_code(code);

  it->second->Write(std::static_pointer_cast<void>(response));
  std::cout << "OtamActorService: Published "
            << "GetAppUpdateSettingsResponse - id: " << id
            << std::endl;
}

void OtamActorService::PublishSetOtaServerConfigResponse(
    int32_t id,
    ReturnValue code) {
  auto it = dds_registry_.find(kTopicSetOtaServerConfigResponse);
  if (it == dds_registry_.end()) {
    std::string err_msg = std::string("Failed: DDS not found for topic: ") + kTopicSetOtaServerConfigResponse;
    std::cerr << "OtamActorService: " << err_msg << std::endl;
    if (otam_diagnostic_service_) {
      otam_diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), err_msg);
    }
    return;
  }

  auto response =
      std::make_shared<otamanager::SetOtaServerConfigResponse>();
  response->id(id);
  response->ret_code(code);

  it->second->Write(std::static_pointer_cast<void>(response));
  std::cout << "OtamActorService: Published "
            << "SetOtaServerConfigResponse - id: " << id
            << std::endl;
}

void OtamActorService::PublishSetAppUpdateSettingsResponse(
    int32_t id,
    ReturnValue code) {
  auto it = dds_registry_.find(
      kTopicSetAppUpdateSettingsResponse);
  if (it == dds_registry_.end()) {
    std::string err_msg = std::string("Failed: DDS not found for topic: ") + kTopicSetAppUpdateSettingsResponse;
    std::cerr << "OtamActorService: " << err_msg << std::endl;
    if (otam_diagnostic_service_) {
      otam_diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), err_msg);
    }
    return;
  }

  auto response =
      std::make_shared<otamanager::SetAppUpdateSettingsResponse>();
  response->id(id);
  response->ret_code(code);

  it->second->Write(std::static_pointer_cast<void>(response));
  std::cout << "OtamActorService: Published "
            << "SetAppUpdateSettingsResponse - id: " << id
            << std::endl;
}

void OtamActorService::PublishAppUpdateStateResponse(
    int32_t id,
    const std::string& app_name,
    const std::string& app_state_info,
    ReturnValue code) {
  auto it = dds_registry_.find(kTopicGetAppUpdateStateResponse);
  if (it == dds_registry_.end()) {
    std::string err_msg = std::string("Failed: DDS not found for topic: ") + kTopicGetAppUpdateStateResponse;
    std::cerr << "OtamActorService: " << err_msg << std::endl;
    if (otam_diagnostic_service_) {
      otam_diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), err_msg);
    }
    return;
  }

  auto response = std::make_shared<otamanager::GetAppUpdateStateResponse>();
  response->id(id);
  response->app_name(app_name);
  response->app_state_info(app_state_info);
  response->ret_code(code);

  it->second->Write(std::static_pointer_cast<void>(response));
  std::cout << "OtamActorService: Published "
            << "GetAppUpdateStateResponse - id: " << id
            << std::endl;
}

void OtamActorService::PublishSetAppUpdateResponse(
    int32_t id,
    const std::string& app_name,
    ReturnValue code,
    bool restore_normal_mode) {
  // Notify registered clients on failure first, so clients are informed even if the
  // DDS path is unavailable (e.g., topic not registered, write throws, no subscribers).
  if (code == ReturnValue::FAIL && otam_client_service_) {
    try {
      otam_client_service_->NotifyAppUpdateStatus(app_name, "FAILED");
    } catch (const std::exception& e) {
      std::cerr << "OtamActorService: Failed to notify client of FAILED status: "
                << e.what() << std::endl;
    }
  }

  // F013: Restore Lifecycle to NORMAL on any OTA failure after entering OTA_MODE.
  // Skipped when lifecycle integration is disabled or when vehicle validation failed prior to OTA_MODE.
  if (code == ReturnValue::FAIL && restore_normal_mode && otam_server_service_
      && otam_server_service_->IsLifecycleEnabled()) {
    WriteServiceModeRequestInternal(0, lifecyclemgr::ServiceMode::NORMAL);
  }

  auto it = dds_registry_.find(kTopicSetAppUpdateResponse);
  if (it == dds_registry_.end()) {
    std::string err_msg = std::string("Failed: DDS not found for topic: ") + kTopicSetAppUpdateResponse;
    std::cerr << "OtamActorService: " << err_msg << std::endl;
    if (otam_diagnostic_service_) {
      otam_diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), err_msg);
    }
    return;
  }

  auto response = std::make_shared<otamanager::SetAppUpdateResponse>();
  response->id(id);
  response->app_name(app_name);
  response->ret_code(code);

  it->second->Write(std::static_pointer_cast<void>(response));
  std::cout << "OtamActorService: Published "
            << "SetAppUpdateResponse - id: " << id << std::endl;

  // If the update started successfully, poll status in a background thread and notify clients.
  // Store the thread in notify_threads_ instead of detaching, so Stop() can safely join it.
  if (code == ReturnValue::SUCCESS && otam_client_service_ && otam_server_service_) {
    std::lock_guard<std::mutex> lk(notify_threads_mutex_);
    notify_threads_.emplace_back([this, app_name]() {
      try {
        std::cout << "OtamActorService: Starting background notification thread for "
                  << app_name << std::endl;

        auto start_time = std::chrono::steady_clock::now();
        const auto timeout_duration = notify_timeout_;
        // 바로 직후에는 허브의 Application 에 새 operation 이 아직 없어 operationState 가 "None" 이다
        // (223 실측 2026-12-15: POST 0.2 초 뒤 None → 11 초 뒤 Succeeded). 예전에는 "Running" 만
        // 계속 폴링해 None 을 최종 상태로 한 번 알리고 끝났다 — 클라이언트는 status=None 만 받았다.
        // 그래서 None 도 진행 중으로 보고 끝 상태(Succeeded/Failed/Error 등)까지 기다리며,
        // 같은 상태를 반복해 알리지 않고 바뀔 때만 알린다. None 은 알리지 않는다(의미 없는 값).
        std::string last_notified;

        bool keep_polling = true;
        while (keep_polling && !stopping_.load()) {
          AppUpdateStateResult result = otam_server_service_->GetOtaUpdateState(app_name);

          std::string operation_state = "Unknown";
          if (result.ret_code == ReturnValue::SUCCESS && !result.app_state_info.empty()) {
            try {
              nlohmann::json state_json = nlohmann::json::parse(result.app_state_info);
              if (state_json.contains("operationState")) {
                operation_state = state_json["operationState"].get<std::string>();
              }
            } catch (const nlohmann::json::exception& e) {
              std::string err_msg = "Failed to parse operationState: " + std::string(e.what());
              std::cerr << "OtamActorService: " << err_msg << std::endl;
              if (otam_diagnostic_service_) {
                otam_diagnostic_service_->PublishOtaMgrInfo(
                    static_cast<int32_t>(OtamError::FAILED), err_msg);
              }
            }
          }

          const bool pending = (operation_state == "None" || operation_state == "Running");
          if (operation_state != "None" && operation_state != last_notified) {
            otam_client_service_->NotifyAppUpdateStatus(app_name, operation_state);
            last_notified = operation_state;
            std::cout << "OtamActorService: Notified client for " << app_name
                      << " with state: " << operation_state << std::endl;
          }

          if (pending) {
            auto elapsed = std::chrono::steady_clock::now() - start_time;
            if (elapsed >= timeout_duration) {
              std::cerr << "OtamActorService: Timeout ("
                        << std::chrono::duration_cast<std::chrono::seconds>(timeout_duration).count()
                        << "s) for " << app_name << " state: " << operation_state << std::endl;
              if (last_notified.empty()) {
                // 끝내 한 번도 상태를 못 받았다 — 클라이언트가 기다리지 않게 Unknown 으로 알린다
                otam_client_service_->NotifyAppUpdateStatus(app_name, "Unknown");
              }
              keep_polling = false;
            } else {
              // Sleep in 50ms slices to react to the stopping_ flag promptly
              for (int i = 0; i < 10 && !stopping_.load(); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
              }
            }
          } else {
            keep_polling = false;
            std::cout << "OtamActorService: Background notification completed for "
                      << app_name << " final state: " << operation_state << std::endl;
          }
        }
      } catch (const std::exception& e) {
        std::string err_msg = "Background notification failed: " + std::string(e.what());
        std::cerr << "OtamActorService: " << err_msg << std::endl;
        if (otam_diagnostic_service_) {
          otam_diagnostic_service_->PublishOtaMgrInfo(
              static_cast<int32_t>(OtamError::FAILED), err_msg);
        }
      }
    });
  }
}

// LCOV_EXCL_START — DDS 리스너 콜백(전 리스너 on_data_available): 실 DataReader.
// 유닛 불가 → 통합 레인이 검증. (파일 끝까지 제외)
void OtamActorService::GetAppUpdateSettingsListener::on_data_available(eprosima::fastdds::dds::DataReader* reader) {
    // This callback is invoked by FastDDS when new registration data arrives
    otamanager::GetAppUpdateSettings message;
    eprosima::fastdds::dds::SampleInfo info;

    try {
        // Attempt to read the next available message
        if (reader->take_next_sample(&message, &info) == eprosima::fastdds::dds::RETCODE_OK) {
            if (info.valid_data) {
                // Forward the message to the service for processing
                service_->OnAppUpdateSettingsRequested(message);
            } else {
                std::cout << "GetAppUpdateSettingsListener: Received invalid data sample" << std::endl;
            }
        } else {
            std::cout << "GetAppUpdateSettingsListener: Failed to read message sample" << std::endl;
        }
    }
    catch (const std::exception& e) {
        std::string err_msg = "GetAppUpdateSettingsListener: Exception in data callback: " + std::string(e.what());
        std::cerr << err_msg << std::endl;
        if (service_->otam_diagnostic_service_) {
            service_->otam_diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), err_msg);
        }
    }
}

void OtamActorService::SetOtaServerConfigListener::on_data_available(eprosima::fastdds::dds::DataReader* reader) {
    otamanager::SetOtaServerConfig message;
    eprosima::fastdds::dds::SampleInfo info;

    try {
        if (reader->take_next_sample(&message, &info) == eprosima::fastdds::dds::RETCODE_OK) {
            if (info.valid_data) {
                service_->OnSetOtaServerConfigReceived(message);
            } else {
                std::cout << "SetOtaServerConfigListener: Received invalid data sample" << std::endl;
            }
        } else {
            std::cout << "SetOtaServerConfigListener: Failed to read message sample" << std::endl;
        }
    }
    catch (const std::exception& e) {
        std::string err_msg = "SetOtaServerConfigListener: Exception in data callback: " + std::string(e.what());
        std::cerr << err_msg << std::endl;
        if (service_->otam_diagnostic_service_) {
            service_->otam_diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), err_msg);
        }
    }
}

void OtamActorService::SetAppUpdateSettingsListener::on_data_available(eprosima::fastdds::dds::DataReader* reader) {
    // This callback is invoked by FastDDS when new registration data arrives
    otamanager::SetAppUpdateSettings message;
    eprosima::fastdds::dds::SampleInfo info;

    try {
        // Attempt to read the next available message
        if (reader->take_next_sample(&message, &info) == eprosima::fastdds::dds::RETCODE_OK) {
            if (info.valid_data) {
                // Forward the message to the service for processing
                service_->OnSetAppUpdateSettingsReceived(message);
            } else {
                std::cout << "SetAppUpdateSettingsListener: Received invalid data sample" << std::endl;
            }
        } else {
            std::cout << "SetAppUpdateSettingsListener: Failed to read message sample" << std::endl;
        }
    }
    catch (const std::exception& e) {
        std::string err_msg = "SetAppUpdateSettingsListener: Exception in data callback: " + std::string(e.what());
        std::cerr << err_msg << std::endl;
        if (service_->otam_diagnostic_service_) {
            service_->otam_diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), err_msg);
        }
    }
}

void OtamActorService::GetAppUpdateStateListener::on_data_available(eprosima::fastdds::dds::DataReader* reader) {
    // This callback is invoked by FastDDS when new registration data arrives
    otamanager::GetAppUpdateState message;
    eprosima::fastdds::dds::SampleInfo info;

    try {
        // Attempt to read the next available message
        if (reader->take_next_sample(&message, &info) == eprosima::fastdds::dds::RETCODE_OK) {
            if (info.valid_data) {
                // Forward the message to the service for processing
                service_->OnAppUpdateStateRequested(message);
            } else {
                std::cout << "GetAppUpdateStateListener: Received invalid data sample" << std::endl;
            }
        } else {
            std::cout << "GetAppUpdateStateListener: Failed to read message sample" << std::endl;
        }
    }
    catch (const std::exception& e) {
        std::string err_msg = "GetAppUpdateStateListener: Exception in data callback: " + std::string(e.what());
        std::cerr << err_msg << std::endl;
        if (service_->otam_diagnostic_service_) {
            service_->otam_diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), err_msg);
        }
    }
}

void OtamActorService::SetAppUpdateListener::on_data_available(eprosima::fastdds::dds::DataReader* reader) {
    // This callback is invoked by FastDDS when new registration data arrives
    otamanager::SetAppUpdate message;
    eprosima::fastdds::dds::SampleInfo info;

    try {
        // Attempt to read the next available message
        if (reader->take_next_sample(&message, &info) == eprosima::fastdds::dds::RETCODE_OK) {
            if (info.valid_data) {
                // Forward the message to the service for processing
                service_->OnAppUpdateRequested(message);
            } else {
                std::cout << "SetAppUpdateListener: Received invalid data sample" << std::endl;
            }
        } else {
            std::cout << "SetAppUpdateListener: Failed to read message sample" << std::endl;
        }
    }
    catch (const std::exception& e) {
        std::string err_msg = "SetAppUpdateListener: Exception in data callback: " + std::string(e.what());
        std::cerr << err_msg << std::endl;
        if (service_->otam_diagnostic_service_) {
            service_->otam_diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), err_msg);
        }
    }
}

void OtamActorService::SetServiceModeResponseListener::on_data_available(eprosima::fastdds::dds::DataReader* reader) {
    lifecyclemgr::SetServiceModeResponse message;
    eprosima::fastdds::dds::SampleInfo info;

    try {
        if (reader->take_next_sample(&message, &info) == eprosima::fastdds::dds::RETCODE_OK) {
            if (info.valid_data) {
                service_->OnSetServiceModeResponseReceived(message);
            } else {
                std::cout << "SetServiceModeResponseListener: Received invalid data sample" << std::endl;
            }
        } else {
            std::cout << "SetServiceModeResponseListener: Failed to read message sample" << std::endl;
        }
    }
    catch (const std::exception& e) {
        std::string err_msg = "SetServiceModeResponseListener: Exception in data callback: " + std::string(e.what());
        std::cerr << err_msg << std::endl;
        if (service_->otam_diagnostic_service_) {
            service_->otam_diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), err_msg);
        }
    }
}

void OtamActorService::GetAppListListener::on_data_available(eprosima::fastdds::dds::DataReader* reader) {
    otamanager::GetAppList message;
    eprosima::fastdds::dds::SampleInfo info;

    try {
        if (reader->take_next_sample(&message, &info) == eprosima::fastdds::dds::RETCODE_OK) {
            if (info.valid_data) {
                service_->OnGetAppListRequested(message);
            } else {
                std::cout << "GetAppListListener: Received invalid data sample" << std::endl;
            }
        } else {
            std::cout << "GetAppListListener: Failed to read message sample" << std::endl;
        }
    }
    catch (const std::exception& e) {
        std::string err_msg = "GetAppListListener: Exception in data callback: " + std::string(e.what());
        std::cerr << err_msg << std::endl;
        if (service_->otam_diagnostic_service_) {
            service_->otam_diagnostic_service_->PublishOtaMgrInfo(static_cast<int32_t>(OtamError::FAILED), err_msg);
        }
    }
}

void OtamActorService::OnGetAppListRequested(const otamanager::GetAppList& msg) {
    if (!otam_client_service_) {
        std::cerr << "OtamActorService::OnGetAppListRequested — OtamClientService not connected" << std::endl;
        return;
    }
    auto resp = BuildGetAppListResponse(msg.id(), otam_client_service_->GetClientInfoListSnapshot());
    auto out = std::make_shared<otamanager::GetAppListResponse>(resp);
    auto it_raw = dds_registry_.find(kTopicGetAppListResponse);
    if (it_raw != dds_registry_.end() && it_raw->second) {
        it_raw->second->Write(std::static_pointer_cast<void>(out));
    }
    std::cout << "OtamActorService: GetAppListResponse id=" << resp.id()
              << " apps=" << resp.app_names().size() << std::endl;
}

// Pure aggregator. Static so unit tests don't need a live OtamActorService
// instance (and don't need to touch DDS at all). Logic relocated unchanged
// from OtamClientService::BuildGetAppListResponse, then extended to also
// emit owner_client_names parallel to owner_client_ids.
otamanager::GetAppListResponse OtamActorService::BuildGetAppListResponse(
    int64_t request_id,
    const std::map<int32_t, OtaClientInfo>& clients) {
    // Step 0: build a quick (client_id -> client_name) lookup so we can
    //         emit owner_client_names alongside owner_client_ids.
    std::map<int32_t, std::string> id_to_name;
    for (const auto& [cid, info] : clients) {
        id_to_name[cid] = info.client_name;
    }

    // Step 1: enumerate every (client, app) pair — do NOT dedupe by app
    //         name. An app name is unique only within a single host, where
    //         exactly one client registers it and apps are never shared
    //         between clients. Across heterogeneous hosts (e.g. a ros2 board
    //         and an agl board) the same app name can legitimately exist,
    //         each registered by its own client; collapsing them to one
    //         owner would hide one host's installation entirely. Each client
    //         therefore contributes one entry per app it registered, even if
    //         another client (on another host) registered the same name.
    //
    //         Emitted in ascending client_id order (std::map iteration) then
    //         registration order within a client. The consumer groups by
    //         owner_client_id, so ordering only matters for determinism.
    std::vector<std::string> names;
    std::vector<int32_t>     owners;
    std::vector<std::string> owner_names;
    for (const auto& [cid, info] : clients) {
        const auto nit = id_to_name.find(cid);
        const std::string cname =
            (nit != id_to_name.end()) ? nit->second : std::string{};
        for (const auto& app : info.app_names) {
            names.push_back(app);
            owners.push_back(cid);
            owner_names.push_back(cname);
        }
    }

    otamanager::GetAppListResponse resp;
    // IDL GetAppListResponse.id 는 int32 — int64 request_id 를 명시적으로 좁힌다.
    // (BuildGetAppListResponse 만 int64 파라미터 — 계약 불일치는 issues md 에 후속 기록)
    resp.id(static_cast<int32_t>(request_id));
    resp.app_names(names);
    resp.owner_client_ids(owners);
    resp.owner_client_names(owner_names);
    resp.ret_code(ReturnValue::SUCCESS);
    return resp;
}

void OtamActorService::DeleteClientRegistrationListener::on_data_available(
    eprosima::fastdds::dds::DataReader* reader) {
    otamanager::DeleteOtaClientRegistration message;
    eprosima::fastdds::dds::SampleInfo info;

    try {
        if (reader->take_next_sample(&message, &info) == eprosima::fastdds::dds::RETCODE_OK) {
            if (info.valid_data) {
                service_->OnDeleteClientRegistrationRequested(message);
            } else {
                std::cout << "DeleteClientRegistrationListener: Received invalid data sample" << std::endl;
            }
        } else {
            std::cout << "DeleteClientRegistrationListener: Failed to read message sample" << std::endl;
        }
    } catch (const std::exception& e) {
        std::string err_msg = "DeleteClientRegistrationListener: Exception in data callback: "
                              + std::string(e.what());
        std::cerr << err_msg << std::endl;
        if (service_->otam_diagnostic_service_) {
            service_->otam_diagnostic_service_->PublishOtaMgrInfo(
                static_cast<int32_t>(OtamError::FAILED), err_msg);
        }
    }
}
// LCOV_EXCL_STOP

void OtamActorService::OnDeleteClientRegistrationRequested(
    const otamanager::DeleteOtaClientRegistration& msg) {
    const int32_t client_id = static_cast<int32_t>(msg.client_id());
    ReturnValue ret = ReturnValue::FAIL;
    if (otam_client_service_) {
        ret = otam_client_service_->DeleteClientById(client_id);
    } else {
        std::cerr << "OtamActorService::OnDeleteClientRegistrationRequested — "
                     "OtamClientService not connected" << std::endl;
    }

    otamanager::DeleteOtaClientRegistrationResponse resp;
    resp.id(msg.id());
    resp.client_id(client_id);
    resp.ret_code(ret);
    auto out = std::make_shared<otamanager::DeleteOtaClientRegistrationResponse>(resp);
    auto it = dds_registry_.find(kTopicDeleteOtaClientRegistrationResponse);
    if (it != dds_registry_.end() && it->second) {
        it->second->Write(std::static_pointer_cast<void>(out));
    }
    std::cout << "OtamActorService: DeleteOtaClientRegistrationResponse id="
              << resp.id() << " client_id=" << client_id
              << " ret=" << static_cast<int>(ret) << std::endl;
}
