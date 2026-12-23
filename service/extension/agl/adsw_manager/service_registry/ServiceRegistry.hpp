#ifndef SERVICE_REGISTRY_HPP_
#define SERVICE_REGISTRY_HPP_

#include "lifecycle/UpdateServiceListRequest.hpp"
#include "common/AppUtils.hpp"

#include <string>
#include <vector>
#include <optional>
#include <map>

namespace adsw_manager::agl {

// yaml 값의 `${VAR}` / `${VAR:-default}` 를 환경변수로 치환한다.
//
// 서비스 목록의 정본을 컨테이너 이미지에 두기 위한 장치다 — 보드마다 다른 값
// (호스트 docker gid, 런타임 uid)만 환경변수로 빼면 목록 자체는 모든 보드에서
// 같아진다. AGL 쪽 AppController::RunDocker 는 fork+execvp 로 셸을 거치지 않아
// (ros2 쪽 system() 과 달리) 확장이 공짜가 아니므로 로드 시 여기서 처리한다.
//
// 규칙은 셸과 같다: 미정의 또는 빈 값이면 `:-default`, default 도 없으면 빈 문자열.
// 헤더에 노출한 이유는 단위 테스트 때문이다 — 잘못 확장하면 gid 가 조용히 틀려
// 런처가 docker.sock 접근을 잃는다.
std::string ExpandEnvVars(const std::string& in);

// k3s 워크로드 항목의 실행 모드 — "k3s" 또는 "docker" (AppDockerInfo::workload_mode).
// 모드 파일(HMI Settings) > 보드 환경 OSS_WORKLOAD_MODE > 항목의 workload_mode > "docker".
// 알 수 없는 값은 경고 후 "docker" — k3s 는 명시한 보드만 쓴다(종전 동작이 기본).
// 쓸 때마다 푼다 — 모드 파일은 운영 중에 바뀌고(Settings), 바뀐 다음 주기부터 따른다.
std::string ResolveWorkloadMode(const std::string& entry_value);

// 모드 파일 — Settings 의 다른 값(Domain ID)과 같은 도메인 파일이다. hmi_launcher Settings 가 쓰고
// (원격 보드는 domain_agent 가 받아 쓴다) adsw_manager 가 읽는다(호스트 /opt/mmf/config/domain.env →
// 컨테이너 /mmf-config). 환경변수로 주지 않는 이유: 환경은 컨테이너를 재생성해야 바뀌지만 모드는
// Settings 에서 바로 바꿀 수 있어야 한다. 경로는 MMF_DOMAIN_ENV_FILE 로 바꾼다.
inline constexpr const char* kDefaultDomainEnvFile = "/mmf-config/domain.env";
// 옛 모드 파일 (2026-10-27 한 날만 쓰던 위치) — 옮기는 동안 도메인 파일에 키가 없으면 읽어 준다.
// 경로는 MMF_WORKLOAD_ENV_FILE 로 바꾼다.
inline constexpr const char* kLegacyWorkloadEnvFile = "/mmf-config/workload.env";
// 도메인 파일(없으면 옛 모드 파일)의 OSS_WORKLOAD_MODE 값. 둘 다 없으면 빈 문자열.
std::string ReadWorkloadModeFile();

    struct AppDockerInfo {
        std::string image;
        std::vector<std::string> extra_args;
        std::vector<std::string> command_args;

        // 관찰 전용(observe-only) 항목.
        //
        // 왜 필요한가: oss-mmf-ext-agl 같은 **인프라 컨테이너**는 호스트의
        // run 스크립트/compose 가 만들고 소유한다. lfc_monitor 에 상태는
        // 보이게 하고 싶지만(운영자가 코어가 살아있는지 봐야 한다), 그 수명을
        // adsw_manager 가 쥐면 안 된다:
        //   · 자동 복구가 걸리면 우리 yaml 인자로 `docker run` 해 **호스트가
        //     의도한 것과 다른 컨테이너**를 만들 수 있다 (인자 정본은 run 스크립트다)
        //   · ext-agl 은 adsw_manager 자신이 도는 컨테이너다 — stop 은 자기 자신을 죽인다
        // image 는 채워 두되(그래야 컨테이너 카드로 발행되고 docker inspect 로
        // 실상태를 읽는다) 제어 경로만 막는다. domain_agent 와 같은 경계 판단:
        // "상태를 읽을 권한과 서비스를 죽일 권한은 다르다".
        bool observe_only = false;

        // "k3s 우선 · docker 대체" — 비어 있으면 종전처럼 docker 로만 띄운다.
        //
        // 값은 k3s 워크로드 이름(deploy/k3s/<이름>, 예: hmi-launcher)이다. 차량 클러스터의
        // server 가 다른 보드(151)라 그 보드 없이 부팅하면 kubelet 이 뜨지 못해 Pod 가 없다.
        // 그때만 이 항목의 docker 설정으로 대신 띄운다. 판단은 k8s API 가 아니라 호스트의
        // 파일 잠금으로 한다 — API 가 없는 바로 그 상황을 다루기 때문이다 (AppController.cpp).
        std::string k3s_workload;
        // claim 이 이만큼 비어 있어야 대체 기동한다. OTA 의 Pod 교체(Recreate) 동안
        // claim 이 잠깐 비는 것을 장애로 오인하지 않도록 교체 시간보다 길게 둔다.
        int k3s_grace_sec = 90;
        // 대체 기동 때 잠금 가드 뒤에 실행할 원래 ENTRYPOINT. 가드를 끼우려고
        // --entrypoint 를 /bin/bash 로 바꾸므로 이미지의 ENTRYPOINT 를 여기 적는다.
        std::string entrypoint;
        // k3s_workload 가 있는 항목을 어떻게 돌릴지 (ResolveWorkloadMode 로 푼다):
        //   k3s    — 위의 "k3s 우선 · docker 대체"
        //   docker — adsw_manager 가 종전처럼 docker 로만 돌린다(부팅 때 바로, 이미지는 image).
        //            Pod 가 이 보드에 배치돼도 guard.sh 가 <W>.mode 를 보고 기다리기만 한다.
        std::string workload_mode;
    };

    class ServiceRegistry {

        public:
            virtual bool Initialize(const std::string& config_path = "");

            virtual std::vector<lifecyclemgr::Service> GetAppList() const;
            virtual std::optional<std::pair<lifecyclemgr::Service, lifecyclemgr::ServiceState>> GetAppInfo(const std::string& app_name) const;
            virtual std::vector<std::pair<std::string, lifecyclemgr::ServiceState>> GetNameStatePairs() const;
            virtual lifecyclemgr::ServiceState GetAppState(const std::string& app_name) const;
            virtual std::optional<AppDockerInfo> GetDockerInfo(const std::string& app_name) const;

            void AddApp(const lifecyclemgr::Service& info);
            void AddApp(const lifecyclemgr::Service& info, lifecyclemgr::ServiceState init_state);
            void RemoveApp(const std::string& app_name);
            virtual void UpdateAppState(const std::string& app_name, lifecyclemgr::ServiceState state);

            virtual ~ServiceRegistry() = default;

        private:
            std::map<lifecyclemgr::Service, lifecyclemgr::ServiceState> app_list_;
            std::map<std::string, AppDockerInfo> docker_info_;

            bool LoadFromYaml(const std::string& path);

    };

} // namespace adsw_manager::agl

#endif
