#include <algorithm>
#include <iostream>
#include <set>
#include <utility>

#include "ServiceRegistry.hpp"
#include "logger/Log.hpp"
#include "include/TypeConvert.hpp"
#include "manager/LifecycleFactory.hpp"
#include "state/StateManager.hpp"
#include "transmitter/DDSTransmitter.hpp"

namespace lifecycle_manager {

ServiceRegistry::ServiceRegistry() {}

bool ServiceRegistry::UpdateServiceList(UpdateServiceListRequest* update){
    return UpdateServiceListFrom(update, "");
}

bool ServiceRegistry::UpdateServiceListFrom(UpdateServiceListRequest* update,
                                            const std::string& owner){

    // 보통은 writer 가 매칭될 때(OwnerAppeared) 이미 알려져 있다. 매칭 이벤트보다 데이터가
    // 먼저 오거나 매칭 경로가 없는 호출(테스트 등)도 같은 규칙을 타게 한다.
    OwnerAppeared(owner);

    std::vector<lifecyclemgr::Service> *slist = &update->service_list();
    std::set<std::shared_ptr<Service>> service_set;

    // F013: refresh container registry first so the Service↔container link
    // can be validated against known metadata when we walk the service list.
    {
        std::vector<lifecyclemgr::Container>& clist = update->container_list();
        for (auto& c : clist) {
            const std::string name = c.name();
            if (name.empty()) {
                continue;
            }
            auto existing = GetContainer(name);
            if (existing) {
                existing->SetImage(c.image());
                existing->SetDeployFile(c.deploy_file());
                existing->SetNamespace(c.container_namespace());
                existing->SetType(TypeConvert::ToContainerType(c.type()));
            } else {
                auto fresh = std::make_shared<Container>(
                    name,
                    c.image(),
                    c.deploy_file(),
                    c.container_namespace(),
                    TypeConvert::ToContainerType(c.type()));
                UpsertContainer(fresh);
            }
            LOG_DEBUG("ServiceRegistry: container registered " << name);
        }
    }

    // Reuse the existing group if any service in the list is already registered.
    // Allocating a new group on every call would cause unbounded group growth
    // and StateMonitor would send redundant GetServiceState requests for empty
    // groups (DESIGN-1 fix).
    std::string group;
    for (auto svc = slist->begin(); svc != slist->end(); ++svc) {
        std::shared_ptr<Service> existing = GetService(svc->name());
        if (existing) {
            group = GetGroupNameByService(existing);
            if (!group.empty()) {
                break;
            }
        }
    }
    // 이름이 겹치는 그룹이 없으면 같은 participant 가 전에 등록한 그룹을 쓴다. 빈 목록은 이
    // 경로로만 그룹을 찾을 수 있다 (223 보드: autoware-* 목록이 빈 목록으로 바뀐 사례).
    if (group.empty() && !owner.empty()) {
        group = groupOfOwner(owner);
    }
    // 빈 목록으로 새 그룹을 만들지 않는다 — 예전에는 빈 목록마다 빈 그룹이 늘었다.
    if (group.empty() && !slist->empty()) {
        group = newGroup();
        AddGroup(group);
    }
    if (!group.empty() && !owner.empty()) {
        std::lock_guard<std::mutex> lock_guard(lock_mutex_);
        group_owner_[group] = owner;
    }

    for( auto svc = slist->begin(); svc != slist->end(); ++svc ){
        std::shared_ptr<Service> service = GetService(svc->name());

        if (service != nullptr){
            // Update mutable properties — recovery policy, type, and enabled flag may
            // change when adsw_manager restarts with a new saved-service-list.yaml.
            service->SetServiceType(TypeConvert::ToServiceType(svc->service_type()));
            service->SetRecoveryPolicy(TypeConvert::ToRecoveryPolicy(svc->recovery_policy()));
            service->SetEnabled(svc->is_enabled());
            // F013: container reassignment is allowed on re-registration.
            service->SetContainerName(svc->container_name());
            LOG_DEBUG("ServiceRegistry: updated service " << svc->name());
        }else{
            // create new service
            service = std::make_shared<Service>(svc->name(),
                                                TypeConvert::ToServiceType(svc->service_type()),
                                                TypeConvert::ToRecoveryPolicy(svc->recovery_policy()),
                                                svc->is_enabled(),
                                                TypeConvert::ToMwType(svc->mw_type()));
            // F013: stamp container linkage from the wire.
            service->SetContainerName(svc->container_name());
            // New Service Add to Registry
            AddService(service, group);
        }
        service_set.insert(service);
        service->Print();
    }

    // adsw_manager(ros2·agl) 는 매번 자기 서비스 전체 목록을 보낸다. 같은 그룹에 남아 있는데
    // 이번 목록에 없는 서비스는 adsw 가 더는 모르는 것이다. 지우지 않으면 lifecycle_mgr 이
    // GetServiceState 로 계속 묻고(adsw: "Service not found"), 응답이 없으니 RUNNING 이 아닌
    // 채로 total 에만 잡혀 "At least one service is not alive" 경고가 영구히 난다.
    // 그룹을 찾았다면(이름 겹침 또는 같은 participant) 빈 목록이어도 그 그룹을 목록대로 맞춘다.
    // owner 를 모르는 빈 목록은 group 이 비어 있어 여기 오지 않는다.
    if (!group.empty()) {
        std::set<std::string> incoming;
        for (const auto& svc : *slist) {
            incoming.insert(svc.name());
        }
        for (const auto& name : PruneGroup(group, incoming)) {
            LOG_INFO("ServiceRegistry: removed service no longer reported by adsw_manager: " << name);
        }
    }

    std::shared_ptr<DDSTransmitter> transmitter = LifecycleFactory::GetInstance()->GetTransmitter();

    bool retval = transmitter->SendMessage(MessageType::UPDATE_SERVICE_LIST_RESPONSE, 
                                    reinterpret_cast<void*>(&udpate_response_));

    if (!service_set.empty()) {
        std::shared_ptr<StateManager> manager = LifecycleFactory::GetInstance()->GetStateMgr();
        if (manager != nullptr){
            manager->ProcessServiceHandling(service_set);
        }
    }
    return retval;       
}

void ServiceRegistry::AddGroup(const std::string& name) {
    std::lock_guard<std::mutex> lock_guard(lock_mutex_);

    if (hasGroup(name)){
        // already had group name
    }

    groups_[name] = std::make_shared<std::vector<std::string>>();
}

void ServiceRegistry::RemoveGroup(const std::string& name) {
    std::lock_guard<std::mutex> lock_guard(lock_mutex_);
 
    auto it = groups_.find(name);

    if (it != groups_.end()){
        groups_.erase(it);
    }
}

bool ServiceRegistry::IsGroup(std::string name){
    return hasGroup(std::move(name));
}

bool ServiceRegistry::AddService(const std::shared_ptr<Service>& service, std::string group) {
    std::lock_guard<std::mutex> lock_guard(lock_mutex_);

    if (hasService(service->GetName())){
        // sevice alreay exist
    }    

    services_[service->GetName()] = service;

    std::shared_ptr<std::vector<std::string>> group_ptr = getGroup(std::move(group));

    if (group_ptr != nullptr){
        vectorAdd(*group_ptr, service->GetName());
    }

    return true;
}

void ServiceRegistry::RemoveService(const std::string& name) {
    std::lock_guard<std::mutex> lock_guard(lock_mutex_);

    auto it = services_.find(name);

    if (it != services_.end()){
        services_.erase(it);
    }

    for (auto& group : groups_) {
        vectorRemove(*group.second, name);
    }
}

std::vector<std::string> ServiceRegistry::PruneGroup(const std::string& group,
                                                     const std::set<std::string>& keep) {
    std::lock_guard<std::mutex> lock_guard(lock_mutex_);

    std::vector<std::string> removed;
    std::shared_ptr<std::vector<std::string>> group_ptr = getGroup(group);
    if (group_ptr == nullptr) {
        return removed;
    }

    for (const auto& name : *group_ptr) {
        if (keep.find(name) == keep.end()) {
            removed.push_back(name);
        }
    }
    for (const auto& name : removed) {
        vectorRemove(*group_ptr, name);
        services_.erase(name);
    }
    // 빈 그룹은 StateMonitor::RequestGetState 가 front() 로 읽으므로 남기지 않는다.
    if (group_ptr->empty()) {
        groups_.erase(group);
        auto owner_it = group_owner_.find(group);
        if (owner_it != group_owner_.end()) {
            gone_owners_.erase(owner_it->second);
            group_owner_.erase(owner_it);
        }
    }
    return removed;
}

void ServiceRegistry::OwnerAppeared(const std::string& owner) {
    if (owner.empty()) {
        return;
    }
    bool is_new_owner = false;
    {
        std::lock_guard<std::mutex> lock_guard(lock_mutex_);
        is_new_owner = appear_seq_.emplace(owner, ++owner_seq_).second;
        alive_owners_.insert(owner);
    }
    // 새 participant = 새로 뜬(또는 재시작한) adsw_manager. 끊긴 옛 participant 의 그룹은
    // 이제 아무도 책임지지 않는다. ros2 adsw 는 서비스가 0개면 목록을 아예 보내지 않으므로
    // (HasRecoveryChanged 가 false) 목록 수신이 아니라 writer 매칭으로 판단해야 한다.
    if (is_new_owner) {
        pruneGoneOwners();
    }
}

void ServiceRegistry::MarkOwnerGone(const std::string& owner) {
    if (owner.empty()) {
        return;
    }
    bool has_replacement = false;
    {
        std::lock_guard<std::mutex> lock_guard(lock_mutex_);
        alive_owners_.erase(owner);

        bool owns_group = false;
        for (const auto& kv : group_owner_) {
            if (kv.second == owner) {
                owns_group = true;
                break;
            }
        }
        if (!owns_group) {
            return;
        }
        gone_owners_.insert(owner);

        // 재시작한 adsw 의 새 writer 가 옛 writer 의 lease 만료보다 먼저 매칭될 수 있다.
        // 이 owner 보다 나중에 나타났고 아직 그룹이 없는 살아 있는 owner 가 있으면 그것이
        // 대체자다. 그룹이 있는 owner(예: 다른 보드의 agl adsw)는 대체자로 보지 않는다.
        std::set<std::string> owners_with_group;
        for (const auto& kv : group_owner_) {
            owners_with_group.insert(kv.second);
        }
        const auto gone_seq_it = appear_seq_.find(owner);
        const uint64_t gone_seq = (gone_seq_it != appear_seq_.end()) ? gone_seq_it->second : 0;
        for (const auto& alive : alive_owners_) {
            auto seq_it = appear_seq_.find(alive);
            if (seq_it != appear_seq_.end() && seq_it->second > gone_seq &&
                owners_with_group.count(alive) == 0) {
                has_replacement = true;
                break;
            }
        }
    }
    if (has_replacement) {
        pruneGoneOwners();
    }
}

std::string ServiceRegistry::groupOfOwner(const std::string& owner) {
    std::lock_guard<std::mutex> lock_guard(lock_mutex_);
    for (const auto& kv : group_owner_) {
        if (kv.second == owner) {
            return kv.first;
        }
    }
    return "";
}

void ServiceRegistry::pruneGoneOwners() {
    std::vector<std::string> stale_groups;
    {
        std::lock_guard<std::mutex> lock_guard(lock_mutex_);
        for (const auto& kv : group_owner_) {
            if (gone_owners_.count(kv.second) != 0) {
                stale_groups.push_back(kv.first);
            }
        }
    }
    for (const auto& group : stale_groups) {
        for (const auto& name : PruneGroup(group, {})) {
            LOG_INFO("ServiceRegistry: removed service of disconnected adsw_manager: " << name);
        }
    }
}

std::shared_ptr<Service> ServiceRegistry::GetService(const std::string& name) {
    std::lock_guard<std::mutex> lock_guard(lock_mutex_);

    auto it = services_.find(name);

    if (it != services_.end()){
        return it->second;
    }
    return nullptr;
}

std::vector<std::shared_ptr<Service>> ServiceRegistry::GetServicesByGroup(const std::string& group) {
    std::lock_guard<std::mutex> lock_guard(lock_mutex_);

    std::vector<std::shared_ptr<Service>> group_list;

    if (group.empty()){
        // return all 
        for (auto& iter : services_) {
            group_list.push_back(iter.second);
        }        
    }
    else
    {
        std::shared_ptr<std::vector<std::string>> group_ptr = getGroup(group);

        if (group_ptr != nullptr){

            for (auto iter = group_ptr->begin() ; iter != group_ptr->end() ; iter++) {

                std::shared_ptr<Service> service = getService(*iter);

                if (service){
                    group_list.push_back(service);
                }
            }
        }
    }

    return group_list;
}

std::vector<std::string> ServiceRegistry::GetServicesNameByGroup(const std::string& group) {
    std::lock_guard<std::mutex> lock_guard(lock_mutex_);

    std::vector<std::string> group_list;

    if (group.empty()){
        // return all 
        for (auto& iter : services_) {
            group_list.push_back(iter.second->GetName());
        }           
    }
    else
    {
        std::shared_ptr<std::vector<std::string>> group_ptr = getGroup(group);

        if (group_ptr != nullptr){
            for (auto iter = group_ptr->begin() ; iter != group_ptr->end() ; iter++) {

                std::shared_ptr<Service> service = getService(*iter);

                if (service){
                    group_list.push_back(service->GetName());
                }
            }
        }

    }
    return group_list;
}

std::string ServiceRegistry::GetGroupNameByService(const std::shared_ptr<Service>& service) {
    std::lock_guard<std::mutex> lock_guard(lock_mutex_);

    for (const auto &iter : groups_)
    {
        if (vectorHas(*iter.second, service->GetName())){
            // return this group
            return iter.first;
        }
    }
    return "";
}

std::vector<std::string> ServiceRegistry::GetGroupList(){
    std::vector<std::string> group_list;

    for (const auto &iter : groups_)
    {
        group_list.push_back(iter.first);
    }
    return group_list;
}


uint64_t ServiceRegistry::GetServiceNum(){
    std::lock_guard<std::mutex> lock_guard(lock_mutex_);

    return services_.size();

}

uint64_t ServiceRegistry::GetServiceNumInGroup(const std::string& group) {
    std::lock_guard<std::mutex> lock_guard(lock_mutex_);

    if (group.empty()) {
        return services_.size();
    }

    std::shared_ptr<std::vector<std::string>> group_ptr = getGroup(group);

    if (group_ptr){
        return group_ptr->size();
    }

    return 0;
}

uint64_t ServiceRegistry::GetGroupNum(){
    std::lock_guard<std::mutex> lock_guard(lock_mutex_);

    return groups_.size();
}

bool ServiceRegistry::hasService(const std::string& name) {

    auto it = services_.find(name);

    return it != services_.end();
}

std::shared_ptr<Service> ServiceRegistry::getService(const std::string& name) {

    auto it = services_.find(name);

    if (it != services_.end()) {
        return it->second;
    }

    return nullptr;
}

bool ServiceRegistry::hasGroup(const std::string& name) {

    auto it = groups_.find(name);

    return it != groups_.end();
}

std::shared_ptr<std::vector<std::string>> ServiceRegistry::getGroup(const std::string& name) {

    auto it = groups_.find(name);

    if (it != groups_.end()) {
        return it->second;
    }

    return nullptr;
}

bool ServiceRegistry::vectorHas(std::vector<std::string> vec, const std::string& item) {

    if(std::find(vec.begin(), vec.end(), item) != vec.end()) { // vector내에 item 이 존재하지 않음
        return true;
    }

    return false;
}

bool ServiceRegistry::vectorAdd(std::vector<std::string>& vec, const std::string& item) {

    if(std::find(vec.begin(), vec.end(), item) == vec.end()) { // vector내에 item 이 존재하지 않음
        vec.push_back(item);
        return true;
    }

    return false;
}

bool ServiceRegistry::vectorRemove(std::vector<std::string>& vec, const std::string& item) {

    auto iter = std::find(vec.begin(), vec.end(), item);

    if (iter != vec.end()){
        // found .. remove this item
        vec.erase(iter);
        return true;
    }

    return false;
}

std::string ServiceRegistry::newGroup(){
    static int32_t groupid = 10;

    std::string groupname = "group_" + std::to_string(groupid);
    groupid += 10;

    return groupname;
}

// ── F013: Container registry API ────────────────────────────────────────

std::shared_ptr<Container> ServiceRegistry::GetContainer(const std::string& name) {
    std::lock_guard<std::mutex> lock(lock_mutex_);
    auto it = containers_.find(name);
    return (it != containers_.end()) ? it->second : nullptr;
}

std::vector<std::shared_ptr<Container>> ServiceRegistry::GetAllContainers() {
    std::lock_guard<std::mutex> lock(lock_mutex_);
    std::vector<std::shared_ptr<Container>> out;
    out.reserve(containers_.size());
    for (auto& kv : containers_) {
        out.push_back(kv.second);
    }
    return out;
}

void ServiceRegistry::UpsertContainer(const std::shared_ptr<Container>& c) {
    if (!c) {
        return;
    }
    std::lock_guard<std::mutex> lock(lock_mutex_);
    containers_[c->GetName()] = c;
}

bool ServiceRegistry::UpdateContainerState(const std::string& name,
                                           ContainerState state,
                                           int32_t exit_code) {
    std::lock_guard<std::mutex> lock(lock_mutex_);
    auto it = containers_.find(name);
    if (it == containers_.end()) {
        // First time we see this container — auto-create a minimal record so
        // a notification arriving before UpdateServiceList still produces a
        // visible entry in lfc_monitor.
        auto fresh = std::make_shared<Container>(
            name, "", "", "", ContainerType::CT_UNKNOWN);
        fresh->SetState(state);
        fresh->SetExitCode(exit_code);
        containers_[name] = fresh;
        return true;  // new record → treat as a transition (publish)
    }
    // Detect a real state transition so the caller can publish on-change only.
    const bool changed = (it->second->GetState() != state);
    it->second->SetState(state);
    it->second->SetExitCode(exit_code);
    return changed;
}

std::vector<std::string> ServiceRegistry::GetServicesInContainer(
    const std::string& container_name) {
    std::lock_guard<std::mutex> lock(lock_mutex_);
    std::vector<std::string> out;
    for (auto& kv : services_) {
        if (kv.second && kv.second->GetContainerName() == container_name) {
            out.push_back(kv.first);
        }
    }
    return out;
}

} // namespace lifecycle_manager
