
#ifndef LIFECYCLE_UPDATE_SERVICE_LIST_MESSAGE_ENDPOINT_HPP_
#define LIFECYCLE_UPDATE_SERVICE_LIST_MESSAGE_ENDPOINT_HPP_

#include <string>
#include <set>
#include <memory>
#include <functional>

#include "transmitter/DDSMessageEndPoint.hpp"

#include "lifecycle/UpdateServiceListRequestPubSubTypes.hpp"

namespace lifecycle_manager {

using namespace lifecyclemgr;

class UpdateServiceListEndPoint : public DDSMessageEndPoint {
  public:
    // owner: 보낸 participant 의 GUID prefix(hex). ServiceRegistry 가 adsw_manager 별 그룹을
    // 구분하는 데 쓴다.
    using Callback = std::function<void(UpdateServiceListRequest*, const std::string& owner)>;

    UpdateServiceListEndPoint(MessageType msgtype, std::string topic, Callback cb = nullptr);
    ~UpdateServiceListEndPoint() override;

    void OnDataAvailable() override;

    void OnDataPublished(bool ret) override;

    // writer 가 매칭되거나 사라지면(adsw_manager 기동·종료·재시작) 그 participant 를 레지스트리에
    // 알린다. ros2 adsw 는 서비스가 0개면 목록을 보내지 않아서 매칭 이벤트가 유일한 신호다.
    void on_subscription_matched(
            eprosima::fastdds::dds::DataReader* reader,
            const eprosima::fastdds::dds::SubscriptionMatchedStatus& info) override;

    // InstanceHandle 앞 12바이트(participant GUID prefix)를 hex 문자열로.
    static std::string OwnerKey(const eprosima::fastdds::dds::InstanceHandle_t& handle);

  private:
    UpdateServiceListRequest data_;
    Callback on_data_cb_;

};

} // namespace lifecycle_manager

#endif // LIFECYCLE_UPDATE_SERVICE_LIST_MESSAGE_ENDPOINT_HPP_
