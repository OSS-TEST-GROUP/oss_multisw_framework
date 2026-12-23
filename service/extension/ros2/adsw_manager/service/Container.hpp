#ifndef ROS2_ADSW_MANAGER_SERVICE_CONTAINER_HPP_
#define ROS2_ADSW_MANAGER_SERVICE_CONTAINER_HPP_

#include <cstdlib>
#include <fstream>
#include <string>
#include <set>
#include <memory>
#include <vector>

namespace ros2 {
namespace adsw_manager {

enum class ContainerType {
    UNKNOWN        = 0,
    K3S            = 1,  // kubectl apply/delete
    DOCKER         = 2,  // docker run/stop/rm
    DOCKER_COMPOSE = 3,  // docker compose up/down
};

class Service;

class Container {
  public:
    Container(const std::string& name, const std::string& image,
              const std::string& deploy_file, const std::string& namespace_,
              ContainerType type = ContainerType::DOCKER);
    virtual ~Container() = default;
    std::string GetName() const;
    std::string GetImage() const;
    std::string GetDeployFile() const;
    std::string GetNamespace() const;
    std::string GetPodName() const;
    ContainerType GetContainerType() const;
    void SetContainerType(ContainerType type);

    // Extra `docker run` args (e.g. --network host, -e, -v) and the container
    // command, interleaved by ContainerController::StartDockerContainer as
    //   docker run -d --init --name <n> <extra_args...> <image> <command_args...>
    // Mirrors the AGL adsw_manager's service extra_args/command_args model so a
    // container whose own CMD is the workload (e.g. an Autoware role script)
    // can be launched with the network/volume/env it needs.
    void SetExtraArgs(const std::vector<std::string>& args);
    const std::vector<std::string>& GetExtraArgs() const;
    void SetCommandArgs(const std::vector<std::string>& args);
    const std::vector<std::string>& GetCommandArgs() const;

    // 관찰 전용(observe-only) 컨테이너 — 호스트의 run 스크립트·compose 가 만들고
    // 소유하는 인프라 컨테이너(oss-mmf-core / oss-mmf-ext-ros2)를 lfc_monitor 에
    // 보이게만 한다. 상태는 ContainerHealthMonitor 가 `docker inspect` 로 읽으므로
    // 등록만으로 충분하고, 제어는 막는다:
    //   · StopContainer 는 `docker stop && docker rm` 이다 — 정지가 아니라 **삭제**다.
    //   · ext-ros2 를 멈추면 dds_bridge 가 죽어 lfc_monitor 자신의 데이터 경로가 끊긴다.
    //   · 재생성 시 우리 yaml 인자를 쓰므로 호스트가 의도한 것과 다른 컨테이너가 된다.
    //
    // 접근자는 **헤더 인라인**이다: 단위 테스트 타깃 일부(ADSWServiceRegistryTest)가
    // ServiceRegistry.cpp 만 컴파일하고 Container.cpp 는 링크하지 않아서, 별도 TU 에
    // 두면 undefined reference 가 난다. 사소한 게터/세터를 위해 테스트 CMake 에
    // 소스를 추가하는 것보다 인라인이 낫다.
    void SetObserveOnly(bool v) { observe_only_ = v; }
    bool IsObserveOnly() const { return observe_only_; }

    // "k3s 우선 · docker 대체" — K3S 컨테이너에만 의미가 있다.
    //
    // k3s Pod 가 grace 동안 claim 잠금을 쥐지 않으면 image/extra_args/command_args 로
    // docker 대체를 띄우고, Pod 가 claim 을 잡으면 내린다. 판단은 k8s API 가 아니라 호스트
    // 파일 잠금으로 한다 — k3s server 가 죽어도 Pod 는 계속 돌 수 있어서 "API 가 답하지 않음"
    // 을 "안 돎" 으로 읽으면 같은 ROS 도메인에 두 벌이 뜬다 (ContainerController.cpp).
    // 접근자를 인라인으로 두는 이유는 observe_only 와 같다.
    void SetDockerFallback(bool v) { docker_fallback_ = v; }
    bool HasDockerFallback() const {
        return docker_fallback_ && container_type_ == ContainerType::K3S;
    }
    void SetFallbackGraceSec(int sec) { fallback_grace_sec_ = sec; }
    int GetFallbackGraceSec() const { return fallback_grace_sec_; }
    // docker 대체의 가드 뒤에 실행할 원래 ENTRYPOINT (가드를 끼우려고 --entrypoint 를 바꾼다)
    void SetEntrypoint(const std::string& ep) { entrypoint_ = ep; }
    const std::string& GetEntrypoint() const { return entrypoint_; }

    // docker_fallback 항목의 실행 모드 — 모드 파일(HMI Settings) > 보드 환경 OSS_WORKLOAD_MODE >
    // 항목의 workload_mode > docker. k3s 는 명시한 보드만 쓴다.
    //   k3s    — 위의 "k3s 우선 · docker 대체"
    //   docker — adsw_manager 가 docker 로만 돌린다(기다리지 않고, 이미지는 image).
    //            Pod 가 배치돼도 guard.sh 가 <W>.mode 를 보고 기다리기만 한다.
    // 저장(Save)에는 항목 값을 그대로 쓰도록 쓸 때 푼다. 모드 파일은 운영 중에 바뀌므로
    // (Settings → domain_agent 가 이 호스트에 쓴다) 매번 읽는다 — 다음 reconcile 부터 따른다.
    void SetWorkloadMode(const std::string& mode) { workload_mode_ = mode; }
    const std::string& GetWorkloadMode() const { return workload_mode_; }
    std::string ResolvedWorkloadMode() const {
        std::string mode = ReadWorkloadModeFile();
        if (mode.empty()) {
            const char* env = std::getenv("OSS_WORKLOAD_MODE");
            mode = (env != nullptr && *env != '\0') ? env : workload_mode_;
        }
        return mode == "k3s" ? "k3s" : "docker";  // 알 수 없는 값은 docker (로드 때 경고)
    }
    // Settings 가 고른 모드 — 도메인 파일(호스트 /opt/mmf/config/domain.env → 컨테이너 /mmf-config,
    // MMF_DOMAIN_ENV_FILE)의 OSS_WORKLOAD_MODE. 없으면 옛 모드 파일 workload.env(MMF_WORKLOAD_ENV_FILE —
    // 2026-10-27 한 날만 쓰던 위치, 옮기는 동안 읽어 준다). 둘 다 없으면 빈 문자열. 환경이 아니라
    // 파일인 이유: 환경은 컨테이너를 재생성해야 바뀌지만 모드는 Settings 에서 바로 바꿀 수 있어야 한다.
    static std::string ReadWorkloadModeFile() {
        const char* d = std::getenv("MMF_DOMAIN_ENV_FILE");
        const char* w = std::getenv("MMF_WORKLOAD_ENV_FILE");
        for (const char* path : {(d != nullptr && *d != '\0') ? d : "/mmf-config/domain.env",
                                 (w != nullptr && *w != '\0') ? w : "/mmf-config/workload.env"}) {
            std::string v = ReadModeKey(path);
            if (!v.empty()) return v;
        }
        return "";
    }
    // env 파일 한 개의 OSS_WORKLOAD_MODE 값 (없으면 빈 문자열)
    static std::string ReadModeKey(const char* path) {
        std::ifstream in(path);
        const std::string key = "OSS_WORKLOAD_MODE=";
        std::string line;
        while (std::getline(in, line)) {
            const auto b = line.find_first_not_of(" \t");
            if (b == std::string::npos || line.compare(b, key.size(), key) != 0) continue;
            std::string v = line.substr(b + key.size());
            v.erase(v.find_last_not_of(" \t\r") + 1);
            return v;
        }
        return "";
    }
    bool IsDockerMode() const { return HasDockerFallback() && ResolvedWorkloadMode() == "docker"; }

  private:
    std::string name_;
    std::string image_;
    std::string deploy_file_;
    std::string namespace_;
    ContainerType container_type_;
    std::vector<std::string> extra_args_;
    std::vector<std::string> command_args_;
    bool observe_only_ = false;
    bool docker_fallback_ = false;
    // OTA 의 Pod 교체(Recreate)·이미지 pull 동안 claim 이 비는 것을 장애로 오인하지 않을 만큼
    int fallback_grace_sec_ = 120;
    std::string entrypoint_;
    std::string workload_mode_;
};

} // namespace adsw_manager
} // namespace ros2

#endif
