# vehicle-interface — Autoware 단일 vECU (`vehicle_interface_vecu`)

Autoware의 `vehicle_interface`를 구현하는 **단일 vECU(Virtual ECU)**입니다.
외부 ROS 2 브리지 프로세스 없이 **FastDDS**를 통해 Autoware의 실제 ROS 2 제어 명령 토픽을 직접 구독하고, 차량 상태 리포트 토픽을 직접 발행합니다.
또한 **MORAI, CARLA, 내장 물리 모델(InProcess), Canonical DDS** 등 다양한 시뮬레이터 및 플랜트 백엔드를 `IPlantBackend` 추상 인터페이스를 통해 단일 프로세스 내에서 플러그형으로 지원합니다.

- 설계 사양서: [../../../../docs/sils/sils-vehicle-interface-autoware.md](../../../../docs/sils/sils-vehicle-interface-autoware.md)
- MORAI 어댑터 설계: [../../../../docs/sils/sils-morai-plant-adapter-design.md](../../../../docs/sils/sils-morai-plant-adapter-design.md)
- CARLA 어댑터 설계: [../../../../docs/sils/sils-carla-plant-adapter-design.md](../../../../docs/sils/sils-carla-plant-adapter-design.md)

---

## 1. 아키텍처 개요

```
┌─────────────────────────────────────────────────────────────────────────────┐
│                       Autoware Universe (ROS 2 / FastDDS)                   │
│   rt/control/command/control_cmd, gear_cmd, turn_indicators_cmd, etc.       │
│   ▲                                                                         │
│   │ (Direct FastDDS Sub/Pub)                                                │
│   ▼                                                                         │
│ ┌─────────────────────────────────────────────────────────────────────────┐ │
│ │                   vehicle_interface_vecu (단일 vECU)                     │ │
│ │                                                                         │ │
│ │  [AutowareFastDdsAdapter]                                               │ │
│ │    - FastDDS CDR 직접 직렬화/역직렬화 (7종 Sub / 7종 Pub)                  │ │
│ │                                                                         │ │
│ │  [VehicleInterfaceCore]                                                 │ │
│ │    - 워치독 Safe-Stop 감속 제어 (타임아웃 시 기본 -3.0 m/s²)             │ │
│ │    - 비상 제동 우선 처리 (Emergency -> -5.0 m/s², 범위 [-5.0, 3.0])       │ │
│ │    - 조향각 클램프 (±0.6 rad) 및 Rate Limiter (최대 1.5 rad/s)           │ │
│ │    - 주행 중 D <-> R/P 오변속 방지 기어 인터록 (|vx| > 0.1 m/s 차단)     │ │
│ │    - 가속도/페달 답력 매핑 및 3단계 우선순위 안전 아비트레이션            │ │
│ │                                                                         │ │
│ │  [IPlantBackend 추상화 계층]                                             │ │
│ │    ├── InProcessPlantBackend : 내장 2자유도 자전거 운동학 물리 모델      │ │
│ │    ├── MoraiBackend          : FastDDS 기반 MORAI 전용 메시지 연동      │ │
│ │    ├── CarlaBackend          : FastDDS 기반 CARLA 제어/상태 연동        │ │
│ │    └── CanonicalDdsBackend   : SiLS 레거시 정준 버스(EgoState/Control)  │ │
│ └─────────────────────────────────────────────────────────────────────────┘ │
│   │                                                                         │
│   ▼                                                                         │
│ [Simulator / Plant] (MORAI Sim, CARLA Sim, or InProcess Model)              │
└─────────────────────────────────────────────────────────────────────────────┘
```

---

## 2. 주요 구성 파일

| 소스 파일 | 위치 | 설명 |
|---|---|---|
| `autoware_fastdds_port.hpp` | `service/sils/vecu/src/` | Autoware ROS 2 표준 토픽 7종 직접 구독 및 상태 리포트 7종 직접 발행 FastDDS 어댑터 |
| `vehicle_interface_core.hpp` | `service/sils/vecu/src/` | 가상 차량 제어 보호 모델링(워치독, 비상제동, 조향 급변 방지, 기어 인터록) 순수 코어 엔진 |
| `autoware_mapping.hpp` | `service/sils/vecu/src/` | Autoware 정준 단위/기어/등화 매핑 및 쿼터니언 변환 유틸리티 |
| `plant_backend.hpp` | `service/sils/vecu/src/` | 백엔드 공통 추상 인터페이스 (`IPlantBackend`) 및 제어 명령 구조체 |
| `plant_backend_factory.hpp` | `service/sils/vecu/src/` | 환경변수(`SILS_BACKEND`) 기반 백엔드 생성 팩토리 |
| `backends/morai_backend.hpp` | `service/sils/vecu/src/backends/` | FastDDS 기반 MORAI 전용 통신 및 단위 변환 어댑터 |
| `backends/carla_backend.hpp` | `service/sils/vecu/src/backends/` | FastDDS 기반 CARLA 전용 통신, 조향 부호 반전 및 상태 복원 어댑터 |
| `backends/inprocess_plant_backend.hpp` | `service/sils/vecu/src/backends/` | 외부 시뮬레이터 없이 독립 구동 가능한 내장 운동학 플랜트 백엔드 |
| `backends/canonical_dds_backend.hpp` | `service/sils/vecu/src/backends/` | SiLS 정준 버스 호환 플랜트 백엔드 |
| `vehicle_interface_run.hpp` | `service/sils/vecu/src/` | vECU 주기 제어(Wall/Lockstep) 및 틱 루프 통합 실행기 |
| `main.cc` | `service/sils/examples/vehicle-interface/src/` | `vehicle_interface` 실행 진입점 |

---

## 3. 환경 변수 설정 (Configuration)

| 환경 변수 | 설명 | 기본값 |
|---|---|---|
| `SILS_BACKEND` | 플랜트 백엔드 선택 (`inprocess`, `morai`, `carla`, `canonical`) | `inprocess` |
| `SILS_DOMAIN_ID` | FastDDS 도메인 ID (`DDS_DOMAIN_ID` → `ROS_DOMAIN_ID` → `0` 순 3단계 폴백) | `0` |
| `SILS_CLOCK_MODE` | 클록 모드 (`wall`: 벽시계 자유주행, `lockstep`: `sils_clock_master` 동기) | `wall` |
| `SILS_PERIOD_MS` | WallClock 제어 주기 및 Lockstep `dt_ns` 폴백 (밀리초, `> 0`) | `500` (단독 20Hz 실행 시 `50` 권장) |
| `SILS_VI_CMD_TIMEOUT_MS` | Autoware 명령 수신 워치독 타임아웃 (밀리초) | `200` |
| `SILS_VI_STEER_LIMIT` | 조향각 클램프 상한/하한 (`±steer_limit`, rad) | `0.6` |
| `SILS_VI_MAX_STEER_RATE` | 조향 각속도 레이트 리미터 최대값 (rad/s) | `1.5` |
| `SILS_VI_MIN_ACCEL` | 가감속 허용 하한 (m/s²) | `-5.0` |
| `SILS_VI_MAX_ACCEL` | 가감속 허용 상한 (m/s²) | `3.0` |
| `SILS_VI_SAFE_DECEL` | 워치독 타임아웃 및 미인게이지(Disengaged) Safe-Stop 감속 크기 (`-safe_decel`, m/s²) | `3.0` |
| `SILS_VI_EMERGENCY_DECEL` | 비상정지(Emergency) 감속 크기 (`-emergency_decel`, m/s²) | `5.0` |
| `SILS_TICKS` | 최대 실행 틱 수 (`0` 인 경우 무한 반복) | `0` |
| `SILS_MORAI_MSG_PKG` | MORAI ROS 2 메시지 패키지 식별자 (`morai_msgs` 등) | `morai_msgs` |
| `SILS_MORAI_LONGL_CMD_TYPE` | MORAI 종방향 제어 모드 (`1`: 페달, `2`: 속도 km/h, `3`: 가속도) | `3` |
| `SILS_MORAI_STEER_MODE` | MORAI 조향 정규화 모드 (`rad` 또는 `norm`, `norm` 일 때 `SILS_MORAI_MAX_STEER_DEG` 적용) | `rad` |
| `SILS_CARLA_ROLE_NAME` | CARLA 에이전트 `role_name` | `ego_vehicle` |

---

## 4. 빌드, 테스트 및 Docker 패키징

### 4.1 빌드 (레포 루트 기준 권장)
```bash
# 1) SILS 활성화 빌드 (기본적으로 vehicle_interface 단일 바이너리만 생성)
./build.sh --release --build-sils

# 2) (선택) 통합/회귀 테스트 바이너리 포함 빌드
./build.sh --release --build-sils --build-unittest

# 결과 바이너리 위치:
# output/x86_64/Release/core/bin/vehicle_interface
# output/x86_64/Release/core/bin/sils_clock_master (Lockstep 외부 클록 마스터)
```

### 4.2 단독 Docker 이미지 생성 및 실행
```bash
# 빌드 산출물(vehicle_interface)만 담아 단독 vECU 이미지 생성
BUILD_TYPE=Release ./docker/build_local.sh --sils-vecu-only

# 실행 예 (InProcess 20Hz)
docker run --rm --net=host \
  -e SILS_BACKEND=inprocess \
  -e SILS_DOMAIN_ID=0 \
  -e SILS_PERIOD_MS=50 \
  oss-mmf-sils-vecu:local
```

### 4.3 단위 및 통합 테스트 실행
```bash
# 전체 단위 검증 및 FastDDS 폐루프 통합 검증 실행
bash src/oss_multisw_framework/service/sils/examples/vehicle-interface/test/run_tests.sh
```
- `test_vehicle_interface_core`: 워치독, 비상제동, 기어인터록, 조향제한, `!engaged` 직접 페달 차단 검증 (38개 항목)
- `test_plant_backends_mapping`: MORAI/CARLA 단위 및 조향·기어 매핑 순수 검증 (33개 항목)
- `test_fastdds_integration`: InProcess, MORAI, CARLA 폐루프 및 3단계 도메인 우선순위·`SILS_PERIOD_MS`·Lockstep 해제 통합 검증 (47개 항목)
- **총 118개 검증 항목 100% 통과 보장**

### 4.4 단독 실행 (스모크 테스트)
```bash
# 내장 2자유도 플랜트로 10틱 단독 실행
SILS_BACKEND=inprocess SILS_TICKS=10 output/x86_64/Release/core/bin/vehicle_interface
```
