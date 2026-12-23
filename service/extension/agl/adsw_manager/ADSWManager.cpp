#include "ADSWManager.hpp"
#include "logger/Log.hpp"

#include <fastdds/dds/domain/DomainParticipantFactory.hpp>

using namespace eprosima::fastdds::dds;
using namespace lifecyclemgr;

namespace adsw_manager::agl {

    ADSWManager::ADSWManager(DomainParticipant* participant,
        std::shared_ptr<ServiceRegistry> registry,
        std::shared_ptr<AppController> app_controller,
        std::shared_ptr<ServiceController> service_controller,
        std::shared_ptr<DDSManager> dds_manager,
        std::shared_ptr<MessageTransmitter> transmitter,
        std::shared_ptr<ServiceMonitor> monitor
    )
        : participant_(participant),
          service_registry_(registry),
          app_controller_(app_controller),
          service_controller_(service_controller),
          dds_manager_(dds_manager),
          message_transmitter_(transmitter),
          service_monitor_(monitor) {}

    bool ADSWManager::Initialize(const std::string& config_path) {

        state_ = AdswState::ADSW_INIT;

        if (!participant_) {
            LOG_ERROR("[ADSWManager] DomainParticipant is null");
            return false;
        }

        if (!service_registry_ || !app_controller_ || !service_controller_ ||
            !dds_manager_ || !message_transmitter_ || !service_monitor_) {
            LOG_ERROR("[ADSWManager] dependencies are not set");
            return false;
        }

        if (!service_registry_->Initialize(config_path)) {
            return false;
        }

        app_controller_->SetServiceRegistry(service_registry_.get());

        if (!service_controller_->Initialize()) {
            return false;
        }

        if (!message_transmitter_->Initialize(participant_)) {
            return false;
        }

        message_transmitter_->SetOnUpdateListConfirm([this]() {
            ConfirmUpdateServiceList();
        });

        if (!service_monitor_->Initialize(participant_, service_registry_, message_transmitter_, app_controller_.get())) {
            return false;
        }

        LOG_INFO("[ADSWManager] Initialized. State -> ADSW_INIT");
        return true;
    }

    bool ADSWManager::StartService() {

        if (!StartDockerBackedServices()) {
            return false;
        }

        message_transmitter_->PublishAppList();
        service_monitor_->StartMonitoring();

        state_ = AdswState::ADSW_STARTED;
        last_publish_time_ = std::chrono::steady_clock::now();

        LOG_INFO("[ADSWManager] Service started. State -> ADSW_STARTED");
        return true;
    }

    bool ADSWManager::StartDockerBackedServices() {
        for (const auto& app : service_registry_->GetAppList()) {
            const auto app_name = app.name();
            if (!app_controller_->CanControlApp(app_name)) {
                continue;
            }
            app_controller_->PublishWorkloadMode(app_name);
            if (app_controller_->IsK3sPreferred(app_name)) {
                // 부팅 직후에 docker 로 띄우면 곧 뜰 k3s Pod 와 경합한다. 모니터가 claim 을
                // grace 만큼 기다린 뒤에만 대체 기동한다 (AppController::ReconcileK3sPreferred).
                LOG_INFO("[ADSWManager] " << app_name << " prefers k3s — docker only as fallback");
                continue;
            }

            LOG_INFO("[ADSWManager] Starting Docker-backed service: " << app_name);
            if (!service_controller_->StartService(app_name)) {
                LOG_ERROR("[ADSWManager] Failed to start Docker-backed service: " << app_name);
                return false;
            }
        }

        return true;
    }

    bool ADSWManager::StopService() {

        service_monitor_->StopMonitoring();
        state_ = AdswState::ADSW_TERMINATE;

        LOG_INFO("[ADSWManager] Service stopped. State -> ADSW_TERMINATE");
        return true;
    }

    void ADSWManager::ConfirmUpdateServiceList() {
        if (state_ == AdswState::ADSW_STARTED) {
            state_ = AdswState::ADSW_RUNNING;
            last_publish_time_ = std::chrono::steady_clock::now();
            LOG_INFO("[ADSWManager] UpdateServiceList confirmed. State -> ADSW_RUNNING");
        }
    }

    void ADSWManager::Process() {
        using namespace std::chrono;

        auto now = steady_clock::now();

        if (state_ == AdswState::ADSW_STARTED) {
            if (now - last_publish_time_ >= seconds(3)) {
                LOG_DEBUG("[ADSWManager] Retrying PublishAppList (ADSW_STARTED)");
                message_transmitter_->PublishAppList();
                last_publish_time_ = now;
            }
        } else if (state_ == AdswState::ADSW_RUNNING) {
            if (now - last_publish_time_ >= seconds(10)) {
                LOG_DEBUG("[ADSWManager] Resyncing PublishAppList (ADSW_RUNNING)");
                message_transmitter_->PublishAppList();
                last_publish_time_ = now;
            }
        }
    }

} // namespace adsw_manager::agl
