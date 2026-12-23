#include "DiagnosticManager.hpp"

#include "logger/Log.hpp"

namespace diagnostic_manager {

DiagnosticManager::DiagnosticManager() {}
DiagnosticManager::DiagnosticManager(
    std::shared_ptr<ServiceExecutor> service_executor,
    std::shared_ptr<MessageTransmitter> message_transmitter,
    std::shared_ptr<DiagInfoRegistry> diag_info_registry,
    std::shared_ptr<DiagnosticAnalyzer> diagnostic_analyzer,
    std::shared_ptr<DiagnosticPublisher> diagnostic_publisher)
    : service_executor_(service_executor),
      message_transmitter_(message_transmitter),
      diag_info_registry_(diag_info_registry),
      diagnostic_analyzer_(diagnostic_analyzer),
      diagnostic_publisher_(diagnostic_publisher) {}

DiagnosticManager::~DiagnosticManager() {
    Stop();
}

bool DiagnosticManager::Initialize() {
    if (!service_executor_) {
        service_executor_ = std::make_shared<ServiceExecutor>();
    }
    if (!service_executor_->Initialize()) {
        LOG_ERROR("Failed to initialize the ServiceExecutor.");
        return false;
    }

    if (!message_transmitter_) {
        message_transmitter_ = std::make_shared<MessageTransmitter>(service_executor_);
    }
    if (!message_transmitter_->Initialize()) {
        LOG_ERROR("Failed to initialize the MessageTransmitter.");
        return false;
    }

    if (!diag_info_registry_) {
        diag_info_registry_ = std::make_shared<DiagInfoRegistry>();
    }

    if (!diagnostic_analyzer_) {
        diagnostic_analyzer_ = std::make_shared<DiagnosticAnalyzer>(service_executor_, message_transmitter_, diag_info_registry_);
    }
    if (!diagnostic_analyzer_->Initialize()) {
        LOG_ERROR("Failed to initialize the DiagnosticAnalyzer.");
    }

    if (!diagnostic_publisher_) {
        diagnostic_publisher_ = std::make_shared<DiagnosticPublisher>(service_executor_, message_transmitter_, diag_info_registry_);
    }
    if (!diagnostic_publisher_->Initialize()) {
        LOG_ERROR("Failed to initialize the DiagnosticPublisher.");
    }

    return true;
}

bool DiagnosticManager::Start() {
    if (!service_executor_ || !service_executor_->Start()) {
        LOG_ERROR("Failed to start the ServiceExecutor.");
        return false;
    }
    return true;
}
void DiagnosticManager::Stop() {
    if (service_executor_) {
        service_executor_->Stop();
    }
}

} // namespace diagnostic_manager
