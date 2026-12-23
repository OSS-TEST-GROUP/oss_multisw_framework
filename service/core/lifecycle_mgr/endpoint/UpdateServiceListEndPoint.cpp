#include "UpdateServiceListEndPoint.hpp"

#include <utility>

#include "lifecycle/UpdateServiceListRequest.hpp"
#include "logger/Log.hpp"
#include "manager/LifecycleFactory.hpp"
#include "service/ServiceRegistry.hpp"

namespace lifecycle_manager {

UpdateServiceListEndPoint::UpdateServiceListEndPoint(MessageType msgtype, std::string topic, Callback cb)
    : DDSMessageEndPoint(std::move(topic)), on_data_cb_(std::move(cb)) {

    if (msgtype == MessageType::UPDATE_SERVICE_LIST_REQUEST){
        SetTypeSupport(std::make_shared<TypeSupport>(new UpdateServiceListRequestPubSubType()));
    }else if (msgtype == MessageType::UPDATE_SERVICE_LIST_RESPONSE){
        SetTypeSupport(std::make_shared<TypeSupport>(new UpdateServiceListResponsePubSubType()));
    }
}

UpdateServiceListEndPoint::~UpdateServiceListEndPoint() {

}


void UpdateServiceListEndPoint::OnDataAvailable(){
    LOG_DEBUG("Message Delivery for " << GetTopic() );

    if (Read<UpdateServiceListRequest>(data_)) {

        UpdateServiceListRequest* message = reinterpret_cast<UpdateServiceListRequest*>(&data_);

        // UpdateServiceListRequest is the trust anchor for our phantom guard:
        // adsw_manager is the only legitimate writer of this topic in the
        // deployment, so the publisher prefix learned here is the prefix we
        // expect on Start/Stop responses too (different writers in the same
        // participant share the prefix). See LifecycleFactory commentary.
        LifecycleFactory::GetInstance()
            ->SetKnownAdswPublisher(LastPublicationHandle());

        if (on_data_cb_) {
            on_data_cb_(message, OwnerKey(LastPublicationHandle()));
        }
    }
}

void UpdateServiceListEndPoint::on_subscription_matched(
        eprosima::fastdds::dds::DataReader* reader,
        const eprosima::fastdds::dds::SubscriptionMatchedStatus& info) {
    DDSMessageEndPoint::on_subscription_matched(reader, info);

    if (info.current_count_change != 1 && info.current_count_change != -1) {
        return;
    }
    auto registry = LifecycleFactory::GetInstance()->GetRegistry();
    if (!registry) {
        return;
    }
    const std::string owner = OwnerKey(info.last_publication_handle);
    if (info.current_count_change == 1) {
        registry->OwnerAppeared(owner);
    } else {
        registry->MarkOwnerGone(owner);
    }
}

std::string UpdateServiceListEndPoint::OwnerKey(
        const eprosima::fastdds::dds::InstanceHandle_t& handle) {
    // LifecycleFactory 의 phantom guard 와 같은 기준 — 앞 12바이트가 participant GUID prefix.
    static const char* kHex = "0123456789abcdef";
    const uint8_t* raw = reinterpret_cast<const uint8_t*>(&handle);
    std::string out;
    out.reserve(24);
    for (std::size_t i = 0; i < 12; ++i) {
        out.push_back(kHex[raw[i] >> 4]);
        out.push_back(kHex[raw[i] & 0x0f]);
    }
    return out;
}

void UpdateServiceListEndPoint::OnDataPublished(bool ret){

    LOG_DEBUG("Message Published for " << GetTopic() << ", " << ((ret == true) ? "Success" : "Fail"));
}



} // namespace lifecycle_manager
