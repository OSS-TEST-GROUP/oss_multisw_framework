#ifndef ROS2_ADSW_MANAGER_CONTROL_CONTAINER_CONTROLLER_HPP_
#define ROS2_ADSW_MANAGER_CONTROL_CONTAINER_CONTROLLER_HPP_

#include <chrono>
#include <map>
#include <set>
#include <string>
#include <memory>
#include <vector>

#include "service/Container.hpp"

namespace ros2 {
namespace adsw_manager {

class ContainerController {
  public:
    ContainerController();
    virtual ~ContainerController() = default;
    bool Initialize();
    void Finalize();

    bool StartContainer(const std::string& container_name);
    bool StopContainer(const std::string& container_name);
    bool RestartContainer(const std::string& container_name);

    bool GetContainerStatus(const std::string& container_name);
    bool GetContainerLogs(const std::string& container_name);

    // 런타임 상태 조회
    std::string GetContainerStatusStr(const std::string& container_name);
    int32_t     GetContainerExitCode(const std::string& container_name);
    bool        IsContainerRunning(const std::string& container_name);

    std::vector<std::shared_ptr<Container>> GetAllContainers();

    std::string BaseCommand(const std::string& container_name);
    std::string BaseRos2Command(const std::string& container_name);

    bool ContainerSupported();

    std::shared_ptr<Container> GetContainer(const std::string& container_name);
    bool AddContainer(const std::shared_ptr<Container>& container);

    // k3s 우선 · docker 대체 (Container::HasDockerFallback). 헬스 모니터가 매 주기 부른다:
    // Pod 가 claim 을 쥐면 docker 대체를 내리고 이미지를 맞춰 두며, claim 이 grace 이상 비면
    // docker 로 띄운다. docker 모드(Container::IsDockerMode)면 기다리지 않고 docker 로 띄운다.
    // 대체가 없는 컨테이너에는 아무것도 하지 않는다.
    void ReconcileFallback(const std::string& container_name);

  protected:
    // 외부 프로세스 실행 seam.
    //
    // start/stop/restart 와 status/exit-code 경로는 전부 여기를 지나 docker /
    // kubectl 을 부른다. 그래서 실제 런타임 없이는 한 줄도 커버되지 않았다
    // (262줄 중 184줄 미커버). 유닛테스트에서 서브클래싱해 가로챌 수 있도록
    // virtual 로 연다. 프로덕션 동작은 그대로다.
    //
    // RunCommand      : system() 과 같은 반환값 규약
    // CaptureCommand  : popen 으로 stdout 첫 줄을 max_len-1 바이트까지 읽는다.
    //                   실패하면 빈 문자열 — 호출부가 그걸 "unknown" / -1 로 접는다.
    virtual int RunCommand(const std::string& cmd);
    virtual std::string CaptureCommand(const std::string& cmd, size_t max_len);

  private:
    // k3s (kubectl) operations
    bool StartK3sContainer(const std::shared_ptr<Container>& container);
    bool StopK3sContainer(const std::shared_ptr<Container>& container);
    bool RestartK3sContainer(const std::shared_ptr<Container>& container);
    // k3s Deployment 상태를 docker 와 같은 어휘(running/exited/pending/unknown)로
    std::string K3sDeploymentStatus(const Container& container);

    // docker run/stop operations
    bool StartDockerContainer(const std::shared_ptr<Container>& container);
    bool StopDockerContainer(const std::shared_ptr<Container>& container);
    bool RestartDockerContainer(const std::shared_ptr<Container>& container);

    // docker compose operations
    bool StartDockerComposeContainer(const std::shared_ptr<Container>& container);
    bool StopDockerComposeContainer(const std::shared_ptr<Container>& container);
    bool RestartDockerComposeContainer(const std::shared_ptr<Container>& container);

    // docker 대체 (k3s 우선 · docker 대체)
    bool IsK3sClaimed(const Container& container) const;
    // guard.sh 가 살아 있는가(<W>.pod) — 정지 표식을 보고 기다리는 Pod 와 Pod 부재를 가른다
    bool IsK3sPodPresent(const Container& container) const;
    // 운영자 정지 표식(<W>.hold) — 두 모드 공통. 디스크에 남겨 재시작해도 유지한다
    bool IsHeld(const Container& container) const;
    bool SetHeld(const Container& container, bool held);
    // 이 보드의 모드(k3s|docker)를 <dir>/<W>.mode 로 남긴다 — Pod 의 guard.sh 가 읽는다
    void PublishWorkloadMode(const Container& container);
    bool IsFallbackRunning(const Container& container);
    bool StartFallback(const Container& container);
    bool StopFallback(const Container& container);
    void SyncFallbackImage(const Container& container);
    std::string BuildFallbackRunCommand(const Container& container, const std::string& image);

    std::vector<std::shared_ptr<Container>> containers_;
    // claim 이 비기 시작한 시각 / 이미지 동기화 시도 (컨테이너별). 운영자 정지는 <W>.hold 파일이다
    std::map<std::string, std::chrono::steady_clock::time_point> claim_absent_since_;
    // 마지막으로 <W>.mode 에 쓴 모드 — 같은 값을 매 주기 다시 쓰지 않게
    std::map<std::string, std::string> mode_published_;
    std::map<std::string, std::pair<std::string, std::chrono::steady_clock::time_point>> image_sync_tried_;
};

} // namespace adsw_manager
} // namespace ros2

#endif
