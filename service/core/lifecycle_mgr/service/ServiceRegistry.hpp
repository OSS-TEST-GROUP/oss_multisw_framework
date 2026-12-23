#ifndef LIFECYCLE_SERVICE_REGISTRY_HPP_
#define LIFECYCLE_SERVICE_REGISTRY_HPP_

#include <string>
#include <map>
#include <memory>
#include <vector>
#include <mutex>
#include <set>

#include "Container.hpp"
#include "Service.hpp"

#include "lifecycle/UpdateServiceListRequest.hpp"

namespace lifecycle_manager {

using namespace lifecyclemgr;

class ServiceRegistry {
  public:
    ServiceRegistry();
    virtual ~ServiceRegistry() = default;
    bool UpdateServiceList(UpdateServiceListRequest* update);
    // owner: 보낸 adsw_manager 의 DDS participant 식별자(빈 문자열 = 모름).
    // 같은 owner 가 보낸 목록은 그 owner 의 그룹을 통째로 대체한다 — 빈 목록이면 그룹을 비운다.
    // 처음 보는 owner 가 등록하면, 연결이 끊긴(MarkOwnerGone) owner 의 그룹을 정리한다
    // (adsw_manager 재시작은 새 participant 로 돌아오므로).
    bool UpdateServiceListFrom(UpdateServiceListRequest* update, const std::string& owner);
    // owner 의 writer 가 매칭됐다(새 adsw_manager participant). 처음 보는 owner 면 끊긴 owner 의
    // 그룹을 정리한다.
    void OwnerAppeared(const std::string& owner);
    // owner 의 writer 가 사라졌음을 기록한다. 대체자가 없으면 그룹을 바로 지우지 않는다 —
    // adsw 가 죽은 동안의 "not alive" 진단은 사실이므로. 이미 대체자가 나타나 있으면 정리한다.
    void MarkOwnerGone(const std::string& owner);

    void AddGroup(const std::string& name);
    void RemoveGroup(const std::string& name);
    bool IsGroup(std::string name);

    bool AddService(const std::shared_ptr<Service>& service, std::string group);
    void RemoveService(const std::string& name);
    // group 에서 keep 에 없는 서비스를 등록 해제하고 그 이름들을 돌려준다.
    // 그룹이 비면 그룹도 지운다.
    std::vector<std::string> PruneGroup(const std::string& group,
                                        const std::set<std::string>& keep);

    std::shared_ptr<Service> GetService(const std::string& name);
    std::vector<std::shared_ptr<Service>> GetServicesByGroup(const std::string& group);
    std::vector<std::string> GetServicesNameByGroup(const std::string& group);
    std::string GetGroupNameByService(const std::shared_ptr<Service>& service);
    std::vector<std::string> GetGroupList();

    uint64_t GetServiceNum();
    uint64_t GetServiceNumInGroup(const std::string& group);
    uint64_t GetGroupNum();

    // ── F013: Container registry surface ────────────────────────────────
    // Populated by UpdateServiceListRequest.container_list (adsw_manager
    // now also publishes its known containers) and refreshed by
    // NotifyContainerState arrivals.
    std::shared_ptr<Container> GetContainer(const std::string& name);
    std::vector<std::shared_ptr<Container>> GetAllContainers();
    void UpsertContainer(const std::shared_ptr<Container>& c);
    // Returns true if the stored state actually changed (or the container was
    // seen for the first time), so callers can publish an aggregated report
    // on-change only — mirror of the service publish-on-change path.
    bool UpdateContainerState(const std::string& name,
                              ContainerState state,
                              int32_t exit_code);
    // Returns the names of services known to live in the given container.
    // Uses Service::GetContainerName() set during UpdateServiceList.
    std::vector<std::string> GetServicesInContainer(const std::string& name);

  private:
    bool hasGroup(const std::string& name);
    std::shared_ptr<std::vector<std::string>> getGroup(const std::string& name);

    bool vectorAdd(std::vector<std::string>& vec, const std::string& item);
    bool vectorRemove(std::vector<std::string>& vec, const std::string& item);
    bool vectorHas(std::vector<std::string> vec, const std::string& item);

    bool hasService(const std::string& name);
    std::shared_ptr<Service> getService(const std::string& name);
    std::string newGroup();
    std::string groupOfOwner(const std::string& owner);
    void pruneGoneOwners();

  private:
    std::map<std::string, std::shared_ptr<Service>> services_;
    std::map<std::string, std::shared_ptr<std::vector<std::string>>> groups_;
    // F013: container metadata keyed by container_name. Distinct from
    // groups_ — groups_ remains a registration-unit abstraction, containers_
    // is the per-container metadata + last-known state.
    std::map<std::string, std::shared_ptr<Container>> containers_;
    // 그룹 → 그 그룹을 등록한 adsw_manager participant. 빈 목록이 왔을 때 어느 그룹을
    // 비울지 이것으로 찾는다.
    std::map<std::string, std::string> group_owner_;
    std::map<std::string, uint64_t> appear_seq_;   // owner → 처음 나타난 순서
    uint64_t owner_seq_ = 0;
    std::set<std::string> alive_owners_;           // writer 가 매칭돼 있는 owner
    std::set<std::string> gone_owners_;            // 그룹을 남긴 채 끊긴 owner
    std::mutex lock_mutex_;

    UpdateServiceListResponse   udpate_response_;

};

} // namespace lifecycle_manager

#endif // LIFECYCLE_SERVICE_REGISTRY_HPP_

