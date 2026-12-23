#include "AppController.hpp"
#include "service_registry/ServiceRegistry.hpp"
#include <iostream>
#include <vector>
#include <string>
#include <cstring>
#include <cerrno>
#include <unistd.h>   // fork, execvp
#include <sys/wait.h> // waitpid
#include <cstdio>     // popen, fgets, pclose
#include <cstdlib>    // getenv
#include <algorithm>
#include <fcntl.h>    // open
#include <fstream>
#include <sys/file.h> // flock

using ForkFn = pid_t(*)();
using ExecvpFn = int(*)(const char*, char* const*);
using WaitpidFn = pid_t(*)(pid_t, int*, int);
using ExitFn = void(*)(int);

ForkFn g_fork = ::fork;
ExecvpFn g_execvp = ::execvp;
WaitpidFn g_waitpid = ::waitpid;
ExitFn g_exit = ::_exit;

pid_t Fork() { return g_fork(); }
int Execvp(const char* f, char* const* a) { return g_execvp(f, a); }
pid_t Waitpid(pid_t p, int* s, int o) { return g_waitpid(p, s, o); }
void ExitNow(int c) { g_exit(c); }

#ifdef UNIT_TEST
namespace adsw_manager::agl::testhook {
  void SetFork(ForkFn f){ g_fork=f; }
  void SetExecvp(ExecvpFn f){ g_execvp=f; }
  void SetWaitpid(WaitpidFn f){ g_waitpid=f; }
  void SetExit(ExitFn f){ g_exit=f; }
  void ResetAll(){ g_fork=::fork; g_execvp=::execvp; g_waitpid=::waitpid; g_exit=::_exit; }
}
#endif

namespace adsw_manager::agl
{
    namespace {
        constexpr const char* kDefaultImage = "registry.obigo.com/oss/oss-hmi-launcher:latest";

        const std::vector<std::string>& DefaultExtraArgs()
        {
            static const std::vector<std::string> args = {
                "-it",
                "--net=host",
                "--privileged",
                "--restart", "unless-stopped",
                "--cap-add", "NET_RAW",
                "--cap-add", "NET_ADMIN",
                "--device", "/dev/dri:/dev/dri",
                "-v", "/run/user/1001:/run/user/1001",
                "-v", "/usr/share/flutter:/usr/share/flutter:ro",
                "-v", "/tmp/models:/tmp/models:ro",
                "-v", "/usr/share/fonts:/usr/share/fonts:ro",
                "-v", "/etc/fonts:/etc/fonts:ro",
                "-v", "/root/oss/hmi_launcher_config.json:/etc/hmi_launcher/config.json:rw",
                "-e", "HMI_LAUNCHER_CONFIG=/etc/hmi_launcher/config.json"
            };
            return args;
        }

        // ── k3s 우선 · docker 대체의 호스트 규약 ─────────────────────────────
        //
        // 판단 근거는 k8s API 가 아니라 호스트 디스크의 **파일 잠금**이다. 대체가 필요한
        // 바로 그 순간(server 보드가 없어 kubelet 이 못 뜸)에는 API 도 없다. 잠금은 쥔
        // 프로세스가 죽으면 커널이 풀어 주므로 오래된 표식이 남지 않는다.
        //   <dir>/<워크로드>.claim  k3s Pod 가 살아 있는 동안 배타로 쥔다 ("k3s 가 맡았다")
        //   <dir>/<워크로드>.run    실제로 도는 쪽(Pod 든 docker 대체든)이 배타로 쥔다.
        //                           커널이 둘의 동시 실행을 막는다 — Pod 는 대체가 내려갈
        //                           때까지 이 잠금에서 기다린다 (deploy/k3s/<워크로드>)
        //   <dir>/<워크로드>.image  Pod 가 남기는 자기 이미지(digest) — 대체도 같은 버전으로
        //   <dir>/<워크로드>.synced 그 이미지를 docker 에 받아 두었다는 표시
        //   <dir>/<워크로드>.mode   이 보드의 모드(k3s|docker) — docker 면 Pod 는 기다리기만 한다
        //   <dir>/<워크로드>.hold   운영자 정지 표식(ros2 adsw_manager 가 lfc_monitor Stop 으로 남긴다).
        //                           있으면 Pod 는 기다리기만 한다. AGL 은 쓰지 않지만 Start 가 지운다 —
        //                           지울 쪽이 없으면 Pod 가 영영 넘겨받지 못한다(63 실측 2026-12-15:
        //                           12-04 의 표식이 남아 OTA 로 올린 버전이 뜨지 않았다)
        //   <dir>/<워크로드>.pod    guard.sh 가 사는 동안(기다리는 중 포함) 배타로 쥔다 — "Pod 는 있다"
        constexpr const char* kDefaultWorkloadDir = "/var/lib/oss-workload";

        // docker 대체 컨테이너의 ENTRYPOINT 앞에 끼우는 가드. run 잠금을 못 잡거나(다른
        // 쪽이 실행 중) k3s 가 claim 을 쥐고 있으면 띄우지 않고 끝난다. claim 확인은
        // 공유 잠금이라 adsw_manager 의 확인(공유)과 겹쳐도 서로 막지 않는다.
        constexpr const char* kFallbackGuard =
            "exec 9>>\"$OSS_WORKLOAD_DIR/$OSS_WORKLOAD.run\"; "
            "flock -n 9 || { echo \"[fallback] $OSS_WORKLOAD already running elsewhere\"; exit 0; }; "
            "if ! flock -s -n \"$OSS_WORKLOAD_DIR/$OSS_WORKLOAD.claim\" true; then "
            "echo \"[fallback] $OSS_WORKLOAD is claimed by k3s\"; exit 0; fi; "
            "echo \"[fallback] starting $OSS_WORKLOAD on docker\"; "
            "exec \"$@\"";

        // adsw_manager 가 직접 만드는 컨테이너(런처 등)의 로그 상한 — compose 의 x-logging 과 같은 값.
        // 도커 기본값은 무제한이고 이 컨테이너들은 compose 를 거치지 않는다(#318, 63 실측 2026-12-15).
        // extra_args 의 --log-opt 가 뒤에 오므로 목록에서 바꿀 수 있다.
        constexpr const char* kDockerLogOpts[] = {"--log-opt", "max-size=50m", "--log-opt", "max-file=5"};

        // 이미지 동기화를 같은 이미지로 다시 시도하기까지의 간격 (pull 실패 시 폭주 방지)
        constexpr auto kImageSyncRetry = std::chrono::minutes(10);

        std::string WorkloadDir()
        {
            const char* dir = std::getenv("OSS_WORKLOAD_DIR");
            return (dir != nullptr && *dir != '\0') ? dir : kDefaultWorkloadDir;
        }

        std::string FallbackTag(const std::string& workload)
        {
            // 로컬 전용 태그 — 레지스트리로 push 하지 않는다(:latest 규칙과 무관)
            return "oss-fallback/" + workload + ":current";
        }

        std::string ReadFirstLine(const std::string& path)
        {
            std::ifstream in(path);
            std::string line;
            std::getline(in, line);
            return line;
        }

        bool ExitedOk(int status)
        {
            return status >= 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
        }
    }

    void AppController::SetServiceRegistry(ServiceRegistry* registry) {
        service_registry_ = registry;
    }

    bool AppController::Initialize()
    {

        std::cout << "I am AppController!!" << std::endl;

        return true;
    }

    bool AppController::LaunchApp(std::string app_name) {
        const auto docker = GetDockerConfig(app_name);
        if (!docker.has_value()) {
            std::cout << "[AppController] " << app_name
                      << " is not Docker-controllable." << std::endl;
            return false;
        }
        if (docker->observe_only) {
            // 인프라 컨테이너 — 호스트 run 스크립트/compose 가 소유한다.
            // 여기서 만들면 우리 yaml 인자로 다른 컨테이너가 생긴다.
            std::cout << "[AppController] " << app_name
                      << " is observe-only; start is owned by the host."
                      << std::endl;
            return false;
        }
        // Start = 운영자 정지 해제 — 두 모드 공통(ros2 adsw_manager 와 같은 규약)
        const bool hold_released = !docker->k3s_workload.empty() && ReleaseHold(*docker);
        if (!docker->k3s_workload.empty() && !UsesK3s(*docker) && IsK3sClaimed(*docker)) {
            // docker 모드인데 Pod 가 아직 돈다(모드를 바꾸기 전에 뜬 Pod). 여기서 띄우면 두 벌이다.
            // 그 Pod 가 끝나면(ArgoCD 앱 삭제 등) 다음 Start·복구에서 docker 로 뜬다.
            std::cout << "[AppController] " << app_name << ": docker mode, but a k3s Pod still runs "
                      << docker->k3s_workload << " — not starting a second one" << std::endl;
            return true;
        }
        if (UsesK3s(*docker)) {
            // Start 요청은 운영자만 보내지 않는다 — lifecycle_mgr 가 복구 정책(ALWAYS)으로
            // NOT_RUNNING 을 보자마자 보낸다. 그대로 띄우면 부팅 직후(곧 뜰 Pod 와 경합)와
            // OTA 의 Pod 교체 몇 초 사이에도 docker 대체가 끼어든다(63 실측 2026-10-27:
            // 부팅 7 초 만에 대체가 떴다). 그래서 grace 는 여기서도 지킨다. 바로 띄우는 것은
            // 운영자가 Stop 한 뒤 다시 Start 할 때뿐이다.
            const bool operator_restart = manually_stopped_apps_.erase(app_name) != 0;
            if (IsK3sClaimed(*docker) || IsDockerRunning(app_name)) {
                return true;
            }
            if (hold_released && IsK3sPodPresent(*docker)) {
                // 표식 때문에 기다리던 Pod 가 곧(guard.sh 주기 1 초) 넘겨받는다. 여기서 대체를 띄우면
                // 바로 다시 내려야 한다.
                std::cout << "[AppController] " << app_name
                          << ": start released to the waiting k3s pod" << std::endl;
                return true;
            }
            const auto now = Clock::now();
            const auto since = k3s_absent_since_.try_emplace(app_name, now).first->second;
            if (!operator_restart && now - since < std::chrono::seconds(docker->k3s_grace_sec)) {
                std::cout << "[AppController] " << app_name
                          << ": start deferred — waiting for k3s (grace "
                          << docker->k3s_grace_sec << "s)" << std::endl;
                return true;  // 받아들였다 — grace 가 지나면 모니터가 대체를 띄운다
            }
            return LaunchFallback(app_name, *docker);
        }
        if (!docker->k3s_workload.empty()) {
            // docker 모드지만 k3s 워크로드가 있는 앱 — 대체와 같은 경로로 띄운다. 종전처럼
            // `docker start`·yaml 이미지로 띄우면 k3s(OTA)로 올린 버전이 아니라 옛 버전이 뜬다
            // (63 실측 2026-12-02: 모드 동기화가 없는 옛 launcher 가 떠 k3s 로 돌아오지 못했다).
            // LaunchFallback 은 Pod 가 마지막으로 돌린 이미지(oss-fallback/<w>:current)를 쓰고,
            // 멈춘 옛 컨테이너를 지운 뒤 --rm 으로 새로 만든다.
            if (IsDockerRunning(app_name)) {
                // 이미 돈다 — 종전 `docker start` 처럼 아무것도 하지 않는다(LaunchFallback 은 rm -f 로 갈아 끼운다)
                manually_stopped_apps_.erase(app_name);
                return true;
            }
            // k3s 경로와 달리 grace 판정이 없어 manual-stop 표시는 띄운 뒤에 지운다
            const bool ok = LaunchFallback(app_name, *docker);
            if (ok) {
                manually_stopped_apps_.erase(app_name);
            }
            return ok;
        }

        int st = RunDocker({"container", "inspect", app_name});
        bool exists = (st >= 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0);

        if (exists)
        {
            int rc = RunDocker({"start", app_name});
            const bool ok = (rc >= 0 && WIFEXITED(rc) && WEXITSTATUS(rc) == 0);
            if (ok) {
                manually_stopped_apps_.erase(app_name);
            }
            return ok;
        }

        std::vector<std::string> run_args = {"run", "-d"};
        run_args.insert(run_args.end(), std::begin(kDockerLogOpts), std::end(kDockerLogOpts));
        run_args.insert(run_args.end(), {"--name", app_name});
        for (const auto& arg : docker->extra_args) {
            run_args.push_back(arg);
        }
        run_args.push_back(docker->image);
        for (const auto& arg : docker->command_args) {
            run_args.push_back(arg);
        }

        int rc = RunDocker(run_args);

        const bool ok = (rc >= 0 && WIFEXITED(rc) && WEXITSTATUS(rc) == 0);
        if (ok) {
            manually_stopped_apps_.erase(app_name);
        }
        return ok;

        // If hmi_launcher becomes docker-compose-managed again, replace the
        // direct docker run block above with this guard.
        //
        // std::cout << "[AppController] " << app_name
        //           << " container does not exist. Start it with docker compose." << std::endl;
        // return false;

        // std::string cmd = "/usr/bin/flutter-auto -b /usr/share/flutter/" + app_name + "/3.24.2/release --xdg-shell-app-id " + app_name;
        // int result = std::system(cmd.c_str());

        // if(result == -1) {
        //     std::cout << "Command execution faile. system() returned -1." << std::endl;
        //     return false;
        // }

        // int exit_code = WEXITSTATUS(result);
        // if(exit_code == 0) {
        //     std::cout << app_name << " launched successfully." << std::endl;
        //     return true;
        // } else {
        //     std::cout << "Command execution failed (exit code: " << exit_code << ")" << std::endl;
        //     return false;
        // }
    }

    bool AppController::TerminateApp(std::string app_name)
    {
        const auto docker = GetDockerConfig(app_name);
        if (!docker.has_value()) {
            std::cout << "[AppController] " << app_name
                      << " is not Docker-controllable." << std::endl;
            return false;
        }
        if (docker->observe_only) {
            // ext-agl 은 adsw_manager 자신이 도는 컨테이너다 — stop 은 자살이다.
            std::cout << "[AppController] " << app_name
                      << " is observe-only; stop is owned by the host."
                      << std::endl;
            return false;
        }
        if (UsesK3s(*docker)) {
            // 멈출 수 있는 것은 docker 대체뿐이다. k3s 쪽은 ArgoCD(OTA)가 소유한다.
            if (IsDockerRunning(app_name)) {
                const bool ok = StopFallback(app_name);
                if (ok) {
                    manually_stopped_apps_.insert(app_name);
                }
                return ok;
            }
            if (IsK3sClaimed(*docker)) {
                std::cout << "[AppController] " << app_name
                          << " runs on k3s; stop is owned by ArgoCD/OTA." << std::endl;
                return false;
            }
            manually_stopped_apps_.insert(app_name);  // 아무것도 안 돈다 — 자동 대체만 막는다
            return true;
        }

        int rc = RunDocker({"stop", app_name});
        const bool ok = (rc >= 0 && WIFEXITED(rc) && WEXITSTATUS(rc) == 0);
        if (ok) {
            manually_stopped_apps_.insert(app_name);
        }
        return ok;

        // std::string cmd = "pkill flutter-auto";
        // int result = std::system(cmd.c_str());

        // if(result == -1) {
        //     std::cout << "Command execution failed. system() returned -1." << std::endl;
        //     return false;
        // }

        // int exit_code = WEXITSTATUS(result);
        // if(exit_code == 0) {
        //     std::cout << app_name << " terminated successfully." << std::endl;
        //     return true;
        // } else {
        //     std::cout << "Command execution failed (exit code: " << exit_code << ")" << std::endl;
        //     return false;
        // }
    }

    bool AppController::IsAppRunning(std::string app_name)
    {
        const auto docker = GetDockerConfig(app_name);
        if (!docker.has_value()) {
            return false;
        }
        // 모드와 무관하게 Pod 가 돌면 돌고 있는 것이다 (docker 모드에서도 — 위 LaunchApp 참조)
        if (!docker->k3s_workload.empty() && IsK3sClaimed(*docker)) {
            return true;
        }
        return IsDockerRunning(app_name);
    }

    bool AppController::IsDockerRunning(const std::string& app_name)
    {
        std::string out;
        if (!ReadDockerOutput(
                "docker inspect -f '{{.State.Running}}' " + app_name + " 2>/dev/null",
                out))
        {
            return false;
        }

        return (out.find("true") != std::string::npos);

        // const std::string unit = ToServiceUnit(app_name);

        // std::string state;
        // bool exists = false;
        // if (!GetUnitActiveStateSystem(unit, state, exists))
        // {
        //     std::cerr << "[systemctl] failed to query ActiveState for " << unit << "\n";
        //     return false;
        // }
        // if (!exists)
        // {
        //     std::cout << unit << " is not loaded (system unit not found).\n";
        //     return false;
        // }
        
        // if (state == "active" || state == "activating")
        // {
        //     std::cout << "AppController::IsAppRunning -> " << unit
        //               << " state=" << state << " (system)\n";
        //     return true;
        // }
        // std::cout << unit << " state=" << state << " (not running, system)\n";
        // return false;

        // // std::string cmd = "ps -a | grep -q " + app_name;
        // // int result = std::system(cmd.c_str());

        // // if(result == -1) {
        // //     std::cout << "Command execution failed: system() returned -1." << std::endl;
        // //     return false;
        // // }

        // // int exit_code = WEXITSTATUS(result);
        // // if(exit_code == 0) {
        // //     std::cout << "AppController::IsAppRunning" << std::endl;
        // //     return true;
        // // } else if (exit_code == 1) {
        // //     std::cout << app_name << " is not running." << std::endl;
        // //     return false;
        // // }
        // // std::cout << "Subcommand failed  (exit code: " << exit_code << ")" << std::endl;
        // // return false;
    }

    bool AppController::CanControlApp(std::string app_name) const
    {
        const auto docker = GetDockerConfig(app_name);
        // observe_only 항목은 상태만 읽고 제어하지 않는다 (AppDockerInfo 주석 참조).
        // IsAppRunning 은 이 게이트를 쓰지 않으므로 docker inspect 상태 보고는 계속된다.
        return docker.has_value() && !docker->observe_only;
    }

    bool AppController::ShouldAutoRestartApp(std::string app_name) const
    {
        return CanControlApp(app_name) &&
               manually_stopped_apps_.find(app_name) == manually_stopped_apps_.end();
    }

    bool AppController::IsK3sPreferred(std::string app_name) const
    {
        const auto docker = GetDockerConfig(app_name);
        return docker.has_value() && !docker->observe_only && UsesK3s(*docker);
    }

    void AppController::PublishWorkloadMode(std::string app_name)
    {
        const auto docker = GetDockerConfig(app_name);
        if (!docker.has_value() || docker->k3s_workload.empty()) {
            return;
        }
        // 디렉토리는 만들지 않는다 — 마운트되지 않은 보드(k3s 를 안 쓰는 보드)에선 쓸 곳이 없다
        const std::string path = WorkloadDir() + "/" + docker->k3s_workload + ".mode";
        const std::string mode = ResolveWorkloadMode(docker->workload_mode);
        // 모니터가 매 주기 부른다 — 바뀌었을 때만 쓴다. 파일을 누가 지웠으면 다시 쓴다.
        if (published_mode_[app_name] == mode && ReadFirstLine(path) == mode) {
            return;
        }
        std::ofstream out(path, std::ios::trunc);
        if (!out) {
            return;
        }
        out << mode << '\n';
        published_mode_[app_name] = mode;
        std::cout << "[AppController] " << app_name << ": workload mode " << mode << std::endl;
    }

    bool AppController::UsesK3s(const AppDockerInfo& docker) const
    {
        return !docker.k3s_workload.empty() && ResolveWorkloadMode(docker.workload_mode) == "k3s";
    }

    bool AppController::ReconcileK3sPreferred(std::string app_name)
    {
        const auto docker = GetDockerConfig(app_name);
        if (!docker.has_value() || !UsesK3s(*docker)) {
            return IsAppRunning(app_name);
        }
        const auto now = Clock::now();

        if (IsK3sClaimed(*docker)) {
            k3s_absent_since_.erase(app_name);
            if (IsDockerRunning(app_name)) {
                // k3s 가 돌아왔다 — Pod 는 run 잠금에서 대체가 내려가기를 기다리고 있다.
                std::cout << "[AppController] " << app_name
                          << ": k3s claimed it — stopping the docker fallback" << std::endl;
                StopFallback(app_name);
            }
            SyncFallbackImage(*docker);
            return true;
        }

        const auto since = k3s_absent_since_.try_emplace(app_name, now).first->second;
        WarnIfHeld(app_name, *docker);
        if (IsDockerRunning(app_name)) {
            return true;
        }
        if (manually_stopped_apps_.count(app_name) != 0) {
            return false;
        }
        if (now - since < std::chrono::seconds(docker->k3s_grace_sec)) {
            return false;  // OTA 교체 중이거나 kubelet 이 아직 뜨는 중일 수 있다
        }
        std::cout << "[AppController] " << app_name << ": no k3s claim for "
                  << docker->k3s_grace_sec << "s — starting the docker fallback" << std::endl;
        return LaunchFallback(app_name, *docker);
    }

    bool AppController::IsK3sClaimed(const AppDockerInfo& docker) const
    {
        // 공유 잠금을 시도해 본다. Pod 가 배타로 쥐고 있으면 EWOULDBLOCK.
        // O_CREAT 를 쓰지 않는다 — 파일이 없으면 Pod 가 한 번도 뜨지 않은 것이다.
        const std::string path = WorkloadDir() + "/" + docker.k3s_workload + ".claim";
        const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            return false;
        }
        const bool held = (::flock(fd, LOCK_SH | LOCK_NB) != 0 && errno == EWOULDBLOCK);
        ::close(fd);  // 잡았다면 닫으면서 풀린다
        return held;
    }

    bool AppController::IsK3sPodPresent(const AppDockerInfo& docker) const
    {
        // guard.sh 가 사는 동안 배타로 쥐는 <W>.pod — IsK3sClaimed 와 같은 방식으로 본다
        const std::string path = WorkloadDir() + "/" + docker.k3s_workload + ".pod";
        const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            return false;
        }
        const bool held = (::flock(fd, LOCK_SH | LOCK_NB) != 0 && errno == EWOULDBLOCK);
        ::close(fd);
        return held;
    }

    bool AppController::ReleaseHold(const AppDockerInfo& docker)
    {
        const std::string path = WorkloadDir() + "/" + docker.k3s_workload + ".hold";
        if (::unlink(path.c_str()) == 0) {
            std::cout << "[AppController] " << docker.k3s_workload
                      << ": operator hold released (" << path << ")" << std::endl;
            return true;
        }
        if (errno != ENOENT) {
            std::cerr << "[AppController] cannot remove " << path << ": " << strerror(errno) << "\n";
        }
        return false;
    }

    void AppController::WarnIfHeld(const std::string& app_name, const AppDockerInfo& docker)
    {
        // 모니터 주기(1 초)마다 불린다 — 표식이 생기거나 사라질 때만 알린다
        const bool held =
            ::access((WorkloadDir() + "/" + docker.k3s_workload + ".hold").c_str(), F_OK) == 0;
        if (held == (held_apps_.count(app_name) != 0)) {
            return;
        }
        if (held) {
            held_apps_.insert(app_name);
            std::cout << "[AppController] " << app_name << ": " << docker.k3s_workload
                      << ".hold exists — the k3s pod waits; Start (lfc_monitor) releases it" << std::endl;
        } else {
            held_apps_.erase(app_name);
        }
    }

    std::vector<std::string> AppController::BuildFallbackRunArgs(const std::string& app_name,
                                                                 const AppDockerInfo& docker,
                                                                 const std::string& image) const
    {
        const std::string dir = WorkloadDir();
        // --rm: 멈추면 사라진다. 다음 대체 기동은 언제나 그때의 이미지·인자로 새로 만든다
        // (`docker start` 로 옛 컨테이너를 되살리면 옛 인자·옛 이미지가 그대로다).
        std::vector<std::string> args = {"run", "-d", "--rm"};
        args.insert(args.end(), std::begin(kDockerLogOpts), std::end(kDockerLogOpts));
        args.insert(args.end(), {
            "--name", app_name,
            "-v", dir + ":" + dir,
            "-e", "OSS_WORKLOAD=" + docker.k3s_workload,
            "-e", "OSS_WORKLOAD_DIR=" + dir,
        });
        for (size_t i = 0; i < docker.extra_args.size(); ++i) {
            const std::string& arg = docker.extra_args[i];
            // --restart 는 --rm 과 함께 쓸 수 없고, 재기동은 adsw_manager 가 맡는다.
            // 무엇보다 docker 가 부팅 때 스스로 되살리면 k3s Pod 와 경합한다.
            if (arg == "--restart") {
                ++i;
                continue;
            }
            if (arg.rfind("--restart=", 0) == 0) {
                continue;
            }
            args.push_back(arg);
        }
        args.insert(args.end(), {"--entrypoint", "/bin/bash", image,
                                 "-c", kFallbackGuard, "oss-fallback"});
        if (!docker.entrypoint.empty()) {
            args.push_back(docker.entrypoint);
        }
        args.insert(args.end(), docker.command_args.begin(), docker.command_args.end());
        return args;
    }

    bool AppController::LaunchFallback(const std::string& app_name, const AppDockerInfo& docker)
    {
        // 마지막으로 k3s 가 돌린 이미지를 받아 두었으면 그것을 쓴다 — 대체도 같은 버전이다.
        std::string image = docker.image;
        const std::string tag = FallbackTag(docker.k3s_workload);
        if (ExitedOk(RunDocker({"image", "inspect", tag}))) {
            image = tag;
        }
        // 같은 이름의 멈춘 컨테이너(--rm 이전에 만든 것)가 남아 있으면 run 이 이름 충돌로 실패한다.
        if (ExitedOk(RunDocker({"container", "inspect", app_name}))) {
            RunDocker({"rm", "-f", app_name});
        }
        const bool ok = ExitedOk(RunDocker(BuildFallbackRunArgs(app_name, docker, image)));
        if (!ok) {
            std::cerr << "[AppController] docker fallback failed: " << app_name
                      << " (" << image << ")\n";
        }
        return ok;
    }

    bool AppController::StopFallback(const std::string& app_name)
    {
        return ExitedOk(RunDocker({"stop", "-t", "10", app_name}));
    }

    void AppController::SyncFallbackImage(const AppDockerInfo& docker)
    {
        const std::string dir = WorkloadDir();
        const std::string& workload = docker.k3s_workload;
        const std::string ref = ReadFirstLine(dir + "/" + workload + ".image");
        const std::string marker = dir + "/" + workload + ".synced";
        if (ref.empty() || ReadFirstLine(marker) == ref) {
            return;
        }
        const auto now = Clock::now();
        const auto tried = image_sync_tried_.find(workload);
        if (tried != image_sync_tried_.end() && tried->second.first == ref &&
            now - tried->second.second < kImageSyncRetry) {
            return;
        }
        image_sync_tried_[workload] = {ref, now};
        std::cout << "[AppController] syncing the docker fallback image of " << workload
                  << " to " << ref << std::endl;
        // pull 은 오래 걸릴 수 있어 백그라운드로 돌린다 — 모니터 주기(1 초)를 막지 않는다.
        // 이미지 이름은 인자로만 넘겨 셸 해석을 거치지 않는다.
        RunProgram({"sh", "-c",
                    "(docker pull \"$1\" && docker tag \"$1\" \"$2\" && "
                    "printf '%s\\n' \"$1\" > \"$3\") >/dev/null 2>&1 &",
                    "oss-fallback-sync", ref, FallbackTag(workload), marker});
    }

    std::optional<AppDockerInfo> AppController::GetDockerConfig(const std::string& app_name) const
    {
        if (!service_registry_) {
            AppDockerInfo docker;
            docker.image = kDefaultImage;
            docker.extra_args = DefaultExtraArgs();
            docker.command_args = {"hmi_launcher"};
            return docker;
        }

        auto info = service_registry_->GetDockerInfo(app_name);
        if (!info || info->image.empty()) {
            return std::nullopt;
        }

        return info;
    }

    int AppController::RunDocker(const std::vector<std::string> &args)
    {
        std::vector<std::string> argv = {"docker"};
        argv.insert(argv.end(), args.begin(), args.end());
        return RunProgram(argv);
    }

    int AppController::RunProgram(const std::vector<std::string> &program_argv)
    {
        std::vector<char *> argv;
        argv.reserve(program_argv.size() + 1);
        for (const auto &a : program_argv)
            argv.push_back(const_cast<char *>(a.c_str()));
        argv.push_back(nullptr);

        pid_t pid = Fork();
        //pid_t pid = fork();
        if (pid < 0)
        {
            std::cerr << "[AppController] fork failed: " << strerror(errno) << "\n";
            return -1;
        }

        if (pid == 0)
        {
            // execvp("docker", argv.data());
            // perror("[AppController] execvp failed");
            // _exit(127);
            Execvp(argv[0], argv.data());
            perror("[AppController] execvp failed");
            ExitNow(127);
        }

        int status = 0;
        //if (waitpid(pid, &status, 0) < 0)
        if (Waitpid(pid, &status, 0) < 0)
        {
            std::cerr << "[AppController] waitpid failed: " << strerror(errno) << "\n";
            return -1;
        }

        return status;
    }

    bool AppController::ReadDockerOutput(const std::string &cmd, std::string &out)
    {

        out.clear();

        FILE *pipe = popen(cmd.c_str(), "r");
        if (!pipe)
        {
            std::cerr << "[docker] popen failed: " << strerror(errno) << "\n";
            return false;
        }

        char buf[256];
        while (fgets(buf, sizeof(buf), pipe))
        {
            out.append(buf);
        }

        pclose(pipe);
        return true;
    }

}
