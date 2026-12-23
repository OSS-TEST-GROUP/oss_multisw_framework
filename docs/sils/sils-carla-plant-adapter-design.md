# SiLS — CARLA 플랜트 어댑터 연동 설계 사양서

> **상태: 구현 완료 (`service/sils/vecu/src/backends/carla_backend.hpp`)**  
> **대상:** `service/sils/vecu` 단일 vECU의 CARLA 백엔드 플러그인  
> **참조:** [sils-vehicle-interface-autoware.md](sils-vehicle-interface-autoware.md), Autoware `autoware_carla_interface` 패키지  
> **최신 개정일:** 2026-11-10  

---

## 1. 연동 개요

CARLA 시뮬레이터는 ROS 2 브리지(`carla_ros_bridge`)를 통해 에이전트와 통신합니다.
단일 vECU(`vehicle_interface_vecu`)는 `IPlantBackend` 인터페이스를 구현하는 `CarlaBackend`를 통해 FastDDS로 CARLA 제어 토픽을 발행하고 상태 토픽을 구독합니다.

```
┌────────────────────────────────────────────────────────────────────────┐
│                        vehicle_interface_vecu                          │
│                                                                        │
│   ┌────────────────────────────────────────────────────────────────┐   │
│   │                          CarlaBackend                          │   │
│   │                                                                │   │
│   │  [송신 변환: ToCarlaControl]                                   │   │
│   │    - steering: Autoware(좌+, rad) -> CARLA(우+, [-1, 1]) 부호반전 │   │
│   │    - accel: 양수 가속도 -> throttle, 음수 감속도 -> brake      │   │
│   │    - gear: Reverse 플래그 및 Park/비상 시 hand_brake 체결       │   │
│   │                                                                │   │
│   │  [수신 변환: FromCarlaStatus]                                  │   │
│   │    - orientation: 쿼터니언 -> 오일러 RPY(roll, pitch, yaw)      │   │
│   │    - velocity: 스칼라 차속 × 후진 부호(reverse ? -1 : 1) 적용  │   │
│   │    - steer: CARLA 정규화 조향 -> rad 단위 변환 및 부호 반전 (-)│   │
│   └────────────────────────────────────────────────────────────────┘   │
└───────────────────────────────────┬────────────────────────────────────┘
                                    │ FastDDS (rt/carla/<role_name>/*)
                                    ▼
                     CARLA Simulator (carla_ros_bridge)
```

---

## 2. CARLA 통신 토픽 및 메시지 정의

### 2.1 토픽 규격
- **제어 명령 발행 (vECU → CARLA)**:
  - 토픽: `rt/carla/<role_name>/vehicle_control_cmd` (기본값: `rt/carla/ego_vehicle/vehicle_control_cmd`)
  - 타입: `carla_msgs/msg/CarlaEgoVehicleControl`
- **차량 상태 수신 (CARLA → vECU)**:
  - 토픽: `rt/carla/<role_name>/vehicle_status` (기본값: `rt/carla/ego_vehicle/vehicle_status`)
  - 타입: `carla_msgs/msg/CarlaEgoVehicleStatus`

### 2.2 IDL 스키마
`src/oss_multisw_framework/idl/dds/ros2/carla_msgs/msg/`에 정의된 공식 IDL:
- `CarlaEgoVehicleControl.idl`: `throttle`, `steer`, `brake`, `hand_brake`, `reverse`, `gear`, `manual_gear_shift`
- `CarlaEgoVehicleStatus.idl`: `velocity`, `acceleration`, `orientation`, `control`

---

## 3. 좌표계 및 단위 변환 사양 (Anti-Corruption Layer)

### 3.1 조향각 부호 및 정규화 변환
- **Autoware 조향 규격**: ISO 8855 좌표계 준수, 좌회전(Left Turn)이 양(+), 단위는 라디안(rad).
- **CARLA 조향 규격**: 언리얼 엔진 좌표계 기반, 우회전(Right Turn)이 양(+), 단위는 최대 조향각 대비 정규화 값 $[-1.0, 1.0]$.
- **변환 공식**:
  $$\text{carla\_steer} = -\left( \frac{\delta_{\text{autoware}}}{\delta_{\text{max\_rad}}} \right) \times \text{steer\_ratio}$$
  $$\delta_{\text{autoware}} = -\text{carla\_steer} \times \delta_{\text{max\_rad}}$$
  (기본 최대 조향각: $\delta_{\text{max\_deg}} = 70.0^\circ$, `SILS_CARLA_MAX_STEER_DEG`로 재정의 가능)

### 3.2 속도 · 가속도 · 요레이트 상태 복원 (`FromCarlaStatus`)
CARLA의 `CarlaEgoVehicleStatus` IDL 메시지는 스칼라 차속(`float velocity`), 선형/각가속도(`geometry_msgs::Accel acceleration`), 자세 쿼터니언(`orientation`), 제어 피드백(`control`)을 제공합니다.
- `vx = msg.velocity() * (msg.control().reverse() ? -1.0 : 1.0)` (스칼라 전/후진 종방향 속도; 3축 월드 속도 토픽이 없으므로 `vy = vz = 0.0` 유지)
- `roll, pitch, yaw`: `QuaternionToRpy(msg.orientation())`으로 오일러 각도 복원
- **제약 (`[확인필요]`)**: `CarlaEgoVehicleStatus` IDL에 각속도(`Twist`) 필드가 없어 현재 `sample.yaw_rate`에는 `msg.acceleration().angular().z()`가 대입됩니다. 실 CARLA-Autoware 연동 시 별도 `Odometry`/IMU 토픽 사용 또는 차분 각속도 보완 여부를 확인해야 합니다.

### 3.3 종방향 제어 변환 (가속도 -> Throttle / Brake)
- $a > 0$: $\text{throttle} = \text{clamp}(a / a_{\text{max\_accel}}, 0.0, 1.0)$, $\text{brake} = 0.0$
- $a \le 0$: $\text{brake} = \text{clamp}(|a| / a_{\text{max\_decel}}, 0.0, 1.0)$, $\text{throttle} = 0.0$
- 기어 상태: $\text{reverse} = (\text{gear} == \text{kReverse})$, $\text{hand\_brake} = (\text{gear} == \text{kPark} \lor \text{emergency})$

---

## 4. 검증 결과

`test_plant_backends_mapping.cpp`(33 checks PASS) 및 `test_fastdds_integration.cpp`(41 checks PASS)를 통해 다음 사항이 검증되었습니다:
- 조향각 부호 반전 및 정규화 $[-1.0, 1.0]$ 변환 검증 완료.
- `FromCarlaStatus()`의 `QuaternionToRpy()`·조향 부호 복원·스칼라 속도 변환 검증 완료.
- 폐루프 FastDDS 통신을 통한 제어 송신 및 상태 수신 검증 완료.
