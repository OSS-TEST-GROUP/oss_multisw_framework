# 도커 런북 — 컨테이너별 구성과 전체 실행 명령 ★

> 작성 2026-08-12 · **명령은 전부 실제로 돈 것**이다 — 살아 있는 컨테이너의
> `docker inspect` 에서 뽑았고, 손으로 지어낸 줄이 없다.
> 짝 문서: [`sils-configuration-map.md`](sils-configuration-map.md) (무엇을 켜고 끄나 / 왜) —
> **이 문서는 "그래서 명령이 뭐냐" 만 다룬다.**

---

## 0. 전제 — 세 가지만 지키면 된다

| | 값 | 왜 |
|---|---|---|
| **도메인** | 기본 **42** (`DDS_DOMAIN_ID` = `ROS_DOMAIN_ID` = 42) | 기본은 단일 도메인(42). 분리 운영 시에는 이중 도메인 `dds_bridge`가 두 평면을 연결(자세한 내용은 [`dds-ros-domain-guide.md`](../guide/dds-ros-domain-guide.md) 참조) |
| **네트워크** | 전부 `--net=host --ipc=host` | DDS SIMPLE discovery + 멀티캐스트가 컨테이너 밖 vECU 까지 닿아야 한다 |
| **러너 중복 금지** | `run_partitions.sh` 는 **한 번에 하나만** | ★ 아래. 여러 개면 **파티션이 흔적 없이 사라진다** |
| **durability** | `SILS_DURABILITY` 를 **버스 전원 동일** | TRANSIENT_LOCAL 리더 ↔ VOLATILE 라이터는 **매칭 자체가 안 된다** |

> RMW 는 **경계마다 다르다.** Autoware 쪽에 붙는 프로세스는 Cyclone
> (`RMW_IMPLEMENTATION=rmw_cyclonedds_cpp`), 정준 SiLS 버스는 네이티브 Fast DDS.
> 어댑터는 **한 프로세스 안에서 둘 다** 쓴다 — 그게 어댑터가 하는 일이다.

### ★★ 파티션이 흔적 없이 사라지면 — `run_partitions.sh` 의 EXIT 트랩부터 의심하라

상류 러너가 이렇게 끝난다:

```bash
trap cleanup INT TERM EXIT     # cleanup() { docker stop <파티션 3종>; }
tail -n +1 -F <로그 3개>        # 영원히 안 끝난다
```

파티션은 `--rm` 이라 **stop 되는 순간 `docker ps -a` 에서도 사라진다.**
그리고 러너를 여러 번 띄우면 **전부 살아남아** 각자 트랩을 들고 같은 세 컨테이너를
겨눈다(2026-08-12 에 8개가 동시에 떠 있었다). 그중 **아무 하나의 프로세스 그룹만
정리돼도 전멸**한다.

```bash
pgrep -cf '[r]un_partitions.sh'      # 1을 넘으면 그게 문제다. [r] 브래킷 필수
```

> ⚠ `kill <pid>` 로는 트랩이 **안 돈다.** bash 는 포그라운드 명령(`tail -F`)이 끝나야
> 트랩을 처리하는데 그게 영원히 안 끝난다. **프로세스 그룹째** 죽어야 돈다 —
> 그래서 증상이 산발적으로 보인다.

**에이전트·스크립트가 띄울 때는 트랩 없는 쪽을 쓴다:**

```bash
tools/sils/ss2/run_partitions_detached.sh --domain-id 42 --map-path "$AUTOWARE_MAP_DIR"
tools/sils/ss2/run_partitions_detached.sh --stop
```

사람이 터미널에 앉아 Ctrl-C 로 내릴 거면 상류 러너가 맞다.

### MMF 의 TypeObject 전파 — 로그는 더럽히지만 죽이지는 않는다

미패치 MMF 가 도메인에 있으면 파티션이 이 줄을 쏟는다:

```
dq.builtin: type [INVALID 0000…]: ddsi_xt_type_init_impl with invalid type object
```

| 참가자 | 규칙 |
|---|---|
| vECU | ✅ `sils_participant_qos.hpp` |
| 어댑터 | ✅ `aw_type_propagation.hpp` |
| MMF | ✅ **고쳐짐** (`DDSProvider.cpp` · `dds_transport.cpp` · `DDSProtocol.cpp`) — 단 **이미지 재빌드 필요** |

| 도메인 42 상태 | `invalid type object` | 파티션 |
|---|---|---|
| MMF 없음 | 0 | 생존 |
| 미패치 MMF | **1260** | **생존** |
| 패치 MMF (`oss-mmf-core:local`) | **0** | 생존 |

> ⚠ **이건 가용성 문제가 아니다.** 초판 런북은 "4초 만에 죽는다" 고 적었는데 **틀렸다** —
> 사망 원인은 위의 트랩이었다. 경위: [`evidence/mmf-typeobject-2026-08-12.md` §4](evidence/mmf-typeobject-2026-08-12.md)
>
> ⚠ **로그 마지막 줄이 `invalid type object` 인 것은 원인의 근거가 못 된다.**
> 그 줄이 decision 로그의 **29%** 를 차지한다 — 아무 이유로 끊겨도 마지막 줄이 그것이기 쉽다.
>
> 판정: `grep -c 'invalid type object' ~/oss/oss_adsw/log/*_log.txt`
> (`tools/sils/ss2/check_mmf_typeobject.sh`)

---

> **2026-11-25 현행화:** 단일 `vehicle_interface` vECU 체제 및 독립 도커 패키징(`oss-mmf-sils-vecu:local`) 반영. 과거 `sils-aw-target`, `sils-aw-status`, `sils-multi-vecu`(ECU 5종), `brake-ecu`, VISS PoC 프로브는 모두 제거·통합되었으며 `vehicle_interface`와 Lockstep 외부 클록 마스터(`sils_clock_master`)만 유지됩니다.

## 1. 이미지 — 빌드 및 패키징

| 이미지 | 무엇 | 만드는 법 |
|---|---|---|
| **`oss-mmf-sils-vecu:local`** | **단일 `vehicle_interface` vECU 단독 이미지** (MMF core/ext 와 분리) | `./build.sh --release --build-sils` →<br>`BUILD_TYPE=Release ./docker/build_local.sh --sils-vecu-only` |
| `oss-mmf-core:local` | MMF Core 서비스 (`lifecycle_mgr`, `VISS`, `diagnostics`, `OtaManager`) — **vECU 미포함** | `BUILD_TYPE=Release ./docker/build_local.sh --core-only` |
| `oss-mmf-ext-ros2:local` | MMF Extension ROS 2 (`adsw_manager`, `ota_client`, `dds_bridge`) — **vECU 미포함** | `BUILD_TYPE=Release ./docker/build_local.sh --ext-ros2-only` |
| `ghcr.io/oss-test-group/autoware-partition:adsw-{control,decision,perception}` | **벤더 Autoware 파티션 3종** | `docker pull` |
| `sils-ss2:humble` / `sils-ss2-dev:humble` | **SS_v2 런타임** (루프 B 전용) | `docker/sils/build-ss2.sh` |
| `sils-ss2-adapter:humble` | **SS_v2 전용 어댑터 3종** (`ss2_ego_bridge`, `aw_localization_bridge`, `ss2_control_bridge`) | `docker/sils/build-ss2-adapter.sh` |

```bash
# 1) 단일 vECU 바이너리 빌드 (core/bin/vehicle_interface 단독 생성, 레거시 툴/예제 제외)
./build.sh --release --build-sils

# 2) 단일 vECU 단독 도커 이미지 생성
BUILD_TYPE=Release ./docker/build_local.sh --sils-vecu-only

# (선택) 멀티아치 레지스트리(x86_64 + aarch64) 빌드·푸시 시 vECU 포함
INCLUDE_SILS_VECU=1 BUILD_TYPE=Release ./docker/build_multiarch.sh
```

```bash
# (루프 B SS_v2 사용 시 최초 1회) SS_v2 이미지 및 맵 추출
docker/sils/build-ss2.sh
docker/sils/build-ss2-adapter.sh

mkdir -p "$HOME/autoware_map"
cid=$(docker create sils-ss2:humble)
docker cp "$cid:/home/ubuntu/Desktop/scenario_simulator_ws/install/kashiwanoha_map/share/kashiwanoha_map/map" \
          "$HOME/autoware_map/kashiwanoha"
docker rm "$cid"
```

---

## 2. 컨테이너 카탈로그 ★ (현행화)

```
   ┌─────────────── Autoware (ROS 2 · Cyclone · 도메인 42) ────────────────┐
   │  adsw-perception-42     adsw-decision-42     adsw-control-42          │
   └───────────────────────────────┬───────────────────────────────────────┘
                                   │ FastDDS 직접 통신 (rt/control/command/* ↔ rt/vehicle/status/*)
                                   ▼
   ┌───────────────────────────────────────────────────────────────────────┐
   │  ★ sils-vecu  (oss-mmf-sils-vecu:local · /oss/bin/vehicle_interface)  │
   │    • SILS_BACKEND=inprocess (내장 2DOF 물리 모델)                      │
   │    • SILS_BACKEND=morai     (rt/ctrl_cmd, rt/lamps ↔ rt/Ego_topic)    │
   │    • SILS_BACKEND=carla     (rt/carla/<role>/vehicle_*)               │
   │    • SILS_BACKEND=canonical (sils/ego/* — SS_v2 어댑터 3종 경유)       │
   └───────────────────────────────┬───────────────────────────────────────┘
                                   ▼
   ┌─── 외부 시뮬레이터 / SS_v2 (필요 시) ─────────────────────────────────┐
   │  MORAI Sim  |  CARLA + ros_bridge  |  SS_v2 (sils-ss2-* + 어댑터 3종) │
   └───────────────────────────────────────────────────────────────────────┘
```

| 컨테이너 | 이미지 | 안에서 도는 것 | 띄우는 법 | RMW / DDS |
|---|---|---|---|---|
| **`sils-vecu`** ★ | `oss-mmf-sils-vecu:local` | **`/oss/bin/vehicle_interface`** (PID 1) | 아래 §3 / §4 `docker run` | Fast DDS |
| `adsw-perception-42` | `:adsw-perception` | `sample_adsw_perception_run.launch.xml` | `run_partitions_detached.sh` | Cyclone |
| `adsw-decision-42` | `:adsw-decision` | `/autoware/start_script/adsw-decision.sh` | 〃 | Cyclone |
| `adsw-control-42` | `:adsw-control` | **우리 launch 파일** (sps OFF) | `run_control_partition_sils.sh` | Cyclone |
| `sils-ss2-scenario` / `mock` | `sils-ss2:humble` | `scenario_test_runner` / `cpp_mock_scenarios` | compose `ss2-*` | 설정 가능 |
| `sils-ss2-adapter` (루프 B) | `sils-ss2-adapter:humble` | ① `ss2_ego_bridge` | compose `ss2-adapter` | Cyclone ↔ Fast DDS |
| `sils-ss2-control` (루프 B) | 〃 | ⑤ `ss2_control_bridge` | compose `ss2-control` | 〃 |
| `sils-aw-localization` (선택) | 〃 | ④ `aw_localization_bridge` | `docker run` | 〃 |

### ★ 이름 함정 — compose 이름과 실제 이름이 다르다

| 어디 | 이름 |
|---|---|
| `docker-compose-integration.yaml` | `oss-adsw-control-container` |
| **실제로 도는 것** | **`adsw-control-42`** ← `run_partitions.sh` / `run_control_partition_sils.sh` 가 만든다 |

**둘은 같은 이미지의 다른 컨테이너다.** compose 로 띄우고 스크립트로 또 띄우면 파티션이 둘이 된다. **compose 경로와 스크립트 경로를 섞지 말 것.** 아래 명령들은 전부 **스크립트 경로**다.

---

## 3. 구성별 전체 실행 명령 ★ 복붙용

전부 `cd /path/to/oss_multisw_framework` 기준. 공통 환경:

```bash
export ROS_DOMAIN_ID=42
export SILS_DOMAIN_ID=42
export AUTOWARE_MAP_DIR="$HOME/autoware_map/kashiwanoha"
```

---

### C0 · `InProcess` 단독 폐루프 (외부 시뮬레이터·브리지 없음)

`vehicle_interface` 내장 2자유도 물리 모델(`SILS_BACKEND=inprocess`, 기본값)만으로 Autoware 와 직접 폐루프 또는 단독 스모크 테스트를 수행합니다.

```bash
# 1) (Autoware 함께 검증 시) Autoware 파티션 3종 기동 (sps OFF)
tools/sils/ss2/run_partitions_detached.sh --domain-id 42 --map-path "$AUTOWARE_MAP_DIR"
tools/sils/ss2/run_control_partition_sils.sh --domain-id 42 --map-path "$AUTOWARE_MAP_DIR"

# 2) 단일 vECU 컨테이너 기동 (InProcess 50Hz)
docker run -d --name sils-vecu --rm --net=host --ipc=host \
    -e SILS_BACKEND=inprocess \
    -e SILS_DOMAIN_ID=42 \
    -e SILS_PERIOD_MS=20 \
    -e SILS_RUN_ID=c0-inprocess \
    oss-mmf-sils-vecu:local
```

**단독 CI 검증 (컨테이너 없이 118항목 전체 실행):**
```bash
bash service/sils/examples/vehicle-interface/test/run_tests.sh
```

---

### C1 / C2 · `SS_v2` 루프 B (`CanonicalDdsBackend` + 잔존 어댑터 3종)

`SS_v2` 의 정준 버스(`sils/ego/state`, `sils/ego/cmd`)와 연동할 때는 **`SILS_BACKEND=canonical`** 로 단일 vECU 를 띄우고, `sils-ss2-adapter:humble` 에서 SS_v2 전용 브리지(①⑤④)를 함께 사용합니다.

```bash
# 1) 파티션 3종 기동
tools/sils/ss2/run_partitions_detached.sh --domain-id 42 --map-path "$AUTOWARE_MAP_DIR"
tools/sils/ss2/run_control_partition_sils.sh --domain-id 42 --map-path "$AUTOWARE_MAP_DIR"

# 2) 단일 vECU 기동 (Canonical DDS 모드)
docker run -d --name sils-vecu --rm --net=host --ipc=host \
    -e SILS_BACKEND=canonical \
    -e SILS_DOMAIN_ID=42 \
    -e SILS_PERIOD_MS=20 \
    -e SILS_RUN_ID=ss2-run \
    oss-mmf-sils-vecu:local

# 3) SS_v2 어댑터 기동
#   - C1(isEgo 없음): ss2_ego_bridge + aw_localization_bridge (+ vECU가 직접 rt/vehicle/status/* 발행)
#   - C2(isEgo 있음, concealer 점유): localization_initialize_shim + deprecated_api + ss2_ego_bridge (status/localization 브리지 끔)
SILS_DOMAIN=42 SILS_RMW=rmw_cyclonedds_cpp SS2_EGO_NAME=ego \
SILS_SS2_STATE_TOPIC=/simulation/entity/status \
  docker compose -f docker/compose/docker-compose-sils-ss2.yaml up -d ss2-adapter
```

*(상세 C2 주행 시에는 `tools/sils/ss2/run_localization_shim.sh --domain-id 42` 및 `deprecated_api.launch.xml` 실행 후 `ss2-scenario` 를 마지막에 기동하십시오.)*

---

### C3 · MORAI / CARLA 본선 (구현 완료 ✅) — vECU 단독 연동

외부 브리지 컨테이너 없이 단일 `vehicle_interface` 컨테이너(`oss-mmf-sils-vecu:local`)가 Autoware 와 MORAI/CARLA 사이를 직접 중개합니다.

#### MORAI 연동 (`SILS_BACKEND=morai`)
```bash
docker run -d --name sils-vecu --rm --net=host --ipc=host \
    -e SILS_BACKEND=morai \
    -e SILS_DOMAIN_ID=42 \
    -e SILS_PERIOD_MS=20 \
    -e SILS_MORAI_LONGL_CMD_TYPE=3 \
    -e SILS_RUN_ID=morai-run \
    oss-mmf-sils-vecu:local
```

#### CARLA 연동 (`SILS_BACKEND=carla`)
```bash
docker run -d --name sils-vecu --rm --net=host --ipc=host \
    -e SILS_BACKEND=carla \
    -e SILS_DOMAIN_ID=42 \
    -e SILS_PERIOD_MS=20 \
    -e SILS_CARLA_ROLE_NAME=ego_vehicle \
    -e SILS_CARLA_MAX_STEER_DEG=40.107 \
    -e SILS_RUN_ID=carla-run \
    oss-mmf-sils-vecu:local
```

---

## 4. SS_v2 전용 어댑터 개별 `docker run` (루프 B 전용)

```bash
docker run -d --name <이름> --rm --net=host --ipc=host \
    -e ROS_DOMAIN_ID=42 \
    -e RMW_IMPLEMENTATION=rmw_cyclonedds_cpp \
    -e ROS_LOCALHOST_ONLY=0 \
    -e SILS_DOMAIN_ID=42 \
    sils-ss2-adapter:humble \
    ros2 run ss2_ego_bridge <실행물> [--ros-args -p <파라미터>]
```

| # | 이름 | `<실행물>` | 추가 인자 |
|---|---|---|---|
| ① | `sils-ss2-adapter` | `ss2_ego_bridge` | `--ros-args -p ss2_topic:=/simulation/entity/status` + `-e SS2_EGO_NAME=ego` |
| ④ | `sils-aw-localization` | `aw_localization_bridge` | (선택) `-p publish_initialpose:=false` |
| ⑤ | `sils-ss2-control` | `ss2_control_bridge` | 없음 |

---

## 5. 확인 명령 모음 ★

```bash
# ── 실행 중인 컨테이너 확인
docker ps --format '{{.Names}}\t{{.Image}}\t{{.Status}}'

# ── 단일 vECU JSONL 트레이스 로그 확인
docker logs -f sils-vecu

# ── 좌석Publisher 수 확인 (1 이어야 정상; 2 면 status 발행 충돌)
docker exec adsw-control-42 bash -lc 'source /opt/ros/humble/setup.bash &&
  ros2 topic info -v /vehicle/status/velocity_status | head -20'

# ── Autoware 제어 명령 도달 확인 (targe_received / control_published / status_published)
docker logs --tail 50 sils-vecu | grep -E 'ready|target_received|state_received|control_published|status_published'
```

---

## 6. 정지 · 청소

```bash
# 단일 vECU 및 SS_v2 어댑터 정지 (파티션은 유지)
docker rm -f sils-vecu sils-ss2-adapter sils-ss2-control sils-aw-localization 2>/dev/null

# 시나리오
docker compose -f docker/compose/docker-compose-sils-ss2.yaml down

# 파티션까지 전부 종료
docker rm -f adsw-control-42 adsw-decision-42 adsw-perception-42
```

---

## 7. 환경변수 한 장 (`vehicle_interface` + 공통)

| 변수 | 기본 | 누가 읽나 | 주의 |
|---|---|---|---|
| `SILS_BACKEND` | `inprocess` | `vehicle_interface` | `inprocess` \| `morai` \| `carla` \| `canonical` |
| `SILS_DOMAIN_ID` | `0` | `vehicle_interface`, `sils_clock_master` | `SILS_DOMAIN_ID`→`DDS_DOMAIN_ID`→`ROS_DOMAIN_ID`→`0` 순 3단계 조회 |
| `ROS_DOMAIN_ID` | `42` | ROS 2 쪽 전부 | `SILS_DOMAIN_ID` 와 같게 |
| `SILS_PERIOD_MS` | `500` | `vehicle_interface` | WallClock 제어 주기 및 Lockstep `dt_ns` 폴백 ms (`20` = 50 Hz) |
| `SILS_CLOCK_MODE` | `wall` | `vehicle_interface` | `wall` \| `lockstep` |
| `SILS_VI_CMD_TIMEOUT_MS` | `200` | `vehicle_interface` | Autoware 명령 워치독 타임아웃(ms) |
| `SILS_VI_SAFE_DECEL` | `3.0` | `vehicle_interface` | Safe-Stop / 비상 감속도 크기(m/s²) |
| `SILS_VI_STEER_LIMIT` / `_MAX_STEER_RATE` | `0.6` / `1.5` | `vehicle_interface` | 조향 한계(rad) / 레이트(rad/s) |
| `SILS_MORAI_LONGL_CMD_TYPE` / `_STEER_MODE` | `3` / 라디안 | `MoraiBackend` | `1`:페달, `2`:속도(km/h), `3`:가속도(m/s²) |
| `SILS_CARLA_ROLE_NAME` / `_MAX_STEER_DEG` | `ego_vehicle` / `40.107` | `CarlaBackend` | CARLA 에이전트 role / 최대 조향각 |
| `SILS_RUN_ID` | `local` | `vehicle_interface` | 트레이스 상관키 |
| `AUTOWARE_MAP_DIR` | — | 파티션 오버레이 | `~` 말고 `$HOME` 사용 |

---

## 8. 자주 나는 실패 → 원인

| 증상 | 원인 |
|---|---|
| `output/x86_64/.../vehicle_interface missing` | `./build.sh --release --build-sils` 미실행 (`docker/build_local.sh --sils-vecu-only` 전제) |
| vECU 가 명령을 무시하고 Safe-Stop(`-3.0`) 지속 | Autoware 토픽 미수신(도메인 불일치) 또는 `engage=false` / `timeout > 200ms` |
| `could not select device driver "nvidia"` | Autoware 파티션이 GPU 요구 |
| 브리지/vECU 동시 기동 시 `Publisher count: 2` | `concealer` 또는 `simple_planning_simulator` 와 status 발행 충돌 |
| **파티션 3종이 흔적 없이 사라짐** | `run_partitions.sh` 중복 + EXIT 트랩 (§0 참조, `run_partitions_detached.sh` 사용) |
| `ros2` 조회가 전부 빈 출력 | `ros2cli` 데몬 오류 (`--no-daemon` 사용) |

---

*관련: [`sils-configuration-map.md`](sils-configuration-map.md) ·
[`sils-vehicle-interface-autoware.md`](sils-vehicle-interface-autoware.md) ·
[`sils-integration-topology.md`](sils-integration-topology.md) ·
[`evidence/`](evidence/)*
