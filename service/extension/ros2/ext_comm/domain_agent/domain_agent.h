// domain_agent — 다른 호스트의 HMI Settings 가 정한 도메인을 이 호스트의
// 도메인 파일에 반영하는 데몬.
//
// 왜 필요한가
// ------------
// hmi_launcher 는 **자기가 도는 호스트의** `domain.env` 만 쓴다. 그런데 Autoware /
// MMF core / ext-ros2 는 다른 호스트(차량 컴퓨트)에서 돌기 때문에, HMI 보드에서
// 도메인을 바꿔도 그쪽 호스트는 옛 값을 그대로 쓴다. 실측 2026-09-04: 81 보드
// Settings 를 5/5 로 저장했으나 151 보드는 42/42 로 남았다.
//
// 이 데몬이 그 경로를 잇는다:
//
//   hmi_launcher(81) --ws--> rosbridge(151) --ROS 평면--> domain_agent(151)
//                                                          → /opt/mmf/config/domain.env
//
// 같은 토픽으로 워크로드 실행 모드(`OSS_WORKLOAD_MODE=k3s|docker`)도 받아 같은 domain.env 에
// 쓴다 — 보드 모드 역시 HMI Settings 에서 고르고 다른 호스트로 따라가야 한다. 한 파일에 두 종류가
// 있으므로 쓸 때마다 현재 파일과 합친다(MergeDomainEnv).
//
// 왜 ROS 평면인가: 명령이 오는 길이 rosbridge 이고, rosbridge 는 rmw 가
// `ROS_DOMAIN_ID` 에 올린다. 또 이 명령은 **도메인을 바꾸기 전** 도메인으로 도착해야
// 하므로(바꾼 뒤엔 서로 안 보인다) 현재 ROS 평면에 붙는 것이 맞다.
//
// 하지 않는 일 (경계)
// -------------------
// 컨테이너를 재기동하지 않는다. 도메인은 프로세스 시작 시에만 읽히므로 반영에는
// 재생성이 필요하지만, 설정 파일을 쓰는 권한과 서비스를 죽이는 권한은 다르다.
// 컨테이너 제어는 lifecycle_mgr / adsw_manager 의 책임이고, 사용자에게는 런처가
// "재생성 필요" 를 알린다(MmfRestarter). 이 데몬은 **사실을 파일에 남기고 상태를
// 되돌려 줄 뿐**이다.
#pragma once

#include <fastdds/dds/domain/DomainParticipant.hpp>
#include <fastdds/dds/publisher/DataWriter.hpp>
#include <fastdds/dds/publisher/Publisher.hpp>
#include <fastdds/dds/subscriber/DataReader.hpp>
#include <fastdds/dds/subscriber/DataReaderListener.hpp>
#include <fastdds/dds/subscriber/Subscriber.hpp>
#include <fastdds/dds/xtypes/dynamic_types/DynamicType.hpp>

#include <memory>
#include <mutex>
#include <string>

// 도메인 ID 유효 범위 (ROS 2 / Fast-DDS 공통).
constexpr int kMinDomainId = 0;
constexpr int kMaxDomainId = 232;

// 파싱 결과. ok=false 면 payload 를 신뢰할 수 없다 — 파일을 건드리지 않는다.
struct DomainRequest {
    bool ok = false;
    int dds = -1;
    int ros = -1;
    std::string error;
};

// `KEY=VALUE` 줄들에서 DDS_DOMAIN_ID / ROS_DOMAIN_ID 를 뽑는다.
//
// 와이어 포맷을 도메인 파일과 **같은 형식**으로 둔 이유: 런처가 자기 호스트에 쓰는
// 내용을 그대로 보내면 되고, 사람이 로그만 봐도 무엇이 오갔는지 안다. 단 받은
// 문자열을 파일에 그대로 쓰지는 않는다 — 값만 취해 정규 형식으로 다시 쓴다
// (원격이 보낸 임의 텍스트가 이 호스트의 설정 파일이 되면 안 된다).
//
// 두 키가 모두 있어야 ok=true. 하나만 바꾸는 부분 갱신은 지원하지 않는다 —
// 절반만 적용된 도메인 상태를 만들지 않기 위한 의도적 제약이다.
DomainRequest ParseDomainRequest(const std::string& payload);

// 워크로드 실행 모드 요청 — `OSS_WORKLOAD_MODE=k3s|docker`. 도메인 요청과 같은 토픽으로 온다.
// present=false 면 모드 요청이 아니다(도메인 요청으로 처리한다).
struct WorkloadModeRequest {
    bool present = false;
    bool ok = false;
    std::string mode;
    std::string error;
};
WorkloadModeRequest ParseWorkloadModeRequest(const std::string& payload);

// 도메인 파일 본문을 만든다 (hmi_launcher 가 쓰는 것과 같은 형식). [mode] 가 비면 모드 줄을 쓰지
// 않는다(= 보드 환경 > 서비스 목록 > docker). 모드는 adsw_manager 가 매 주기 읽으므로 도메인과 달리
// 컨테이너 재생성이 필요 없다.
std::string RenderDomainEnv(int dds, int ros, const std::string& mode);

// 현재 도메인 파일 [current] 에 한쪽 요청만 반영한 본문 — [domain] 이나 [mode] 중 null 인 쪽은
// 현재 값을 그대로 둔다. 도메인 파일을 못 읽으면 [fallback_*](이 프로세스가 도는 도메인)을 쓴다.
// 알려진 세 키 밖의 줄은 남기지 않는다 — 받은 텍스트처럼 파일도 정규 형식으로만 쓴다.
std::string MergeDomainEnv(const std::string& current, const DomainRequest* domain,
                           const std::string* mode, int fallback_dds, int fallback_ros);

// 도메인 파일(·옛 모드 파일) 본문을 상태 토픽의 파일 요약으로 만든다 —
// "file_dds=..;file_ros=..;file_mode=..". 읽을 수 없는 값은 "?".
// 모드는 [domain_env], 없으면 [workload_env] — adsw_manager 가 읽는 순서와 같다.
// 런처는 file_mode 를 차량 단위 모드의 기준으로 삼는다(hmi_launcher WorkloadModeStore).
std::string SummarizeConfigFiles(const std::string& domain_env, const std::string& workload_env);

// [path] 에 원자적으로 쓴다: 같은 디렉토리 임시파일 → rename.
// 읽는 쪽(run 스크립트/compose)이 반쯤 쓰인 파일을 보는 일이 없어야 한다.
bool WriteFileAtomic(const std::string& path, const std::string& body, std::string* err);

// 호스트 경로에 docker.sock 을 경유해 쓴다.
//
// 왜 이 경로가 필요한가: 배포 요구가 **"컨테이너만 업데이트하면 동작"** 이다. 그런데
// 도메인 파일은 호스트에 있고, ext-ros2 에는 그 디렉토리 마운트가 없다(실측 2026-09-04:
// /dev/shm, docker.sock, ${SAVED_REGISTRY_BACKUP:-/dev/null}:/config 뿐). 새 마운트를
// 요구하면 호스트 compose/run 스크립트를 함께 고쳐야 하므로 요구를 못 맞춘다.
//
// docker.sock 은 이미 마운트돼 있다 — adsw_manager 가 호스트 컨테이너를 만들기 위해
// 그렇게 설계됐다. 같은 통로로 짧게 뜨는 컨테이너에 호스트 디렉토리를 붙여 쓴다.
// 본문은 **stdin 으로** 넘긴다(명령 문자열에 넣지 않는다) → payload 로 인한 셸 주입 없음.
//
// [image] 는 헬퍼로 쓸 이미지. 자기 이미지를 쓰면 보드에 반드시 존재한다.
bool WriteFileViaDocker(const std::string& host_path, const std::string& body,
                        const std::string& image, std::string* err);

// 호스트 파일을 docker.sock 경유로 읽는다 (마운트 없는 배포의 상태 관측용).
std::string ReadFileViaDocker(const std::string& host_path, const std::string& image);

// 잘 알려진 컨테이너 이름으로 자기 이미지를 찾는다 (MMF_SELF_CONTAINER, 기본
// oss-mmf-ext-ros2). 실패하면 빈 문자열 — 호출부가 이유를 상태로 알린다.
std::string DiscoverSelfImage();

class DomainAgent;

// 수신 리스너 — 샘플 하나를 받아 DomainAgent 에 넘긴다.
class DomainSetListener : public eprosima::fastdds::dds::DataReaderListener {
  public:
    DomainSetListener(eprosima::fastdds::dds::DynamicType::_ref_type type, DomainAgent* agent);
    void on_data_available(eprosima::fastdds::dds::DataReader* reader) override;

  private:
    eprosima::fastdds::dds::DynamicType::_ref_type type_;
    DomainAgent* agent_;
};

// ROS 평면에 붙어 도메인 변경 요청을 받고, 결과 상태를 되돌려 발행한다.
class DomainAgent {
  public:
    // [idl_root] 는 std_msgs/String.idl 을 찾을 루트, [env_path] 는 쓸 도메인 파일.
    bool Initialize(const std::string& idl_root, const std::string& env_path);

    // payload 를 검증하고 도메인 파일(또는 모드 파일)에 반영한다. 성공/실패 모두 상태를 발행한다.
    void HandleRequest(const std::string& payload);

    // 현재 파일 내용 + 이 프로세스가 보는 도메인을 상태 토픽에 발행한다.
    void PublishState(const std::string& note);

    // 도메인 파일이 이 데몬을 거치지 않고 바뀌었으면(사람이 직접 고침 등) 상태를 다시 발행한다.
    //
    // 왜: 상태는 기동·요청 때만 발행되는 latch 라, 파일을 손으로 고치면 런처는 옛 값을 계속
    // 받는다. 런처가 이 값을 차량 단위 모드의 기준으로 삼으므로(151 실측 2026-12-01: 151 domain.env
    // 가 docker 로 바뀐 것을 HMI 가 한 달간 몰랐다) 파일이 바뀌면 다시 알려야 한다.
    // 마운트로 직접 읽을 수 있을 때만 본다 — docker 헬퍼 경유는 컨테이너를 띄우므로 주기 호출하기엔
    // 무겁다(그 배포에서는 기존대로 기동·요청 때만 발행). 다시 발행했으면 true.
    bool RepublishIfFilesChanged();

  private:
    eprosima::fastdds::dds::DomainParticipant* participant_ = nullptr;
    eprosima::fastdds::dds::Publisher*         publisher_   = nullptr;
    eprosima::fastdds::dds::Subscriber*        subscriber_  = nullptr;
    eprosima::fastdds::dds::DataWriter*        state_writer_ = nullptr;
    eprosima::fastdds::dds::DynamicType::_ref_type string_type_;
    std::unique_ptr<DomainSetListener> listener_;
    std::string env_path_;
    std::string workload_path_;

    // 컨테이너 경로에 직접, 안 되면 docker.sock 경유로 호스트 경로에 쓴다.
    // 돌려주는 값은 쓴 방법("direct"|"docker"), 실패면 빈 문자열.
    std::string WriteConfig(const std::string& path, const std::string& host_path,
                            const std::string& body, std::string* err);
    // 같은 두 통로로 읽는다 (상태 보고용).
    std::string ReadConfig(const std::string& path, const std::string& host_path);
    // 도메인 파일(·옛 모드 파일)의 요약. [direct_only] 면 마운트 경로만 읽고, 도메인 파일을
    // 못 읽으면 *ok=false.
    std::string ReadFilesSummary(bool direct_only, bool* ok);

    // PublishState 는 리스너 스레드(요청)와 main 루프(파일 변경 확인)에서 불린다.
    std::mutex state_mutex_;
    std::string last_files_;  // 마지막으로 발행한 파일 요약
};
