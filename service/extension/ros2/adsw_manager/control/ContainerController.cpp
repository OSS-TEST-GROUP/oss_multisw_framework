#include "ContainerController.hpp"
#include "logger/Log.hpp"

#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <sys/file.h>
#include <unistd.h>

namespace ros2 {
namespace adsw_manager {

const std::string ADSW_ROS2_CONTAINER_NAME = "oss-mmf-ext-ros2";

namespace {

// adsw_manager 가 직접 만드는 컨테이너의 로그 상한(compose 의 x-logging 과 같은 값). 도커 기본값은
// 무제한이라 compose 를 거치지 않는 컨테이너는 따로 걸어야 한다(#318, 63 실측 2026-12-15).
constexpr const char* kDockerLogOpts = "--log-opt max-size=50m --log-opt max-file=5";

// ── k3s 우선 · docker 대체의 호스트 규약 (Pod 쪽은 deploy/k3s/_components/workload-guard) ──
//
// 판단 근거는 k8s API 가 아니라 이 디렉토리의 **파일 잠금**이다. 151 처럼 server 를 겸하는
// 보드에서는 k3s server 가 죽어도 Pod 가 계속 돈다 — "API 가 답하지 않음" 을 "안 돎" 으로
// 읽으면 같은 ROS 도메인에 autoware 가 두 벌 뜬다. 잠금은 쥔 프로세스가 죽으면 커널이 푼다.
//   <W>.claim   k3s Pod 가 사는 동안 배타로 쥔다 ("k3s 가 맡았다")
//   <W>.run     실제로 도는 쪽이 배타로 쥔다 — 커널이 Pod 와 docker 대체의 동시 실행을 막는다
//   <W>.image   Pod 의 이미지(digest) → docker 에 같은 버전을 받아 둔다(<W>.synced)
//   <W>.start.sh / <W>.env   Pod 가 남긴 실행 스크립트·환경 — 대체는 마지막 OTA 버전 그대로 돈다
//   <W>.hold    운영자 정지(lfc_monitor Stop)를 여기서 남긴다. 두 모드 공통 — docker 대체는 띄우지
//               않고, Pod 의 guard.sh 는 워크로드를 내리고 기다린다. Start 가 지운다. 디스크라
//               adsw_manager·보드를 재시작해도 "멈춘 상태" 가 유지된다
//   <W>.pod     guard.sh 가 사는 동안(기다리는 중 포함) 배타로 쥔다 — "Pod 는 있다"
// 디렉토리는 디스크다. 대체가 필요한 것이 바로 재부팅 직후라 그때 이 정보가 남아 있어야 한다.
constexpr const char* kDefaultWorkloadDir = "/var/lib/oss-workload";

// docker 대체의 ENTRYPOINT 앞에 끼우는 가드 (AGL adsw_manager 와 같은 내용).
// run 잠금을 못 잡거나 k3s 가 claim 을 쥐고 있으면 띄우지 않고 끝난다. claim 확인은 공유
// 잠금이라 adsw_manager 의 확인(공유)과 겹쳐도 서로 막지 않는다.
constexpr const char* kFallbackGuard =
    "exec 9>>\"$OSS_WORKLOAD_DIR/$OSS_WORKLOAD.run\"; "
    "flock -n 9 || { echo \"[fallback] $OSS_WORKLOAD already running elsewhere\"; exit 0; }; "
    "if ! flock -s -n \"$OSS_WORKLOAD_DIR/$OSS_WORKLOAD.claim\" true; then "
    "echo \"[fallback] $OSS_WORKLOAD is claimed by k3s\"; exit 0; fi; "
    "echo \"[fallback] starting $OSS_WORKLOAD on docker\"; "
    "exec \"$@\"";

constexpr auto kImageSyncRetry = std::chrono::minutes(10);

std::string WorkloadDir() {
    const char* dir = std::getenv("OSS_WORKLOAD_DIR");
    return (dir != nullptr && *dir != '\0') ? dir : kDefaultWorkloadDir;
}

std::string FallbackTag(const std::string& workload) {
    // 로컬 전용 태그 — 레지스트리로 push 하지 않는다
    return "oss-fallback/" + workload + ":current";
}

// RunCommand 는 system() 이라 셸을 지난다. 셸이 해석하면 안 되는 값(가드, 파일에서 읽은
// 이미지 이름)만 감싼다. yaml 의 extra_args/command_args 는 `${VAR:-…}` 확장을 위해 그대로 둔다.
std::string ShellQuote(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') {
            out += "'\\''";
        } else {
            out += c;
        }
    }
    return out + "'";
}

std::string ReadFirstLine(const std::string& path) {
    std::ifstream in(path);
    std::string line;
    std::getline(in, line);
    return line;
}

}  // namespace

ContainerController::ContainerController() {
    LOG_DEBUG("ContainerController create");
}


bool ContainerController::Initialize() {
    return true;
}

void ContainerController::Finalize() {}

// ─────────────────────────────────────────────────────────────
// Public interface: dispatch to per-type implementation
// ─────────────────────────────────────────────────────────────

bool ContainerController::StartContainer(const std::string& container_name) {
    LOG_DEBUG("ContainerController::StartContainer " << container_name);
    std::shared_ptr<Container> container = GetContainer(container_name);
    if (!container) {
        return false;
    }
    if (container->HasDockerFallback()) {
        // 운영자의 Start — 정지 표식을 지운다. k3s 가 맡고 있으면 이미 도는 것이다 — docker 모드라도
        // 모드를 바꾸기 전에 뜬 Pod 가 있으면 두 벌을 띄우지 않는다.
        SetHeld(*container, false);
        claim_absent_since_.erase(container_name);  // 자동 대체의 grace 는 Start 부터 다시 센다
        if (IsK3sClaimed(*container) || IsFallbackRunning(*container)) {
            return true;
        }
        // k3s 모드에 Pod 가 있으면(정지 표식을 보고 기다리던 Pod) 그 guard.sh 가 곧 넘겨받는다
        // (주기 1 초). Pod 가 없으면(server 다운) grace 를 기다리지 않고 docker 로 띄운다.
        if (!container->IsDockerMode() && IsK3sPodPresent(*container)) {
            LOG_INFO("ContainerController: " << container_name << " — start released to the k3s pod");
            return true;
        }
        return StartFallback(*container);
    }
    if (container->IsObserveOnly()) {
        // 호스트가 소유하는 인프라 컨테이너 — 상태만 보고한다 (Container.hpp 주석).
        LOG_ERROR("ContainerController::StartContainer: " << container_name
                  << " is observe-only; its lifecycle is owned by the host");
        return false;
    }

    switch (container->GetContainerType()) {
        case ContainerType::K3S:            return StartK3sContainer(container);
        case ContainerType::DOCKER:         return StartDockerContainer(container);
        case ContainerType::DOCKER_COMPOSE: return StartDockerComposeContainer(container);
        default:
            LOG_ERROR("ContainerController::StartContainer unknown type: " << container_name);
            return false;
    }
}

bool ContainerController::StopContainer(const std::string& container_name) {
    LOG_DEBUG("ContainerController::StopContainer " << container_name);
    std::shared_ptr<Container> container = GetContainer(container_name);
    if (!container) {
        return false;
    }
    if (container->HasDockerFallback()) {
        // 운영자의 Stop — 두 모드 공통으로 정지 표식을 남긴다. docker 대체는 여기서 내리고, k3s Pod 는
        // guard.sh 가 표식을 보고 워크로드를 내린다(Pod 자체는 Running — ArgoCD 는 Synced 유지).
        // 표식을 못 쓰면 Pod 를 멈출 수단이 없다 — 실패로 알린다.
        if (!SetHeld(*container, true)) {
            LOG_ERROR("ContainerController::StopContainer: " << container_name
                      << " — cannot write the hold file in " << WorkloadDir());
            return false;
        }
        if (IsFallbackRunning(*container)) {
            return StopFallback(*container);
        }
        if (IsK3sClaimed(*container)) {
            LOG_INFO("ContainerController: " << container_name << " — stop handed to the k3s pod guard");
        }
        return true;
    }
    if (container->IsObserveOnly()) {
        // 호스트가 소유하는 인프라 컨테이너 — 상태만 보고한다 (Container.hpp 주석).
        LOG_ERROR("ContainerController::StopContainer: " << container_name
                  << " is observe-only; its lifecycle is owned by the host");
        return false;
    }

    switch (container->GetContainerType()) {
        case ContainerType::K3S:            return StopK3sContainer(container);
        case ContainerType::DOCKER:         return StopDockerContainer(container);
        case ContainerType::DOCKER_COMPOSE: return StopDockerComposeContainer(container);
        default:
            LOG_ERROR("ContainerController::StopContainer unknown type: " << container_name);
            return false;
    }
}

bool ContainerController::RestartContainer(const std::string& container_name) {
    LOG_DEBUG("ContainerController::RestartContainer " << container_name);
    std::shared_ptr<Container> container = GetContainer(container_name);
    if (!container) {
        return false;
    }
    if (container->IsObserveOnly()) {
        // 호스트가 소유하는 인프라 컨테이너 — 상태만 보고한다 (Container.hpp 주석).
        LOG_ERROR("ContainerController::RestartContainer: " << container_name
                  << " is observe-only; its lifecycle is owned by the host");
        return false;
    }

    switch (container->GetContainerType()) {
        case ContainerType::K3S:            return RestartK3sContainer(container);
        case ContainerType::DOCKER:         return RestartDockerContainer(container);
        case ContainerType::DOCKER_COMPOSE: return RestartDockerComposeContainer(container);
        default:
            LOG_ERROR("ContainerController::RestartContainer unknown type: " << container_name);
            return false;
    }
}

bool ContainerController::GetContainerStatus(const std::string& container_name) {
    std::shared_ptr<Container> container = GetContainer(container_name);
    if (!container) {
        return false;
    }

    std::string cmd;
    switch (container->GetContainerType()) {
        case ContainerType::K3S:
            // 워크로드는 Deployment 다(ArgoCD 가 배포). Pod 이름에는 ReplicaSet 해시 접미사가
            // 붙어(autoware-perception-777c57cd7b-ftrtt) 컨테이너 이름과 일치하지 않는다.
            cmd = "kubectl get deploy " + container->GetName()
                + " -n " + container->GetNamespace()
                + " -o jsonpath='{.status.readyReplicas}'";
            break;
        case ContainerType::DOCKER:
        case ContainerType::DOCKER_COMPOSE:
            cmd = "docker inspect --format='{{.State.Status}}' " + container_name;
            break;
        default:
            return false;
    }
    return RunCommand(cmd) == 0;
}

bool ContainerController::GetContainerLogs(const std::string& container_name) {
    std::shared_ptr<Container> container = GetContainer(container_name);
    if (!container) {
        return false;
    }

    std::string cmd;
    switch (container->GetContainerType()) {
        case ContainerType::K3S:
            cmd = "kubectl logs deploy/" + container->GetName()
                + " -n " + container->GetNamespace()
                + " -c " + container_name;
            break;
        case ContainerType::DOCKER:
        case ContainerType::DOCKER_COMPOSE:
            cmd = "docker logs " + container_name;
            break;
        default:
            return false;
    }
    return RunCommand(cmd) == 0;
}

// ─────────────────────────────────────────────────────────────
// k3s (kubectl) implementations
// ─────────────────────────────────────────────────────────────

bool ContainerController::StartK3sContainer(const std::shared_ptr<Container>& container) {
    std::string cmd = "kubectl apply -f " + container->GetDeployFile();
    if (RunCommand(cmd) == 0) {
        LOG_DEBUG("ContainerController::StartK3sContainer success " << container->GetName());
        return true;
    }
    LOG_ERROR("ContainerController::StartK3sContainer failed " << container->GetName());
    return false;
}

bool ContainerController::StopK3sContainer(const std::shared_ptr<Container>& container) {
    std::string cmd = "kubectl delete pod " + container->GetName()
                    + " -n " + container->GetNamespace() + " --ignore-not-found";
    if (RunCommand(cmd) == 0) {
        LOG_DEBUG("ContainerController::StopK3sContainer success " << container->GetName());
        return true;
    }
    LOG_ERROR("ContainerController::StopK3sContainer failed " << container->GetName());
    return false;
}

bool ContainerController::RestartK3sContainer(const std::shared_ptr<Container>& container) {
    // k3s pods are immutable: delete + re-apply
    if (!StopK3sContainer(container)) {
        return false;
    }
    return StartK3sContainer(container);
}

// ─────────────────────────────────────────────────────────────
// docker run/stop implementations
// ─────────────────────────────────────────────────────────────

bool ContainerController::StartDockerContainer(const std::shared_ptr<Container>& container) {
    const std::string name  = container->GetName();

    // NOTE: image pull/update is intentionally NOT done at Start. Container
    // image updates (pull + container re-create on a new image) are owned by
    // the OTA Manager, so Start stays fast and deterministic — it only does
    // docker start/run using whatever image is already present locally. If the
    // image is absent the docker-run below fails and Start returns false.

    // Try to start existing stopped container first, otherwise run a new one
    std::string start_cmd = "docker start " + name + " 2>/dev/null";
    if (RunCommand(start_cmd) == 0) {
        LOG_DEBUG("ContainerController::StartDockerContainer restarted existing " << name);
        return true;
    }

    // `--init` injects docker-init (tini) as PID 1, which reap()s child
    // processes. Without it, services we `docker exec ros2 run`'d into the
    // container become zombies when they exit, because the container's own
    // entrypoint (`tail -f /dev/null` in adsw-test-app) never calls wait().
    // Zombies retain their cmdline only briefly, so a poll cycle later
    // IsServiceAliveInContainer's `pgrep -f` misses them and reports alive=no
    // — which under PolicyAlways/OnFailure triggers an auto-restart, which
    // produces another zombie, and the operator sees an unending Stop/Start
    // loop. tini fixes the root cause: dead services stay reaped, alive
    // services stay matched.
    // docker run -d --init --name <n> <extra_args...> <image> <command_args...>
    // extra_args (--network host, -e, -v ...) and command_args (the container's
    // own CMD, e.g. an Autoware role start script) come from the YAML container
    // spec — see Container::SetExtraArgs/SetCommandArgs. Empty for the classic
    // adsw-test-app model, which keeps the original bare-run behaviour.
    // 로그 상한 — 도커 기본값은 무제한이다(#318). YAML extra_args 에 --log-opt 가 있으면 그것이 이긴다(뒤에 온다).
    std::string run_cmd = "docker run -d --init " + std::string(kDockerLogOpts) + " --name " + container->GetName();
    for (const auto& arg : container->GetExtraArgs()) {
        run_cmd += " " + arg;
    }
    run_cmd += " " + container->GetImage();
    for (const auto& carg : container->GetCommandArgs()) {
        run_cmd += " " + carg;
    }
    if (RunCommand(run_cmd) == 0) {
        LOG_DEBUG("ContainerController::StartDockerContainer new container " << container->GetName());
        return true;
    }
    LOG_ERROR("ContainerController::StartDockerContainer failed " << container->GetName());
    return false;
}

bool ContainerController::StopDockerContainer(const std::shared_ptr<Container>& container) {
    std::string cmd = "docker stop " + container->GetName()
                    + " && docker rm " + container->GetName();
    if (RunCommand(cmd) == 0) {
        LOG_DEBUG("ContainerController::StopDockerContainer success " << container->GetName());
        return true;
    }
    LOG_ERROR("ContainerController::StopDockerContainer failed " << container->GetName());
    return false;
}

bool ContainerController::RestartDockerContainer(const std::shared_ptr<Container>& container) {
    std::string cmd = "docker restart " + container->GetName();
    if (RunCommand(cmd) == 0) {
        LOG_DEBUG("ContainerController::RestartDockerContainer success " << container->GetName());
        return true;
    }
    LOG_ERROR("ContainerController::RestartDockerContainer failed " << container->GetName());
    return false;
}

// ─────────────────────────────────────────────────────────────
// docker compose implementations
// ─────────────────────────────────────────────────────────────

bool ContainerController::StartDockerComposeContainer(const std::shared_ptr<Container>& container) {
    std::string cmd = "docker compose -f " + container->GetDeployFile() + " up -d";
    if (RunCommand(cmd) == 0) {
        LOG_DEBUG("ContainerController::StartDockerComposeContainer success " << container->GetName());
        return true;
    }
    LOG_ERROR("ContainerController::StartDockerComposeContainer failed " << container->GetName());
    return false;
}

bool ContainerController::StopDockerComposeContainer(const std::shared_ptr<Container>& container) {
    std::string cmd = "docker compose -f " + container->GetDeployFile() + " down";
    if (RunCommand(cmd) == 0) {
        LOG_DEBUG("ContainerController::StopDockerComposeContainer success " << container->GetName());
        return true;
    }
    LOG_ERROR("ContainerController::StopDockerComposeContainer failed " << container->GetName());
    return false;
}

bool ContainerController::RestartDockerComposeContainer(const std::shared_ptr<Container>& container) {
    std::string cmd = "docker compose -f " + container->GetDeployFile() + " restart";
    if (RunCommand(cmd) == 0) {
        LOG_DEBUG("ContainerController::RestartDockerComposeContainer success " << container->GetName());
        return true;
    }
    LOG_ERROR("ContainerController::RestartDockerComposeContainer failed " << container->GetName());
    return false;
}

// ─────────────────────────────────────────────────────────────
// BaseCommand helpers (for exec into container)
// ─────────────────────────────────────────────────────────────

std::string ContainerController::BaseCommand(const std::string& container_name) {
    if (container_name == ADSW_ROS2_CONTAINER_NAME) {
        return "";
    }

    std::shared_ptr<Container> container = GetContainer(container_name);
    if (!container) {
        return "";
    }

    switch (container->GetContainerType()) {
        case ContainerType::K3S:
            return "kubectl exec -n " + container->GetNamespace()
                 + " deploy/" + container->GetName() + " -- ";
        case ContainerType::DOCKER:
        case ContainerType::DOCKER_COMPOSE:
            return "docker exec " + container_name + " ";
        default:
            return "";
    }
}

std::string ContainerController::BaseRos2Command(const std::string& container_name) {
    if (container_name == ADSW_ROS2_CONTAINER_NAME) {
        return "";
    }

    std::string base = BaseCommand(container_name);
    if (base.empty()) {
        return "";
    }

    // 원래 여기 container type 별 switch 가 있었는데 K3S / DOCKER / DOCKER_COMPOSE
    // 세 분기가 전부 같은 문자열을 반환했다 (bugprone-branch-clone). default 분기도
    // 도달하지 않는다 — 알 수 없는 타입이면 BaseCommand 가 이미 "" 를 주고 바로 위
    // 조기 반환에 걸린다. 타입에 따라 갈릴 이유가 생기면 그때 다시 나누면 된다.
    return base + "bash -c \"source /opt/ros/humble/setup.bash && ";
}

// ─────────────────────────────────────────────────────────────
// Runtime status queries
// ─────────────────────────────────────────────────────────────

std::string ContainerController::GetContainerStatusStr(const std::string& container_name) {
    std::shared_ptr<Container> container = GetContainer(container_name);
    if (!container) {
        return "unknown";
    }

    if (container->HasDockerFallback() &&
        (IsK3sClaimed(*container) || IsFallbackRunning(*container))) {
        // 누가 돌리든(Pod 든 docker 대체든) 워크로드는 돌고 있다. API 가 죽어 있어도 맞는 답이다.
        return "running";
    }
    if (container->HasDockerFallback() && IsHeld(*container)) {
        // 운영자가 멈췄고 Pod·대체 어느 쪽도 돌지 않는다 — Deployment 는 Ready 여도 워크로드는 멈췄다.
        return "exited";
    }
    if (container->IsDockerMode()) {
        // docker 모드는 k8s 를 보지 않는다. 대체는 --rm 이라 멈추면 inspect 할 것도 없다.
        return "exited";
    }
    if (container->HasDockerFallback() && IsK3sPodPresent(*container)) {
        // Pod 는 있는데 claim 이 없다 — guard.sh 가 기다리고 있거나 막 넘겨받는 중이라 워크로드는 아직 안 돈다.
        // 기다리는 Pod 도 Ready 라 Deployment 를 물으면 "running" 이 된다: lfc Start 직후 워크로드가
        // 뜨기 전에 RUNNING 으로 보였다(151 실측 2026-10-28, 최대 9 초 앞섬).
        return "pending";
    }

    std::string cmd;
    switch (container->GetContainerType()) {
        case ContainerType::K3S:
            return K3sDeploymentStatus(*container);
        case ContainerType::DOCKER:
        case ContainerType::DOCKER_COMPOSE:
            cmd = "docker inspect --format='{{.State.Status}}' " + container_name + " 2>/dev/null";
            break;
        default:
            return "unknown";
    }

    std::string result = CaptureCommand(cmd, 64);
    // strip trailing newline and surrounding single-quotes added by shell
    while (!result.empty() && (result.back() == '\n' || result.back() == '\'' || result.back() == '\r')) {
        result.pop_back();
    }
    if (!result.empty() && result.front() == '\'') {
        result.erase(0, 1);
    }
    return result.empty() ? "unknown" : result;
}

int32_t ContainerController::GetContainerExitCode(const std::string& container_name) {
    std::shared_ptr<Container> container = GetContainer(container_name);
    if (!container) {
        return -1;
    }

    std::string cmd;
    switch (container->GetContainerType()) {
        case ContainerType::K3S:
            // Deployment 의 Pod 를 라벨로 찾는다(app.kubernetes.io/name=<이름> — deploy/k3s/*
            // 매니페스트 규약). 크래시 루프 중인 Pod 는 지금 state 가 waiting 이라 직전 종료
            // 코드는 lastState 에 있다.
            cmd = "kubectl get pods -n " + container->GetNamespace()
                + " -l app.kubernetes.io/name=" + container->GetName()
                + " -o jsonpath='{.items[0].status.containerStatuses[0].lastState.terminated.exitCode}'"
                + " 2>/dev/null";
            break;
        case ContainerType::DOCKER:
        case ContainerType::DOCKER_COMPOSE:
            cmd = "docker inspect --format='{{.State.ExitCode}}' " + container_name + " 2>/dev/null";
            break;
        default:
            return -1;
    }

    try {
        return static_cast<int32_t>(std::stoi(CaptureCommand(cmd, 32)));
    } catch (...) {
        return -1;
    }
}

bool ContainerController::IsContainerRunning(const std::string& container_name) {
    std::string status = GetContainerStatusStr(container_name);
    return (status == "running" || status == "Running");
}

// k3s Deployment 의 상태를 docker 와 같은 어휘로 돌려준다 — 헬스 모니터·lfc_monitor 는
// 타입을 모르고 "running" 여부만 본다.
//   readyReplicas ≥ 1         → "running"
//   spec.replicas == 0        → "exited"   (의도적으로 0 으로 줄인 상태)
//   그 밖(뜨는 중·크래시 루프) → "pending"
//   출력 없음(없는 Deployment, API 접근 불가) → "unknown"
std::string ContainerController::K3sDeploymentStatus(const Container& container) {
    const std::string cmd = "kubectl get deploy " + container.GetName()
        + " -n " + container.GetNamespace()
        + " -o jsonpath='{.status.readyReplicas}/{.spec.replicas}' 2>/dev/null";
    std::string out = CaptureCommand(cmd, 64);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == '\'')) {
        out.pop_back();
    }
    if (!out.empty() && out.front() == '\'') {
        out.erase(0, 1);
    }
    const size_t slash = out.find('/');
    if (slash == std::string::npos) {
        return "unknown";
    }
    // readyReplicas 는 0 이면 필드 자체가 없어 빈 문자열로 온다.
    const std::string ready = out.substr(0, slash);
    const std::string spec  = out.substr(slash + 1);
    if (!ready.empty() && ready != "0") {
        return "running";
    }
    if (spec == "0") {
        return "exited";
    }
    return "pending";
}

std::vector<std::shared_ptr<Container>> ContainerController::GetAllContainers() {
    return containers_;
}

// ─────────────────────────────────────────────────────────────
// k3s 우선 · docker 대체
// ─────────────────────────────────────────────────────────────

void ContainerController::ReconcileFallback(const std::string& container_name) {
    std::shared_ptr<Container> container;
    for (const auto& c : containers_) {
        if (c->GetName() == container_name) {
            container = c;
        }
    }
    if (!container || !container->HasDockerFallback()) {
        return;
    }
    PublishWorkloadMode(*container);
    const auto now = std::chrono::steady_clock::now();

    if (container->IsDockerMode()) {
        // docker 모드 — 기다리지 않는다. Pod 가 claim 을 쥐고 있으면(모드를 바꾸기 전에 뜬 Pod)
        // 둘 다 건드리지 않는다: 그 Pod 를 내리는 것은 ArgoCD(OTA) 쪽 일이다.
        if (IsK3sClaimed(*container) || IsFallbackRunning(*container) || IsHeld(*container)) {
            return;
        }
        LOG_INFO("ContainerController: " << container_name << " (docker mode) — starting on docker");
        StartFallback(*container);
        return;
    }

    if (IsK3sClaimed(*container)) {
        claim_absent_since_.erase(container_name);
        if (IsFallbackRunning(*container)) {
            // k3s 가 돌아왔다 — Pod 는 run 잠금에서 대체가 내려가기를 기다리고 있다
            LOG_INFO("ContainerController: " << container_name
                     << " claimed by k3s — stopping the docker fallback");
            StopFallback(*container);
        }
        SyncFallbackImage(*container);
        return;
    }

    const auto since = claim_absent_since_.try_emplace(container_name, now).first->second;
    if (IsFallbackRunning(*container) || IsHeld(*container) ||
        now - since < std::chrono::seconds(container->GetFallbackGraceSec())) {
        return;  // 돌고 있거나, 운영자가 멈췄거나, OTA 교체·kubelet 기동 중일 수 있다
    }
    LOG_INFO("ContainerController: " << container_name << " has no k3s claim for "
             << container->GetFallbackGraceSec() << "s — starting the docker fallback");
    StartFallback(*container);
}

bool ContainerController::IsK3sClaimed(const Container& container) const {
    // 공유 잠금을 시도해 본다. Pod 가 배타로 쥐고 있으면 EWOULDBLOCK.
    // O_CREAT 를 쓰지 않는다 — 파일이 없으면 Pod 가 한 번도 뜨지 않은 것이다.
    const std::string path = WorkloadDir() + "/" + container.GetName() + ".claim";
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    const bool held = (::flock(fd, LOCK_SH | LOCK_NB) != 0 && errno == EWOULDBLOCK);
    ::close(fd);  // 잡았다면 닫으면서 풀린다
    return held;
}

bool ContainerController::IsK3sPodPresent(const Container& container) const {
    // guard.sh 가 사는 동안 배타로 쥐는 <W>.pod — IsK3sClaimed 와 같은 방식으로 본다.
    const std::string path = WorkloadDir() + "/" + container.GetName() + ".pod";
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    const bool held = (::flock(fd, LOCK_SH | LOCK_NB) != 0 && errno == EWOULDBLOCK);
    ::close(fd);
    return held;
}

bool ContainerController::IsHeld(const Container& container) const {
    return ::access((WorkloadDir() + "/" + container.GetName() + ".hold").c_str(), F_OK) == 0;
}

bool ContainerController::SetHeld(const Container& container, bool held) {
    const std::string path = WorkloadDir() + "/" + container.GetName() + ".hold";
    if (!held) {
        return ::unlink(path.c_str()) == 0 || errno == ENOENT;
    }
    std::ofstream out(path, std::ios::trunc);
    if (!out) {
        return false;
    }
    out << "stopped by operator\n";
    return static_cast<bool>(out);
}

void ContainerController::PublishWorkloadMode(const Container& container) {
    const std::string mode = container.ResolvedWorkloadMode();
    const std::string path = WorkloadDir() + "/" + container.GetName() + ".mode";
    auto& published = mode_published_[container.GetName()];
    // Settings 가 운영 중에 모드를 바꾸면 여기서 Pod 의 guard.sh 에 알린다. 같은 값이면 다시 쓰지
    // 않지만, 누가 파일을 지웠으면 되살린다.
    if (published == mode && ReadFirstLine(path) == mode) {
        return;
    }
    // 디렉토리는 만들지 않는다 — 마운트되지 않았으면 쓸 곳이 없다(다음 주기에 다시 시도)
    std::ofstream out(path, std::ios::trunc);
    if (!out) {
        return;
    }
    out << mode << '\n';
    published = mode;
    LOG_INFO("ContainerController: " << container.GetName() << " workload mode " << mode);
}

bool ContainerController::IsFallbackRunning(const Container& container) {
    const std::string out = CaptureCommand(
        "docker inspect --format='{{.State.Running}}' " + container.GetName() + " 2>/dev/null", 16);
    return out.find("true") != std::string::npos;
}

std::string ContainerController::BuildFallbackRunCommand(const Container& container,
                                                         const std::string& image) {
    const std::string dir = WorkloadDir();
    const std::string& name = container.GetName();
    // --rm: 멈추면 사라진다 — 다음 대체는 언제나 그때의 이미지·인자로 새로 만든다.
    // --init: StartDockerContainer 와 같은 이유(자식 회수).
    std::string cmd = "docker run -d --rm --init " + std::string(kDockerLogOpts) + " --name " + name
                    + " -v " + dir + ":" + dir
                    + " -e OSS_WORKLOAD=" + name
                    + " -e OSS_WORKLOAD_DIR=" + dir;
    const auto& extra = container.GetExtraArgs();
    for (size_t i = 0; i < extra.size(); ++i) {
        // --restart 는 --rm 과 함께 쓸 수 없고, docker 가 부팅 때 스스로 되살리면 k3s Pod 와
        // 경합한다. 재기동은 이 모니터가 맡는다.
        if (extra[i] == "--restart") {
            ++i;
            continue;
        }
        if (extra[i].rfind("--restart=", 0) == 0) {
            continue;
        }
        cmd += " " + extra[i];
    }
    cmd += " --entrypoint /bin/bash " + image + " -c " + ShellQuote(kFallbackGuard) + " oss-fallback";
    if (!container.GetEntrypoint().empty()) {
        cmd += " " + container.GetEntrypoint();
    }
    for (const auto& carg : container.GetCommandArgs()) {
        cmd += " " + carg;
    }
    return cmd;
}

bool ContainerController::StartFallback(const Container& container) {
    // k3s 모드: 마지막으로 k3s 가 돌린 이미지를 받아 두었으면 그것을 쓴다 — 대체도 같은 버전이다.
    // docker 모드: OTA(ArgoCD)를 쓰지 않으므로 서비스 목록의 image 가 정본이다.
    const std::string tag = FallbackTag(container.GetName());
    const std::string image =
        (!container.IsDockerMode() && RunCommand("docker image inspect " + tag + " >/dev/null 2>&1") == 0)
            ? tag : container.GetImage();
    // 같은 이름의 멈춘 컨테이너(--rm 이전에 만든 것)가 있으면 run 이 이름 충돌로 실패한다
    RunCommand("docker rm -f " + container.GetName() + " >/dev/null 2>&1");
    if (RunCommand(BuildFallbackRunCommand(container, image)) == 0) {
        LOG_INFO("ContainerController: docker fallback started " << container.GetName()
                 << " (" << image << ")");
        return true;
    }
    LOG_ERROR("ContainerController: docker fallback failed " << container.GetName()
              << " (" << image << ")");
    return false;
}

bool ContainerController::StopFallback(const Container& container) {
    return RunCommand("docker stop -t 10 " + container.GetName() + " >/dev/null 2>&1") == 0;
}

void ContainerController::SyncFallbackImage(const Container& container) {
    const std::string dir = WorkloadDir();
    const std::string& name = container.GetName();
    const std::string ref = ReadFirstLine(dir + "/" + name + ".image");
    const std::string marker = dir + "/" + name + ".synced";
    if (ref.empty() || ReadFirstLine(marker) == ref) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    const auto tried = image_sync_tried_.find(name);
    if (tried != image_sync_tried_.end() && tried->second.first == ref &&
        now - tried->second.second < kImageSyncRetry) {
        return;
    }
    image_sync_tried_[name] = {ref, now};
    LOG_INFO("ContainerController: syncing the docker fallback image of " << name << " to " << ref);
    // pull 은 오래 걸린다(autoware 수 GB) — 백그라운드로 돌려 모니터 주기를 막지 않는다
    const std::string q = ShellQuote(ref);
    RunCommand("(docker pull " + q + " && docker tag " + q + " " + FallbackTag(name)
               + " && printf '%s\\n' " + q + " > " + ShellQuote(marker) + ") >/dev/null 2>&1 &");
}

// ─────────────────────────────────────────────────────────────
// Container registry management
// ─────────────────────────────────────────────────────────────

std::shared_ptr<Container> ContainerController::GetContainer(const std::string& container_name) {
    for (const auto& container : containers_) {
        if (container->GetName() == container_name) {
            return container;
        }
    }
    LOG_ERROR("ContainerController::GetContainer not found: " << container_name);
    return nullptr;
}

bool ContainerController::AddContainer(const std::shared_ptr<Container>& container) {
    if (!container) {
        LOG_ERROR("ContainerController::AddContainer received null container.");
        return false;
    }
    for (const auto& existing : containers_) {
        if (existing->GetName() == container->GetName()) {
            LOG_ERROR("ContainerController::AddContainer already exists: " << container->GetName());
            return false;
        }
    }
    containers_.push_back(container);
    LOG_DEBUG("ContainerController::AddContainer added: " << container->GetName()
              << " type=" << static_cast<int>(container->GetContainerType()));
    return true;
}

bool ContainerController::ContainerSupported() {
    return !containers_.empty();
}

// ─────────────────────────────────────────────────────────────
// Internal helpers
// ─────────────────────────────────────────────────────────────

int ContainerController::RunCommand(const std::string& cmd) {
    LOG_DEBUG("ContainerController::RunCommand: " << cmd);
    return system(cmd.c_str());
}

// popen 으로 stdout 첫 줄을 max_len-1 바이트까지 읽는다.
// popen 실패나 빈 출력은 모두 빈 문자열로 접힌다 — 호출부가
// "unknown"(status) / -1(exit code) 로 변환한다.
std::string ContainerController::CaptureCommand(const std::string& cmd, size_t max_len) {
    LOG_DEBUG("ContainerController::CaptureCommand: " << cmd);

    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe) {
        return "";
    }

    std::vector<char> buf(max_len, '\0');
    if (fgets(buf.data(), static_cast<int>(max_len), pipe) == nullptr) {
        buf[0] = '\0';
    }
    pclose(pipe);

    return std::string(buf.data());
}

} // namespace adsw_manager
} // namespace ros2
