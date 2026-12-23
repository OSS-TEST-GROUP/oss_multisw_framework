#ifndef APP_CONTROLLER_HPP_
#define APP_CONTROLLER_HPP_

#include "service_registry/ServiceRegistry.hpp"

#include <chrono>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace adsw_manager::agl {

    class AppController {

        public:
            virtual bool Initialize();
            virtual bool LaunchApp(std::string app_name);
            virtual bool TerminateApp(std::string app_name);
            virtual bool IsAppRunning(std::string app_name);
            virtual bool CanControlApp(std::string app_name) const;
            virtual bool ShouldAutoRestartApp(std::string app_name) const;

            // ── k3s 우선 · docker 대체 (AppDockerInfo::k3s_workload) ──────────
            // 이 앱이 k3s 를 먼저 쓰는 항목인가 (k3s_workload 가 있고 모드가 k3s).
            virtual bool IsK3sPreferred(std::string app_name) const;
            // 이 보드의 모드를 <dir>/<워크로드>.mode 로 남긴다 — Pod 의 guard.sh 가 읽고,
            // docker 모드면 기다리기만 한다. 부팅 때와 모니터 주기마다 부른다 — 모드는 Settings 에서
            // 운영 중에 바뀐다(ReadWorkloadModeFile). 바뀌었을 때만 쓴다.
            virtual void PublishWorkloadMode(std::string app_name);
            // 모니터가 매 주기 부른다. k3s 가 맡고 있으면 docker 대체를 내리고, claim 이
            // grace 이상 비면 docker 로 띄운다. 돌려주는 값은 "지금 누군가 돌리고 있는가".
            virtual bool ReconcileK3sPreferred(std::string app_name);

            void SetServiceRegistry(ServiceRegistry* registry);

        private:
            using Clock = std::chrono::steady_clock;

            ServiceRegistry* service_registry_ {nullptr};
            std::set<std::string> manually_stopped_apps_;
            // claim 이 비기 시작한 시각 (워크로드별). 없으면 지금 k3s 가 맡고 있다.
            std::map<std::string, Clock::time_point> k3s_absent_since_;
            // 대체 이미지 동기화를 마지막으로 시도한 이미지와 시각 — 같은 것을 반복 pull 하지 않게.
            std::map<std::string, std::pair<std::string, Clock::time_point>> image_sync_tried_;
            // 앱별로 마지막에 <W>.mode 에 쓴 모드 — 매 주기 같은 값을 다시 쓰지 않게.
            std::map<std::string, std::string> published_mode_;
            // <W>.hold 가 있다고 이미 알린 앱 — 매 주기 같은 경고를 찍지 않게.
            std::set<std::string> held_apps_;

            std::optional<AppDockerInfo> GetDockerConfig(const std::string& app_name) const;
            int RunDocker(const std::vector<std::string>& args);
            int RunProgram(const std::vector<std::string>& argv);
            bool ReadDockerOutput(const std::string& cmd, std::string& out);

            bool UsesK3s(const AppDockerInfo& docker) const;
            bool IsK3sClaimed(const AppDockerInfo& docker) const;
            // Pod 의 guard.sh 가 살아 있는가(기다리는 중 포함) — <W>.pod 배타 잠금.
            bool IsK3sPodPresent(const AppDockerInfo& docker) const;
            // <W>.hold(운영자 정지 표식)를 지운다. 지웠으면 true.
            bool ReleaseHold(const AppDockerInfo& docker);
            // <W>.hold 가 생기거나 사라질 때 한 번 알린다.
            void WarnIfHeld(const std::string& app_name, const AppDockerInfo& docker);
            bool IsDockerRunning(const std::string& app_name);
            bool LaunchFallback(const std::string& app_name, const AppDockerInfo& docker);
            bool StopFallback(const std::string& app_name);
            void SyncFallbackImage(const AppDockerInfo& docker);
            std::vector<std::string> BuildFallbackRunArgs(const std::string& app_name,
                                                          const AppDockerInfo& docker,
                                                          const std::string& image) const;

    };

} // namespace adsw_manager::agl

#ifdef UNIT_TEST
namespace adsw_manager::agl::testhook {
  using ForkFn = pid_t(*)();
  using ExecvpFn = int(*)(const char*, char* const*);
  using WaitpidFn = pid_t(*)(pid_t, int*, int);
  using ExitFn = void(*)(int);

  void SetFork(ForkFn);
  void SetExecvp(ExecvpFn);
  void SetWaitpid(WaitpidFn);
  void SetExit(ExitFn);
  void ResetAll();
}
#endif

#endif
