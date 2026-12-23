# SiLS — Vehicle Interface (VCU) ↔ Autoware 연동 사양서

> **상태: 구현 완료 (단일 vECU FastDDS 직접 통신 및 다중 플랜트 백엔드 통합)**  
> **대상:** `service/sils/vecu` 및 `service/sils/examples/vehicle-interface` (`vehicle_interface` 단일 바이너리)  
> **관련 문서:** [sils-morai-plant-adapter-design.md](sils-morai-plant-adapter-design.md), [sils-carla-plant-adapter-design.md](sils-carla-plant-adapter-design.md), [sils-integration-topology.md](sils-integration-topology.md)  
> **최신 개정일:** 2026-11-16  

---

## 1. 아키텍처 개요 및 전환 배경

기존 설계(초기안)에서는 Autoware와 SiLS 간에 별도의 외부 ROS 2 브리지(`rclcpp` 기반 프로세스) 및 중간 IDL(`ControlTarget.idl`)을 두었으나, 이는 다중 프로세스 관리 오버헤드, 프로세스 간 컨텍스트 스위칭 지연, 외부 ROS 2 설치 의존성 문제를 유발했습니다.

이에 따라 **Autoware의 `vehicle_interface`를 구현하는 단일 vECU(`vehicle_interface_vecu`, 실행 바이너리 `vehicle_interface`)**로 전면 개편되었습니다:
1. **외부 브리지 제거 및 FastDDS 직접 통신**:
   - `autoware_fastdds_port.hpp`에서 Autoware Universe의 실제 ROS 2 제어 토픽(`rt/control/command/*`, `rt/autoware/engage`) 7종을 FastDDS로 직접 구독.
   - 차량 상태 리포트 토픽(`rt/vehicle/status/*`) 7종을 FastDDS로 직접 발행.
2. **백엔드 추상화 (`IPlantBackend`)**:
   - 내장 2자유도 운동학 모델(`InProcessPlantBackend`), MORAI 시뮬레이터(`MoraiBackend`), CARLA 시뮬레이터(`CarlaBackend`), SiLS 정준 버스(`CanonicalDdsBackend`)를 런타임(`SILS_BACKEND`)에 동적으로 선택 가능.
3. **ISO 26262 차량 안전 제어 코어 (`VehicleInterfaceCore`)**:
   - 워치독 타임아웃 및 비상정지(Emergency) Safe-Stop 감속 제어: 기본 `safe_decel_mps2 = 3.0 m/s²` (`-3.0 m/s²`), 가속도 한계 `[-5.0, +3.0] m/s²` 클램프, 워치독 기본 타임아웃 200ms (`SILS_VI_CMD_TIMEOUT_MS`).
   - 조향 급변 차단: 조향각 클램프(±0.6 rad, `SILS_VI_STEER_LIMIT`) 및 Rate Limiter (최대 1.5 rad/s, `SILS_VI_MAX_STEER_RATE`).
   - 기어 오변속 인터록: 주행 중(속도 > 0.1 m/s) D ↔ R/P 변속 요청 차단.
   - 3단계 우선순위 아비트레이션: 비상정지(`Emergency`) > 세이프스톱(`Watchdog 200ms` / `!engaged`) > 자율주행(`Control`).
4. **단일 바이너리 빌드 및 독립 컨테이너 패키징**:
   - 기본 `--build-sils` 빌드에서 레거시 PoC 프로브·예제(`SILS_BUILD_LEGACY_TOOLS=OFF`, `SILS_BUILD_LEGACY_EXAMPLES=OFF`)를 제외하고 `vehicle_interface` 단 1개 바이너리만 생성.
   - `docker/Dockerfile.rel`의 `runtime-mmf-sils-vecu` 스테이지를 통해 MMF Core/Ext와 분리된 전용 vECU 이미지(`oss-mmf-sils-vecu`)로 패키징.

---

## 2. Autoware 인터페이스 사양

### 2.1 vECU가 직접 구독 (Autoware → vECU)
| FastDDS 토픽명 | ROS 2 메시지 타입 | 용도 및 핵심 필드 |
|---|---|---|
| `rt/control/command/control_cmd` | `autoware_control_msgs/msg/Control` | 종방향 목표 가속도(`acceleration`), 속도(`velocity`), 횡방향 조향각(`steering_tire_angle`), 조향속도(`steering_tire_rotation_rate`) |
| `rt/control/command/gear_cmd` | `autoware_vehicle_msgs/msg/GearCommand` | 목표 기어(`command`: NONE, NEUTRAL, DRIVE, REVERSE, PARK) |
| `rt/control/command/turn_indicators_cmd` | `autoware_vehicle_msgs/msg/TurnIndicatorsCommand` | 방향지시등 제어 명령 (NO_COMMAND, DISABLE, ENABLE_LEFT, ENABLE_RIGHT) |
| `rt/control/command/hazard_lights_cmd` | `autoware_vehicle_msgs/msg/HazardLightsCommand` | 비상등 제어 명령 (NO_COMMAND, DISABLE, ENABLE) |
| `rt/control/command/emergency_cmd` | `tier4_vehicle_msgs/msg/VehicleEmergencyStamped` | 비상 제동 명령 (`emergency`) |
| `rt/control/command/actuation_cmd` | `tier4_vehicle_msgs/msg/ActuationCommandStamped` | (직접 액추에이터 제어 모드) accel/brake pedal, steer_cmd |
| `rt/autoware/engage` | `autoware_vehicle_msgs/msg/Engage` | 자율주행 모드 인게이지 상태 (`engage`) |

### 2.2 vECU가 직접 발행 (vECU → Autoware)
| FastDDS 토픽명 | ROS 2 메시지 타입 | 용도 및 핵심 필드 |
|---|---|---|
| `rt/vehicle/status/velocity_status` | `autoware_vehicle_msgs/msg/VelocityReport` | 종방향 속도(`longitudinal_velocity`), 횡방향 속도(`lateral_velocity`), 요레이트(`heading_rate`) |
| `rt/vehicle/status/steering_status` | `autoware_vehicle_msgs/msg/SteeringReport` | 실제 조향각(`steering_tire_angle`) |
| `rt/vehicle/status/gear_status` | `autoware_vehicle_msgs/msg/GearReport` | 현재 체결 기어(`report`) |
| `rt/vehicle/status/control_mode` | `autoware_vehicle_msgs/msg/ControlModeReport` | 제어 모드 상태 (`mode`: AUTONOMOUS, MANUAL, DISENGAGED) |
| `rt/vehicle/status/turn_indicators_status` | `autoware_vehicle_msgs/msg/TurnIndicatorsReport` | 현재 방향지시등 상태 (`report`) |
| `rt/vehicle/status/hazard_lights_status` | `autoware_vehicle_msgs/msg/HazardLightsReport` | 현재 비상등 상태 (`report`) |
| `rt/vehicle/status/actuation_status` | `tier4_vehicle_msgs/msg/ActuationStatusStamped` | 액추에이터 상태 (accel_status, brake_status, steer_status) |

---

## 3. 백엔드 플러그인 (`IPlantBackend`) 지원

vECU 프로세스 내부에서 환경변수 `SILS_BACKEND` 값에 따라 플랜트 연동 모드가 결정됩니다.

```
                  ┌───────────────────────────────┐
                  │    vehicle_interface_vecu     │
                  │                               │
                  │   ┌───────────────────────┐   │
                  │   │     IPlantBackend     │   │
                  │   └───────────┬───────────┘   │
                  └───────────────┼───────────────┘
          ┌───────────────┬───────┴───────┬───────────────┐
          ▼               ▼               ▼               ▼
┌──────────────────┐ ┌─────────┐   ┌─────────────┐ ┌─────────────┐
│ InProcessBackend │ │  Morai  │   │    Carla    │ │  Canonical  │
│ (2자유도 물리모델)│ │ Backend │   │   Backend   │ │ DDS Backend │
└──────────────────┘ └────┬────┘   └──────┬──────┘ └──────┬──────┘
                          │               │               │
                          ▼ FastDDS       ▼ FastDDS       ▼ FastDDS
                       MORAI Sim       CARLA Sim       SiLS 버스
```

1. **InProcess (`SILS_BACKEND=inprocess`, 기본값)**:
   - 외부 시뮬레이터 구동 없이 자체 2자유도 자전거 운동학(Bicycle Kinematics) 물리 모델을 실행하여 단독/CI 환경에서 즉시 검증 가능.
2. **MORAI (`SILS_BACKEND=morai`)**:
   - `morai_msgs/msg/CtrlCmd` (`longl_cmd_type=3` 가속도 모드 또는 1 페달/2 속도 모드) 및 `Lamps` 발행.
   - `morai_msgs/msg/EgoVehicleStatus` (속도, 조향각, 헤딩) 구독 및 SI 단위 변환.
3. **CARLA (`SILS_BACKEND=carla`)**:
   - `carla_msgs/msg/CarlaEgoVehicleControl` 발행 (조향 부호 반전, 페달, 리버스/핸드브레이크).
   - `carla_msgs/msg/CarlaEgoVehicleStatus` 구독 (쿼터니언→RPY, 스칼라 속도×후진 부호 및 조향 부호 반전 복원).
4. **Canonical DDS (`SILS_BACKEND=canonical`)**:
   - SiLS 레거시 정준 버스 타입(`sils/ego/state`, `sils/ego/cmd`) 연동.

---

## 4. 검증 결과

- `test_vehicle_interface_core.cpp`: 코어 안전 로직 단위 검증 (38개 항목 통과)
- `test_plant_backends_mapping.cpp`: 백엔드 매핑/단위변환 순수 검증 (33개 항목 통과)
- `test_fastdds_integration.cpp`: InProcess, MORAI, CARLA 폐루프 및 도메인/Lockstep 정리 통합 검증 (41개 항목 통과)
- **총 112개 검증 항목 100% 통과 (`service/sils/examples/vehicle-interface/test/run_tests.sh`, Failures: 0)**
