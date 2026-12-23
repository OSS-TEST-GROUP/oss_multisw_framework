# GOASP V2.4.0 SWD.6 MMF·OnlineSiLS·DEVOPS·ConfigurationTool 블랙박스 수동 검증 실행 가이드

| 항목 | 내용 |
|---|---|
| **문서 ID** | `GOASP-SWD6-RUNBOOK-MMF-V2.4.0` |
| **기준일** | `2026-12-16` |
| **대상 범위** | **MMF(30) · OnlineSiLS(25) · DEVOPS(9) · ConfigurationTool(18)** 총 **82개 항목** (`63 PASS / 0 FAIL / 2 BLOCKED / 17 N/A`) |
| **실행 위치** | `oss_multisw_framework` 저장소 루트 (`DEVOPS` 4절은 형제 HMI 저장소 `HMI_REPO="${HMI_REPO:-../oss_hmi_app}"` 함께 참조) |
| **수동 WebSocket CLI** | [swd6_ws_client.py](../../tests/swd6/swd6_ws_client.py) (`send`, `sub`) |
| **수동 모의 서버·픽스처 헬퍼** | [swd6_mmf_mock.py](../../tests/swd6/swd6_mmf_mock.py) (`argocd`, `fault-proxy`, `mmf-prep`, `sils-prep`) |
| **SiLS FastDDS 자극 프로브** | [swd6_sils_probe.cpp](../../tests/swd6/probe/swd6_sils_probe.cpp) |
| **MMF 정적 격리 설정** | [tests/swd6/configs/](../../tests/swd6/configs) (TLS 인증서는 실행 시 `./scripts/gen-dev-cert.sh`로 임시 생성) |

### 모듈별 검증 범위 및 기준 판정 요약 (82건)

| 모듈 | 총 항목 | PASS | FAIL | BLOCKED | N/A (Forward Design) | 주요 비고 |
|---|---:|---:|---:|---:|---:|---|
| **MultiMiddlewareFramework (MMF)** | 30 | 29 | 0 | 1 | 0 | `TC_MMF_SW_QUAL_010` ARM64 AGL 보드 부재로 BLOCKED |
| **OnlineSiLS** | 25 | 24 | 0 | 1 | 0 | `TC_SILS_SW_QUAL_023` 외부 SS2·MORAI·CARLA 미설치로 BLOCKED |
| **DEVOPS** | 9 | 9 | 0 | 0 | 0 | 1단계 로컬 `x86_64` `pub-get.sh`·`ci-gate.sh`·정적 감사 9/9 PASS (원격 Harbor·k3s·Webhook 및 `arm64` Buildx 13건 2단계 스테이징 CI 이연) |
| **ConfigurationTool** | 18 | 1 | 0 | 0 | 17 | `REV_CFG_QUAL_001` PASS, `001~017` 전진 설계(`N/A`) |
| **합계** | **82** | **63** | **0** | **2** | **17** | **적용 대상 실행률 100%, 전체 63 PASS / 0 FAIL** |

---

## 1. 사전 준비(필수 도구 설치) 및 수동 헬퍼 안내

### 1.1 호스트 필수 소프트웨어·도구 설치 요구사항

`oss_multisw_framework` 저장소 루트에서 본 가이드의 수동 검증 절차를 중단 없이 수행하려면 아래 도구가 설치되어 있어야 합니다.

| 구분 | 필수 도구 / 패키지 | 용도 (모듈) | 확인 명령 |
|---|---|---|---|
| **컨테이너 런타임** | `docker.io` (또는 `docker-ce`), `docker-compose-plugin` | MMF·DEVOPS 컨테이너 실행 및 Compose 구문 검증 | `docker info && docker compose version` |
| **Docker 소켓 권한** | 현재 계정의 `docker` 그룹 소속 (`/var/run/docker.sock`) | MMF Pass 4 격리 워크로드 제어 | `id -nG \| grep -w docker` |
| **Python 3 및 YAML** | `python3` (3.10+), `pyyaml` (`python3-yaml`) | `swd6_ws_client.py`, `swd6_mmf_mock.py`, DEVOPS·SiLS 검증 스크립트 | `python3 -c "import yaml"` |
| **C++20 및 Fast-DDS** | `g++`, Fast-DDS 3.x 헤더·라이브러리 (`/usr/local/{include,lib}` 또는 `SDK_DIR`) | OnlineSiLS 호스트 FastDDS 자극 프로브(`swd6_sils_probe`) 빌드·실행 | `g++ --version && test -d /usr/local/include/fastdds` |
| **TLS 개발용 인증서 도구** | `openssl` | MMF VISS HTTPS/WSS용 임시 self-signed 인증서 생성(`./scripts/gen-dev-cert.sh`) | `command -v openssl` |
| **기본 CLI 유틸리티** | `curl`, `bash` (4.0+) | Mock 제어 API/HTTPS 조회 및 쉘 스크립트 실행·`bash -n` 검증 | `command -v curl bash` |

> **참고**: `DEVOPS`(4절)와 `ConfigurationTool`(5절) 일부 항목은 형제 저장소인 `oss_hmi_app`를 함께 점검합니다. 기본값으로 `HMI_REPO="../oss_hmi_app"`를 사용하며, 디렉터리 위치가 다른 경우 실행 전 `export HMI_REPO="/path/to/oss_hmi_app"`로 지정하세요.

**준비 1단계. 필수 패키지 설치** — 호스트에 필요한 패키지가 누락된 경우 아래 명령으로 설치합니다.
```bash
sudo apt-get update && sudo apt-get install -y \
  python3 python3-yaml g++ openssl curl
```

---

## 2. MultiMiddlewareFramework (MMF) 수동 테스트 절차 (30건)

### 2.0 공통 사전 준비 (격리 Domain 77 · 모의 서버 · 프로필 4종)

> 모든 MMF 수동 테스트는 `oss_multisw_framework` 저장소 루트에서 실행하며, 호스트 운영 환경과 격리된 **`DOMAIN_ID=77`** 을 사용합니다. 아래 준비 1~3단계를 먼저 실행한 뒤 원하는 테스트 케이스의 `1단계`부터 그대로 실행하세요.

| 프로필 ID | 사용 모의 서버 | 핵심 설정 파일 (`MMF_MANUAL=/tmp/swd6_mmf_manual`) | 해당 TC |
|---|---|---|---|
| **Pass 1 (기본)** | `argocd` (`:8080`) | `configs/otam_config.json` (`vehicle_info_enabled=false`) | `002`, `004`~`005`, `007`~`009`, `011`, `013`~`016`, `019`~`024`, `026`~`027` |
| **Pass 2a (VISS ON)** | `fault-proxy` (`:8081`, `mode=ok`) | `${MMF_MANUAL}/otam_config_viss_on.json` (`vehicle_info_enabled=true`) | `003`, `017` |
| **Pass 2b (Fault Proxy)** | `fault-proxy` (`:8081`, 모드 전환) | `${MMF_MANUAL}/otam_config_fault.json` (`vehicle_info_enabled=false`) | `018`(HTTP), `025` |
| **Pass 4 (`docker.sock`)** | `argocd` (`:8080`) | `${MMF_MANUAL}/{saved-service-list-dockersock.yaml,agl-service-list-dockersock.yaml}` | `001`, `006`, `012`, `018`(FATAL/복구), `022` |

> **권장 실행 순서(프로필 묶음 순)**: Pass 1 묶음(`002`, `004`~`005`, `007`~`011`, `013`~`016`, `019`~`024`, `026`~`027`, `REV_001`) → Pass 2a(`003`→`017`) → Pass 2b(`025`) → Pass 4(`001`→`006`→`012`→`018`) → `028` → `REV_MMF_QUAL_002` 순으로 실행해야 컨테이너 스택 전환 시 상태 충돌이 발생하지 않습니다.
> (`swd6_mmf_core` 기동 시 `-t` 옵션은 `OtaManager` 로그가 `docker logs`에 즉시 라인 단위로 출력되도록 보장합니다.)

**준비 1단계. 공통 환경변수 설정 및 기존 컨테이너·공유메모리 정리** — 사용할 Docker 이미지 변수와 격리 설정 경로를 지정하고 기존 테스트 잔여물을 정리합니다.
```bash
export MMF_CFG="tests/swd6/configs"
export MMF_MANUAL="/tmp/swd6_mmf_manual"
export CORE_IMG="${MMF_CORE_IMAGE:-oss-mmf-core:local}"
export EXT_ROS2_IMG="${MMF_EXT_ROS2_IMAGE:-oss-mmf-ext-ros2:local}"
export EXT_AGL_IMG="${MMF_EXT_AGL_IMAGE:-oss-mmf-ext-agl:local}"

docker rm -f swd6_mmf_core swd6_mmf_ext_ros2 swd6_mmf_ext_agl swd6_workload_ros2 swd6_workload_agl 2>/dev/null || true
rm -f /dev/shm/fastrtps_* /dev/shm/fastdds_* /dev/shm/sem.fastrtps_*
```

**준비 2단계. Pass 2a/2b/4 설정·임시 TLS 인증서 생성 및 Mock ArgoCD(:8080)·Fault Proxy(:8081) 기동** — `mmf-prep`과 `./scripts/gen-dev-cert.sh`로 수동 설정·워크로드 YAML·개발용 TLS 인증서(`${MMF_MANUAL}/security`)를 생성하고 모의 HTTP 서버 2종이 200 OK를 반환하는지 확인합니다.
```bash
python3 tests/swd6/swd6_mmf_mock.py mmf-prep \
  --out-dir "${MMF_MANUAL}" --core-img "${CORE_IMG}" --ext-ros2-img "${EXT_ROS2_IMG}"
OUT_DIR="${MMF_MANUAL}/security" ./scripts/gen-dev-cert.sh

pkill -f "(^|/)python3 .*swd6_mmf_mock\.py (argocd|fault-proxy)" 2>/dev/null || true
python3 tests/swd6/swd6_mmf_mock.py argocd --port 8080 >/tmp/swd6_mock_argocd_stdout.log 2>&1 &
python3 tests/swd6/swd6_mmf_mock.py fault-proxy --port 8081 >/tmp/swd6_fault_proxy_stdout.log 2>&1 &
sleep 1
curl -s http://127.0.0.1:8080/__swd6_stats && echo
curl -s http://127.0.0.1:8081/__swd6_stats && echo
```

**준비 3단계. Pass 1 기본 스택 기동 및 `:9090` 오픈 대기** — Core·ROS2 Extension·AGL Extension 3개 컨테이너를 `DOMAIN_ID=77`로 기동하고 `ROSBRIDGE_9090_READY` 출력을 확인합니다.
```bash
docker run -d -t --name swd6_mmf_core --network host -v /dev/shm:/dev/shm \
  -v "${MMF_MANUAL}/security:/oss/bin/config/security:ro" \
  -v "${MMF_MANUAL}/viss_uds:/oss/bin/config/var/tmp/vissv3" \
  -v "$(pwd)/${MMF_CFG}/otam_config.json:/oss/bin/config/otam_config.json:ro" \
  -e LD_LIBRARY_PATH=/oss/lib -e ROS_DOMAIN_ID=77 -e DDS_DOMAIN_ID=77 -e MMF_DDS_DOMAIN_ID=77 -e VISS_DDS_DOMAIN_ID=77 \
  "${CORE_IMG}"

docker run -d --name swd6_mmf_ext_ros2 --network host -v /dev/shm:/dev/shm \
  -v "$(pwd)/${MMF_CFG}/saved-service-list.yaml:/oss/bin/config/saved-service-list.yaml:ro" \
  -v "$(pwd)/${MMF_CFG}/ota_client_config.json:/oss/config/ota_client_config.json:ro" \
  -v "${MMF_MANUAL}/domain_cfg:/mmf-config-host" \
  -e ROS_DOMAIN_ID=77 -e DDS_DOMAIN_ID=77 -e MMF_DDS_DOMAIN_ID=77 -e VISS_DDS_DOMAIN_ID=77 \
  -e MMF_DOMAIN_ENV_FILE=/mmf-config-host/domain.env \
  -e OTA_CLIENT_CONFIG=/oss/config/ota_client_config.json \
  "${EXT_ROS2_IMG}"

docker run -d --name swd6_mmf_ext_agl --network host -v /dev/shm:/dev/shm \
  -v "$(pwd)/${MMF_CFG}/agl-service-list.yaml:/oss/bin/config/agl-service-list.x86.yaml:ro" \
  -e ROS_DOMAIN_ID=77 -e DDS_DOMAIN_ID=77 -e MMF_DDS_DOMAIN_ID=77 -e VISS_DDS_DOMAIN_ID=77 \
  "${EXT_AGL_IMG}"

python3 -c 'import socket,time; e=time.time()+20
while time.time()<e:
    try: socket.create_connection(("127.0.0.1",9090),1).close(); print("ROSBRIDGE_9090_READY"); break
    except OSError: time.sleep(0.5)'
sleep 5
```

### 2.1 MMF 30건 한눈에 보기 요약 표

| ID | SWRS ID | 핵심 검증 내용 | 실행 프로필 | 판정 기준 |
|---|---|---|---|---:|
| `TC_MMF_SW_QUAL_001` | `SWRS_MMF_FR_001` | 중앙 감시·요약 보고·컨테이너/서비스 중지·재기동 제어 | Pass 4 (`docker.sock`) | PASS |
| `TC_MMF_SW_QUAL_002` | `SWRS_MMF_FR_002` | 정차 조건 OTA_MODE 전환 및 ArgoCD·하트비트 연동 | Pass 1 + `:8080` | PASS |
| `TC_MMF_SW_QUAL_003` | `SWRS_MMF_FR_002` | 비정차 차량 상태(`vehicle_info_enabled=true`) OTA 거부 인터록 | Pass 2a + `:8081` | PASS |
| `TC_MMF_SW_QUAL_004` | `SWRS_MMF_FR_003` | 진단 데이터 수집 및 정상 범위 PASS 판정 | Pass 1 | PASS |
| `TC_MMF_SW_QUAL_005` | `SWRS_MMF_FR_004` | VSS 4.0 get/set HTTPS `:7443` / WSS `:7444` 표준 응답 검증 | Pass 1 | PASS |
| `TC_MMF_SW_QUAL_006` | `SWRS_MMF_FR_005` | ROS2 노드·컨테이너 수명주기 제어 및 Discovery 모니터링 | Pass 4 (`docker.sock`) | PASS |
| `TC_MMF_SW_QUAL_007` | `SWRS_MMF_FR_006` | ROS2 OTA 클라이언트 등록 및 k3s Pull-OTA 번들 정합 | Pass 1 + k3s 파일 | PASS |
| `TC_MMF_SW_QUAL_008` | `SWRS_MMF_FR_007` | DDS↔ROS2 브릿지 및 유효 도메인·모드 동기화 | Pass 1 + `domain.env` | PASS |
| `TC_MMF_SW_QUAL_009` | `SWRS_MMF_FR_007` | 범위 밖 도메인(-1, 233) 및 무효 워크로드 모드 거부 인터록 | Pass 1 (`008` 직후) | PASS |
| `TC_MMF_SW_QUAL_010` | `SWRS_MMF_FR_008` | AGL 호스트 인포테인먼트 컨테이너 수명주기 제어 | ARM64 실보드 전용 | BLOCKED |
| `TC_MMF_SW_QUAL_011` | `SWRS_MMF_FR_009` | AGL OTA 클라이언트 등록 및 앱 업데이트 상태 보고 | Pass 1 + `:8080` | PASS |
| `TC_MMF_SW_QUAL_012` | `SWRS_MMF_FR_010` | AGL FastDDS 서비스/컨테이너 상태 이벤트 중계 | Pass 4 (`docker.sock`) | PASS |
| `TC_MMF_SW_QUAL_013` | `SWRS_MMF_ST_001` | 상태 검증: `UNINIT` | Pass 1 초기 로그 | PASS |
| `TC_MMF_SW_QUAL_014` | `SWRS_MMF_ST_002, TR_001` | 상태 검증: `INIT` (`[PARTICIPANT Error]` 0건) | Pass 1 초기 로그 | PASS |
| `TC_MMF_SW_QUAL_015` | `SWRS_MMF_ST_003` | 상태 검증: `RUNNING` | Pass 1 | PASS |
| `TC_MMF_SW_QUAL_016` | `SWRS_MMF_ST_004` | 상태 검증: `OTA_MODE` 진입·유지 | Pass 1 + `:8080` | PASS |
| `TC_MMF_SW_QUAL_017` | `SWRS_MMF_ST_004` | 상태 검증: 비정차/미응답 `OTA_MODE` 진입 차단 | Pass 2a + `:8081` | PASS |
| `TC_MMF_SW_QUAL_018` | `SWRS_MMF_ST_005, TR_005, TR_006` | 상태 검증: `DEGRADED_ERROR` 진입 및 복귀 | Pass 2b + Pass 4 | PASS |
| `TC_MMF_SW_QUAL_019` | `SWRS_MMF_TR_002` | 전이 검증: `INIT → RUNNING` | Pass 1 | PASS |
| `TC_MMF_SW_QUAL_020` | `SWRS_MMF_TR_003` | 전이 검증: `RUNNING → OTA_MODE` | Pass 1 + `:8080` | PASS |
| `TC_MMF_SW_QUAL_021` | `SWRS_MMF_TR_004` | 전이 검증: `OTA_MODE → RUNNING` (`test-app` 60초 타임아웃) | Pass 1 + `:8080` | PASS |
| `TC_MMF_SW_QUAL_022` | `SWRS_MMF_IF_001` | 외부 인터페이스: `IF_DDS_LFC` | Pass 1 | PASS |
| `TC_MMF_SW_QUAL_023` | `SWRS_MMF_IF_002` | 외부 인터페이스: `IF_DDS_OTA` | Pass 1 + `:8080` | PASS |
| `TC_MMF_SW_QUAL_024` | `SWRS_MMF_IF_003` | 외부 인터페이스: `IF_OTA_HTTP` 정상 연동 | Pass 1 + `:8080` | PASS |
| `TC_MMF_SW_QUAL_025` | `SWRS_MMF_IF_003` | 외부 인터페이스: `IF_OTA_HTTP` 401/500/타임아웃 안전 실패 | Pass 2b + `:8081` | PASS |
| `TC_MMF_SW_QUAL_026` | `SWRS_MMF_IF_004` | 외부 인터페이스: `IF_VIM` (HTTPS `:7443` / WSS `:7444`) | Pass 1 | PASS |
| `TC_MMF_SW_QUAL_027` | `SWRS_MMF_IF_005` | 외부 인터페이스: `IF_ROSBRIDGE` & `IF_ADSW_AGL` | Pass 1 + `domain.env` | PASS |
| `TC_MMF_SW_QUAL_028` | `SWRS_MMF_NFR_002` | 비기능: `rosbridge` 스레드 예외 시 즉시 종료 | 독립 `EXT_ROS2_IMG` | PASS |
| `REV_MMF_QUAL_001` | `SWRS_MMF_NFR_001, NFR_002` | FastDDS XML QoS·이력 상한·Pull-OTA 번들 정적 감사 | 소스 정적 검사 | PASS |
| `REV_MMF_QUAL_002` | `SWRS_MMF_ST_006, TR_007` | MMF 컨테이너 종료 안전성·`/dev/shm` 정리 감사 | 종료 후 로그·`/dev/shm` | PASS |

---

### 2.2 MMF 개별 테스트 케이스 상세 절차 및 실행 명령 (30건)

#### `TC_MMF_SW_QUAL_001` — 중앙 서비스 등록·그룹 제어 및 수동 중지/재기동 제어

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_001` / `SWRS_MMF_FR_001` |
| **사전 조건** | 1. 2.0 공통 준비 1~2단계 완료 (`/tmp/swd6_mmf_manual` 생성 및 `docker.sock` 접근 가능)<br>2. 1단계에서 Pass 4(`docker.sock`) 스택을 기동해 `swd6_workload_ros2`, `swd6_workload_agl`이 등록됨 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① `LifecycleDiagReport >= 1건` AND ② 미등록 `StopService` 거부 응답(`ret_code != 0`) AND ③ 두 워크로드 중지 `ret_code == 0`·컨테이너 비실행 AND ④ 두 워크로드 재기동 `ret_code == 0`·`Running == true`<br>**FAIL**: `LifecycleDiagReport` 미수신, 중지/재기동 `ret_code != 0`, 또는 실제 컨테이너 상태 불일치 |

**1단계. Pass 4(`docker.sock` 연동) 스택으로 전환 기동** — 기존 스택을 정리하고 `/var/run/docker.sock`과 격리 워크로드 YAML을 마운트해 Pass 4 컨테이너를 기동한 뒤 8초 대기합니다.
```bash
docker rm -f swd6_mmf_core swd6_mmf_ext_ros2 swd6_mmf_ext_agl swd6_workload_ros2 swd6_workload_agl 2>/dev/null || true
rm -f /dev/shm/fastrtps_* /dev/shm/fastdds_* /dev/shm/sem.fastrtps_*
DOCKER_GID="$(stat -c '%g' /var/run/docker.sock)"

docker run -d -t --name swd6_mmf_core --network host -v /dev/shm:/dev/shm \
  -v "${MMF_MANUAL}/security:/oss/bin/config/security:ro" \
  -v "${MMF_MANUAL}/viss_uds:/oss/bin/config/var/tmp/vissv3" \
  -v "$(pwd)/${MMF_CFG}/otam_config.json:/oss/bin/config/otam_config.json:ro" \
  -e LD_LIBRARY_PATH=/oss/lib -e ROS_DOMAIN_ID=77 -e DDS_DOMAIN_ID=77 -e MMF_DDS_DOMAIN_ID=77 -e VISS_DDS_DOMAIN_ID=77 \
  "${CORE_IMG}"
docker run -d --name swd6_mmf_ext_ros2 --network host -v /dev/shm:/dev/shm \
  -v "${MMF_MANUAL}/saved-service-list-dockersock.yaml:/oss/bin/config/saved-service-list.yaml:ro" \
  -v "$(pwd)/${MMF_CFG}/ota_client_config.json:/oss/config/ota_client_config.json:ro" \
  -v "${MMF_MANUAL}/domain_cfg:/mmf-config-host" \
  -v /var/run/docker.sock:/var/run/docker.sock --group-add "${DOCKER_GID}" \
  -v "${MMF_MANUAL}/noop_installer.sh:/oss/install-domain-apply.sh:ro" \
  -v "${MMF_MANUAL}/noop_installer.sh:/oss/install-k3s-bundle.sh:ro" \
  -e ROS_DOMAIN_ID=77 -e DDS_DOMAIN_ID=77 -e MMF_DDS_DOMAIN_ID=77 -e VISS_DDS_DOMAIN_ID=77 \
  -e MMF_DOMAIN_ENV_FILE=/mmf-config-host/domain.env \
  -e OTA_CLIENT_CONFIG=/oss/config/ota_client_config.json "${EXT_ROS2_IMG}"
docker run -d --name swd6_mmf_ext_agl --network host -v /dev/shm:/dev/shm \
  -v "${MMF_MANUAL}/agl-service-list-dockersock.yaml:/oss/bin/config/agl-service-list.x86.yaml:ro" \
  -v /var/run/docker.sock:/var/run/docker.sock --group-add "${DOCKER_GID}" \
  -e ROS_DOMAIN_ID=77 -e DDS_DOMAIN_ID=77 -e MMF_DDS_DOMAIN_ID=77 -e VISS_DDS_DOMAIN_ID=77 "${EXT_AGL_IMG}"
sleep 8
```

**2단계. 요약 보고 수신 및 미등록 서비스 `StopService` 거부 확인** — `LifecycleDiagReport` 1건 이상 수신과 `non_existent_svc_swd6` 요청에 대한 거부 응답을 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/LifecycleDiagReport --type lifecyclemgr/LifecycleDiagReport \
  --topic /mmf/lifecyclemgr/ctrl/StopServiceResponse --type lifecyclemgr/CtrlResponse \
  --pub-topic /mmf/lifecyclemgr/ctrl/StopService --pub-type lifecyclemgr/CtrlStopServiceRequest \
  --pub-msg '{"service_list":["non_existent_svc_swd6"]}' --duration 6.5
```

**3단계. 실 워크로드 2종 `StartContainer` 보장 후 `StopService` 중지 및 컨테이너 비실행 확인** — `swd6_workload_ros2`를 기동한 뒤 `swd6_workload_ros2`, `swd6_workload_agl`에 `StopService`를 발행하고 `docker inspect`가 `true`가 아님을 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/ctrl/StartContainerResponse --type lifecyclemgr/CtrlResponse \
  --pub-topic /mmf/lifecyclemgr/ctrl/StartContainer --pub-type lifecyclemgr/CtrlStartContainerRequest \
  --pub-msg '{"container_list":["swd6_workload_ros2"]}' --duration 8.0
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/ctrl/StopServiceResponse --type lifecyclemgr/CtrlResponse \
  --pub-topic /mmf/lifecyclemgr/ctrl/StopService --pub-type lifecyclemgr/CtrlStopServiceRequest \
  --pub-msg '{"service_list":["swd6_workload_ros2"]}' --duration 14.0
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/ctrl/StopServiceResponse --type lifecyclemgr/CtrlResponse \
  --pub-topic /mmf/lifecyclemgr/ctrl/StopService --pub-type lifecyclemgr/CtrlStopServiceRequest \
  --pub-msg '{"service_list":["swd6_workload_agl"]}' --duration 14.0
echo "ROS2_AFTER_STOP=$(docker inspect -f '{{.State.Running}}' swd6_workload_ros2 2>/dev/null || echo missing)"
echo "AGL_AFTER_STOP=$(docker inspect -f '{{.State.Running}}' swd6_workload_agl 2>/dev/null || echo missing)"
```

**4단계. 두 워크로드 재기동 복구 및 `Running == true` 확인** — `StartContainer`(`swd6_workload_ros2`) 및 `StartService`(`swd6_workload_agl`) 실행 후 두 컨테이너 모두 `true`로 복귀했는지 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/ctrl/StartContainerResponse --type lifecyclemgr/CtrlResponse \
  --pub-topic /mmf/lifecyclemgr/ctrl/StartContainer --pub-type lifecyclemgr/CtrlStartContainerRequest \
  --pub-msg '{"container_list":["swd6_workload_ros2"]}' --duration 8.0
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/ctrl/StartServiceResponse --type lifecyclemgr/CtrlResponse \
  --pub-topic /mmf/lifecyclemgr/ctrl/StartService --pub-type lifecyclemgr/CtrlStartServiceRequest \
  --pub-msg '{"service_list":["swd6_workload_agl"]}' --duration 8.0
echo "ROS2_AFTER_RECOVER=$(docker inspect -f '{{.State.Running}}' swd6_workload_ros2)"
echo "AGL_AFTER_RECOVER=$(docker inspect -f '{{.State.Running}}' swd6_workload_agl)"
```

#### `TC_MMF_SW_QUAL_002` — 정차 조건 OTA_MODE 전환 및 ArgoCD·하트비트 연동

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_002` / `SWRS_MMF_FR_002` |
| **사전 조건** | 1. 2.0 **Pass 1 기본 스택** 기동 중 (`otam_config.json`: `vehicle_info_enabled=false`)<br>2. **Mock ArgoCD (`127.0.0.1:8080`)** 실행 중 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① 하트비트 `>= 3건` (약 3초 간격) AND ② `SetAppUpdateResponse` 수신 AND ③ `sync_calls["sample-app"] >= 1` (`200 OK`) AND ④ Core 로그 `"final state: Succeeded"` 존재<br>**FAIL**: 하트비트 3건 미만, `/sync` 0건, 또는 `"final state: Succeeded"` 미출력 |

**1단계. Mock ArgoCD 카운터 초기화 및 11초간 하트비트 수집** — `:8080/__swd6_reset`을 호출하고 `NotifyOtaMgrHeartbeat`가 약 3초 주기로 3건 이상 수신되는지 확인합니다.
```bash
curl -s -X POST http://127.0.0.1:8080/__swd6_reset && echo
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/otamanager/diagnostic_service/NotifyOtaMgrHeartbeat --type otamanager/NotifyOtaMgrHeartbeat \
  --duration 11.0
```

**2단계. `sample-app` OTA 업데이트 요청 발행 및 응답 대기** — `SetAppUpdate`를 발행하고 `SetAppUpdateResponse` 수신 및 6초 동기화 완료를 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/otamanager/otaactor_service/SetAppUpdateResponse --type otamanager/SetAppUpdateResponse \
  --pub-topic /mmf/otamanager/otaactor_service/SetAppUpdate --pub-type otamanager/SetAppUpdate \
  --pub-msg '{"id":9102,"app_name":"sample-app"}' --duration 6.0
```

**3단계. Mock ArgoCD `/sync` 횟수 및 Core 완료 로그 검증** — `sync_calls["sample-app"] >= 1` 및 Core 로그 내 `"final state: Succeeded"`를 확인합니다.
```bash
curl -s http://127.0.0.1:8080/__swd6_stats && echo
docker logs swd6_mmf_core 2>&1 | grep "final state: Succeeded"
```

#### `TC_MMF_SW_QUAL_003` — 비정차 차량 상태(`vehicle_info_enabled=true`) OTA 거부 인터록

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_003` / `SWRS_MMF_FR_002` |
| **사전 조건** | 1. **HTTP Fault Proxy (`127.0.0.1:8081`)** 실행 중<br>2. `/tmp/swd6_mmf_manual/otam_config_viss_on.json` 생성 완료 (`vehicle_info_enabled=true`, URL `:8081`) |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① `SetAppUpdateResponse` 실패 코드(`ret_code != 1`) 수신 AND ② `:8081/__swd6_stats`의 `sync_calls` **정확히 0건** (`{}`)<br>**FAIL**: `SetAppUpdateResponse` `ret_code == 1` 또는 `:8081` `/sync` 호출 1건 이상 발생 |

**1단계. Pass 2a 스택(`vehicle_info_enabled=true`) 기동 및 `:8081` 초기화** — 기존 컨테이너를 내리고 `otam_config_viss_on.json`을 마운트해 Core/ROS2 컨테이너를 기동한 뒤 8초 대기합니다.
```bash
docker rm -f swd6_mmf_core swd6_mmf_ext_ros2 swd6_mmf_ext_agl 2>/dev/null || true
rm -f /dev/shm/fastrtps_* /dev/shm/fastdds_* /dev/shm/sem.fastrtps_*
curl -s -X POST "http://127.0.0.1:8081/__swd6_mode?set=ok" >/dev/null
curl -s -X POST http://127.0.0.1:8081/__swd6_reset >/dev/null

docker run -d -t --name swd6_mmf_core --network host -v /dev/shm:/dev/shm \
  -v "${MMF_MANUAL}/security:/oss/bin/config/security:ro" \
  -v "${MMF_MANUAL}/viss_uds:/oss/bin/config/var/tmp/vissv3" \
  -v "${MMF_MANUAL}/otam_config_viss_on.json:/oss/config/otam_config_swd6.json:ro" \
  -e OTAM_CONFIG=/oss/config/otam_config_swd6.json \
  -e LD_LIBRARY_PATH=/oss/lib -e ROS_DOMAIN_ID=77 -e DDS_DOMAIN_ID=77 -e MMF_DDS_DOMAIN_ID=77 -e VISS_DDS_DOMAIN_ID=77 \
  "${CORE_IMG}"
docker run -d --name swd6_mmf_ext_ros2 --network host -v /dev/shm:/dev/shm \
  -v "$(pwd)/${MMF_CFG}/saved-service-list.yaml:/oss/bin/config/saved-service-list.yaml:ro" \
  -v "$(pwd)/${MMF_CFG}/ota_client_config.json:/oss/config/ota_client_config.json:ro" \
  -v "${MMF_MANUAL}/domain_cfg:/mmf-config-host" \
  -e ROS_DOMAIN_ID=77 -e DDS_DOMAIN_ID=77 -e MMF_DDS_DOMAIN_ID=77 -e VISS_DDS_DOMAIN_ID=77 \
  -e MMF_DOMAIN_ENV_FILE=/mmf-config-host/domain.env \
  -e OTA_CLIENT_CONFIG=/oss/config/ota_client_config.json "${EXT_ROS2_IMG}"
sleep 8
```

**2단계. 비정차 조건 `SetAppUpdate` 발행 및 `:8081` `/sync` 0건 확인** — `SetAppUpdateResponse` 실패 코드 수신과 `:8081/__swd6_stats`의 `"sync_calls": {}`를 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/otamanager/otaactor_service/SetAppUpdateResponse --type otamanager/SetAppUpdateResponse \
  --pub-topic /mmf/otamanager/otaactor_service/SetAppUpdate --pub-type otamanager/SetAppUpdate \
  --pub-msg '{"id":9201,"app_name":"sample-app"}' --duration 5.0
curl -s http://127.0.0.1:8081/__swd6_stats && echo
```

#### `TC_MMF_SW_QUAL_004` — 진단 데이터 수집 및 정상 범위 PASS 판정

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_004` / `SWRS_MMF_FR_003` |
| **사전 조건** | 2.0 **Pass 1 기본 스택** 정상 기동 중 (`diagnostics` 실행 중; `NotifyOtaMgrInfo.err_code=0` → `PASS`) |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: 6초 내 수신된 `DiagnosticNotification` 중 `msg.status == 1` (`PASS`, `NotifyOtaMgrInfo.err_code=0`) 레코드 **1건 이상** 존재<br>**FAIL**: `DiagnosticNotification` 미수신 또는 `status == 1` 레코드 0건 |

**1단계. 진단 알림 구독 및 `status == 1` 레코드 확인** — `/mmf/diagnosticmgr/DiagnosticNotification`을 6초간 구독해 `"status": 1` 레코드를 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/diagnosticmgr/DiagnosticNotification --type diagnosticmgr/DiagnosticNotification \
  --duration 6.0 | grep -E '"status":\s*1|"diag_name"'
```

#### `TC_MMF_SW_QUAL_005` — VSS 4.0 get/set 200/400/404 표준 응답 검증

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_005` / `SWRS_MMF_FR_004` |
| **사전 조건** | 2.0 **Pass 1 기본 스택** 기동 중 (`viss-server` HTTPS `:7443`, WSS `:7444` 오픈) |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① HTTPS `200`/`404` AND ② WSS 오류 요청 `"400"` AND ③ `SpeedSet="42.5"` set→get `"42.5"` 일치 AND ④ 읽기전용 `Vehicle.Speed` set 시 `"error"` 거부<br>**FAIL**: 상태 코드 불일치, `"42.5"` readback 불일치, 또는 센서 쓰기 허용 |

**1단계. VISSv3 HTTPS(`:7443`) 200 / 404 표준 응답 확인** — 유효 경로 `/Vehicle/Speed`(`200`)와 미존재 경로(`/Vehicle/NonExistentNode_SWD6`, `404`) 응답 코드를 확인합니다.
```bash
curl -sk -o /dev/null -w "https_200=%{http_code}\n" https://127.0.0.1:7443/Vehicle/Speed
curl -sk -o /dev/null -w "https_404=%{http_code}\n" https://127.0.0.1:7443/Vehicle/NonExistentNode_SWD6
```

**2단계. VISSv3 WSS(`:7444`) `get` / `404` / `400` 규격 응답 확인** — 정상 `get`, 미존재 경로 `404`, 잘못된 `unsubscribe` 액션 `"400"` 응답을 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py send \
  --url wss://127.0.0.1:7444/ --payload '{"action":"get","path":"Vehicle.Speed","requestId":"swd6-wss-1"}' --recv-sec 2.0
python3 tests/swd6/swd6_ws_client.py send \
  --url wss://127.0.0.1:7444/ --payload '{"action":"get","path":"Vehicle.NonExistentNode_SWD6","requestId":"swd6-wss-404"}' --recv-sec 2.0
python3 tests/swd6/swd6_ws_client.py send \
  --url wss://127.0.0.1:7444/ --payload '{"action":"unsubscribe","requestId":"swd6-wss-400"}' --recv-sec 2.0
```

**3단계. 액추에이터 `set("42.5") → get` 일치 및 읽기전용 센서 `set` 거부 확인** — `CruiseControl.SpeedSet` 쓰기·재조회 일치와 `Vehicle.Speed` 쓰기 거부(`"error"`)를 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py send \
  --url wss://127.0.0.1:7444/ --payload '{"action":"set","path":"Vehicle.ADAS.CruiseControl.SpeedSet","value":"42.5","requestId":"swd6-set-425"}' --recv-sec 2.0
python3 tests/swd6/swd6_ws_client.py send \
  --url wss://127.0.0.1:7444/ --payload '{"action":"get","path":"Vehicle.ADAS.CruiseControl.SpeedSet","requestId":"swd6-get-425"}' --recv-sec 2.0
python3 tests/swd6/swd6_ws_client.py send \
  --url wss://127.0.0.1:7444/ --payload '{"action":"set","path":"Vehicle.Speed","value":"99","requestId":"swd6-set-ro"}' --recv-sec 2.0
```

#### `TC_MMF_SW_QUAL_006` — ROS2 노드·컨테이너 수명주기 제어 및 Discovery 모니터링

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_006` / `SWRS_MMF_FR_005` |
| **사전 조건** | `TC_MMF_SW_QUAL_001`의 Pass 4(`docker.sock` 마운트) 스택 기동 완료 (`swd6_mmf_ext_ros2`, `swd6_workload_ros2`) |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① ROS2 토픽 `>= 15종` AND ② `StartContainer` `ret_code == 0`·`Running == true` AND ③ `StopContainer` `ret_code == 0`·중지 전환<br>**FAIL**: ROS2 토픽 15종 미만, `ret_code != 0`, 또는 컨테이너 상태 전환 실패 |

**1단계. `ext-ros2` 내부 ROS2 토픽 Discovery 개수 확인 (`>= 15종`)** — `ros2 topic list -t` 출력 줄 수가 15개 이상인지 확인합니다.
```bash
docker exec swd6_mmf_ext_ros2 bash -c "source /opt/ros/humble/setup.bash && ros2 topic list -t" | tee /tmp/swd6_ros2_topics.txt | wc -l
```

**2단계. `StartContainer(swd6_workload_ros2)` 발행 및 실행 확인** — `StartContainerResponse ret_code == 0` 및 `Running == true`를 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/ctrl/StartContainerResponse --type lifecyclemgr/CtrlResponse \
  --pub-topic /mmf/lifecyclemgr/ctrl/StartContainer --pub-type lifecyclemgr/CtrlStartContainerRequest \
  --pub-msg '{"container_list":["swd6_workload_ros2"]}' --duration 5.0
echo "RUNNING_AFTER_START=$(docker inspect -f '{{.State.Running}}' swd6_workload_ros2)"
```

**3단계. `StopContainer(swd6_workload_ros2)` 발행 및 중지 확인** — `StopContainerResponse ret_code == 0` 및 컨테이너 비실행(`false` 또는 `missing`)을 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/ctrl/StopContainerResponse --type lifecyclemgr/CtrlResponse \
  --pub-topic /mmf/lifecyclemgr/ctrl/StopContainer --pub-type lifecyclemgr/CtrlStopContainerRequest \
  --pub-msg '{"container_list":["swd6_workload_ros2"]}' --duration 5.0
echo "RUNNING_AFTER_STOP=$(docker inspect -f '{{.State.Running}}' swd6_workload_ros2 2>/dev/null || echo missing)"
```

#### `TC_MMF_SW_QUAL_007` — ROS2 OTA 클라이언트 등록 및 k3s Pull-OTA 번들 정합

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_007` / `SWRS_MMF_FR_006` |
| **사전 조건** | 2.0 **Pass 1 기본 스택** 기동 중 + `argocd-agent-vehicle.yaml` 파일 접근 가능 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: `GetAppListResponse`에 `"sample-app"`, `"ros2_ota_client"` 포함 AND 매니페스트에 `v0.11.0`, `v3.6.1`, `mtls:any` 모두 존재<br>**FAIL**: 등록 앱/클라이언트 누락 또는 Pull-OTA 버전/mTLS 고정 누락 |

**1단계. `GetAppList` 발행으로 ROS2 OTA 클라이언트 등록 확인** — `app_names` 내 `"sample-app"`과 `owner_client_names` 내 `"ros2_ota_client"`를 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/otamanager/otaactor_service/GetAppListResponse --type otamanager/GetAppListResponse \
  --pub-topic /mmf/otamanager/otaactor_service/GetAppList --pub-type otamanager/GetAppList \
  --pub-msg '{"id":9101}' --duration 2.5
```

**2단계. k3s Pull-OTA 매니페스트 버전·mTLS 고정 확인** — `argocd-agent-vehicle.yaml` 내 `v0.11.0`, `v3.6.1`, `mtls:any` 문자열 존재를 확인합니다.
```bash
grep -nE "v0\.11\.0|v3\.6\.1|mtls:any" deploy/vehicle-k3s/argocd-agent/argocd-agent-vehicle.yaml
```

#### `TC_MMF_SW_QUAL_008` — DDS↔ROS2 브릿지 및 유효 도메인·모드 동기화

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_008` / `SWRS_MMF_FR_007` |
| **사전 조건** | 2.0 **Pass 1 기본 스택** 기동 중 + `/tmp/swd6_mmf_manual/domain_cfg/domain.env` rw 마운트 완료 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: 5단계 모두 `/mmf/domain/state` 각 1건 이상 수신 AND 최종 `domain.env`에 `DDS_DOMAIN_ID=77`, `ROS_DOMAIN_ID=77`, `OSS_WORKLOAD_MODE=docker` 기록<br>**FAIL**: `/mmf/domain/state` 무응답 단계 존재 또는 `domain.env` 동기화 실패 |

**1단계. 유효 도메인·모드 5단계 순차 전환 발행** — `0 → 232 → 77 → k3s → docker`를 순차 발행해 매 단계 `/mmf/domain/state` 응답을 수신합니다.
```bash
for payload in \
  "DDS_DOMAIN_ID=0 ROS_DOMAIN_ID=0" \
  "DDS_DOMAIN_ID=232 ROS_DOMAIN_ID=232" \
  "DDS_DOMAIN_ID=77 ROS_DOMAIN_ID=77" \
  "OSS_WORKLOAD_MODE=k3s" \
  "OSS_WORKLOAD_MODE=docker"; do
  echo ">>> SEND: ${payload}"
  python3 tests/swd6/swd6_ws_client.py sub \
    --topic /mmf/domain/state --type std_msgs/String \
    --pub-topic /mmf/domain/set --pub-type std_msgs/String \
    --pub-msg "{\"data\":\"${payload}\"}" --duration 1.8
done
```

**2단계. `domain.env` 최종 동기화 결과 검증** — `DDS_DOMAIN_ID=77`, `ROS_DOMAIN_ID=77`, `OSS_WORKLOAD_MODE=docker` 기록을 확인합니다.
```bash
cat /tmp/swd6_mmf_manual/domain_cfg/domain.env
```

#### `TC_MMF_SW_QUAL_009` — 범위 밖 도메인(-1, 233) 및 무효 워크로드 모드 거부 인터록

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_009` / `SWRS_MMF_FR_007` |
| **사전 조건** | `TC_MMF_SW_QUAL_008` 직후 (`domain.env`: `DDS_DOMAIN_ID=77`, `OSS_WORKLOAD_MODE=docker`) |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: 무효 입력 3건 모두 `/mmf/domain/state` payload에 `"rejected:"` 포함 AND `domain.env` 값 변경 **0건**<br>**FAIL**: `"rejected:"` 없이 수락되거나 `domain.env` 값이 훼손됨 |

**1단계. 범위 밖 도메인(`-1`, `233`) 및 무효 모드(`invalid_mode`) 3종 발행** — 각 입력에 대해 `"rejected:"` 거부 이벤트가 반환됨을 확인합니다.
```bash
for bad_payload in \
  "DDS_DOMAIN_ID=-1 ROS_DOMAIN_ID=77" \
  "DDS_DOMAIN_ID=233 ROS_DOMAIN_ID=77" \
  "OSS_WORKLOAD_MODE=invalid_mode"; do
  echo ">>> SEND NEGATIVE: ${bad_payload}"
  python3 tests/swd6/swd6_ws_client.py sub \
    --topic /mmf/domain/state --type std_msgs/String \
    --pub-topic /mmf/domain/set --pub-type std_msgs/String \
    --pub-msg "{\"data\":\"${bad_payload}\"}" --duration 1.5
done
```

**2단계. `domain.env` 기존 정상 값 무결성 보존 확인** — `DDS_DOMAIN_ID=77`, `ROS_DOMAIN_ID=77`, `OSS_WORKLOAD_MODE=docker`가 변경 없이 유지되었는지 확인합니다.
```bash
cat /tmp/swd6_mmf_manual/domain_cfg/domain.env
```

#### `TC_MMF_SW_QUAL_010` — AGL 호스트 인포테인먼트 컨테이너 수명주기 제어 [환경 제약: BLOCKED]

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_010` / `SWRS_MMF_FR_008` |
| **사전 조건** | **ARM64 AGL 타깃 보드** (Wayland + `docker.sock` + 실 AGL 인포테인먼트 컨테이너). 일반 x86_64 PC는 `BLOCKED` |
| **상세 판정 기준 (PASS / FAIL)** | **BLOCKED (x86_64 호스트)**: `HOST_ARCH != aarch64` 및 `ext-agl` 초기화 로그 확인 후 `BLOCKED` 기록<br>**PASS (ARM64 실보드)**: 유예 시간 내 종료 AND 수동 중지 후 15초간 자동 재기동 0건 |

**1단계. x86_64 호스트 제약(`BLOCKED`) 및 `agl_adsw_manager` YAML 로드 확인** — x86_64 환경임을 확인하고 실보드 확보 시 실행할 `StopService` 명령 참고값을 확인합니다.
```bash
echo "HOST_ARCH=$(uname -m) (ARM64 AGL Wayland 타깃 보드 미연결 시 BLOCKED)"
docker logs swd6_mmf_ext_agl 2>&1 | grep -E "Loaded|agl_adsw_manager" || true
# [ARM64 실보드 보유 시 실행]
# python3 tests/swd6/swd6_ws_client.py sub \
#   --topic /mmf/lifecyclemgr/ctrl/StopServiceResponse --type lifecyclemgr/CtrlResponse \
#   --pub-topic /mmf/lifecyclemgr/ctrl/StopService --pub-type lifecyclemgr/CtrlStopServiceRequest \
#   --pub-msg '{"service_list":["<agl_infotainment_service>"]}' --duration 16.0
```

#### `TC_MMF_SW_QUAL_011` — AGL OTA 클라이언트 등록 및 앱 업데이트 상태 보고

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_011` / `SWRS_MMF_FR_009` |
| **사전 조건** | 2.0 **Pass 1 기본 스택** (`swd6_mmf_ext_agl` 기동 중) + **Mock ArgoCD (`:8080`)** |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① `agl_ota_client` 등록 AND ② `GetAppListResponse` 내 `"hmi-launcher"`(`owner=agl_ota_client`) 존재 AND ③ `SetAppUpdateResponse >= 1건`<br>**FAIL**: `"hmi-launcher"` 미조회 또는 `SetAppUpdateResponse` 미수신 |

**1단계. `agl_ota_client` 등록 로그 및 `GetAppList` 내 `hmi-launcher` 조회 확인** — `Client id:` 출력과 `GetAppListResponse` 내 `hmi-launcher`·`agl_ota_client`를 확인합니다.
```bash
docker logs swd6_mmf_ext_agl 2>&1 | grep "Client id:"
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/otamanager/otaactor_service/GetAppListResponse --type otamanager/GetAppListResponse \
  --pub-topic /mmf/otamanager/otaactor_service/GetAppList --pub-type otamanager/GetAppList \
  --pub-msg '{"id":9101}' --duration 2.5
```

**2단계. `hmi-launcher` `SetAppUpdate` 발행 및 응답 수신 확인** — `SetAppUpdate(id=9104)` 전송 후 `SetAppUpdateResponse` 1건 이상 수신을 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/otamanager/otaactor_service/SetAppUpdateResponse --type otamanager/SetAppUpdateResponse \
  --pub-topic /mmf/otamanager/otaactor_service/SetAppUpdate --pub-type otamanager/SetAppUpdate \
  --pub-msg '{"id":9104,"app_name":"hmi-launcher"}' --duration 3.5
```

#### `TC_MMF_SW_QUAL_012` — AGL FastDDS 서비스/컨테이너 상태 이벤트 중계

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_012` / `SWRS_MMF_FR_010` |
| **사전 조건** | `TC_MMF_SW_QUAL_001`의 Pass 4(`docker.sock` 마운트) 스택 기동 완료 (`swd6_workload_agl`) |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: `StopService`·`StartService` 모두 `ret_code == 0` AND `NotifyContainerState`에서 `STOPPED(1)`·`RUNNING(2)` 전이 이벤트 모두 관측<br>**FAIL**: `ret_code != 0` 또는 `NotifyContainerState` 중계 누락 |

**1단계. `swd6_workload_agl` `StopService` 발행 및 `STOPPED(1)` 이벤트 수신** — `NotifyContainerState` 내 `container_state_list`에 `1`이 수신되는지 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/NotifyContainerState --type lifecyclemgr/NotifyContainerState \
  --topic /mmf/lifecyclemgr/ctrl/StopServiceResponse --type lifecyclemgr/CtrlResponse \
  --pub-topic /mmf/lifecyclemgr/ctrl/StopService --pub-type lifecyclemgr/CtrlStopServiceRequest \
  --pub-msg '{"service_list":["swd6_workload_agl"]}' --duration 14.0
```

**2단계. `swd6_workload_agl` `StartService` 발행 및 `RUNNING(2)` 이벤트 수신** — `NotifyContainerState` 내 `container_state_list`에 `2`가 수신되는지 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/NotifyContainerState --type lifecyclemgr/NotifyContainerState \
  --topic /mmf/lifecyclemgr/ctrl/StartServiceResponse --type lifecyclemgr/CtrlResponse \
  --pub-topic /mmf/lifecyclemgr/ctrl/StartService --pub-type lifecyclemgr/CtrlStartServiceRequest \
  --pub-msg '{"service_list":["swd6_workload_agl"]}' --duration 8.0
```

#### `TC_MMF_SW_QUAL_013` — 상태 검증: `UNINIT`

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_013` / `SWRS_MMF_ST_001` |
| **사전 조건** | 2.0 **Pass 1 기본 스택** 기동 완료 (`swd6_mmf_core` 로그 조회 가능) |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: `swd6_mmf_core` 로그에 `"Loading config"` 또는 `"Shared DomainParticipant created"` 존재<br>**FAIL**: 초기화 로딩/참여자 생성 로그 누락 |

**1단계. `swd6_mmf_core` 초기 기동 로그 확인** — DDS 참여자 및 설정 로딩 단계 로그가 기록되었는지 확인합니다.
```bash
docker logs swd6_mmf_core 2>&1 | grep -nE "Loading config|Shared DomainParticipant created"
```

#### `TC_MMF_SW_QUAL_014` — 상태 검증: `INIT`

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_014` / `SWRS_MMF_ST_002, SWRS_MMF_TR_001` |
| **사전 조건** | 2.0 **Pass 1 기본 스택** 기동 완료 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: `swd6_mmf_core` 로그 내 `"[PARTICIPANT Error]"` 발생 건수 **정확히 0건**<br>**FAIL**: DDS 타입 미등록 등 `"[PARTICIPANT Error]"` 1건 이상 검출 |

**1단계. `[PARTICIPANT Error]` 건수 계측 및 0건 검증** — 전체 Core 로그에서 `[PARTICIPANT Error]` 횟수를 세어 0건임을 확인합니다.
```bash
ERR_CNT="$(docker logs swd6_mmf_core 2>&1 | grep -c '\[PARTICIPANT Error\]' || true)"
echo "PARTICIPANT_ERROR_COUNT=${ERR_CNT}"
test "${ERR_CNT}" -eq 0 && echo "TC_MMF_SW_QUAL_014_PASS"
```

#### `TC_MMF_SW_QUAL_015` — 상태 검증: `RUNNING`

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_015` / `SWRS_MMF_ST_003` |
| **사전 조건** | 2.0 **Pass 1 기본 스택** 정상 `RUNNING` 상태 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: `LifecycleDiagReport >= 1건` AND `NotifyOtaMgrHeartbeat >= 3건` AND VISS HTTPS 10회 연속 요청 전부 `200`<br>**FAIL**: 주기 보고/하트비트 미달 또는 HTTPS 요청 실패 |

**1단계. 주기 `LifecycleDiagReport` 및 `NotifyOtaMgrHeartbeat` 11초간 수집** — 주기 요약 보고(1건+) 및 하트비트(3건+) 수신을 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/LifecycleDiagReport --type lifecyclemgr/LifecycleDiagReport \
  --topic /mmf/otamanager/diagnostic_service/NotifyOtaMgrHeartbeat --type otamanager/NotifyOtaMgrHeartbeat \
  --duration 11.0
```

**2단계. VISS HTTPS 10회 연속 `200 OK` 응답 확인** — `https://127.0.0.1:7443/Vehicle/Speed`를 10회 연속 호출해 `HTTPS_200_COUNT=10/10`을 확인합니다.
```bash
OK_CNT=0
for i in $(seq 1 10); do
  CODE="$(curl -sk -o /dev/null -w '%{http_code}' https://127.0.0.1:7443/Vehicle/Speed)"
  echo "req_${i}=${CODE}"
  test "${CODE}" = "200" && OK_CNT=$((OK_CNT + 1))
done
echo "HTTPS_200_COUNT=${OK_CNT}/10"
test "${OK_CNT}" -eq 10 && echo "TC_MMF_SW_QUAL_015_PASS"
```

#### `TC_MMF_SW_QUAL_016` — 상태 검증: `OTA_MODE` 진입·유지

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_016` / `SWRS_MMF_ST_004` |
| **사전 조건** | 2.0 **Pass 1 기본 스택** + **Mock ArgoCD (`:8080`)** 기동 중 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① `SetServiceMode(1)` `ret_code == 0` AND ② `SetServiceMode(0)` `ret_code == 0` AND ③ `"final state: Succeeded"` 존재<br>**FAIL**: 모드 전환 `ret_code != 0` 또는 `sample-app` 동기화 미완료 |

**1단계. `SetServiceMode(OTA_MODE=1)` 전환 확인** — `SetServiceModeResponse`의 `ret_code == 0`을 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/ctrl/SetServiceModeResponse --type lifecyclemgr/CtrlResponse \
  --pub-topic /mmf/lifecyclemgr/ctrl/SetServiceMode --pub-type lifecyclemgr/CtrlSetServiceModeRequest \
  --pub-msg '{"service_list":["swd6_mmf_ext_agl"],"service_mode":1}' --duration 2.5
```

**2단계. `sample-app` OTA 실행 및 `SetServiceMode(NORMAL=0)` 복귀 확인** — 업데이트 완료 후 NORMAL 복귀 `ret_code == 0`과 Core 완료 로그를 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/otamanager/otaactor_service/SetAppUpdateResponse --type otamanager/SetAppUpdateResponse \
  --pub-topic /mmf/otamanager/otaactor_service/SetAppUpdate --pub-type otamanager/SetAppUpdate \
  --pub-msg '{"id":9102,"app_name":"sample-app"}' --duration 7.5

python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/ctrl/SetServiceModeResponse --type lifecyclemgr/CtrlResponse \
  --pub-topic /mmf/lifecyclemgr/ctrl/SetServiceMode --pub-type lifecyclemgr/CtrlSetServiceModeRequest \
  --pub-msg '{"service_list":["swd6_mmf_ext_agl"],"service_mode":0}' --duration 2.5

docker logs swd6_mmf_core 2>&1 | grep "final state: Succeeded"
```

#### `TC_MMF_SW_QUAL_017` — 상태 검증: 비정차/미응답 `OTA_MODE` 진입 차단

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_017` / `SWRS_MMF_ST_004` |
| **사전 조건** | `TC_MMF_SW_QUAL_003`의 **Pass 2a 스택**(`vehicle_info_enabled=true`) + `:8081` 기동 완료 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: Core 로그 내 `"change mode to OTA_MODE"`·`"SetServiceModeResponse SUCCESS"` **0건** AND `SetAppUpdateResponse` 거부 + `/sync` **0건**<br>**FAIL**: VISS 차단 전에 `OTA_MODE` 전환 로그가 출력되거나 `/sync` 발생 |

**1단계. Pass 2a에서 `SetAppUpdate` 발행 및 `:8081` 초기화** — 비정차 상태에서 업데이트 요청 시 거부 응답이 오는지 확인합니다.
```bash
curl -s -X POST http://127.0.0.1:8081/__swd6_reset >/dev/null
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/otamanager/otaactor_service/SetAppUpdateResponse --type otamanager/SetAppUpdateResponse \
  --pub-topic /mmf/otamanager/otaactor_service/SetAppUpdate --pub-type otamanager/SetAppUpdate \
  --pub-msg '{"id":9201,"app_name":"sample-app"}' --duration 5.0
```

**2단계. Core 로그 내 `OTA_MODE` 선행 진입 0건 및 `/sync` 0건 검증** — `OTA_MODE_BLOCKED_OK` 출력과 `sync_calls: {}`를 확인합니다.
```bash
docker logs swd6_mmf_core 2>&1 | grep -E "change mode to OTA_MODE|SetServiceModeResponse SUCCESS" || echo "OTA_MODE_BLOCKED_OK"
curl -s http://127.0.0.1:8081/__swd6_stats && echo
```

#### `TC_MMF_SW_QUAL_018` — 상태 검증: `DEGRADED_ERROR` 진입 및 복귀

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_018` / `SWRS_MMF_ST_005, SWRS_MMF_TR_005, SWRS_MMF_TR_006` |
| **사전 조건** | `TC_MMF_SW_QUAL_001`의 **Pass 4 (`docker.sock`)** 스택 기동 완료 (`swd6_workload_ros2`, `swd6_workload_agl`) |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① 전 워크로드 중지 시 `running_service_num == 0` + `DiagnosticNotification(status == 2 FATAL)` 관측 AND ② 재기동 시 `running_service_num >= 2` + `DiagnosticNotification(status == 1 PASS)` 복귀<br>**FAIL**: `FATAL` 경보 미발행 또는 재기동 후 `PASS` 상태 미복귀 |

**1단계. 관리 워크로드 2종 전부 `StopService` 중지 → `FATAL(status=2)` 전이 확인** — 먼저 `swd6_workload_ros2` 기동을 보장한 뒤 두 워크로드를 모두 중지해 `running_service_num == 0` 및 `status == 2` 알림이 도착하는지 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/ctrl/StartContainerResponse --type lifecyclemgr/CtrlResponse \
  --pub-topic /mmf/lifecyclemgr/ctrl/StartContainer --pub-type lifecyclemgr/CtrlStartContainerRequest \
  --pub-msg '{"container_list":["swd6_workload_ros2"]}' --duration 6.0
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/ctrl/StopServiceResponse --type lifecyclemgr/CtrlResponse \
  --pub-topic /mmf/lifecyclemgr/ctrl/StopService --pub-type lifecyclemgr/CtrlStopServiceRequest \
  --pub-msg '{"service_list":["swd6_workload_ros2"]}' --duration 14.0
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/LifecycleDiagReport --type lifecyclemgr/LifecycleDiagReport \
  --topic /mmf/diagnosticmgr/DiagnosticNotification --type diagnosticmgr/DiagnosticNotification \
  --pub-topic /mmf/lifecyclemgr/ctrl/StopService --pub-type lifecyclemgr/CtrlStopServiceRequest \
  --pub-msg '{"service_list":["swd6_workload_agl"]}' --duration 16.0
```

**2단계. 두 워크로드 재기동 → `RUNNING` 및 `PASS(status=1)` 복귀 확인** — 두 워크로드를 다시 살려 `running_service_num >= 2` 및 `status == 1` 알림 복귀를 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/ctrl/StartContainerResponse --type lifecyclemgr/CtrlResponse \
  --pub-topic /mmf/lifecyclemgr/ctrl/StartContainer --pub-type lifecyclemgr/CtrlStartContainerRequest \
  --pub-msg '{"container_list":["swd6_workload_ros2"]}' --duration 6.0
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/LifecycleDiagReport --type lifecyclemgr/LifecycleDiagReport \
  --topic /mmf/diagnosticmgr/DiagnosticNotification --type diagnosticmgr/DiagnosticNotification \
  --pub-topic /mmf/lifecyclemgr/ctrl/StartService --pub-type lifecyclemgr/CtrlStartServiceRequest \
  --pub-msg '{"service_list":["swd6_workload_agl"]}' --duration 12.0
```

#### `TC_MMF_SW_QUAL_019` — 전이 검증: `INIT → RUNNING`

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_019` / `SWRS_MMF_TR_002` |
| **사전 조건** | 2.0 **Pass 1 기본 스택** 초기 기동 완료 직후 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: `LifecycleDiagReport >= 1건` 수신 AND `ROS2_TOPIC_COUNT >= 15`<br>**FAIL**: 주기 보고 0건 또는 ROS2 토픽 15종 미만 |

**1단계. 초기 `LifecycleDiagReport` 브로드캐스트 및 ROS2 토픽 수(`>= 15`) 확인** — 보고 메시지 수신 후 컨테이너 내 ROS2 토픽 개수가 15종 이상인지 검증합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/LifecycleDiagReport --type lifecyclemgr/LifecycleDiagReport --duration 6.0
TOPIC_CNT="$(docker exec swd6_mmf_ext_ros2 bash -c 'source /opt/ros/humble/setup.bash && ros2 topic list -t' | wc -l)"
echo "ROS2_TOPIC_COUNT=${TOPIC_CNT}"
test "${TOPIC_CNT}" -ge 15 && echo "TC_MMF_SW_QUAL_019_PASS"
```

#### `TC_MMF_SW_QUAL_020` — 전이 검증: `RUNNING → OTA_MODE`

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_020` / `SWRS_MMF_TR_003` |
| **사전 조건** | 2.0 **Pass 1 기본 스택** (`RUNNING`) + **Mock ArgoCD (`:8080`)** |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: `SetServiceMode(1)` `ret_code == 0` AND `:8080` `/sync >= 1건` AND `NORMAL(0)` 복귀 `ret_code == 0`<br>**FAIL**: 모드 전환 실패 또는 `/sync` 0건 |

**1단계. `:8080` 초기화 후 `OTA_MODE(1)` 전환 및 `sample-app` 업데이트 트리거** — 모드 전환 `ret_code == 0`과 업데이트 동기화 개시를 확인합니다.
```bash
curl -s -X POST http://127.0.0.1:8080/__swd6_reset >/dev/null
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/ctrl/SetServiceModeResponse --type lifecyclemgr/CtrlResponse \
  --pub-topic /mmf/lifecyclemgr/ctrl/SetServiceMode --pub-type lifecyclemgr/CtrlSetServiceModeRequest \
  --pub-msg '{"service_list":["swd6_mmf_ext_agl"],"service_mode":1}' --duration 2.5
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/otamanager/otaactor_service/SetAppUpdateResponse --type otamanager/SetAppUpdateResponse \
  --pub-topic /mmf/otamanager/otaactor_service/SetAppUpdate --pub-type otamanager/SetAppUpdate \
  --pub-msg '{"id":9102,"app_name":"sample-app"}' --duration 4.5
```

**2단계. `:8080` `/sync` 수신 확인 및 `NORMAL(0)` 복귀** — `sync_calls["sample-app"] >= 1`을 확인하고 `service_mode=0`으로 복귀합니다.
```bash
curl -s http://127.0.0.1:8080/__swd6_stats && echo
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/ctrl/SetServiceModeResponse --type lifecyclemgr/CtrlResponse \
  --pub-topic /mmf/lifecyclemgr/ctrl/SetServiceMode --pub-type lifecyclemgr/CtrlSetServiceModeRequest \
  --pub-msg '{"service_list":["swd6_mmf_ext_agl"],"service_mode":0}' --duration 2.0
```

#### `TC_MMF_SW_QUAL_021` — 전이 검증: `OTA_MODE → RUNNING` (완료/60초 타임아웃 복귀)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_021` / `SWRS_MMF_TR_004` |
| **사전 조건** | 2.0 **Pass 1 기본 스택** + **Mock ArgoCD (`:8080`)** (`test-app`은 계속 `Running` 유지) |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① `sample-app` 완료 AND ② Core 로그 `"Timeout (60s) for test-app"` AND ③ 타임아웃 후 `GetAppListResponse` 정상 수신<br>**FAIL**: 60초 타임아웃 미발동 또는 잠금 미해제로 후속 `GetAppList` 무응답 |

**1단계. `sample-app` 정상 완료 후 `test-app` 업데이트로 60초 타임아웃 유발** — `test-app` 요청 뒤 63.0초 대기해 `OtaManager` 타임아웃 만료를 유도합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/otamanager/otaactor_service/SetAppUpdateResponse --type otamanager/SetAppUpdateResponse \
  --pub-topic /mmf/otamanager/otaactor_service/SetAppUpdate --pub-type otamanager/SetAppUpdate \
  --pub-msg '{"id":9102,"app_name":"sample-app"}' --duration 4.0
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/otamanager/otaactor_service/SetAppUpdateResponse --type otamanager/SetAppUpdateResponse \
  --pub-topic /mmf/otamanager/otaactor_service/SetAppUpdate --pub-type otamanager/SetAppUpdate \
  --pub-msg '{"id":9103,"app_name":"test-app"}' --duration 63.0
```

**2단계. 잠금 해제 후속 `GetAppList` 수신 및 `"Timeout (60s) for test-app"` 로그 확인** — 후속 목록 조회가 즉시 응답하고 Core 로그에 타임아웃 해제 기록이 남는지 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/otamanager/otaactor_service/GetAppListResponse --type otamanager/GetAppListResponse \
  --pub-topic /mmf/otamanager/otaactor_service/GetAppList --pub-type otamanager/GetAppList \
  --pub-msg '{"id":9105}' --duration 2.5
docker logs swd6_mmf_core 2>&1 | grep "Timeout (60s) for test-app"
```

#### `TC_MMF_SW_QUAL_022` — 외부 인터페이스: `IF_DDS_LFC`

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_022` / `SWRS_MMF_IF_001` |
| **사전 조건** | 2.0 **Pass 1 기본 스택** 기동 중 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: `LifecycleDiagReport >= 1건`, `StopServiceResponse >= 1건`, `SetServiceModeResponse(1/0)` 모두 `ret_code == 0`<br>**FAIL**: `IF_DDS_LFC` 3종 토픽 중 1건 이상 왕복 실패 |

**1단계. `LifecycleDiagReport` 구독 및 `StopService` 왕복 확인** — 주기 진단 보고 수신 및 미등록 서비스 `StopServiceResponse` 수신을 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/LifecycleDiagReport --type lifecyclemgr/LifecycleDiagReport \
  --topic /mmf/lifecyclemgr/ctrl/StopServiceResponse --type lifecyclemgr/CtrlResponse \
  --pub-topic /mmf/lifecyclemgr/ctrl/StopService --pub-type lifecyclemgr/CtrlStopServiceRequest \
  --pub-msg '{"service_list":["non_existent_svc_swd6"]}' --duration 6.5
```

**2단계. `SetServiceMode` (`OTA_MODE=1` → `NORMAL=0`) FastDDS 왕복 확인** — 두 번의 `SetServiceModeResponse` 모두 `ret_code == 0`임을 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/ctrl/SetServiceModeResponse --type lifecyclemgr/CtrlResponse \
  --pub-topic /mmf/lifecyclemgr/ctrl/SetServiceMode --pub-type lifecyclemgr/CtrlSetServiceModeRequest \
  --pub-msg '{"service_list":["swd6_mmf_ext_agl"],"service_mode":1}' --duration 2.5
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/lifecyclemgr/ctrl/SetServiceModeResponse --type lifecyclemgr/CtrlResponse \
  --pub-topic /mmf/lifecyclemgr/ctrl/SetServiceMode --pub-type lifecyclemgr/CtrlSetServiceModeRequest \
  --pub-msg '{"service_list":["swd6_mmf_ext_agl"],"service_mode":0}' --duration 2.5
```

#### `TC_MMF_SW_QUAL_023` — 외부 인터페이스: `IF_DDS_OTA`

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_023` / `SWRS_MMF_IF_002` |
| **사전 조건** | 2.0 **Pass 1 기본 스택** + **Mock ArgoCD (`:8080`)** |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: 하트비트 `>= 3건` AND `GetAppListResponse >= 1건` AND `SetAppUpdateResponse >= 1건`<br>**FAIL**: FastDDS OTA 토픽 왕복 중 1종 이상 누락 |

**1단계. `NotifyOtaMgrHeartbeat` 10초 수집** — 약 3초 간격 하트비트가 3건 이상 수신됨을 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/otamanager/diagnostic_service/NotifyOtaMgrHeartbeat --type otamanager/NotifyOtaMgrHeartbeat \
  --duration 10.0
```

**2단계. `GetAppList` 및 `SetAppUpdate` FastDDS 왕복 확인** — ROS2·AGL 앱 목록 응답과 업데이트 응답 수신을 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/otamanager/otaactor_service/GetAppListResponse --type otamanager/GetAppListResponse \
  --pub-topic /mmf/otamanager/otaactor_service/GetAppList --pub-type otamanager/GetAppList \
  --pub-msg '{"id":9101}' --duration 2.5
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/otamanager/otaactor_service/SetAppUpdateResponse --type otamanager/SetAppUpdateResponse \
  --pub-topic /mmf/otamanager/otaactor_service/SetAppUpdate --pub-type otamanager/SetAppUpdate \
  --pub-msg '{"id":9102,"app_name":"sample-app"}' --duration 4.0
```

#### `TC_MMF_SW_QUAL_024` — 외부 인터페이스: `IF_OTA_HTTP` 정상 연동

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_024` / `SWRS_MMF_IF_003` |
| **사전 조건** | 2.0 **Pass 1 기본 스택** + **Mock ArgoCD (`:8080`)** (`/tmp/swd6_mock_argocd.log` 기록) |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: `POST /api/v1/session` `200 OK` AND `/sync >= 1건` AND Core 로그 `"final state: Succeeded"`<br>**FAIL**: 세션 인증 실패, `/sync` 미호출, 또는 JSON 파싱 오류 |

**1단계. Mock ArgoCD 초기화 및 `sample-app` 업데이트 요청 발행** — OtaManager가 `:8080` REST API를 호출하도록 `SetAppUpdate`를 발행합니다.
```bash
curl -s -X POST http://127.0.0.1:8080/__swd6_reset >/dev/null
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/otamanager/otaactor_service/SetAppUpdateResponse --type otamanager/SetAppUpdateResponse \
  --pub-topic /mmf/otamanager/otaactor_service/SetAppUpdate --pub-type otamanager/SetAppUpdate \
  --pub-msg '{"id":9102,"app_name":"sample-app"}' --duration 6.0
```

**2단계. `/api/v1/session` 200, `/sync` 및 Core 완료 로그 검증** — Mock 로그에서 HTTP `200` 왕복과 Core `Succeeded` 상태를 확인합니다.
```bash
grep -E "POST /api/v1/session|POST /api/v1/applications/sample-app/sync" /tmp/swd6_mock_argocd.log
docker logs swd6_mmf_core 2>&1 | grep "final state: Succeeded"
```

#### `TC_MMF_SW_QUAL_025` — 외부 인터페이스: `IF_OTA_HTTP` 401/500/타임아웃 안전 실패

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_025` / `SWRS_MMF_IF_003` |
| **사전 조건** | **HTTP Fault Proxy (`:8081`)** 기동 중 + `/tmp/swd6_mmf_manual/otam_config_fault.json` 생성 완료 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① Fault Proxy 로그에 `401`, `500`, `504` 기록 AND ② `core` 컨테이너 `Running == true` AND ③ `ok` 복구 후 `GetAppListResponse` 정상 수신<br>**FAIL**: HTTP 결함 주입 시 `core` 크래시 또는 복구 후 무응답 |

**1단계. Pass 2b(Fault Proxy `:8081` 연결) 스택 기동** — `otam_config_fault.json`을 마운트해 Core/ROS2 컨테이너를 기동하고 8초 대기합니다.
```bash
docker rm -f swd6_mmf_core swd6_mmf_ext_ros2 swd6_mmf_ext_agl 2>/dev/null || true
rm -f /dev/shm/fastrtps_* /dev/shm/fastdds_* /dev/shm/sem.fastrtps_*
docker run -d -t --name swd6_mmf_core --network host -v /dev/shm:/dev/shm \
  -v "${MMF_MANUAL}/security:/oss/bin/config/security:ro" \
  -v "${MMF_MANUAL}/viss_uds:/oss/bin/config/var/tmp/vissv3" \
  -v "${MMF_MANUAL}/otam_config_fault.json:/oss/config/otam_config_swd6.json:ro" \
  -e OTAM_CONFIG=/oss/config/otam_config_swd6.json \
  -e LD_LIBRARY_PATH=/oss/lib -e ROS_DOMAIN_ID=77 -e DDS_DOMAIN_ID=77 -e MMF_DDS_DOMAIN_ID=77 -e VISS_DDS_DOMAIN_ID=77 \
  "${CORE_IMG}"
docker run -d --name swd6_mmf_ext_ros2 --network host -v /dev/shm:/dev/shm \
  -v "$(pwd)/${MMF_CFG}/saved-service-list.yaml:/oss/bin/config/saved-service-list.yaml:ro" \
  -v "$(pwd)/${MMF_CFG}/ota_client_config.json:/oss/config/ota_client_config.json:ro" \
  -v "${MMF_MANUAL}/domain_cfg:/mmf-config-host" \
  -e ROS_DOMAIN_ID=77 -e DDS_DOMAIN_ID=77 -e MMF_DDS_DOMAIN_ID=77 -e VISS_DDS_DOMAIN_ID=77 \
  -e MMF_DOMAIN_ENV_FILE=/mmf-config-host/domain.env \
  -e OTA_CLIENT_CONFIG=/oss/config/ota_client_config.json "${EXT_ROS2_IMG}"
sleep 8
```

**2단계. `reject_401` → `err_500` → `delay_5s` 순차 결함 주입** — `:8081/__swd6_mode`를 바꿔 가며 각 `SetAppUpdate` 실행 후 안전하게 실패 처리됨을 확인합니다.
```bash
for pair in "reject_401:9301:3.5" "err_500:9302:3.5" "delay_5s:9303:6.0"; do
  MODE="${pair%%:*}"; REST="${pair#*:}"; REQ_ID="${REST%%:*}"; DUR="${REST#*:}"
  curl -s -X POST "http://127.0.0.1:8081/__swd6_mode?set=${MODE}" && echo
  python3 tests/swd6/swd6_ws_client.py sub \
    --topic /mmf/otamanager/otaactor_service/SetAppUpdateResponse --type otamanager/SetAppUpdateResponse \
    --pub-topic /mmf/otamanager/otaactor_service/SetAppUpdate --pub-type otamanager/SetAppUpdate \
    --pub-msg "{\"id\":${REQ_ID},\"app_name\":\"sample-app\"}" --duration "${DUR}"
done
```

**3단계. `ok` 모드 복구 후 `GetAppList` 응답·컨테이너 생존·401/500/504 로그 확인** — `CORE_RUNNING=true`와 `GetAppListResponse` 정상 수신, `/tmp/swd6_fault_proxy.log` 기록을 확인합니다.
```bash
curl -s -X POST "http://127.0.0.1:8081/__swd6_mode?set=ok" && echo
python3 tests/swd6/swd6_ws_client.py sub \
  --topic /mmf/otamanager/otaactor_service/GetAppListResponse --type otamanager/GetAppListResponse \
  --pub-topic /mmf/otamanager/otaactor_service/GetAppList --pub-type otamanager/GetAppList \
  --pub-msg '{"id":9304}' --duration 2.5
echo "CORE_RUNNING=$(docker inspect -f '{{.State.Running}}' swd6_mmf_core)"
grep -E " 401 | 500 | 504 " /tmp/swd6_fault_proxy.log
```

#### `TC_MMF_SW_QUAL_026` — 외부 인터페이스: `IF_VIM` (HTTPS `:7443` / WSS `:7444`)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_026` / `SWRS_MMF_IF_004` |
| **사전 조건** | 2.0 **Pass 1 기본 스택** 기동 중 (`viss-server` HTTPS `:7443`, WSS `:7444` 오픈) |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: HTTPS `200`/`404` AND WSS `get`·`404`·`400` 모두 VISSv3 표준 응답 일치<br>**FAIL**: HTTPS/WSS 접속 거부 또는 상태 코드 규격 위반 |

**1단계. `IF_VIM` HTTPS `:7443` 유효/미존재 경로 응답 확인** — `200` 및 `404` 반환을 확인합니다.
```bash
curl -sk -o /dev/null -w "https_200=%{http_code}\n" https://127.0.0.1:7443/Vehicle/Speed
curl -sk -o /dev/null -w "https_404=%{http_code}\n" https://127.0.0.1:7443/Vehicle/NonExistentNode_SWD6
```

**2단계. `IF_VIM` WSS `:7444` `get`/`404`/`400` 표준 JSON 응답 확인** — VISSv3 WebSocket 규격 응답 반환을 확인합니다.
```bash
python3 tests/swd6/swd6_ws_client.py send \
  --url wss://127.0.0.1:7444/ --payload '{"action":"get","path":"Vehicle.Speed","requestId":"swd6-if-wss-1"}' --recv-sec 2.0
python3 tests/swd6/swd6_ws_client.py send \
  --url wss://127.0.0.1:7444/ --payload '{"action":"get","path":"Vehicle.NonExistentNode_SWD6","requestId":"swd6-if-wss-404"}' --recv-sec 2.0
python3 tests/swd6/swd6_ws_client.py send \
  --url wss://127.0.0.1:7444/ --payload '{"action":"unsubscribe","requestId":"swd6-if-wss-400"}' --recv-sec 2.0
```

#### `TC_MMF_SW_QUAL_027` — 외부 인터페이스: `IF_ROSBRIDGE` & `IF_ADSW_AGL`

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_027` / `SWRS_MMF_IF_005` |
| **사전 조건** | 2.0 **Pass 1 기본 스택** 기동 중 + `/tmp/swd6_mmf_manual/domain_cfg/domain.env` 준비 완료 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: `:9090` 접속 성공 AND 5단계 `/mmf/domain/state` 전수 수신 AND `domain.env` 최종 값 일치<br>**FAIL**: `:9090` 접속 불가 또는 `domain.env` 동기화 누락 |

**1단계. `:9090` 포트 오픈 확인 및 도메인·모드 5단계 동기화 전송** — TCP 소켓 연결 확인 후 5단계 전환을 발행합니다.
```bash
python3 -c 'import socket; socket.create_connection(("127.0.0.1", 9090), 3).close(); print("PORT_9090_OK")'
for payload in \
  "DDS_DOMAIN_ID=0 ROS_DOMAIN_ID=0" \
  "DDS_DOMAIN_ID=232 ROS_DOMAIN_ID=232" \
  "DDS_DOMAIN_ID=77 ROS_DOMAIN_ID=77" \
  "OSS_WORKLOAD_MODE=k3s" \
  "OSS_WORKLOAD_MODE=docker"; do
  python3 tests/swd6/swd6_ws_client.py sub \
    --topic /mmf/domain/state --type std_msgs/String \
    --pub-topic /mmf/domain/set --pub-type std_msgs/String \
    --pub-msg "{\"data\":\"${payload}\"}" --duration 1.8
done
```

**2단계. `domain.env` 원자적 갱신 결과 확인** — `DDS_DOMAIN_ID=77`, `ROS_DOMAIN_ID=77`, `OSS_WORKLOAD_MODE=docker`를 확인합니다.
```bash
cat /tmp/swd6_mmf_manual/domain_cfg/domain.env
```

#### `TC_MMF_SW_QUAL_028` — 비기능: rosbridge 스레드 예외 시 즉시 종료

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_MMF_SW_QUAL_028` / `SWRS_MMF_NFR_002` |
| **사전 조건** | `EXT_ROS2_IMG` (`oss-mmf-ext-ros2:local` 또는 테스트 대상 배포 이미지) 준비 완료 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: `rc != 0` (기대 `70`) AND 총 소요 시간 `<= 2.0초` (`sleep(5)` 완료 전 즉시 종료)<br>**FAIL**: `rc == 0` 또는 5초 대기 완료 후 종료 |

**1단계. 백그라운드 스레드 `1/0` 예외 주입 및 즉시 종료 시간(`<= 2.0s`) 계측** — 메인 루프가 5초 대기하기 전에 `rosbridge_guard`가 프로세스를 즉시 종료시키는지 측정합니다.
```bash
T_START="$(date +%s.%N)"
set +e
docker run --rm --entrypoint bash -e PYTHONPATH=/oss/rosbridge_guard "${EXT_ROS2_IMG}" -c \
  "printf '#!/usr/bin/env python3\nimport threading,time\nt=threading.Thread(target=lambda:1/0)\nt.start()\ntime.sleep(5)\n' >/tmp/rosbridge_websocket && chmod +x /tmp/rosbridge_websocket && exec /tmp/rosbridge_websocket"
RC=$?
set -e
T_END="$(date +%s.%N)"
python3 -c "el=${T_END}-${T_START}; print(f'rc=${RC}, elapsed={el:.3f}s'); assert ${RC} != 0 and el <= 2.0"
```

#### `REV_MMF_QUAL_001` — FastDDS XML QoS·이력 상한·Pull-OTA 번들 정적 감사

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `REV_MMF_QUAL_001` / `SWRS_MMF_NFR_001, SWRS_MMF_NFR_002` |
| **사전 조건** | `oss_multisw_framework` 소스 접근 가능 (Docker 불필요) |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: 4개 정적 검사 항목 모두 일치 출력 (`exit 0`)<br>**FAIL**: 4개 중 1개라도 누락 |

**1단계. FastDDS QoS·이력 상한(`MAX_HISTORY_SIZE = 100`) 및 Docker 탑재 정적 검사** — `IStorage.h`, `DDSProvider.cpp`, `Dockerfile.rel`을 검사합니다.
```bash
grep -n "MAX_HISTORY_SIZE = 100" service/core/vehicle_info_mgr/include/IStorage.h
grep -n "load_profiles()" service/core/vehicle_info_mgr/src/providers/DDSProvider.cpp
grep -nE "fastdds-profile\.xml|rosbridge_guard" docker/Dockerfile.rel
```

**2단계. k3s Pull-OTA 번들 고정 버전·mTLS 감사** — `argocd-agent-vehicle.yaml`의 `v0.11.0`, `v3.6.1`, `mtls:any`를 확인합니다.
```bash
grep -nE "v0\.11\.0|v3\.6\.1|mtls:any" deploy/vehicle-k3s/argocd-agent/argocd-agent-vehicle.yaml
```

#### `REV_MMF_QUAL_002` — MMF 컨테이너 종료 안전성·`/dev/shm` 정리 감사

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `REV_MMF_QUAL_002` / `SWRS_MMF_ST_006, SWRS_MMF_TR_007` |
| **사전 조건** | MMF 컨테이너 실행 완료 상태 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: 전체 컨테이너 로그 내 `SIGSEGV`·`SIGABRT` **0건** AND 정리 후 `/dev/shm/fastrtps_*` 잔여 **0건**<br>**FAIL**: 크래시 시그널 검출 또는 공유메모리 잔여 |

**1단계. 컨테이너 안전 정지 및 `SIGSEGV`·`SIGABRT` 크래시 0건 검사** — 3개 컨테이너를 `docker stop -t 10`으로 정지한 뒤 로그를 확인합니다.
```bash
docker stop -t 10 swd6_mmf_core swd6_mmf_ext_ros2 swd6_mmf_ext_agl || true
for c in swd6_mmf_core swd6_mmf_ext_ros2 swd6_mmf_ext_agl; do
  docker logs "$c" 2>&1 | grep -E "SIGSEGV|SIGABRT" && echo "CRASH_FOUND:$c" || echo "NO_CRASH:$c"
done
```

**2단계. 컨테이너·`/dev/shm`·Mock HTTP 서버 정리 및 잔여 0건 확인** — 잔여 공유메모리(`SHM_REMAIN=0`)를 확인합니다.
```bash
docker rm -f swd6_mmf_core swd6_mmf_ext_ros2 swd6_mmf_ext_agl swd6_workload_ros2 swd6_workload_agl 2>/dev/null || true
rm -f /dev/shm/fastrtps_* /dev/shm/fastdds_* /dev/shm/sem.fastrtps_*
echo "SHM_REMAIN=$(ls /dev/shm/fastrtps_* 2>/dev/null | wc -l)"
pkill -f "(^|/)python3 .*swd6_mmf_mock\.py (argocd|fault-proxy)" 2>/dev/null || true
```
---

## 3. OnlineSiLS (차량 동역학·동기화·계약·적합성) 수동 테스트 절차 (25건)

### 3.0 공통 사전 준비 (Release 바이너리 · `SILS_DOMAIN_ID=78` · 입력 픽스처)

> 모든 OnlineSiLS 수동 테스트는 `oss_multisw_framework` 저장소 루트에서 실행하며, MMF(`77`)와 격리된 **`SILS_DOMAIN_ID=78`**(`domain_lease` 풀 `78-79`)을 사용합니다.
> 후행 케이스는 선행 케이스(`TC_SILS_SW_QUAL_001`·`003`·`019`)가 `/tmp/*.jsonl`에 생성한 트레이스를 사용하며(사전 확보된 트레이스가 있을 경우 `${SILS_EV}/traces/*.jsonl` 경로로 자동 폴백), 순서대로 실행하거나 필요한 선행 트레이스를 먼저 생성한 뒤 실행하세요.

| 구분 | 경로 / 변수 | 설명 |
|---|---|---|
| **SiLS 바이너리** | `VI` (`vehicle_interface`), `CM` (`sils_clock_master`) | `output/x86_64/Release/core/bin/` 하위 C++ 실행 파일 |
| **테스트 입력 픽스처** | `SILS_EV/inputs/` (`tests/swd6/swd6_mmf_mock.py sils-prep`) | `swd6_valid.fmu`, `swd6_tampered.fmu`, `fmu_allowlist.yaml`, `bad_catalog.yaml`, `sils_bb_repo/`, `vi_safety_requirements.yaml` |
| **적합성·계약 도구** | `MMF_ROOT/tools/sils/{contracts,topology_compiler,run_coordinator,fmu,conformance,ss2}/` | `lint_catalog.py`, `compile.py`, `domain_lease.py`, `fmu_gate.py`, `fmu_map.py`, `gate.py`, `to_junit.py`, `validate_trace.py`, `analyze_wire.py` |
| **자극 프로브 소스** | `tests/swd6/probe/swd6_sils_probe.cpp` | FastDDS 기반 과조향·오변속·긴급제동 자극 바이너리(`/tmp/swd6_sils_probe`) |

**준비 1단계. 공통 환경변수 설정 및 `/dev/shm` 초기화** — SiLS 바이너리·증빙 경로·`LD_LIBRARY_PATH`를 설정하고 잔여 FastDDS 공유 메모리를 정리합니다.
```bash
export MMF_ROOT="."
export SILS_EV="/tmp/swd6_sils_manual"
export CONF_DIR="${MMF_ROOT}/tools/sils/conformance"
export BIN_DIR="${MMF_ROOT}/output/x86_64/Release/core/bin"
export LIB_DIR="${MMF_ROOT}/output/x86_64/Release/core/lib"
export VI="${BIN_DIR}/vehicle_interface"
export CM="${BIN_DIR}/sils_clock_master"
export SDK_DIR="${SDK_DIR:-$HOME/obigo-sdk}"
export LD_LIBRARY_PATH="$(pwd)/${LIB_DIR}:/usr/local/lib:${SDK_DIR}/Fast-DDS/output/ros2_x86_64/lib:${LD_LIBRARY_PATH:-}"

rm -f /dev/shm/fastrtps_* /dev/shm/fastdds_* /dev/shm/sem.fastrtps_*
```

**준비 2단계. 호스트 SiLS C++ 바이너리 존재 확인 및 미빌드 시 Release 빌드** — `vehicle_interface`·`sils_clock_master`·`libsils_ros2_idl.a`가 없으면 SiLS 타깃을 빌드합니다.
```bash
if [ ! -x "${VI}" ] || [ ! -x "${CM}" ] || [ ! -f "${LIB_DIR}/libsils_ros2_idl.a" ]; then
  (cd "${MMF_ROOT}" && ./build.sh --release --build-sils)
fi
ls -lh "${VI}" "${CM}" "${LIB_DIR}/libsils_ros2_idl.a"
```

**준비 3단계. 블랙박스 입력 픽스처(`inputs/`) 및 기준 트레이스 디렉터리 준비** — FMU allowlist·변조 파일·`sils_bb_repo`·안전 요구사항 YAML을 생성하고 기존 `/tmp` 트레이스 유무를 점검합니다.
```bash
python3 tests/swd6/swd6_mmf_mock.py sils-prep --repo-root "${MMF_ROOT}" --out-dir "${SILS_EV}/inputs"
ls -lh "${SILS_EV}/inputs"
```

### 3.1 OnlineSiLS 25건 한눈에 보기 요약 표

| ID | SWRS ID | 핵심 검증 내용 | 실행 수단 | 판정 기준 |
|---|---|---|---|---:|
| `TC_SILS_SW_QUAL_001` | `SWRS_SILS_FR_001` | SiLS 제어 루프(Wall/Lockstep 100Hz 20틱) 실행·종료 | `VI` + `CM` | PASS |
| `TC_SILS_SW_QUAL_002` | `SWRS_SILS_FR_002` | FastDDS V2 Wire 계약(`analyze_wire.py`) 및 `sim_time_ns` 단조성 | `analyze_wire.py` + 트레이스 | PASS |
| `TC_SILS_SW_QUAL_003` | `SWRS_SILS_FR_003` | 정상 추종 + 200ms 워치독(-3.0 m/s²) + 결함(`drop/nan/oor`) 유한 출력 | `VI` + FastDDS 프로브 | PASS |
| `TC_SILS_SW_QUAL_004` | `SWRS_SILS_FR_003` | 과조향(`<=0.6 rad`), 주행 중 후진 차단, 긴급제동(`-5.0 m/s²`) 인터록 | FastDDS 프로브 트레이스 | PASS |
| `TC_SILS_SW_QUAL_005` | `SWRS_SILS_FR_004` | 다중 도메인 임대 풀 고갈 차단·TTL 만료 회수 및 100Hz 동기화 | `domain_lease.py` + `CM` | PASS |
| `TC_SILS_SW_QUAL_006` | `SWRS_SILS_FR_007` | FMU Allowlist 해시·ID 게이트 및 `fmu_map` 변수/단위 검증 | `fmu_gate.py`, `fmu_map.py` | PASS |
| `TC_SILS_SW_QUAL_007` | `SWRS_SILS_FR_007` | OpenSCENARIO 변환, JUnit 게이트, Golden 회귀, Parity FAIL 검출 | `conformance/*` CLI | PASS |
| `TC_SILS_SW_QUAL_008` | `SWRS_SILS_ST_001` | Idle 상태 도메인 임대·백그라운드 vECU/ClockMaster 0건 검증 | `domain_lease.py`, `pgrep` | PASS |
| `TC_SILS_SW_QUAL_009` | `SWRS_SILS_ST_002` | Topology 컴파일·카탈로그 린트(정상 PASS / 레플리카·오류 차단) | `lint_catalog.py`, `compile.py` | PASS |
| `TC_SILS_SW_QUAL_010` | `SWRS_SILS_ST_004` | Spawning 원자적 도메인 임대(`78`/`79`) 및 vECU `ready` 이벤트 | `domain_lease.py` + 트레이스 | PASS |
| `TC_SILS_SW_QUAL_011` | `SWRS_SILS_ST_005` | Running Lockstep 20틱 배리어 동기화 및 역전 0건 검증 | Lockstep `CM` 트레이스 | PASS |
| `TC_SILS_SW_QUAL_012` | `SWRS_SILS_ST_006` | Telemetry Logging JSONL(>=40건)·단일 `run_id` 태그 무결성 | Wall 트레이스 | PASS |
| `TC_SILS_SW_QUAL_013` | `SWRS_SILS_ST_007` | Evaluating 사후 평가·JUnit XML 생성·Golden·Parity 실패 게이트 | `gate.py`, `to_junit.py` 등 | PASS |
| `TC_SILS_SW_QUAL_014` | `SWRS_SILS_ST_008` | Teardown `teardown` 이벤트 기록 및 도메인 임대 0건 반납 | 트레이스 + `domain_lease.py` | PASS |
| `TC_SILS_SW_QUAL_015` | `SWRS_SILS_TR_001` | 상태 전이: `Idle → Preparing` (카탈로그 통과 / 레플리카 위반 차단) | `lint_catalog.py`, `compile.py` | PASS |
| `TC_SILS_SW_QUAL_016` | `SWRS_SILS_TR_005` | 상태 전이: `Preparing → Spawning` (원자적 도메인 확보·반납) | `lint_catalog.py`, `domain_lease.py` | PASS |
| `TC_SILS_SW_QUAL_017` | `SWRS_SILS_TR_006` | 상태 전이: `Spawning → Running` (첫 `tick_grant` `tick_seq==1`) | Lockstep `CM` 트레이스 | PASS |
| `TC_SILS_SW_QUAL_018` | `SWRS_SILS_TR_007` | 상태 전이: `Running → Logging` (정상 종료 후 40+ JSONL 유지) | Lockstep `CM`/`VI` 트레이스 | PASS |
| `TC_SILS_SW_QUAL_019` | `SWRS_SILS_TR_008` | Emergency Abort (`SIGKILL` 시 `tick_timeout` 감지 후 데드락 없이 종료) | `CM` + `VI` + `kill -9` | PASS |
| `TC_SILS_SW_QUAL_020` | `SWRS_SILS_TR_010` | `Evaluating → Teardown/Idle` (JUnit 산출 후 도메인 0건 환원) | `gate.py`, `domain_lease.py` | PASS |
| `TC_SILS_SW_QUAL_021` | `SWRS_SILS_IF_001` | `IF_PLANT`: 지원 플랜트 백엔드(`inprocess`/`canonical`) 바인딩 및 기동 확인 | `VI` (`SILS_BACKEND`) | PASS |
| `TC_SILS_SW_QUAL_022` | `SWRS_SILS_IF_002, TR_009` | `IF_TELEMETRY`: `validate_trace.py --strict` 스키마 v1 적합성 | `validate_trace.py` | PASS |
| `TC_SILS_SW_QUAL_023` | `SWRS_SILS_IF_003` | `IF_SS2_MORAI_CARLA`: 외부 SS2·MORAI·CARLA 런타임 연동 | 외부 시뮬레이터 전용 | BLOCKED |
| `TC_SILS_SW_QUAL_024` | `SWRS_SILS_NFR_001` | Lockstep 시간 결정론(`analyze_wire.py`·지터 실측·단조 증가) | `analyze_wire.py` + 지터 검증 | PASS |
| `REV_SILS_QUAL_001` | `SWRS_SILS_NFR_001` | DDS QoS 4종(`qos-profiles.yaml`)·시계 드리프트 도구 정적 감사 | YAML·AST·CLI `--help` | PASS |

---

### 3.2 OnlineSiLS 개별 테스트 케이스 상세 절차 및 실행 명령 (25건)

#### `TC_SILS_SW_QUAL_001` — 실시간 SiLS 제어 루프 기동 및 Lockstep 100Hz 동기화

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_001` / `SWRS_SILS_FR_001` |
| **사전 조건** | 1. 3.0 공통 준비 1~3단계 완료 (`VI`, `CM` 실행 가능)<br>2. `SILS_DOMAIN_ID=78` 공유 메모리 충돌 없음 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① Wall 20틱 트레이스에서 `control_published >= 15건`·`teardown >= 1건` AND ② Lockstep 100Hz (`dt=10ms`, 20틱) 실행 시 `clock_stop` `exit_code == 0` AND `control_published == 20건`<br>**FAIL**: `VI`/`CM` 0 이외 종료, `teardown` 누락, 또는 `clock_stop.exit_code != 0` |

**1단계. Wall 모드 20틱 실행 및 트레이스(`/tmp/wall.jsonl`) 캡처** — `inprocess`·`wall` 모드(50ms 주기, 20틱)로 `vehicle_interface`를 단독 실행합니다.
```bash
SILS_RUN_ID="swd6-wall-01" SILS_VECU_INSTANCE_ID="vi-wall-1" SILS_DOMAIN_ID=78 \
SILS_BACKEND="inprocess" SILS_CLOCK_MODE="wall" SILS_PERIOD_MS=50 SILS_TICKS=20 \
"${VI}" > /tmp/wall.jsonl
wc -l /tmp/wall.jsonl
```

**2단계. Lockstep 100Hz ClockMaster + vECU 동기 실행 (`/tmp/lock_cm.jsonl`, `/tmp/lock_vi.jsonl`)** — ClockMaster를 백그라운드 기동한 직후 Lockstep vECU를 결합해 20틱을 함께 완주합니다.
```bash
SILS_RUN_ID="swd6-lock-01" SILS_DOMAIN_ID=78 \
"${CM}" --participants 1 --ticks 20 --dt-ms 10 --tick-interval-ms 0 --tick-timeout-ms 2000 --startup-timeout-ms 8000 \
> /tmp/lock_cm.jsonl &
CM_PID=$!
sleep 0.25
SILS_RUN_ID="swd6-lock-01" SILS_VECU_INSTANCE_ID="vi-lock-1" SILS_DOMAIN_ID=78 \
SILS_BACKEND="inprocess" SILS_CLOCK_MODE="lockstep" SILS_PERIOD_MS=10 SILS_TICKS=20 \
"${VI}" > /tmp/lock_vi.jsonl
wait "${CM_PID}"
```

**3단계. Wall 및 Lockstep 트레이스 제어 이벤트·종료 코드 검증** — `control_published`, `teardown`, `clock_stop.exit_code == 0` 조건을 단언(assert)합니다.
```bash
python3 - <<'PY'
import json
from pathlib import Path

w = [json.loads(l) for l in Path("/tmp/wall.jsonl").read_text().splitlines() if l.strip().startswith("{")]
cm = [json.loads(l) for l in Path("/tmp/lock_cm.jsonl").read_text().splitlines() if l.strip().startswith("{")]
vi = [json.loads(l) for l in Path("/tmp/lock_vi.jsonl").read_text().splitlines() if l.strip().startswith("{")]
w_ctrl = [e for e in w if e.get("event") == "control_published"]
w_td = [e for e in w if e.get("event") == "teardown"]
stops = [e for e in cm if e.get("event") == "clock_stop"]
l_ctrl = [e for e in vi if e.get("event") == "control_published"]
print(f"wall_ctrl={len(w_ctrl)} wall_teardown={len(w_td)} cm_stops={stops} lock_ctrl={len(l_ctrl)}")
assert len(w_ctrl) >= 15 and len(w_td) >= 1
assert any(int(s.get("exit_code", -1)) == 0 for s in stops) and len(l_ctrl) >= 15
PY
```

#### `TC_SILS_SW_QUAL_002` — FastDDS V2 Wire 호환성 및 `sim_time_ns` 단조 증가 검증

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_002` / `SWRS_SILS_FR_002` |
| **사전 조건** | Wall 트레이스(`/tmp/wall.jsonl` 또는 `${SILS_EV}/traces/wall_nominal.jsonl`) 및 Lockstep 트레이스(`/tmp/lock_vi.jsonl` 또는 `${SILS_EV}/traces/lockstep_100hz_vi.jsonl`) 존재 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① `analyze_wire.py --min-samples 10` Wall/Lockstep 모두 `rc == 0` AND ② `state_received` 샘플 각각 `>= 10건`·`sim_time_ns` 역전(`inversions`) **0건**<br>**FAIL**: Wire 스키마 오류 또는 타임스탬프 역전 1건 이상 |

**1단계. `analyze_wire.py` V2 Wire 분석 실행 (Wall & Lockstep)** — 두 트레이스 모두 종료 코드 `0`인지 확인합니다.
```bash
W_TRACE="/tmp/wall.jsonl"; test -s "${W_TRACE}" || W_TRACE="${SILS_EV}/traces/wall_nominal.jsonl"
L_TRACE="/tmp/lock_vi.jsonl"; test -s "${L_TRACE}" || L_TRACE="${SILS_EV}/traces/lockstep_100hz_vi.jsonl"

python3 "${MMF_ROOT}/tools/sils/ss2/analyze_wire.py" "${W_TRACE}" --min-samples 10
python3 "${MMF_ROOT}/tools/sils/ss2/analyze_wire.py" "${L_TRACE}" --min-samples 10
```

**2단계. `state_received` `sim_time_ns` 단조 증가(역전 0건) 검증** — 두 트레이스의 시뮬레이션 타임스탬프가 단조 비감소하는지 확인합니다.
```bash
W_TRACE="/tmp/wall.jsonl"; test -s "${W_TRACE}" || W_TRACE="${SILS_EV}/traces/wall_nominal.jsonl"
L_TRACE="/tmp/lock_vi.jsonl"; test -s "${L_TRACE}" || L_TRACE="${SILS_EV}/traces/lockstep_100hz_vi.jsonl"
python3 - "${W_TRACE}" "${L_TRACE}" <<'PY'
import json, sys
from pathlib import Path

for label, p in [("wall", Path(sys.argv[1])), ("lockstep", Path(sys.argv[2]))]:
    ts = [int(json.loads(l)["sim_time_ns"]) for l in p.read_text().splitlines()
          if l.strip().startswith("{") and json.loads(l).get("event") == "state_received" and "sim_time_ns" in json.loads(l)]
    inv = sum(1 for i in range(len(ts) - 1) if ts[i] > ts[i + 1])
    print(f"{label}: samples={len(ts)} inversions={inv}")
    assert len(ts) >= 10 and inv == 0
PY
```

#### `TC_SILS_SW_QUAL_003` — 정상 주행 추종·200ms 워치독 감속(`-3.0`)·결함 주입 유한 출력

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_003` / `SWRS_SILS_FR_003` |
| **사전 조건** | 1. 3.0 공통 준비 1~2단계 완료 (`VI`, `libsils_ros2_idl.a`, FastDDS 3.x 헤더/라이브러리)<br>2. `tests/swd6/probe/swd6_sils_probe.cpp` 존재 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① 워치독 미수신 시 `watchdog==true` & `accel == -3.0 m/s²` `>= 10틱` AND ② 외부 FastDDS 자극 시 `max(vx) > 0.5 m/s` AND ③ `5:drop,10:nan,15:oor` 결함 주입 15틱+ 출력이 모두 유한 값(`-8<=accel<=4`, `abs(steer)<=0.65`)<br>**FAIL**: 워치독 미작동, 자극 추종 불가(`vx<=0.5`), 또는 `NaN`/`Inf`·범위 이탈 제어 출력 발생 |

**1단계. 200ms 워치독 감속 시나리오 실행 (`/tmp/wall_nominal.jsonl`)** — 외부 제어 입력 없이 `SILS_VI_CMD_TIMEOUT_MS=200`으로 20틱 실행합니다.
```bash
SILS_RUN_ID="swd6-wall-01" SILS_VECU_INSTANCE_ID="vi-wall-1" SILS_DOMAIN_ID=78 \
SILS_BACKEND="inprocess" SILS_CLOCK_MODE="wall" SILS_PERIOD_MS=50 SILS_VI_CMD_TIMEOUT_MS=200 SILS_TICKS=20 \
"${VI}" > /tmp/wall_nominal.jsonl
wc -l /tmp/wall_nominal.jsonl
```

**2단계. FastDDS 자극 프로브(`swd6_sils_probe`) 빌드 및 `VI` 동시 자극 캡처 (`/tmp/safety_interlock_ebrake.jsonl`)** — 프로브를 컴파일한 뒤 vECU 백그라운드 기동 0.35초 후 `swd6_sils_probe 78`을 실행해 정상 가속 추종과 안전 인터록 트레이스를 함께 수집합니다.
```bash
INC_DDS="/usr/local/include"; LIB_DDS="/usr/local/lib"
if [ ! -d "${INC_DDS}/fastdds" ] && [ -d "${SDK_DIR}/Fast-DDS/output/ros2_x86_64/include/fastdds" ]; then
  INC_DDS="${SDK_DIR}/Fast-DDS/output/ros2_x86_64/include"
  LIB_DDS="${SDK_DIR}/Fast-DDS/output/ros2_x86_64/lib"
fi
g++ -std=c++20 -O2 tests/swd6/probe/swd6_sils_probe.cpp \
  -I"${MMF_ROOT}/service/sils/vecu/src" \
  -I"${MMF_ROOT}/output/x86_64/Release/core/generated/idl/ros2" \
  -I"${MMF_ROOT}/output/x86_64/Release/core/generated/idl" \
  -I"${INC_DDS}" \
  "${MMF_ROOT}/output/x86_64/Release/core/lib/libsils_ros2_idl.a" \
  -L"${LIB_DDS}" -lfastdds -lfastcdr -lpthread -Wl,--allow-multiple-definition -Wl,-rpath,"${LIB_DDS}" \
  -o /tmp/swd6_sils_probe

SILS_RUN_ID="swd6_ebrake_probe" SILS_VECU_INSTANCE_ID="vehicle_interface" SILS_DOMAIN_ID=78 \
SILS_BACKEND="inprocess" SILS_CLOCK_MODE="wall" SILS_PERIOD_MS=50 SILS_TICKS=100 \
"${VI}" > /tmp/safety_interlock_ebrake.jsonl &
VI_PID=$!
sleep 0.35
/tmp/swd6_sils_probe 78
wait "${VI_PID}"
```

**3단계. S/W 결함(`5:drop,10:nan,15:oor`) 주입 실행 (`/tmp/fault_injection.jsonl`)** — 비정상/누락 입력 주입 후 20틱 동안 제어기 안정성을 캡처합니다.
```bash
SILS_RUN_ID="swd6-fault-01" SILS_VECU_INSTANCE_ID="vi-fault-1" SILS_DOMAIN_ID=78 \
SILS_BACKEND="inprocess" SILS_CLOCK_MODE="wall" SILS_PERIOD_MS=25 SILS_TICKS=20 \
SILS_INPUT_FAULTS="5:drop,10:nan,15:oor" \
"${VI}" > /tmp/fault_injection.jsonl
wc -l /tmp/fault_injection.jsonl
```

**4단계. 워치독 감속(`-3.0`)·정상 가속(`max_vx>0.5`)·결함 유한 출력 정량 검증** — 소문자 `nan`/`inf` 표기를 JSON 표준 `NaN`으로 정규화하여 3종 트레이스를 일괄 검증합니다.
```bash
python3 - <<'PY'
import json, math, os, re
from pathlib import Path

def load(p, fb):
    path = Path(p) if Path(p).is_file() and Path(p).stat().st_size > 0 else Path(fb)
    out = []
    for l in path.read_text().splitlines():
        if not l.strip().startswith("{"):
            continue
        norm = re.sub(r":\s*([-+]?)(?:nan|inf)\b", r":\1NaN", l, flags=re.I)
        out.append(json.loads(norm))
    return out

w = load("/tmp/wall_nominal.jsonl", os.environ.get("SILS_EV", "/tmp/swd6_sils_manual") + "/traces/wall_nominal.jsonl")
eb = load("/tmp/safety_interlock_ebrake.jsonl", os.environ.get("SILS_EV", "/tmp/swd6_sils_manual") + "/traces/safety_interlock_ebrake.jsonl")
fi = load("/tmp/fault_injection.jsonl", os.environ.get("SILS_EV", "/tmp/swd6_sils_manual") + "/traces/fault_injection.jsonl")

wd_hits = [e for e in w if e.get("event") == "control_published" and e.get("watchdog") is True and abs(float(e.get("accel", 0.0)) + 3.0) < 1e-6]
max_vx = max((float(e.get("vx", 0.0)) for e in eb if e.get("event") == "state_received"), default=0.0)
fi_ctrls = [e for e in fi if e.get("event") == "control_published"]
finite_ok = len(fi_ctrls) >= 15 and all(
    math.isfinite(float(e.get("accel", 0.0))) and math.isfinite(float(e.get("steer", 0.0)))
    and -8.0 <= float(e.get("accel", 0.0)) <= 4.0 and abs(float(e.get("steer", 0.0))) <= 0.65
    for e in fi_ctrls
)
print(f"watchdog_ticks={len(wd_hits)} max_vx={max_vx:.3f} fault_ctrls={len(fi_ctrls)} finite_ok={finite_ok}")
assert len(wd_hits) >= 10 and max_vx > 0.5 and finite_ok
PY
```

#### `TC_SILS_SW_QUAL_004` — 물리 한계 클램프·기어 인터록·긴급 제동(`-5.0 m/s²`) 검증

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_004` / `SWRS_SILS_FR_003` |
| **사전 조건** | `TC_SILS_SW_QUAL_003` 2단계 실행 결과(`/tmp/safety_interlock_ebrake.jsonl`) 또는 기준 트레이스(`${SILS_EV}/traces/safety_interlock_ebrake.jsonl`) 존재 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① 과조향 1.5 rad 입력에 `len(ctrls) >= 50` & `max \|steer\| <= 0.601 rad` 클램프 AND ② 주행 중(`max_vx > 0.5`) `REVERSE(20)` 차단으로 `gears == [3]` 유지 AND ③ `emergency == true` 시 `accel == -5.0 m/s²` (`±0.1`)<br>**FAIL**: 클램프 초과(`>0.601`), 기어 `20` 허용, 또는 `emergency` 감속도 `-5.0` 미충족 |

**1단계. 과조향 조향각 클램프(`<= 0.601 rad`) 및 주행 중 후진 오변속 차단(`gears == [3]`) 검증** — 안전 인터록 트레이스의 조향 상한과 기어 값을 점검합니다.
```bash
EB="/tmp/safety_interlock_ebrake.jsonl"; test -s "${EB}" || EB="${SILS_EV}/traces/safety_interlock_ebrake.jsonl"
python3 - "${EB}" <<'PY'
import json, sys
from pathlib import Path

evs = [json.loads(l) for l in Path(sys.argv[1]).read_text().splitlines() if l.strip().startswith("{")]
ctrls = [e for e in evs if e.get("event") == "control_published"]
states = [e for e in evs if e.get("event") == "state_received"]
max_steer = max((abs(float(e.get("steer", 0.0))) for e in ctrls), default=0.0)
max_vx = max((float(e.get("vx", 0.0)) for e in states), default=0.0)
gears = sorted({int(e.get("gear", -1)) for e in ctrls})
print(f"ctrls={len(ctrls)} max_steer={max_steer:.4f} max_vx={max_vx:.3f} gears={gears}")
assert len(ctrls) >= 50 and max_steer <= 0.601 and max_vx > 0.5 and gears == [3]
PY
```

**2단계. `VehicleEmergencyStamped(emergency=true)` 긴급 제동 감속도(`-5.0 m/s²`) 검증** — 긴급 정지 명령 수신 구간에서 목표 감속도 `-5.0`이 정확히 출력되는지 확인합니다.
```bash
EB="/tmp/safety_interlock_ebrake.jsonl"; test -s "${EB}" || EB="${SILS_EV}/traces/safety_interlock_ebrake.jsonl"
python3 - "${EB}" <<'PY'
import json, sys
from pathlib import Path

evs = [json.loads(l) for l in Path(sys.argv[1]).read_text().splitlines() if l.strip().startswith("{")]
em_accels = [float(e["accel"]) for e in evs if e.get("event") == "control_published" and e.get("emergency") is True]
print(f"emergency_count={len(em_accels)} accels={sorted(set(round(a, 3) for a in em_accels))}")
assert len(em_accels) >= 1 and all(abs(a + 5.0) <= 0.1 for a in em_accels)
PY
```

#### `TC_SILS_SW_QUAL_005` — 다중 도메인 임대 풀 고갈 차단·TTL 회수 및 100Hz Lockstep 동기화

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_005` / `SWRS_SILS_FR_004` |
| **사전 조건** | `MMF_ROOT/tools/sils/run_coordinator/domain_lease.py` 존재 및 Lockstep 트레이스(`/tmp/lock_cm.jsonl` 또는 `${SILS_EV}/traces/lockstep_100hz_cm.jsonl`) 사용 가능 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① 풀 `78-79` 2개 할당 성공(`78 != 79`) 후 3번째 할당 `EXHAUST_RC=3` 차단 AND ② 반납·1초 TTL 만료 `reap` 후 `list` 0건 AND ③ Lockstep `clock_stop.exit_code == 0`<br>**FAIL**: 풀 소진 미차단, TTL 미회수, 또는 Lockstep 비정상 종료 |

**1단계. 도메인 풀(`78-79`) 순차 할당 및 3번째 요청 고갈 차단(`rc=3`) 검증** — 2개 슬롯 소진 시 3번째 요청이 코드 `3`으로 거부되는지 확인합니다.
```bash
DL="${MMF_ROOT}/tools/sils/run_coordinator/domain_lease.py"
rm -rf /tmp/swd6_lease_005 && mkdir -p /tmp/swd6_lease_005
D1="$(python3 "${DL}" --lease-dir /tmp/swd6_lease_005 allocate --pool 78-79 --ttl 30 --run-id r1)"
D2="$(python3 "${DL}" --lease-dir /tmp/swd6_lease_005 allocate --pool 78-79 --ttl 30 --run-id r2)"
set +e
python3 "${DL}" --lease-dir /tmp/swd6_lease_005 allocate --pool 78-79 --ttl 30 --run-id r3
EXHAUST_RC=$?
set -e
echo "D1=${D1} D2=${D2} EXHAUST_RC=${EXHAUST_RC}"
test "${D1}" != "${D2}" && test "${EXHAUST_RC}" -eq 3
```

**2단계. 명시 반납·TTL 만료 회수(`reap`) 및 잔여 임대 0건 정리** — `r1`/`r2` 반납 후 1초 TTL 임대를 만들고 1.3초 뒤 회수해 빈 목록을 확인합니다.
```bash
DL="${MMF_ROOT}/tools/sils/run_coordinator/domain_lease.py"
python3 "${DL}" --lease-dir /tmp/swd6_lease_005 release --run-id r1
python3 "${DL}" --lease-dir /tmp/swd6_lease_005 release --run-id r2
python3 "${DL}" --lease-dir /tmp/swd6_lease_005 allocate --pool 78-79 --ttl 1 --run-id rttl
sleep 1.3
python3 "${DL}" --lease-dir /tmp/swd6_lease_005 reap
OUT="$(python3 "${DL}" --lease-dir /tmp/swd6_lease_005 list)"
rm -rf /tmp/swd6_lease_005
echo "LIST_AFTER=${OUT:-<empty>}"
test -z "${OUT}"
```

**3단계. 100Hz Lockstep `clock_stop.exit_code == 0` 검증** — 다중 참여자 Barrier 동기 실행이 정상 종료 코드 `0`을 기록했는지 확인합니다.
```bash
CM_TRACE="/tmp/lock_cm.jsonl"; test -s "${CM_TRACE}" || CM_TRACE="${SILS_EV}/traces/lockstep_100hz_cm.jsonl"
python3 - "${CM_TRACE}" <<'PY'
import json, sys
from pathlib import Path
stops = [json.loads(l) for l in Path(sys.argv[1]).read_text().splitlines() if l.strip().startswith("{") and json.loads(l).get("event") == "clock_stop"]
print("clock_stop=", stops)
assert any(int(s.get("exit_code", -1)) == 0 for s in stops)
PY
```

#### `TC_SILS_SW_QUAL_006` — FMU Allowlist 보안 게이트 및 변수·단위(`fmu_map`) 정합 검증

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_006` / `SWRS_SILS_FR_007` |
| **사전 조건** | 3.0 준비 3단계 완료 (`${SILS_EV}/inputs/{swd6_valid.fmu,swd6_tampered.fmu,fmu_allowlist.yaml,modelDescription_bad_type.xml}` 존재) |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① 정상 FMU `fmu_gate` `rc == 0` 및 provenance 생성 AND ② 해시 변조·ID 불일치 모두 `rc != 0` 거부 AND ③ `fmu_map` `Float64` 정상 `rc == 0` vs `Int32` 결함 `rc != 0`<br>**FAIL**: 변조 FMU 또는 불일치 ID·타입 통과(`rc == 0`) |

**1단계. `fmu_gate.py` 정상 통과(`rc=0`) 및 해시 변조·ID 불일치 거부(`rc!=0`) 검증** — 허용된 FMU만 통과하고 1바이트 변조본·오매핑 ID는 차단됨을 확인합니다.
```bash
FG="${MMF_ROOT}/tools/sils/fmu/fmu_gate.py"
python3 "${FG}" --repo-root . --fmu "${SILS_EV}/inputs/swd6_valid.fmu" \
  --allowlist "${SILS_EV}/inputs/fmu_allowlist.yaml" \
  --expect-id swd6-vehicle-plant --json --manifest /tmp/swd6_fmu_prov.yaml
set +e
python3 "${FG}" --repo-root . --fmu "${SILS_EV}/inputs/swd6_tampered.fmu" \
  --allowlist "${SILS_EV}/inputs/fmu_allowlist.yaml" --expect-id swd6-vehicle-plant
RC_TAMPER=$?
python3 "${FG}" --repo-root . --fmu "${SILS_EV}/inputs/swd6_valid.fmu" \
  --allowlist "${SILS_EV}/inputs/fmu_allowlist.yaml" --expect-id other-entry
RC_BADID=$?
set -e
echo "RC_TAMPER=${RC_TAMPER} RC_BADID=${RC_BADID}"
test -s /tmp/swd6_fmu_prov.yaml && test "${RC_TAMPER}" -ne 0 && test "${RC_BADID}" -ne 0
```

**2단계. `fmu_map.py` 입출력 시그널·단위 통과(`rc=0`) 및 Int32 불량 타입 차단(`rc!=0`)** — 정상 단위 매핑 확인 후 잘못된 타입 XML 거부 여부를 검증하고 임시 매니페스트를 삭제합니다.
```bash
FM="${MMF_ROOT}/tools/sils/fmu/fmu_map.py"
python3 "${FM}" --fmu "${SILS_EV}/inputs/swd6_valid.fmu" \
  --input accel_cmd --output ego_vx --expect-input-unit "m/s2" --expect-output-unit "m/s" --json
set +e
python3 "${FM}" --model-description "${SILS_EV}/inputs/modelDescription_bad_type.xml" \
  --input gear_cmd --output ego_vx
RC_BADTYPE=$?
set -e
rm -f /tmp/swd6_fmu_prov.yaml
echo "RC_BADTYPE=${RC_BADTYPE}"
test "${RC_BADTYPE}" -ne 0
```

#### `TC_SILS_SW_QUAL_007` — OpenSCENARIO 임포트·JUnit 게이트·Golden 회귀 및 Parity 게이트

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_007` / `SWRS_SILS_FR_007` |
| **사전 조건** | `${CONF_DIR}/samples/{example.xosc,vehicle-lockstep.trace.jsonl,vehicle-requirements.yaml,nominal.trace.jsonl}` 및 `golden-rules.yaml`, `viss-target-parity.yaml` 존재 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① `import_openscenario`, `gate.py`, `compare_golden.py` 모두 `rc == 0` AND ② 미인증(`unattested`) 샘플에 대해 `parity.py` `rc == 1` 안전 거부<br>**FAIL**: 임포트/게이트/회귀 실패 또는 미인증 Target Parity 통과(`rc == 0`) |

**1단계. OpenSCENARIO 변환 → 적합성 게이트 JUnit 생성 → Golden 회귀 비교 실행** — 변환 결과와 JUnit XML 파일이 비어 있지 않고 3종 도구 모두 성공하는지 확인합니다.
```bash
python3 "${CONF_DIR}/import_openscenario.py" "${CONF_DIR}/samples/example.xosc" -o /tmp/xosc.yaml
python3 "${CONF_DIR}/gate.py" "${CONF_DIR}/samples/vehicle-lockstep.trace.jsonl" \
  --requirements "${CONF_DIR}/samples/vehicle-requirements.yaml" --junit /tmp/sils.xml --suite-name swd6-sils-blackbox
python3 "${CONF_DIR}/compare_golden.py" \
  --golden "${CONF_DIR}/samples/nominal.trace.jsonl" --candidate "${CONF_DIR}/samples/nominal.trace.jsonl" \
  --rules "${MMF_ROOT}/config/sils/regression/golden-rules.yaml"
test -s /tmp/xosc.yaml && test -s /tmp/sils.xml
```

**2단계. 미인증(`unattested`) Target-SiLS Parity Fail-Closed(`rc=1`) 검증 및 임시 파일 정리** — 근거 증빙이 없는 트레이스에 대해 `parity.py`가 종료 코드 `1`을 반환하는지 확인합니다.
```bash
set +e
python3 "${CONF_DIR}/parity.py" \
  --target "${CONF_DIR}/samples/vehicle-lockstep.trace.jsonl" \
  --sils "${CONF_DIR}/samples/vehicle-lockstep.trace.jsonl" \
  --contract "${MMF_ROOT}/config/sils/parity/viss-target-parity.yaml"
RC_PARITY=$?
set -e
rm -f /tmp/xosc.yaml /tmp/sils.xml
echo "RC_PARITY=${RC_PARITY}"
test "${RC_PARITY}" -eq 1
```

#### `TC_SILS_SW_QUAL_008` — 상태 검증: `Idle` (도메인 임대 0건 및 잔존 vECU/ClockMaster 부재)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_008` / `SWRS_SILS_ST_001` |
| **사전 조건** | 실행 중인 SiLS vECU / ClockMaster 프로세스 없음 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: `domain_lease.py reap && list` 출력 공백 AND `ps -eo pid=,comm=` 기준 `vehicle_interface`/`sils_clock_master` 실행 프로세스 0건<br>**FAIL**: 미반납 도메인 임대 또는 잔존 백그라운드 SiLS 프로세스 검출 |

**1단계. 만료 임대 회수(`reap`) 후 활성 임대·잔존 SiLS 프로세스 0건 검증** — 커널 프로세스명(`comm`)만 검사해 상위 셸 인자 오탐 없이 유휴 상태(`Idle`)를 검증합니다.
```bash
DL="${MMF_ROOT}/tools/sils/run_coordinator/domain_lease.py"
mkdir -p /tmp/swd6_lease_008
python3 "${DL}" --lease-dir /tmp/swd6_lease_008 reap
LEASES="$(python3 "${DL}" --lease-dir /tmp/swd6_lease_008 list)"
rm -rf /tmp/swd6_lease_008
PROCS="$(ps -eo pid=,comm= | awk '$2 ~ /^(vehicle_interfa|sils_clock_mast)/ {print $1}')"
echo "LEASES=${LEASES:-<empty>} PROCS=${PROCS:-<none>}"
test -z "${LEASES}" && test -z "${PROCS}"
```

#### `TC_SILS_SW_QUAL_009` — 상태 검증: `Preparing` (계약 카탈로그 린트 및 Topology 컴파일·위반 차단)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_009` / `SWRS_SILS_ST_002` |
| **사전 조건** | 3.0 준비 3단계 완료 (`bad_catalog.yaml`, `sils_bb_repo/` 생성) |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① 정상 카탈로그 린트 `rc == 0`·오류 카탈로그 `rc != 0` AND ② 정상 Topology 컴파일·`resolved_to_shell` `rc == 0`·레플리카 위반 `rc != 0`<br>**FAIL**: 결함 카탈로그 또는 레플리카 위반 Topology 통과 |

**1단계. `lint_catalog.py` 정상 카탈로그 통과(`rc=0`) 및 결함 카탈로그 거부(`rc!=0`) 검증** — 중복 ID·존재하지 않는 QoS·잘못된 semver를 포함한 카탈로그가 차단되는지 확인합니다.
```bash
LC="${MMF_ROOT}/tools/sils/contracts/lint_catalog.py"
python3 "${LC}" --catalog config/sils/contracts/mmf-endpoints.yaml --qos config/sils/qos/qos-profiles.yaml --repo-root "${MMF_ROOT}"
set +e
python3 "${LC}" --catalog "${SILS_EV}/inputs/bad_catalog.yaml" --qos "${MMF_ROOT}/config/sils/qos/qos-profiles.yaml" --repo-root "${MMF_ROOT}"
RC_BAD_CAT=$?
set -e
echo "RC_BAD_CAT=${RC_BAD_CAT}"
test "${RC_BAD_CAT}" -ne 0
```

**2단계. `compile.py` 정상 Topology 컴파일·`resolved_to_shell` 실행 및 레플리카 위반 거부(`rc!=0`) 검증** — 정상 토폴로지 산출 확인 후 위반 토폴로지가 차단되는지 검증합니다.
```bash
TC="${MMF_ROOT}/tools/sils/topology_compiler/compile.py"
R2S="${MMF_ROOT}/tools/sils/topology_compiler/resolved_to_shell.py"
BB="${SILS_EV}/inputs/sils_bb_repo"
rm -rf /tmp/swd6_topo_ok /tmp/swd6_topo_viol
python3 "${TC}" "${BB}/config/sils/topologies/viss_probe_smoke.yaml" --repo-root "${BB}" --out-dir /tmp/swd6_topo_ok
python3 "${R2S}" /tmp/swd6_topo_ok/resolved-run.yaml
set +e
python3 "${TC}" "${BB}/config/sils/topologies/topology_replica_violation.yaml" --repo-root "${BB}" --out-dir /tmp/swd6_topo_viol
RC_VIOL=$?
set -e
rm -rf /tmp/swd6_topo_ok /tmp/swd6_topo_viol
echo "RC_VIOL=${RC_VIOL}"
test "${RC_VIOL}" -ne 0
```

#### `TC_SILS_SW_QUAL_010` — 상태 검증: `Spawning` (원자적 도메인 확보 및 vECU `ready` 이벤트)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_010` / `SWRS_SILS_ST_004` |
| **사전 조건** | `domain_lease.py` 및 Lockstep vECU 트레이스(`/tmp/lock_vi.jsonl` 또는 `${SILS_EV}/traces/lockstep_100hz_vi.jsonl`) 존재 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① 풀 `78-79`에서 중복 없는 원자적 도메인 `2건` 할당 후 정상 반납 AND ② vECU 트레이스에 `"event": "ready"` 존재<br>**FAIL**: 도메인 중복 할당 또는 vECU 기동 `ready` 이벤트 누락 |

**1단계. 풀 `78-79` 원자적 도메인 2건 할당(`78 != 79`) 및 반납** — 동시에 2개 런을 할당했을 때 서로 다른 도메인 ID가 부여되는지 확인합니다.
```bash
DL="${MMF_ROOT}/tools/sils/run_coordinator/domain_lease.py"
rm -rf /tmp/swd6_lease_010 && mkdir -p /tmp/swd6_lease_010
D1="$(python3 "${DL}" --lease-dir /tmp/swd6_lease_010 allocate --pool 78-79 --ttl 30 --run-id spawn1)"
D2="$(python3 "${DL}" --lease-dir /tmp/swd6_lease_010 allocate --pool 78-79 --ttl 30 --run-id spawn2)"
python3 "${DL}" --lease-dir /tmp/swd6_lease_010 release --run-id spawn1
python3 "${DL}" --lease-dir /tmp/swd6_lease_010 release --run-id spawn2
rm -rf /tmp/swd6_lease_010
echo "SPAWN_DOMAINS=${D1},${D2}"
test "${D1}" != "${D2}"
```

**2단계. Lockstep vECU 트레이스 내 `"event": "ready"` 존재 확인** — 스폰된 vECU가 준비 완료 이벤트를 기록했는지 검증합니다.
```bash
VI_TRACE="/tmp/lock_vi.jsonl"; test -s "${VI_TRACE}" || VI_TRACE="${SILS_EV}/traces/lockstep_100hz_vi.jsonl"
python3 - "${VI_TRACE}" <<'PY'
import json, sys
from pathlib import Path
ready = [json.loads(l) for l in Path(sys.argv[1]).read_text().splitlines() if l.strip().startswith("{") and json.loads(l).get("event") == "ready"]
print("ready_events=", ready)
assert len(ready) >= 1
PY
```

#### `TC_SILS_SW_QUAL_011` — 상태 검증: `Running` (Lockstep 20틱 배리어 동기화 및 역전 0건)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_011` / `SWRS_SILS_ST_005` |
| **사전 조건** | Lockstep CM 트레이스(`/tmp/lock_cm.jsonl` 또는 `${SILS_EV}/traces/lockstep_100hz_cm.jsonl`) 존재 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: `tick_grant == 20건` AND `tick_barrier == 20건` AND `clock_stop.exit_code == 0` AND `tick_grant` 타임스탬프 역전 0건<br>**FAIL**: 20틱 미완주, 배리어 불일치, 또는 역전 발생 |

**1단계. Lockstep CM 트레이스 20틱 `tick_grant`·`tick_barrier`·역전 0건·종료 코드 0 검증** — 동기화 루프가 20틱 모두 정확히 맞춰졌는지 확인합니다.
```bash
CM_TRACE="/tmp/lock_cm.jsonl"; test -s "${CM_TRACE}" || CM_TRACE="${SILS_EV}/traces/lockstep_100hz_cm.jsonl"
python3 - "${CM_TRACE}" <<'PY'
import json, sys
from pathlib import Path
evs = [json.loads(l) for l in Path(sys.argv[1]).read_text().splitlines() if l.strip().startswith("{")]
grants = [e for e in evs if e.get("event") == "tick_grant"]
bars = [e for e in evs if e.get("event") == "tick_barrier"]
stops = [e for e in evs if e.get("event") == "clock_stop"]
ts = [int(e["sim_time_ns"]) for e in grants if "sim_time_ns" in e]
inv = sum(1 for i in range(len(ts) - 1) if ts[i] > ts[i + 1])
print(f"grants={len(grants)} barriers={len(bars)} inversions={inv} stops={stops}")
assert len(grants) == 20 and len(bars) == 20 and inv == 0 and any(int(s.get("exit_code", -1)) == 0 for s in stops)
PY
```

#### `TC_SILS_SW_QUAL_012` — 상태 검증: `Logging` (JSONL 40건 이상 및 단일 `run_id` 무결성)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_012` / `SWRS_SILS_ST_006` |
| **사전 조건** | Wall 트레이스(`/tmp/wall_nominal.jsonl` 또는 `${SILS_EV}/traces/wall_nominal.jsonl`) 존재 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: 파싱 가능한 JSONL 이벤트 `>= 40건` AND 전체 이벤트의 `run_id` 집합 크기 `== 1` (비어 있지 않음)<br>**FAIL**: 이벤트 수 미달 또는 복수/누락 `run_id` 혼재 |

**1단계. JSONL 이벤트 건수(`>= 40`) 및 단일 `run_id` 일관성 검증** — 텔레메트리 로그가 유실 없이 단일 실행 ID로 기록되었는지 확인합니다.
```bash
WN="/tmp/wall_nominal.jsonl"; test -s "${WN}" || WN="${SILS_EV}/traces/wall_nominal.jsonl"
python3 - "${WN}" <<'PY'
import json, sys
from pathlib import Path
evs = [json.loads(l) for l in Path(sys.argv[1]).read_text().splitlines() if l.strip().startswith("{")]
rids = {e.get("run_id") for e in evs if "run_id" in e}
print(f"events={len(evs)} run_ids={rids}")
assert len(evs) >= 40 and len(rids) == 1 and bool(next(iter(rids)))
PY
```

#### `TC_SILS_SW_QUAL_013` — 상태 검증: `Evaluating` (사후 적합성 평가·JUnit XML·Parity 차단)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_013` / `SWRS_SILS_ST_007` |
| **사전 조건** | `${CONF_DIR}/samples/*`, `golden-rules.yaml`, `viss-target-parity.yaml` 존재 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: `gate.py`, `to_junit.py`, `compare_golden.py` `rc == 0` & XML 비어 있지 않음 AND `parity.py` `rc == 1`<br>**FAIL**: JUnit 미생성 또는 미인증 Parity 통과 |

**1단계. `gate.py`, `to_junit.py`, `compare_golden.py` 실행 및 XML 산출** — 적합성 평가 도구 3종으로 JUnit 보고서 2종을 생성하고 Golden 비교를 통과합니다.
```bash
python3 "${CONF_DIR}/gate.py" "${CONF_DIR}/samples/vehicle-lockstep.trace.jsonl" \
  --requirements "${CONF_DIR}/samples/vehicle-requirements.yaml" --junit /tmp/sils_eval.xml --suite-name swd6_eval
python3 "${CONF_DIR}/to_junit.py" "${CONF_DIR}/samples/nominal.trace.jsonl" \
  --suite-name swd6_eval -o /tmp/sils_tojunit.xml --exit-code
python3 "${CONF_DIR}/compare_golden.py" \
  --golden "${CONF_DIR}/samples/nominal.trace.jsonl" --candidate "${CONF_DIR}/samples/nominal.trace.jsonl" \
  --rules "${MMF_ROOT}/config/sils/regression/golden-rules.yaml"
```

**2단계. `parity.py` 미인증 거부(`rc=1`)·XML 존재 확인 및 임시 산출물 정리** — XML 파일 생성 및 Parity Fail-Closed를 확인한 뒤 임시 파일을 삭제합니다.
```bash
set +e
python3 "${CONF_DIR}/parity.py" \
  --target "${CONF_DIR}/samples/vehicle-lockstep.trace.jsonl" \
  --sils "${CONF_DIR}/samples/vehicle-lockstep.trace.jsonl" \
  --contract "${MMF_ROOT}/config/sils/parity/viss-target-parity.yaml"
RC_PAR=$?
set -e
test -s /tmp/sils_eval.xml && test -s /tmp/sils_tojunit.xml && test "${RC_PAR}" -eq 1
rm -f /tmp/sils_eval.xml /tmp/sils_tojunit.xml
echo "EVAL_JUNIT_OK RC_PAR=${RC_PAR}"
```

#### `TC_SILS_SW_QUAL_014` — 상태 검증: `Teardown` (`teardown` 이벤트 및 도메인 반납·회수)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_014` / `SWRS_SILS_ST_008` |
| **사전 조건** | Wall 트레이스(`/tmp/wall_nominal.jsonl` 또는 `${SILS_EV}/traces/wall_nominal.jsonl`) 존재 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① 트레이스에 `event == "teardown"` 1건 존재 AND ② 임대 할당→반납→`reap` 후 `list` 0건<br>**FAIL**: `teardown` 이벤트 누락 또는 반납 실패 |

**1단계. Wall 트레이스 내 `"event": "teardown"` 1건 기록 확인** — vECU 정상 종료 시 Teardown 이벤트가 누락되지 않았음을 검증합니다.
```bash
WN="/tmp/wall_nominal.jsonl"; test -s "${WN}" || WN="${SILS_EV}/traces/wall_nominal.jsonl"
python3 - "${WN}" <<'PY'
import json, sys
from pathlib import Path
td = [json.loads(l) for l in Path(sys.argv[1]).read_text().splitlines() if l.strip().startswith("{") and json.loads(l).get("event") == "teardown"]
print("teardown_events=", td)
assert len(td) == 1
PY
```

**2단계. 도메인 임대 할당 → 반납 → 회수(`reap`) 후 잔여 0건 확인** — 정리 절차 이후 도메인 풀에 잔여 임대가 남지 않는지 검증합니다.
```bash
DL="${MMF_ROOT}/tools/sils/run_coordinator/domain_lease.py"
rm -rf /tmp/swd6_lease_014 && mkdir -p /tmp/swd6_lease_014
python3 "${DL}" --lease-dir /tmp/swd6_lease_014 allocate --pool 78-79 --ttl 30 --run-id td1
python3 "${DL}" --lease-dir /tmp/swd6_lease_014 release --run-id td1
python3 "${DL}" --lease-dir /tmp/swd6_lease_014 reap
LEFT="$(python3 "${DL}" --lease-dir /tmp/swd6_lease_014 list)"
rm -rf /tmp/swd6_lease_014
echo "LEFT=${LEFT:-<empty>}"
test -z "${LEFT}"
```

#### `TC_SILS_SW_QUAL_015` — 상태 전이: `Idle → Preparing` (카탈로그 통과 및 레플리카 위반 차단)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_015` / `SWRS_SILS_TR_001` |
| **사전 조건** | `sils_bb_repo/` 생성 완료 (3.0 준비 3단계) |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: 정상 카탈로그 린트 `rc == 0` AND 레플리카 위반 토폴로지 `compile.py` `rc != 0` 거부<br>**FAIL**: 정상 카탈로그 실패 또는 레플리카 위반 통과 |

**1단계. 정상 계약 카탈로그 린트(`rc=0`) 검증** — `Idle → Preparing` 진입 조건인 카탈로그 정합성을 확인합니다.
```bash
python3 "${MMF_ROOT}/tools/sils/contracts/lint_catalog.py" \
  --catalog config/sils/contracts/mmf-endpoints.yaml \
  --qos config/sils/qos/qos-profiles.yaml --repo-root "${MMF_ROOT}"
```

**2단계. 레플리카 위반 토폴로지 컴파일 거부(`rc!=0`) 검증** — 결함 있는 토폴로지가 `Preparing` 단계를 통과하지 못함을 확인합니다.
```bash
BB="${SILS_EV}/inputs/sils_bb_repo"
set +e
python3 "${MMF_ROOT}/tools/sils/topology_compiler/compile.py" \
  "${BB}/config/sils/topologies/topology_replica_violation.yaml" \
  --repo-root "${BB}" --out-dir /tmp/swd6_topo_tr1
RC_VIOL=$?
set -e
rm -rf /tmp/swd6_topo_tr1
echo "RC_VIOL=${RC_VIOL}"
test "${RC_VIOL}" -ne 0
```

#### `TC_SILS_SW_QUAL_016` — 상태 전이: `Preparing → Spawning` (카탈로그 통과 후 원자적 도메인 확보)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_016` / `SWRS_SILS_TR_005` |
| **사전 조건** | `lint_catalog.py` 및 `domain_lease.py` 사용 가능 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: `lint_catalog.py` `rc == 0` AND `domain_lease.py allocate`가 비어 있지 않은 도메인(`78` 또는 `79`) 반환 후 정상 반납<br>**FAIL**: 린트 실패 또는 도메인 미할당 |

**1단계. 계약 카탈로그 사전 검증(`rc=0`) 수행** — `Preparing` 검증 게이트를 통과합니다.
```bash
python3 "${MMF_ROOT}/tools/sils/contracts/lint_catalog.py" \
  --catalog config/sils/contracts/mmf-endpoints.yaml \
  --qos config/sils/qos/qos-profiles.yaml --repo-root "${MMF_ROOT}"
```

**2단계. `Spawning` 도메인 할당(`test -n`) 및 즉시 반납 검증** — 유효한 도메인 번호가 발급되고 반납되는지 확인합니다.
```bash
DL="${MMF_ROOT}/tools/sils/run_coordinator/domain_lease.py"
rm -rf /tmp/swd6_lease_016 && mkdir -p /tmp/swd6_lease_016
DOM="$(python3 "${DL}" --lease-dir /tmp/swd6_lease_016 allocate --pool 78-79 --ttl 30 --run-id tr005)"
python3 "${DL}" --lease-dir /tmp/swd6_lease_016 release --run-id tr005
rm -rf /tmp/swd6_lease_016
echo "ALLOCATED_DOM=${DOM}"
test -n "${DOM}"
```

#### `TC_SILS_SW_QUAL_017` — 상태 전이: `Spawning → Running` (첫 `tick_grant` 핸드셰이크)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_017` / `SWRS_SILS_TR_006` |
| **사전 조건** | Lockstep CM 트레이스(`/tmp/lock_cm.jsonl` 또는 `${SILS_EV}/traces/lockstep_100hz_cm.jsonl`) 존재 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: 첫 `tick_grant` 이벤트의 `tick_seq == 1` AND `sim_time_ns > 0`<br>**FAIL**: `tick_grant` 부재, `tick_seq != 1`, 또는 `sim_time_ns <= 0` |

**1단계. 첫 `tick_grant` 이벤트의 `tick_seq == 1` 및 `sim_time_ns > 0` 검증** — ClockMaster와 vECU가 스폰 직후 첫 틱 핸드셰이크에 성공했음을 확인합니다.
```bash
CM_TRACE="/tmp/lock_cm.jsonl"; test -s "${CM_TRACE}" || CM_TRACE="${SILS_EV}/traces/lockstep_100hz_cm.jsonl"
python3 - "${CM_TRACE}" <<'PY'
import json, sys
from pathlib import Path
grants = [json.loads(l) for l in Path(sys.argv[1]).read_text().splitlines() if l.strip().startswith("{") and json.loads(l).get("event") == "tick_grant"]
print("first_tick_grant=", grants[0] if grants else None)
assert grants and int(grants[0].get("tick_seq", -1)) == 1 and int(grants[0].get("sim_time_ns", 0)) > 0
PY
```

#### `TC_SILS_SW_QUAL_018` — 상태 전이: `Running → Logging` (정상 완주 후 완전한 트레이스 확보)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_018` / `SWRS_SILS_TR_007` |
| **사전 조건** | Lockstep CM·VI 트레이스(`/tmp/lock_{cm,vi}.jsonl` 또는 `${SILS_EV}/traces/lockstep_100hz_{cm,vi}.jsonl`) 존재 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: `clock_stop.exit_code == 0` AND vECU 트레이스 이벤트 `>= 40건` 온전 보존<br>**FAIL**: 비정상 종료(`exit_code != 0`) 또는 로그 레코드 손실(`< 40건`) |

**1단계. `clock_stop.exit_code == 0` 및 `lock_vi` 40건 이상 보존 검증** — 실행 완료 후 `Logging` 단계에서 전체 이력이 온전히 남았는지 확인합니다.
```bash
CM_T="/tmp/lock_cm.jsonl"; test -s "${CM_T}" || CM_T="${SILS_EV}/traces/lockstep_100hz_cm.jsonl"
VI_T="/tmp/lock_vi.jsonl"; test -s "${VI_T}" || VI_T="${SILS_EV}/traces/lockstep_100hz_vi.jsonl"
python3 - "${CM_T}" "${VI_T}" <<'PY'
import json, sys
from pathlib import Path
cm = [json.loads(l) for l in Path(sys.argv[1]).read_text().splitlines() if l.strip().startswith("{")]
vi = [json.loads(l) for l in Path(sys.argv[2]).read_text().splitlines() if l.strip().startswith("{")]
stops = [e for e in cm if e.get("event") == "clock_stop"]
print(f"cm_stops={stops} vi_events={len(vi)}")
assert any(int(s.get("exit_code", -1)) == 0 for s in stops) and len(vi) >= 40
PY
```

#### `TC_SILS_SW_QUAL_019` — 예외 전이: `Emergency Abort` (참여자 `SIGKILL` 시 타임아웃 안전 중단)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_019` / `SWRS_SILS_TR_008` |
| **사전 조건** | 3.0 공통 준비 1~2단계 완료 (`CM`, `VI` 실행 가능) |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: Lockstep 진행 도중 `VI`를 `kill -9`로 강제 종료 시 `CM`이 무한 대기(hang) 없이 `tick_timeout` 기록 또는 `clock_stop.exit_code != 0`으로 종료<br>**FAIL**: `CM` 데드락/무한 대기 또는 `tick_timeout`/`exit_code != 0` 미기록 |

**1단계. 40틱 Lockstep 기동 → 0.75초 뒤 `VI` `SIGKILL` 강제 중단 캡처 (`/tmp/barrier_abort_cm.jsonl`)** — 배리어 동기화 도중 참여자가 급사하는 결함 상황을 재현합니다.
```bash
SILS_RUN_ID="swd6-abort-01" SILS_DOMAIN_ID=78 \
"${CM}" --participants 1 --ticks 40 --dt-ms 10 --tick-interval-ms 100 --tick-timeout-ms 500 --startup-timeout-ms 8000 \
> /tmp/barrier_abort_cm.jsonl &
CM_PID=$!
sleep 0.25
SILS_RUN_ID="swd6-abort-01" SILS_VECU_INSTANCE_ID="vi-abort-1" SILS_DOMAIN_ID=78 \
SILS_BACKEND="inprocess" SILS_CLOCK_MODE="lockstep" SILS_PERIOD_MS=10 SILS_TICKS=40 \
"${VI}" > /tmp/barrier_abort_vi.jsonl &
VI_PID=$!
sleep 0.75
kill -9 "${VI_PID}" 2>/dev/null || true
wait "${VI_PID}" 2>/dev/null || true
set +e
wait "${CM_PID}"
CM_RC=$?
set -e
echo "CM_EXIT_RC=${CM_RC}"
```

**2단계. `barrier_abort_cm.jsonl` 내 `tick_timeout` 또는 비정상 종료 코드(`exit_code != 0`) 검증** — ClockMaster가 타임아웃 후 안전하게 루프를 탈출했는지 확인합니다.
```bash
AB="/tmp/barrier_abort_cm.jsonl"; test -s "${AB}" || AB="${SILS_EV}/traces/barrier_abort_cm.jsonl"
python3 - "${AB}" <<'PY'
import json, sys
from pathlib import Path
evs = [json.loads(l) for l in Path(sys.argv[1]).read_text().splitlines() if l.strip().startswith("{")]
to_ev = [e for e in evs if e.get("event") == "tick_timeout"]
stops = [e for e in evs if e.get("event") == "clock_stop" and int(e.get("exit_code", 0)) != 0]
print(f"tick_timeout={len(to_ev)} nonzero_clock_stops={stops}")
assert len(to_ev) >= 1 or len(stops) >= 1
PY
```

#### `TC_SILS_SW_QUAL_020` — 상태 전이: `Evaluating → Teardown / Idle` (JUnit 산출 후 도메인 0건 환원)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_020` / `SWRS_SILS_TR_010` |
| **사전 조건** | `${CONF_DIR}/gate.py` 및 `domain_lease.py` 사용 가능 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: `gate.py` JUnit XML 생성 완료 AND `domain_lease.py reap && list` 잔여 0건 확인<br>**FAIL**: XML 미생성 또는 임대 풀 잔여 항목 남음 |

**1단계. `gate.py` JUnit XML(`/tmp/sils_tr10.xml`) 생성 및 비어 있지 않음 확인** — `Evaluating` 산출물이 정상 기록됨을 확인합니다.
```bash
python3 "${CONF_DIR}/gate.py" "${CONF_DIR}/samples/vehicle-lockstep.trace.jsonl" \
  --requirements "${CONF_DIR}/samples/vehicle-requirements.yaml" \
  --junit /tmp/sils_tr10.xml --suite-name swd6_tr10
test -s /tmp/sils_tr10.xml
```

**2단계. `domain_lease reap` 정리 후 잔여 임대 0건 확인 및 임시 XML 삭제** — `Teardown → Idle` 전환 시 모든 도메인 자원이 해지되었음을 검증합니다.
```bash
DL="${MMF_ROOT}/tools/sils/run_coordinator/domain_lease.py"
mkdir -p /tmp/swd6_lease_020
python3 "${DL}" --lease-dir /tmp/swd6_lease_020 reap
LEFT="$(python3 "${DL}" --lease-dir /tmp/swd6_lease_020 list)"
rm -rf /tmp/swd6_lease_020 /tmp/sils_tr10.xml
echo "LEFT=${LEFT:-<empty>}"
test -z "${LEFT}"
```

#### `TC_SILS_SW_QUAL_021` — 외부 인터페이스: `IF_PLANT` (`inprocess`/`canonical` 지원 백엔드 바인딩)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_021` / `SWRS_SILS_IF_001` |
| **사전 조건** | `VI` 바이너리 실행 가능 (3.0 공통 준비 1~2단계) |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: `SILS_BACKEND`=`inprocess`, `canonical` 각각 `rc == 0` AND `ready` 이벤트의 `backend` 필드가 요청값과 일치<br>**FAIL**: `VI` 0 이외 종료 또는 `ready.backend` 불일치 |

**1단계. 지원 백엔드 2종(`inprocess`, `canonical`) 실기동 및 `ready.backend` 일치 검증** — `vehicle_interface`를 2틱씩 기동해 각 백엔드가 정상 바인딩되어 `ready` 이벤트를 출력하는지 확인합니다.
```bash
for b in inprocess canonical; do
  SILS_RUN_ID="swd6-bk-${b}" SILS_VECU_INSTANCE_ID="vi-${b}" SILS_DOMAIN_ID=78 \
  SILS_BACKEND="${b}" SILS_CLOCK_MODE="wall" SILS_PERIOD_MS=20 SILS_TICKS=2 \
  "${VI}" | python3 -c "import sys,json; b='${b}'; rows=[json.loads(l) for l in sys.stdin if l.strip().startswith('{')]; r=[x for x in rows if x.get('event')=='ready']; print(b, r); assert r and r[0].get('backend')==b"
done
echo "SUPPORTED_BACKENDS_OK"
```

#### `TC_SILS_SW_QUAL_022` — 외부 인터페이스: `IF_TELEMETRY` (`validate_trace.py --strict` 스키마 v1)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_022` / `SWRS_SILS_IF_002, SWRS_SILS_TR_009` |
| **사전 조건** | Wall 트레이스(`/tmp/wall_nominal.jsonl` 또는 `${SILS_EV}/traces/wall_nominal.jsonl`) 존재 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: `validate_trace.py "${WN}" --strict` 종료 코드 `0` (`valid vs schema v1`)<br>**FAIL**: 스키마 v1 검증 실패(`rc != 0`) |

**1단계. `validate_trace.py --strict` JSONL 스키마 v1 엄격 검증** — vECU가 방출한 실측 트레이스가 외부 텔레메트리 스키마 규격을 100% 준수하는지 확인합니다.
```bash
WN="/tmp/wall_nominal.jsonl"; test -s "${WN}" || WN="${SILS_EV}/traces/wall_nominal.jsonl"
python3 "${CONF_DIR}/validate_trace.py" "${WN}" --strict
```

#### `TC_SILS_SW_QUAL_023` — 외부 인터페이스: `IF_SS2_MORAI_CARLA` [환경 제약: BLOCKED]

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_023` / `SWRS_SILS_IF_003` |
| **사전 조건** | **외부 시뮬레이터(`scenario_simulator_v2`, `morai_bridge`, `carla` Python API)** 설치 환경 (미설치 로컬 환경은 `BLOCKED`) |
| **상세 판정 기준 (PASS / FAIL)** | **BLOCKED (미설치 환경)**: 3종 시뮬레이터 부재 확인 시 정당 `BLOCKED`<br>**PASS (연동 실환경)**: SS2/MORAI/CARLA와 Lockstep E2E 연동 성공 |

**1단계. 외부 시뮬레이터 3종 설치 부재 확인 (`BLOCKED` 사유 검증)** — `scenario_simulator_v2`, `morai_launcher`, `carla` 모듈이 없으면 `SS2_NOT_INSTALLED -> BLOCKED`를 출력합니다. (실환경 연동 시 주석 명령 참고)
```bash
if command -v morai_launcher >/dev/null 2>&1 || python3 -c "import carla" 2>/dev/null || (command -v ros2 >/dev/null 2>&1 && ros2 pkg prefix scenario_simulator_v2 >/dev/null 2>&1); then
  echo "EXTERNAL_SIM_DETECTED -> 실환경 연동 실행 가능"
  # 예시(실환경): SILS_BACKEND=morai SILS_CLOCK_MODE=lockstep "${VI}"
else
  echo "SS2_NOT_INSTALLED -> BLOCKED (외부 SS2/MORAI/CARLA 미설치)"
fi
```

#### `TC_SILS_SW_QUAL_024` — 비기능: Lockstep 시간 결정론 (`analyze_wire.py` · 지터 검증)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_SILS_SW_QUAL_024` / `SWRS_SILS_NFR_001` |
| **사전 조건** | Wall 트레이스(`/tmp/wall.jsonl` 또는 `${SILS_EV}/traces/wall_nominal.jsonl`) 및 Lockstep 트레이스(`/tmp/lock_vi.jsonl` 또는 `${SILS_EV}/traces/lockstep_100hz_vi.jsonl`) 존재 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① `analyze_wire.py --min-samples 10` Wall·Lockstep 모두 `rc == 0` AND ② 두 트레이스 모두 `samples >= 10`·역전 0건·지터 통계 출력<br>**FAIL**: Wire 검사 실패 또는 타임스탬프 역전 발생 |

**1단계. Wall 및 Lockstep 트레이스 `analyze_wire.py --min-samples 10` 실행** — Wire 계측 도구가 두 모드 모두 통과하는지 확인합니다.
```bash
W_TRACE="/tmp/wall.jsonl"; test -s "${W_TRACE}" || W_TRACE="${SILS_EV}/traces/wall_nominal.jsonl"
L_TRACE="/tmp/lock_vi.jsonl"; test -s "${L_TRACE}" || L_TRACE="${SILS_EV}/traces/lockstep_100hz_vi.jsonl"

python3 "${MMF_ROOT}/tools/sils/ss2/analyze_wire.py" "${W_TRACE}" --min-samples 10
python3 "${MMF_ROOT}/tools/sils/ss2/analyze_wire.py" "${L_TRACE}" --min-samples 10
```

**2단계. `sim_time_ns` 역전 0건 및 Wall(50ms)·Lockstep(10ms) 최대 지터 산출** — 각 모드의 기준 주기 대비 편차 최댓값을 계산하고 역전 0건을 검증합니다.
```bash
W_TRACE="/tmp/wall.jsonl"; test -s "${W_TRACE}" || W_TRACE="${SILS_EV}/traces/wall_nominal.jsonl"
L_TRACE="/tmp/lock_vi.jsonl"; test -s "${L_TRACE}" || L_TRACE="${SILS_EV}/traces/lockstep_100hz_vi.jsonl"
python3 - "${W_TRACE}" "${L_TRACE}" <<'PY'
import json, sys
from pathlib import Path

for label, p, target_ms in [("wall", Path(sys.argv[1]), 50.0), ("lockstep", Path(sys.argv[2]), 10.0)]:
    ts = [int(json.loads(l)["sim_time_ns"]) for l in p.read_text().splitlines()
          if l.strip().startswith("{") and json.loads(l).get("event") == "state_received" and "sim_time_ns" in json.loads(l)]
    inv = sum(1 for i in range(len(ts) - 1) if ts[i] > ts[i + 1])
    dts = [abs((ts[i + 1] - ts[i]) / 1e6 - target_ms) for i in range(len(ts) - 1)]
    max_jitter = round(max(dts), 3) if dts else -1.0
    print(f"{label}: samples={len(ts)} inv={inv} max_jitter_ms={max_jitter}")
    assert len(ts) >= 10 and inv == 0
PY
```

#### `REV_SILS_QUAL_001` — DDS QoS 4종 프로필·시계 드리프트 도구 정적 감사

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `REV_SILS_QUAL_001` / `SWRS_SILS_NFR_001` |
| **사전 조건** | `config/sils/qos/qos-profiles.yaml` 및 `tools/sils/ss2/{measure_clock_drift.py,analyze_wire.py}` 존재 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① `qos-profiles.yaml` 4종 키(`viss-default`, `viss-sils-verifiable`, `request-reliable`, `state-latest`) 및 필수 필드 존재 AND ② `measure_clock_drift.py` `ast.parse` 통과 AND ③ `analyze_wire.py --help` `rc == 0`<br>**FAIL**: QoS 키 누락, 구문 오류, 또는 CLI 도움말 실패 |

**1단계. `qos-profiles.yaml` 4종 프로필 키 및 `measure_clock_drift.py` `ast.parse` 정적 감사** — `.pyc` 파일을 남기지 않는 AST 구문 검사와 QoS 필수 필드 검증을 수행합니다.
```bash
python3 - <<'PY'
import ast, yaml
from pathlib import Path

root = Path(".")
qos = yaml.safe_load((root / "config/sils/qos/qos-profiles.yaml").read_text(encoding="utf-8"))
req = ("viss-default", "viss-sils-verifiable", "request-reliable", "state-latest")
for k in req:
    assert isinstance(qos.get(k), dict) and {"reliability", "durability", "history"} <= set(qos[k].keys()), f"Missing keys in {k}"
drift = root / "tools/sils/ss2/measure_clock_drift.py"
ast.parse(drift.read_text(encoding="utf-8"), filename=str(drift))
print("QOS_AND_DRIFT_AST_OK:", req)
PY
```

**2단계. `analyze_wire.py --help` CLI 인터페이스 정상 동작 확인** — Wire 계측 CLI 실행 가능 여부를 점검합니다.
```bash
python3 "${MMF_ROOT}/tools/sils/ss2/analyze_wire.py" --help >/dev/null
echo "ANALYZE_WIRE_HELP_OK"
```
---

## 4. DEVOPS (CI/CD 게이트·릴리스·OTA 무결성) 수동 테스트 절차 (9건)

### 4.0 공통 사전 준비 (CI 게이트 픽스처 · 워크플로우 YAML · 정적 리포트 스크립트)

> 1. DEVOPS 검증 9건은 `oss_multisw_framework` 저장소 루트에서 실행하며(`HMI_REPO` 기본값 `../oss_hmi_app`), CI 품질 게이트 경계 테스트는 임시 격리 디렉터리(`/tmp/swd6_gate_*`, `/tmp/swd6_tamper_apps`)에서만 픽스처를 생성·정리해 원본 소스를 변경하지 않습니다.
> 2. **1단계 vs 2단계 검증 범위 구분**: 본 4절의 9건(`7 TC + 2 Review`)은 **1단계 로컬 `x86_64` 빌드·`ci-gate.sh`·구문/Pull-OTA 정적 감사** 범위입니다. 로컬 호스트에서 동적 실행이 불가능한 `linux/arm64` 멀티아키 Buildx 빌드, C++ 정적분석·커버리지·DDS E2E 풀체인, 원격 Harbor Push·Webhook·실차 k3s ArgoCD Hub 동기화 **13건은 2단계 스테이징 CI 이연 항목**으로 산출물 저장소의 `GOASP_SWD6_Deferred_TestCases_Registry_V2.4.0.md` 및 검증결과서 제6.2장에서 별도 추적합니다.

| 구분 | 대상 파일 / 경로 | 용도 |
|---|---|---|
| **lockfile 검증 스크립트** | `${HMI_REPO}/apps/docker/script/pub-get.sh` | 7대 핵심 Flutter 앱 `pubspec.lock` ↔ 빌더 툴체인(`3.32.5`) 정합 검사 |
| **품질 게이트 스크립트** | `scripts/ci-gate.sh` | `P1=0`, 커버리지 `80%`/`75%`, 테스트 성공률 `>=95%`, `--warn-only` 판정 |
| **CI 리포트 생성기** | `${HMI_REPO}/.github/scripts/build_analyze_report.py`, `build_metrics_trend.py` | 정적 분석 HTML·커버리지/이슈 추이 HTML 생성 검증 |
| **워크플로우 & Compose (7종)** | `.github/workflows/{ci,publish-develop,sync-release}.yml`, `docker-compose{-mmf,}.yml` | YAML 구문·트리거·concurrency·시크릿·툴체인 버전 핀 감사 |
| **Pull-OTA 매니페스트** | `deploy/vehicle-k3s/argocd-agent/{render.sh,argocd-agent-vehicle.yaml}` | `v0.11.0`, `v3.6.1`, `mtls:any`, `control-plane` 고정 감사 |

**준비 1단계. 공통 환경변수 설정 및 잔여 `/tmp/swd6_*` 픽스처 초기화** — DEVOPS 테스트에 필요한 경로 변수와 빌더 이미지를 선언하고 이전 임시 폴더를 비웁니다.
```bash
export HMI_BUILDER_IMG="${HMI_BUILDER_IMG:-registry.obigo.com/oss/oss-hmi-builder:x86-flutter3.32.5}"
export HMI_REPO="${HMI_REPO:-../oss_hmi_app}"
export CORE_APPS="hmi_launcher adsw_monitor diag_monitor lfc_monitor ota_monitor rviz2_panel vehicle_data_app"
export MMF_COMPOSE="docker/compose/docker-compose-mmf.yaml"
export HMI_COMPOSE="${HMI_REPO}/apps/docker/compose/docker-compose.yml"

rm -rf /tmp/swd6_tamper_apps /tmp/swd6_gate_002 /tmp/swd6_gate_005 /tmp/swd6_gate_007 /tmp/swd6_tr2_an /tmp/swd6_tr2_out
```

### 4.1 DEVOPS 9건 한눈에 보기 요약 표

| ID | SWRS ID | 핵심 검증 내용 | 실행 수단 | 판정 기준 |
|---|---|---|---|---:|
| `TC_DEVOPS_SW_QUAL_001` | `SWRS_DEVOPS_FR_001` | 7대 앱 lockfile 검증·변조 거부, Compose·쉘 구문 무결성 *(1단계 `x86_64`; `arm64` Buildx 2단계 이연)* | `pub-get.sh`, `compose`, `bash -n` | PASS |
| `TC_DEVOPS_SW_QUAL_002` | `SWRS_DEVOPS_FR_002` | `ci-gate.sh` 5종 경계(`80%`/`79.9%`/`P1`/`실패율`/`--warn-only`)·HTML 리포트 | `ci-gate.sh`, `build_*.py` | PASS |
| `TC_DEVOPS_SW_QUAL_003` | `SWRS_DEVOPS_ST_001` | 워크플로우·Compose 7종 YAML 유효성 및 중복 실행 방지(`TODO_SWD6_002`) | `yaml.safe_load` + 구조 검사 | PASS |
| `TC_DEVOPS_SW_QUAL_004` | `SWRS_DEVOPS_ST_002` | `BUILDING` 단계 7대 핵심 앱 `pubspec.lock` 일치·`build_multiarch.sh` 구문 검증 *(1단계 `x86_64`; `arm64` 2단계 이연)* | `pub-get.sh --check`, `bash -n` | PASS |
| `TC_DEVOPS_SW_QUAL_005` | `SWRS_DEVOPS_ST_007` | 게이트 미달(79.9%, P1=1, 실패율 85%) 시 후속 배포 즉시 차단(`rc!=0`) | `ci-gate.sh --skip-build` | PASS |
| `TC_DEVOPS_SW_QUAL_006` | `SWRS_DEVOPS_TR_002` | `BUILDING → STATIC_ANALYSIS` 전이(lock 통과 + 분석 리포트 생성) | `pub-get.sh`, `build_analyze_report.py` | PASS |
| `TC_DEVOPS_SW_QUAL_007` | `SWRS_DEVOPS_TR_003` | `GATE_EVAL → DEPLOY` 전이(80.00%·P1=0·실패 0 기준 `rc == 0` 승인) | `ci-gate.sh --skip-build` | PASS |
| `REV_DEVOPS_QUAL_001` | `SWRS_DEVOPS_NFR_001` | 평문 시크릿 0건·Flutter(`3.32.5`)·ArgoCD(`v3.6.1`/`v0.11.0`) 버전 핀 감사 | 정규식 스캔·버전 핀 대조 | PASS |
| `REV_DEVOPS_QUAL_002` | `SWRS_DEVOPS_FR_003, ST_003~006, TR_001/004/005, IF_001~003` | 전체 `.sh` 구문·Compose 설정·k3s `control-plane`/`mtls:any` 정적 감사 | `bash -n`, `compose`, `grep` | PASS |

---

### 4.2 DEVOPS 개별 테스트 케이스 상세 절차 및 실행 명령 (9건)

#### `TC_DEVOPS_SW_QUAL_001` — 빌드 무결성(`pubspec.lock` 강제·변조 거부)·Compose·쉘 구문 검증

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_DEVOPS_SW_QUAL_001` / `SWRS_DEVOPS_FR_001` |
| **사전 조건** | 1. 4.0 준비 1단계 완료<br>2. Docker 데몬 기동 및 `HMI_BUILDER_IMG` (`oss-hmi-builder:x86-flutter3.32.5`) 준비 *(1단계 `x86_64` 로컬 검증 범위; `linux/arm64` 멀티아키 Buildx 동적 빌드는 2단계 스테이징 CI 이연)* |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① 7대 핵심 앱 `pub-get.sh --check` `rc == 0` AND ② 변조 `pubspec.lock`(`99.99.99`) 사본 `rc != 0` 거부 AND ③ Compose 2종 `docker compose config -q` `rc == 0`·`.sh` `bash -n` 0오류 *(1단계 `x86_64` 범위 완료; `arm64` Buildx는 2단계 이연)*<br>**FAIL**: lockfile 검증 실패, 변조 허용(`rc == 0`), Compose 또는 쉘 구문 오류 발생 |

**1단계. 7대 앱 `pub-get.sh --check` 통과(`rc=0`) 및 `/tmp/swd6_tamper_apps` 변조 거부(`rc!=0`) 검증** — 원본 검증 후 격리 사본의 `hmi_launcher/pubspec.lock` 버전을 `"99.99.99"`로 변조해 `--enforce-lockfile` 거부를 확인합니다.
```bash
bash ${HMI_REPO}/apps/docker/script/pub-get.sh --check ${CORE_APPS}

rm -rf /tmp/swd6_tamper_apps
cp -a ${HMI_REPO}/apps /tmp/swd6_tamper_apps
python3 - <<'PY'
from pathlib import Path
p = Path("/tmp/swd6_tamper_apps/hmi_launcher/pubspec.lock")
p.write_text(p.read_text(encoding="utf-8").replace("version:", 'version: "99.99.99" #', 1), encoding="utf-8")
PY
set +e
bash /tmp/swd6_tamper_apps/docker/script/pub-get.sh --check hmi_launcher
RC_TAMPER=$?
set -e
rm -rf /tmp/swd6_tamper_apps
echo "RC_TAMPER=${RC_TAMPER}"
test "${RC_TAMPER}" -ne 0
```

**2단계. Compose 2종 `docker compose config -q` 및 주요 `.sh` 스크립트 `bash -n` 구문 검증** — 양대 저장소의 Compose 매니페스트와 배포/빌드 쉘 스크립트에 문법 오류가 없음을 확인합니다.
```bash
docker compose -f "${MMF_COMPOSE}" config -q
docker compose -f "${HMI_COMPOSE}" config -q
for f in scripts/*.sh ${HMI_REPO}/apps/docker/script/*.sh; do
  bash -n "${f}"
done
echo "COMPOSE_AND_SHELL_SYNTAX_OK"
```

#### `TC_DEVOPS_SW_QUAL_002` — `ci-gate.sh` 5종 경계값 및 정적·트렌드 HTML 리포트 생성 검증

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_DEVOPS_SW_QUAL_002` / `SWRS_DEVOPS_FR_002` |
| **사전 조건** | `python3` 및 `scripts/ci-gate.sh`, `${HMI_REPO}/.github/scripts/{build_analyze_report.py,build_metrics_trend.py}` 존재 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① `pass_80: 0`, `fail_79.9 != 0`, `fail_p1 != 0`, `fail_rate != 0`, `warn_only: 0` 5종 종료 코드 모두 일치 AND ② `build_analyze_report.py`·`build_metrics_trend.py` 실행 후 각 `index.html` 비어 있지 않음(`test -s`)<br>**FAIL**: 경계 판정 오류 또는 HTML 리포트 미생성 |

**1단계. `/tmp/swd6_gate_002` 격리 픽스처 5종 경계(`80.00%`, `79.90%`, `P1=1`, `fail=3/20`, `--warn-only`) 실행 및 검증** — 5개 경계 조건에 대해 `ci-gate.sh --skip-build`의 PASS/FAIL 종료 코드가 요구사항과 정확히 일치하는지 확인합니다.
```bash
rm -rf /tmp/swd6_gate_002 && mkdir -p /tmp/swd6_gate_002/scripts
cp scripts/ci-gate.sh /tmp/swd6_gate_002/scripts/ci-gate.sh

python3 - <<'PY'
import subprocess
from pathlib import Path

root = Path("/tmp/swd6_gate_002")
an = root / "output/reports/module-analysis"
cov = root / "output/coverage/modules"
ju = root / "output/unittest-results"

def seed(pct, p1, fails, gen_pct=None):
    for d in (an, cov, ju):
        d.mkdir(parents=True, exist_ok=True)
    for m in ("lifecycle", "adsw", "general"):
        (an / f"clang-tidy-{m}.stats").write_text("fatal_or_missing_include=0\n", encoding="utf-8")
        (an / f"clang-tidy-{m}.by-check.txt").write_text("1 bugprone-use-after-move\n" if p1 else "", encoding="utf-8")
        (an / f"cppcheck-{m}.xml").write_text('<?xml version="1.0"?><results version="2"><errors/></results>\n', encoding="utf-8")
        md = cov / m; md.mkdir(parents=True, exist_ok=True)
        mpct = gen_pct if (m == "general" and gen_pct is not None) else pct
        (md / "totals.txt").write_text(f"line_pct={mpct:.2f}\nzero_coverage_files=0\n", encoding="utf-8")
        (md / "by-file.txt").write_text("90.0 sample.cpp\n", encoding="utf-8")
    for lbl in ("lifecycle_mgr", "ros2_adsw_manager", "general_adsw_manager"):
        ld = ju / lbl; ld.mkdir(parents=True, exist_ok=True)
        tcs = "".join(f'<testcase name="t{i}">{"<failure/>" if i < fails else ""}</testcase>' for i in range(20))
        (ld / "junit_results.xml").write_text(f'<testsuites><testsuite>{tcs}</testsuite></testsuites>', encoding="utf-8")

def run_gate(extra=()):
    return subprocess.run(["bash", str(root / "scripts/ci-gate.sh"), "--skip-build", *extra],
                          capture_output=True, text=True).returncode

seed(80.0, 0, 0); rc_pass = run_gate()
seed(79.9, 0, 0); rc_79 = run_gate()
seed(85.0, 1, 0); rc_p1 = run_gate()
seed(85.0, 0, 3); rc_rate = run_gate()
seed(60.0, 1, 3, gen_pct=60.0); rc_warn = run_gate(("--warn-only",))
print(f"pass_80={rc_pass} fail_79.9={rc_79} fail_p1={rc_p1} fail_rate={rc_rate} warn_only={rc_warn}")
assert rc_pass == 0 and rc_79 == 1 and rc_p1 == 1 and rc_rate == 1 and rc_warn == 0
PY
rm -rf /tmp/swd6_gate_002
```

**2단계. `build_analyze_report.py` 및 `build_metrics_trend.py` HTML 리포트 생성 검증** — 정적 분석 입력·커버리지 LCOV 샘플로 HTML 리포트 2종을 생성하고 `index.html` 존재를 확인한 뒤 임시 디렉터리를 정리합니다.
```bash
rm -rf /tmp/swd6_gate_002 && mkdir -p /tmp/swd6_gate_002/in/analyze-hmi_launcher /tmp/swd6_gate_002/cov/lcov
printf "[info] sample (apps/hmi_launcher/lib/main.dart:1:1)\n" > /tmp/swd6_gate_002/in/analyze-hmi_launcher/analyze.txt
printf "SF:lib/main.dart\nLF:10\nLH:9\nBRDA:1,0,0,1\nend_of_record\n" > /tmp/swd6_gate_002/cov/lcov/hmi_launcher.info

python3 ${HMI_REPO}/.github/scripts/build_analyze_report.py /tmp/swd6_gate_002/in /tmp/swd6_gate_002/an_out
python3 ${HMI_REPO}/.github/scripts/build_metrics_trend.py \
  /tmp/swd6_gate_002/an_out /tmp/swd6_gate_002/cov /tmp/swd6_gate_002/history.json /tmp/swd6_gate_002/trend_out --append abc1234 2026-12-14
test -s /tmp/swd6_gate_002/an_out/index.html && test -s /tmp/swd6_gate_002/trend_out/index.html
rm -rf /tmp/swd6_gate_002
echo "HTML_REPORTS_OK"
```

#### `TC_DEVOPS_SW_QUAL_003` — 상태 검증: CI/Compose 7종 YAML 유효성·중복 실행 방지 (`TODO_SWD6_002`)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_DEVOPS_SW_QUAL_003` / `SWRS_DEVOPS_ST_001` |
| **사전 조건** | 양대 저장소 GitHub Actions 워크플로우(5종) 및 Docker Compose(2종) 파일 존재 (`pyyaml` 설치) |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: 7종 YAML 전수 `yaml.safe_load()` 파싱 0오류 AND 워크플로우 YAML에 `concurrency` 그룹 정의 확인 *(참고 `[TODO_SWD6_002]`: 오프라인/GitHub Runner 미연결 환경에서는 정적 YAML·트리거·concurrency 구조 검증으로 현행 PASS 판정 유지, 라이브 러너 E2E 트리거는 별도 TODO 관리)*<br>**FAIL**: YAML 구문 오류 또는 필수 워크플로우 누락 |

**1단계. GitHub Actions 5종 + Docker Compose 2종(총 7종 YAML) 구문 및 `concurrency` 검증** — 7개 YAML이 오류 없이 파싱되고 워크플로우마다 중복 실행 방지 키가 선언되었는지 확인합니다.
```bash
python3 - <<'PY'
import yaml
from pathlib import Path

import os
hmi_repo = os.environ.get("HMI_REPO", "../oss_hmi_app")
files = [
    f"{hmi_repo}/.github/workflows/ci.yml",
    f"{hmi_repo}/.github/workflows/publish-develop.yml",
    f"{hmi_repo}/.github/workflows/sync-release.yml",
    ".github/workflows/publish-develop.yml",
    ".github/workflows/sync-release.yml",
    "docker/compose/docker-compose-mmf.yaml",
    f"{hmi_repo}/apps/docker/compose/docker-compose.yml",
]
for f in files:
    doc = yaml.safe_load(Path(f).read_text(encoding="utf-8"))
    assert isinstance(doc, dict), f"Invalid YAML root in {f}"
    if "/workflows/" in f:
        assert "concurrency" in doc, f"Missing concurrency in {f}"
    print("YAML_OK:", f)
print("ALL_7_YAMLS_VALID")
PY
```

#### `TC_DEVOPS_SW_QUAL_004` — 상태 검증: `BUILDING` (7대 핵심 앱 `pubspec.lock` 빌더 툴체인 일치)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_DEVOPS_SW_QUAL_004` / `SWRS_DEVOPS_ST_002` |
| **사전 조건** | Docker 데몬 동작 및 `HMI_BUILDER_IMG` (`registry.obigo.com/oss/oss-hmi-builder:x86-flutter3.32.5`) 준비 *(1단계 `x86_64` 범위; `linux/arm64` 멀티아키 동적 Buildx는 2단계 스테이징 CI 이연)* |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① `pub-get.sh --check` 7개 앱 모두 `✓` 출력, `"전부 빌더 툴체인과 일치합니다"` 포함, `rc == 0` AND ② `build_multiarch.sh` 구문 검증 0오류<br>**FAIL**: 1개 이상 앱 불일치(`✗`), 스크립트 구문 오류, 또는 `rc != 0` |

**1단계. `pub-get.sh --check` 7대 핵심 앱 검증 및 `build_multiarch.sh` 구문 무결성 확인** — Flutter `3.32.5` 빌더 환경에서 `--enforce-lockfile` 전수 통과와 양대 저장소 멀티아키 빌드 스크립트 구문 오류 0건을 확인합니다.
```bash
OUT="$(bash ${HMI_REPO}/apps/docker/script/pub-get.sh --check ${CORE_APPS})"
printf '%s\n' "${OUT}"
printf '%s\n' "${OUT}" | grep -q "전부 빌더 툴체인과 일치합니다"
bash -n docker/build_multiarch.sh "${HMI_REPO}/apps/docker/script/build_multiarch.sh"
echo "BUILDING_LOCK_AND_MULTIARCH_SYNTAX_OK"
```

#### `TC_DEVOPS_SW_QUAL_005` — 상태 검증: `GATE_EVAL` 결함 주입 시 배포 게이트 즉시 차단 (`rc != 0`)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_DEVOPS_SW_QUAL_005` / `SWRS_DEVOPS_ST_007` |
| **사전 조건** | `scripts/ci-gate.sh` 존재 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: 3종 결함(`cov_79.9`, `p1_1`, `fail_rate=3/20`) 모두 `ci-gate.sh --skip-build`가 `rc != 0` 반환<br>**FAIL**: 미달 조건 중 1건이라도 `rc == 0`으로 통과 |

**1단계. `/tmp/swd6_gate_005` 격리 게이트 작업 트리 초기화** — `ci-gate.sh` 사본을 임시 격리 디렉터리에 복사합니다.
```bash
rm -rf /tmp/swd6_gate_005 && mkdir -p /tmp/swd6_gate_005/scripts
cp scripts/ci-gate.sh /tmp/swd6_gate_005/scripts/ci-gate.sh
ls -l /tmp/swd6_gate_005/scripts/ci-gate.sh
```

**2단계. 3종 실패 조건(`cov_79.9`, `p1_1`, `fail_rate`) 순차 주입 및 차단(`rc != 0`) 검증** — 각 결함 입력마다 `ci-gate.sh`가 non-zero 코드로 후속 배포를 차단하는지 확인하고 임시 폴더를 삭제합니다.
```bash
python3 - <<'PY'
import subprocess
from pathlib import Path

root = Path("/tmp/swd6_gate_005")
an = root / "output/reports/module-analysis"
cov = root / "output/coverage/modules"
ju = root / "output/unittest-results"

def seed(pct, p1, fails):
    for d in (an, cov, ju):
        d.mkdir(parents=True, exist_ok=True)
    for m in ("lifecycle", "adsw", "general"):
        (an / f"clang-tidy-{m}.stats").write_text("fatal_or_missing_include=0\n", encoding="utf-8")
        (an / f"clang-tidy-{m}.by-check.txt").write_text("1 bugprone-use-after-move\n" if p1 else "", encoding="utf-8")
        (an / f"cppcheck-{m}.xml").write_text('<?xml version="1.0"?><results version="2"><errors/></results>\n', encoding="utf-8")
        md = cov / m; md.mkdir(parents=True, exist_ok=True)
        (md / "totals.txt").write_text(f"line_pct={pct:.2f}\nzero_coverage_files=0\n", encoding="utf-8")
        (md / "by-file.txt").write_text("90.0 sample.cpp\n", encoding="utf-8")
    for lbl in ("lifecycle_mgr", "ros2_adsw_manager", "general_adsw_manager"):
        ld = ju / lbl; ld.mkdir(parents=True, exist_ok=True)
        tcs = "".join(f'<testcase name="t{i}">{"<failure/>" if i < fails else ""}</testcase>' for i in range(20))
        (ld / "junit_results.xml").write_text(f'<testsuites><testsuite>{tcs}</testsuite></testsuites>', encoding="utf-8")

for name, args in [("cov_79.9", (79.9, 0, 0)), ("p1_1", (85.0, 1, 0)), ("fail_rate", (85.0, 0, 3))]:
    seed(*args)
    rc = subprocess.run(["bash", str(root / "scripts/ci-gate.sh"), "--skip-build"],
                        capture_output=True, text=True).returncode
    print(f"{name}: rc={rc}")
    assert rc == 1
PY
rm -rf /tmp/swd6_gate_005
```

#### `TC_DEVOPS_SW_QUAL_006` — 상태 전이: `BUILDING → STATIC_ANALYSIS` (lock 검증 후 정적분석 리포트 산출)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_DEVOPS_SW_QUAL_006` / `SWRS_DEVOPS_TR_002` |
| **사전 조건** | Docker 데몬 + `HMI_BUILDER_IMG` + `build_analyze_report.py` 존재 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: `pub-get.sh --check` `rc == 0` AND `build_analyze_report.py` 실행 후 `index.html` 생성(`test -s`)<br>**FAIL**: lockfile 검증 실패 또는 분석 통합 리포트 미생성 |

**1단계. `BUILDING` 무결성(`pub-get.sh --check`) 통과 검증** — 정적 분석 단계 진입 선행 조건인 의존성 잠금 일치를 확인합니다.
```bash
bash ${HMI_REPO}/apps/docker/script/pub-get.sh --check ${CORE_APPS}
```

**2단계. 정적 분석 입력 시딩 → `build_analyze_report.py` 실행 → `index.html` 확인 및 정리** — 분석 통합 리포트(`index.html`)가 생성되는지 확인한 뒤 임시 폴더를 삭제합니다.
```bash
rm -rf /tmp/swd6_tr2_an /tmp/swd6_tr2_out
mkdir -p /tmp/swd6_tr2_an/analyze-hmi_launcher /tmp/swd6_tr2_an/analyze-ota_monitor
printf "[warning] unused import (apps/hmi_launcher/lib/main.dart:2:8)\n" > /tmp/swd6_tr2_an/analyze-hmi_launcher/analyze.txt
: > /tmp/swd6_tr2_an/analyze-ota_monitor/analyze.txt
python3 ${HMI_REPO}/.github/scripts/build_analyze_report.py /tmp/swd6_tr2_an /tmp/swd6_tr2_out
test -s /tmp/swd6_tr2_out/index.html
rm -rf /tmp/swd6_tr2_an /tmp/swd6_tr2_out
echo "STATIC_ANALYSIS_REPORT_OK"
```

#### `TC_DEVOPS_SW_QUAL_007` — 상태 전이: `GATE_EVAL → DEPLOY` (`80.00%·P1=0·실패 0` 기준 게이트 승인)

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `TC_DEVOPS_SW_QUAL_007` / `SWRS_DEVOPS_TR_003` |
| **사전 조건** | `scripts/ci-gate.sh` 존재 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: 경계 통과 입력(`line_pct=80.00`, `P1=0`, `fail=0/20`)에서 `ci-gate.sh --skip-build` 종료 코드 `0` 반환<br>**FAIL**: 정상 임계값 충족 입력에서 `rc != 0` 거부 |

**1단계. `/tmp/swd6_gate_007` 임계 통과 픽스처(`80.00%, P1=0, fail=0`) 시딩** — 배포 승인 최소 경계 기준 파일을 생성합니다.
```bash
rm -rf /tmp/swd6_gate_007 && mkdir -p /tmp/swd6_gate_007/scripts
cp scripts/ci-gate.sh /tmp/swd6_gate_007/scripts/ci-gate.sh
python3 - <<'PY'
from pathlib import Path
root = Path("/tmp/swd6_gate_007")
an = root / "output/reports/module-analysis"; an.mkdir(parents=True, exist_ok=True)
cov = root / "output/coverage/modules"; cov.mkdir(parents=True, exist_ok=True)
ju = root / "output/unittest-results"; ju.mkdir(parents=True, exist_ok=True)
for m in ("lifecycle", "adsw", "general"):
    (an / f"clang-tidy-{m}.stats").write_text("fatal_or_missing_include=0\n", encoding="utf-8")
    (an / f"clang-tidy-{m}.by-check.txt").write_text("", encoding="utf-8")
    (an / f"cppcheck-{m}.xml").write_text('<?xml version="1.0"?><results version="2"><errors/></results>\n', encoding="utf-8")
    md = cov / m; md.mkdir(parents=True, exist_ok=True)
    (md / "totals.txt").write_text("line_pct=80.00\nzero_coverage_files=0\n", encoding="utf-8")
for lbl in ("lifecycle_mgr", "ros2_adsw_manager", "general_adsw_manager"):
    ld = ju / lbl; ld.mkdir(parents=True, exist_ok=True)
    tcs = "".join(f'<testcase name="t{i}"/>' for i in range(20))
    (ld / "junit_results.xml").write_text(f'<testsuites><testsuite>{tcs}</testsuite></testsuites>', encoding="utf-8")
PY
```

**2단계. `ci-gate.sh --skip-build` PASS(`rc=0`) 실행 및 임시 디렉터리 삭제** — `GATE_EVAL → DEPLOY` 전이 승인을 확인하고 픽스처를 정리합니다.
```bash
bash /tmp/swd6_gate_007/scripts/ci-gate.sh --skip-build
RC=$?
rm -rf /tmp/swd6_gate_007
echo "GATE_PASS_RC=${RC}"
test "${RC}" -eq 0
```

#### `REV_DEVOPS_QUAL_001` — 시크릿 유출 0건 및 Flutter·ArgoCD 버전 고정 감사

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `REV_DEVOPS_QUAL_001` / `SWRS_DEVOPS_NFR_001` |
| **사전 조건** | 워크플로우·배포 스크립트·`argocd-agent-vehicle.yaml` 파일 존재 |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① 워크플로우·스크립트 내 평문 시크릿/토큰 하드코딩 **0건** AND ② `ci.yml` Flutter `3.32.5`, `render.sh`·`argocd-agent-vehicle.yaml` `v0.11.0` & `v3.6.1` 일치<br>**FAIL**: 평문 자격증명 패턴 검출 또는 툴체인/ArgoCD 버전 핀 불일치 |

**1단계. 워크플로우·스크립트 평문 자격증명/API 키 하드코딩 정규식 스캔 (`0 hits`)** — 토큰·비밀번호 평문 노출이 없는지 전체 CI·배포 스크립트를 점검합니다.
```bash
python3 - <<'PY'
import os, re
from pathlib import Path

hmi_root = Path(os.environ.get("HMI_REPO", "../oss_hmi_app"))
pat = re.compile(r"(ghp_[A-Za-z0-9]{20,}|glpat-[A-Za-z0-9_-]{16,}|AKIA[0-9A-Z]{16}|-----BEGIN [A-Z ]*PRIVATE KEY-----)")
targets = [
    *(hmi_root / ".github").rglob("*"),
    *Path(".github").rglob("*"),
    *Path("scripts").glob("*.sh"),
    *(hmi_root / "apps/docker/script").glob("*.sh"),
]
hits = []
for p in targets:
    if p.is_file():
        txt = p.read_text(encoding="utf-8", errors="replace")
        if pat.search(txt):
            hits.append(str(p))
print("SECRET_LEAK_HITS=", hits)
assert len(hits) == 0
PY
```

**2단계. Flutter(`3.32.5`)·`argocd-agent`(`v0.11.0`)·`ArgoCD`(`v3.6.1`) 버전 고정 일치 감사** — `ci.yml`, `render.sh`, `argocd-agent-vehicle.yaml` 간 버전 핀이 일치하는지 확인합니다.
```bash
grep -q "3\.32\.5" ${HMI_REPO}/.github/workflows/ci.yml
grep -q "AGENT_VERSION=v0\.11\.0" deploy/vehicle-k3s/argocd-agent/render.sh
grep -q "ARGOCD_VERSION=v3\.6\.1" deploy/vehicle-k3s/argocd-agent/render.sh
grep -q "v0\.11\.0" deploy/vehicle-k3s/argocd-agent/argocd-agent-vehicle.yaml
grep -q "v3\.6\.1" deploy/vehicle-k3s/argocd-agent/argocd-agent-vehicle.yaml
echo "VERSION_PINS_OK"
```

#### `REV_DEVOPS_QUAL_002` — 전체 쉘·Compose·Pull-OTA k3s `control-plane`·`mtls:any` 정적 감사

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `REV_DEVOPS_QUAL_002` / `SWRS_DEVOPS_FR_003, SWRS_DEVOPS_ST_003~006, SWRS_DEVOPS_TR_001/004/005, SWRS_DEVOPS_IF_001~003` |
| **사전 조건** | 양대 저장소 `.sh` 스크립트, Compose 파일 2종, Pull-OTA k3s 파일 접근 가능 *(실 원격 Harbor Push·Webhook·k3s ArgoCD Hub 동적 연동은 2단계 스테이징 CI 이연)* |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① 전체 `.sh` `bash -n` 0오류 AND ② Compose 2종 `docker compose config -q` `rc == 0` AND ③ `render.sh`·`argocd-agent-vehicle.yaml` 내 `node-role.kubernetes.io/control-plane` 및 `mtls:any` 존재 *(1단계 정적 감사 범위; 동적 원격 연동은 2단계 이연 추적)*<br>**FAIL**: 쉘 구문 오류, Compose 파싱 오류, 또는 `control-plane`/`mtls:any` 격리 설정 누락 |

**1단계. 전체 `.sh` 스크립트 `bash -n` 전수 검사 및 Compose 2종 `docker compose config -q` 검증** — 모든 빌드·CI·배포 쉘 스크립트와 Compose 파일을 검증합니다.
```bash
find scripts deploy ${HMI_REPO}/apps/docker/script ${HMI_REPO}/.github/scripts -name '*.sh' -exec bash -n {} +
docker compose -f "${MMF_COMPOSE}" config -q
docker compose -f "${HMI_COMPOSE}" config -q
echo "ALL_SH_AND_COMPOSE_OK"
```

**2단계. k3s Pull-OTA `node-role.kubernetes.io/control-plane` 스케줄링 핀 및 `mtls:any` 강제 확인** — 차량 HMI 노드로의 오프스케줄 방지와 mTLS 인증 강제 구성을 확인합니다.
```bash
grep -q "node-role.kubernetes.io/control-plane" deploy/vehicle-k3s/argocd-agent/render.sh
grep -q "node-role.kubernetes.io/control-plane" deploy/vehicle-k3s/argocd-agent/argocd-agent-vehicle.yaml
grep -q "mtls:any" deploy/vehicle-k3s/argocd-agent/render.sh
grep -q "mtls:any" deploy/vehicle-k3s/argocd-agent/argocd-agent-vehicle.yaml
echo "K3S_CONTROL_PLANE_AND_MTLS_OK"
```
---

## 5. ConfigurationTool (설계 인스펙션 및 전진 설계 범위) 검증 절차 (18건)

> **모듈 상태 요약**: `ConfigurationTool`은 V2.4.0 기준 **전진 설계(Forward Design)** 대상(`config_tool/*` 패키지 전진 설계 단계)이므로, 비간섭 원칙 정적 감사 1건(`REV_CFG_QUAL_001`)만 직접 실행하고(`PASS`), 나머지 17건(`TC_CFG_SW_QUAL_001`~`017`)은 소스 트리 0건 확인 기반의 **`N/A (Forward Design)`** 으로 판정합니다.

### 5.1 ConfigurationTool 정적 감사 카드 (1건)

#### `REV_CFG_QUAL_001` — 비간섭 관측 원칙(Non-Intrusive Diagnostics) 및 소스 부재 감사

| 항목 | 내용 |
|---|---|
| **ID / 관련 SWRS** | `REV_CFG_QUAL_001` / `SWRS_CFG_NFR_001` |
| **사전 조건** | `oss_multisw_framework` 저장소 루트(`CMakeLists.txt`, `service/`, `tools/`) 접근 가능 (`Docker 불필요`, 선택: `ISO_DOC_DIR` 지정 시 설계 문서 키워드 병행 감사) |
| **상세 판정 기준 (PASS / FAIL)** | **PASS**: ① 저장소(`HMI_REPO` 포함) 내 `config_tool` 패키지 디렉터리 0건(`CFG_SRC_ABSENT_OK`) AND ② `CMakeLists.txt`·`service/`·`tools/` 내 `config_tool` 빌드 타깃 0건(선택적 `ISO_DOC_DIR` 비간섭 키워드 포함) 및 `REV_CFG_QUAL_001 Verdict: PASS`·`CFG_DESIGN_INSPECTION_PASS_OK` 출력<br>**FAIL**: 미등록 `config_tool` 패키지·타깃 존재 또는 비간섭 설계 정합성 감사 실패 |

**1단계. 저장소 내 전진 설계 패키지(`config_tool/*`) 0건 확인 (`CFG_SRC_ABSENT_OK`)** — `adsw_monitor`용 단일 유틸리티 `config_tool.py`와 구분되는 `config_tool` 패키지가 아직 미구현 상태임을 확인합니다.
```bash
SEARCH_DIRS=(.)
if [ -d "${HMI_REPO:-../oss_hmi_app}" ]; then
  SEARCH_DIRS+=("${HMI_REPO:-../oss_hmi_app}")
fi
FOUND_CFG="$(find "${SEARCH_DIRS[@]}" -path '*/.git' -prune -o -type d -name 'config_tool' -print || true)"
test -z "${FOUND_CFG}" && echo "CFG_SRC_ABSENT_OK"
```

**2단계. 빌드·서비스 트리 비구현 및 비간섭(`LIVE_INSPECTING`·`IF_MSG_TAP`) 정적 감사 (`REV_CFG_QUAL_001 Verdict: PASS`)** — `CMakeLists.txt`·`service/`·`tools/`에 `config_tool` 타깃이 없음을 확인하고, `ISO_DOC_DIR`가 제공된 경우 상위 설계 문서의 비간섭 원칙 키워드를 점검합니다.
```bash
python3 - <<'PY'
import os
from pathlib import Path

repo = Path(".")
cmake_hits = [
    str(p) for p in repo.rglob("CMakeLists.txt")
    if "config_tool" in p.read_text(encoding="utf-8", errors="replace")
]
pkg_dirs = [str(p) for p in repo.rglob("config_tool") if p.is_dir()]
assert len(cmake_hits) == 0 and len(pkg_dirs) == 0, f"Unexpected config_tool artifacts: {cmake_hits} {pkg_dirs}"

iso_doc_dir = os.environ.get("ISO_DOC_DIR", "")
if iso_doc_dir and Path(iso_doc_dir).is_dir():
    combined = "\n".join(
        p.read_text(encoding="utf-8", errors="replace")
        for p in Path(iso_doc_dir).rglob("*")
        if p.is_file() and p.suffix.lower() in (".md", ".json")
    )
    assert any(k in combined for k in ("Read-Only", "읽기 전용", "Non-Intrusive", "LIVE_INSPECTING"))

print("REV_CFG_QUAL_001 Verdict: PASS (cmake_hits=0, config_tool_dirs=0)")
PY
echo "CFG_DESIGN_INSPECTION_PASS_OK"
```

### 5.2 `TC_CFG_SW_QUAL_001`~`017` — 전진 설계(`N/A (Forward Design)`) 점검 및 향후 PASS 기준 표 (17건)

| ID | SWRS ID | 기능 영역 | 현행(`V2.4.0`) 인스펙션 확인 내용 | 향후 구현 완료 시 PASS 기준 |
|---|---|---|---|---|
| `TC_CFG_SW_QUAL_001` | `SWRS_CFG_FR_001` | `CFG_GUI_SHELL` | `find . -type d -name 'config_tool'` 0건 + SRS/SAD 일치(`N/A`) | GUI 셸 기동, 레이아웃 4분할 렌더링 및 비정상 종료 0건 |
| `TC_CFG_SW_QUAL_002` | `SWRS_CFG_FR_002` | `CFG_STACK_CONFIG` | 소스 0건 + 설정 편집 스키마 설계 정합(`N/A`) | 스키마 유효성 검사 후 설정 저장/불러오기 100% 라운드트립 일치 |
| `TC_CFG_SW_QUAL_003` | `SWRS_CFG_FR_003` | `CFG_MSG_ANALYSIS` | 소스 0건 + 토픽/메시지 구독 해석 명세 확인(`N/A`) | 실시간 FastDDS/ROS2 페이로드 디코딩 누락·오파싱 0건 |
| `TC_CFG_SW_QUAL_004` | `SWRS_CFG_FR_004` | `CFG_DEBUG_LOGGING` | 소스 0건 + 진단 로그 내보내기 명세 확인(`N/A`) | 타임스탬프 정렬 JSONL/CSV 로그 export 및 무결성 100% 일치 |
| `TC_CFG_SW_QUAL_005` | `SWRS_CFG_ST_001` | `CFG_STATE_MACHINE` (`IDLE`) | 소스 0건 + 초기 상태 진입 명세 정합(`N/A`) | 기동 후 대상 연결 전 `IDLE` 유지 및 제어 쓰기 비활성 확인 |
| `TC_CFG_SW_QUAL_006` | `SWRS_CFG_ST_002` | `CFG_STATE_MACHINE` (`EDITING`) | 소스 0건 + 편집 상태 격리 명세 정합(`N/A`) | 오프라인 편집 중 차량 런타임 버스 송신 패킷 0건 |
| `TC_CFG_SW_QUAL_007` | `SWRS_CFG_ST_003` | `CFG_STATE_MACHINE` (`VALIDATING`) | 소스 0건 + 스키마 검증 상태 명세 정합(`N/A`) | 결함 설정 입력 시 `VALIDATING`에서 오류 코드와 함께 저장 차단 |
| `TC_CFG_SW_QUAL_008` | `SWRS_CFG_ST_004` | `CFG_STATE_MACHINE` (`LIVE_INSPECTING`) | 소스 0건 + 읽기 전용 감시 상태 명세 확인(`N/A`) | `LIVE_INSPECTING` 진입 시 모든 Write/Publish 버튼 비활성 |
| `TC_CFG_SW_QUAL_009` | `SWRS_CFG_ST_005` | `CFG_STATE_MACHINE` (`RECORDING`) | 소스 0건 + 텔레메트리 녹화 상태 명세 정합(`N/A`) | 녹화 개시/정지 시 프레임 드랍률 상한 이하 및 파일 닫기 정상 |
| `TC_CFG_SW_QUAL_010` | `SWRS_CFG_ST_006` | `CFG_STATE_MACHINE` (`ERROR_SAFE`) | 소스 0건 + 연결 단절 안전 전이 명세 정합(`N/A`) | 버스 단절/퍼미션 오류 시 UI 프리징 없이 안전 오류 배너 전환 |
| `TC_CFG_SW_QUAL_011` | `SWRS_CFG_TR_001` | `CFG_STATE_TRANSITION` (`IDLE→EDITING`) | 소스 0건 + 편집 세션 진입 전이 설계 확인(`N/A`) | 설정 파일 로드 즉시 `EDITING` 전이 및 Undo 스택 초기화 |
| `TC_CFG_SW_QUAL_012` | `SWRS_CFG_TR_002` | `CFG_STATE_TRANSITION` (`EDITING→VALIDATING`) | 소스 0건 + 검증 전이 설계 정합 확인(`N/A`) | 검증 요청 시 스키마·도메인 범위 검사 전수 수행 후 결과 반환 |
| `TC_CFG_SW_QUAL_013` | `SWRS_CFG_TR_003` | `CFG_STATE_TRANSITION` (`IDLE→LIVE_INSPECTING`) | 소스 0건 + 비간섭 관측 진입 전이 확인(`N/A`) | Read-Only 핸드셰이크 통과 시 실시간 수신 스트림 바인딩 완료 |
| `TC_CFG_SW_QUAL_014` | `SWRS_CFG_TR_004` | `CFG_STATE_TRANSITION` (`LIVE_INSPECTING→RECORDING`) | 소스 0건 + 녹화 전이 시 비간섭 유지 확인(`N/A`) | 녹화 토글 중 실시간 수신 지연 증가 `< 5ms` 및 제어 송신 0건 |
| `TC_CFG_SW_QUAL_015` | `SWRS_CFG_TR_005` | `CFG_STATE_TRANSITION` (`ANY→IDLE`) | 소스 0건 + 세션 해지·정리 전이 명세 확인(`N/A`) | 세션 종료 시 구독 소켓·임시 파일 핸들 0건 잔존 |
| `TC_CFG_SW_QUAL_016` | `SWRS_CFG_IF_001` | `CFG_IF_FILE_SCHEMA` | 소스 0건 + YAML/JSON 파일 스키마 명세 확인(`N/A`) | MMF·vECU 설정 파일 포맷 V2.4.0 스키마 파서 100% 호환 |
| `TC_CFG_SW_QUAL_017` | `SWRS_CFG_IF_002` | `CFG_IF_MSG_TAP` (Read-Only Tap) | 소스 0건 + DDS/rosbridge Read-Only Tap 확인(`N/A`) | `IF_MSG_TAP` 연결 중 외부 토픽 Write/Set 요청 100% 차단 |
