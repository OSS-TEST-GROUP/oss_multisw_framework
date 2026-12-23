# SiLS vECU 개발 가이드 (`libsils_vecu` SDK & `vehicle_interface` 단일 vECU)

이 문서는 **SiLS 단일 vECU(`vehicle_interface`) 구조에서 백엔드(`IPlantBackend`)를 확장·연동**하거나, **`libsils_vecu` SDK로 커스텀 가상 ECU(vECU)를 개발·패키징·배포**하는 전체 흐름을 설명합니다.

- **설계/경계 근거**: [sils-extension-model.md](sils-extension-model.md) (SDK 확장 경계)
- **Autoware 연동 사양**: [sils-vehicle-interface-autoware.md](sils-vehicle-interface-autoware.md)
- **MORAI / CARLA 백엔드 사양**: [sils-morai-plant-adapter-design.md](sils-morai-plant-adapter-design.md), [sils-carla-plant-adapter-design.md](sils-carla-plant-adapter-design.md)
- **아키텍처 전체**: [sils-virtual-ecu-architecture-v3.md](sils-virtual-ecu-architecture-v3.md)
- **참조 구현**: [vehicle-interface](../../service/sils/examples/vehicle-interface/) (`vehicle_interface` 단일 vECU — `AutowareFastDdsAdapter` + `VehicleInterfaceCore` + `IPlantBackend`)

> **2026-11 아키텍처 전환 안내:** 과거 `brake-ecu`, `brake-ecu-native`, `steer-ecu`, `plainc-ecu`, `adaptive-ecu`, `classic-vecu` 등 다중 서브 ECU 예제와 Phase 1 VISS PoC 프로브는 모두 정리·제거되었으며, **단일 `vehicle_interface` vECU**와 Lockstep 외부 클록 마스터(`sils_clock_master`)만 유지됩니다.

---

## 1. 큰 그림 — 현행 단일 vECU 구조 (`vehicle_interface`)

현행 SiLS vECU는 **하나의 독립 프로세스(`vehicle_interface`)**로 동작하며, 크게 3개의 계층으로 구성됩니다.

| 계층 | 주요 컴포넌트 (`service/sils/vecu/src/`) | 역할 |
|---|---|---|
| **상위 인터페이스 (Autoware)** | `autoware_fastdds_port.hpp` (`AutowareFastDdsAdapter`)<br>`autoware_mapping.hpp` | 외부 ROS 2 브리지 없이 FastDDS로 `rt/control/command/*` · `rt/autoware/engage` 7종을 직접 구독하고 `rt/vehicle/status/*` 7종을 직접 발행 |
| **안전 제어 코어** | `vehicle_interface_core.hpp` (`VehicleInterfaceCore`) | 제어 보호·안전 코어: 200ms 워치독 Safe-Stop(`-3.0 m/s²`), 비상정지 우선(`-5.0 m/s²`), 조향각 클램프(`±0.6 rad`)·Rate Limiter(`1.5 rad/s`), 기어 인터록(`0.1 m/s`), 3단계 우선순위 아비트레이션 |
| **하위 플랜트 추상화** | `plant_backend.hpp` (`IPlantBackend`)<br>`plant_backend_factory.hpp` (`MakePlantBackend`) | `SILS_BACKEND` 환경변수로 런타임 전환:<br>• `inprocess`: `InProcessPlantBackend` (내장 2DOF 물리)<br>• `morai`: `MoraiBackend` (`rt/ctrl_cmd`, `rt/lamps`, `rt/Ego_topic`)<br>• `carla`: `CarlaBackend` (`rt/carla/<role>/...`)<br>• `canonical`: `CanonicalDdsBackend` (`sils/ego/*` 호환) |

실행 루프 진입점은 `vehicle_interface_run.hpp`의 `RunVehicleInterfaceVecu()`이며, [service/sils/examples/vehicle-interface/src/main.cc](../../service/sils/examples/vehicle-interface/src/main.cc)가 이를 호출합니다.

---

## 2. 신규 시뮬레이터 백엔드 추가 절차 (`IPlantBackend`)

새로운 시뮬레이터(또는 실차/HIL 게이트웨이)를 연동할 때는 Autoware 포트나 `VehicleInterfaceCore`를 수정할 필요 없이 **`IPlantBackend` 구현체만 추가**하면 됩니다.

### Step 1 — `IPlantBackend` 인터페이스 구현

[`service/sils/vecu/src/plant_backend.hpp`](../../service/sils/vecu/src/plant_backend.hpp)에 정의된 순수 가상 인터페이스를 구현합니다 (`backends/my_sim_backend.hpp`).

```cpp
#pragma once
#include "plant_backend.hpp"

namespace sils::backends {

class MySimBackend : public IPlantBackend {
public:
    const char* name() const override { return "mysim"; }

    bool Initialize(std::string& error) override {
        // FastDDS Participant/Writer/Reader 생성 (ApplySilsParticipantQos 필수 호출)
        return true;
    }

    bool SendActuation(const VehicleActuationCommand& cmd) override {
        // 정준 명령(cmd.acceleration, cmd.steering_tire_angle, cmd.gear 등)을
        // 시뮬레이터 규격으로 단위/좌표계 변환 후 발행
        return true;
    }

    std::vector<EgoStateSample> PollStates(int64_t dt_ns) override {
        // 시뮬레이터 상태를 수신해 정준 SI 단위 EgoStateSample 로 변환하여 반환
        return {};
    }

    void Shutdown() override {
        // 생성한 FastDDS 엔티티 정리
    }
};

} // namespace sils::backends
```

> **주의:** `Initialize()`에서 FastDDS `DomainParticipant`를 생성할 때는 반드시 `sils_participant_qos.hpp`의 `ApplySilsParticipantQos(pqos)`를 호출하여 TypeObject 전파를 비활성화해야 Autoware(Cyclone DDS)와의 상호운용 로그 오염을 막을 수 있습니다.

### Step 2 — 단위 변환 계층 분리 (Anti-Corruption Layer)

시뮬레이터 고유의 단위(deg/km/h, 좌/우회전 부호, 월드/로컬 좌표계)를 변환하는 로직은 `morai_mapping.hpp` / `carla_mapping.hpp`처럼 **DDS 의존성이 없는 순수 헤더**로 분리하여 단위 테스트가 가능하도록 작성합니다.

### Step 3 — `PlantBackendFactory` 등록

[`service/sils/vecu/src/plant_backend_factory.hpp`](../../service/sils/vecu/src/plant_backend_factory.hpp)의 `MakePlantBackend()`에 새 백엔드 분기(`SILS_BACKEND=mysim`)를 추가합니다. 신규 IDL이 필요한 경우 `idl/dds/ros2/<pkg>/msg/*.idl`을 추가하면 `sils_ros2_idl` 정적 라이브러리가 자동으로 컴파일해 링크합니다.

---

## 3. 환경 변수 계약 (`vehicle_interface` 런타임 설정)

전체 환경변수 정의는 [`config.hpp`](../../service/sils/vecu/src/config.hpp), [`vehicle_interface_run.hpp`](../../service/sils/vecu/src/vehicle_interface_run.hpp), [`autoware_fastdds_port.hpp`](../../service/sils/vecu/src/autoware_fastdds_port.hpp), [`backends/morai_backend.hpp`](../../service/sils/vecu/src/backends/morai_backend.hpp), [`backends/carla_backend.hpp`](../../service/sils/vecu/src/backends/carla_backend.hpp)에 정의되어 있습니다.

| env | 의미 | 기본값 |
|---|---|---|
| `SILS_BACKEND` | 플랜트 백엔드 선택 (`inprocess` \| `morai` \| `carla` \| `canonical`) | `inprocess` |
| `SILS_DOMAIN_ID` | 기본 DDS 도메인 (`SILS_DOMAIN_ID`→`DDS_DOMAIN_ID`→`ROS_DOMAIN_ID`→`0` 순서 3단계 조회) | `0` |
| `SILS_RUN_ID` / `SILS_VECU_INSTANCE_ID` | JSONL trace 식별자 | `local` / `vehicle_interface` |
| `SILS_PERIOD_MS` | WallClock 제어 주기 및 Lockstep `dt_ns` 폴백 (ms, `> 0`) | `500` (예: `20` = 50 Hz) |
| `SILS_CLOCK_MODE` | 클록 소스 (`wall` \| `lockstep`) | `wall` |
| `SILS_TICKS` | 최대 틱 수 (`0`이면 무한 루프) | `0` |
| `SILS_VI_STEER_LIMIT` | 조향각 최대 절댓값 한계 (rad) | `0.6` |
| `SILS_VI_MAX_STEER_RATE` | 조향각 속도 상한 (rad/s) | `1.5` |
| `SILS_VI_MIN_ACCEL` / `SILS_VI_MAX_ACCEL` | 가감속도 한계 (m/s²) | `-5.0` / `3.0` |
| `SILS_VI_SAFE_DECEL` | 워치독·미인게이지(Disengaged) 시 Safe-Stop 감속 크기 (m/s²) | `3.0` |
| `SILS_VI_EMERGENCY_DECEL` | 비상정지(Emergency) 감속 크기 (m/s²) | `5.0` |
| `SILS_VI_CMD_TIMEOUT_MS` | Autoware 명령 수신 워치독 타임아웃 (ms) | `200` |
| `SILS_MORAI_MSG_PKG` / `_LONGL_CMD_TYPE` / `_STEER_MODE` | MORAI 메시지 패키지명 / 종방향 모드(`1`:페달, `2`:속도, `3`:가속도) / 조향 모드(`normalized` 등) | `morai_msgs` / `3` / 라디안 |
| `SILS_CARLA_ROLE_NAME` / `_MAX_STEER_DEG` | CARLA 에이전트 `role_name` / 정규화 기준 최대 조향각(deg) | `ego_vehicle` / `40.107` |

---

## 4. 빌드 및 컨테이너 패키징 (단일 바이너리 & 독립 이미지)

### A. 단일 `vehicle_interface` 빌드

기본 `--build-sils` 빌드 실행 시 레거시 예제(`brake_ecu`)·PoC 프로브는 제외되었으며 **단일 `vehicle_interface` 바이너리**와 Lockstep 외부 클록 마스터(**`sils_clock_master`**)가 생성됩니다.

```bash
# 1) 프로젝트 루트에서 Release + SiLS 빌드 (Core 단계에서만 SiLS 빌드, Ext 중복 설치 방지)
./build.sh --release --build-sils

# 산출물 위치:
# output/x86_64/Release/core/bin/vehicle_interface
# output/x86_64/Release/core/bin/sils_clock_master
```

### B. 로컬 단독 스모크 실행

```bash
# 내장 2DOF 물리 모델로 10틱 실행 확인
SILS_BACKEND=inprocess SILS_TICKS=10 output/x86_64/Release/core/bin/vehicle_interface
```

### C. 독립 도커 이미지 패키징 (`oss-mmf-sils-vecu`)

`docker/Dockerfile.rel`의 `runtime-mmf-sils-vecu` 스테이지는 MMF Core/Ext 서비스와 분리하여 **`/oss/bin/vehicle_interface` 바이너리와 런타임 라이브러리만** 포함하는 경량 컨테이너를 생성합니다. ([docker/entrypoint/sils_vecu_entrypoint.sh](../../docker/entrypoint/sils_vecu_entrypoint.sh)가 PID 1로 `exec` 실행)

```bash
# 로컬 x86_64 단일 vECU 이미지 생성 (oss-mmf-sils-vecu:local)
BUILD_TYPE=Release ./docker/build_local.sh --sils-vecu-only

# 실행 예시 (MORAI 백엔드)
docker run --rm --net=host --ipc=host \
  -e SILS_BACKEND=morai \
  -e SILS_DOMAIN_ID=42 \
  -e SILS_PERIOD_MS=20 \
  oss-mmf-sils-vecu:local
```

> 멀티아치(`x86_64` + `aarch64`) 레지스트리 배포 시 `INCLUDE_SILS_VECU=1 BUILD_TYPE=Release ./docker/build_multiarch.sh`를 사용하면 `oss-mmf-sils-vecu`도 함께 빌드·푸시됩니다. (MMF Core 및 Extension 이미지는 `Dockerfile.rel`에서 `vehicle_interface`를 자동 제외하므로 서로 섞이지 않습니다.)

---

## 5. 단위 및 FastDDS 통합 테스트

```bash
bash service/sils/examples/vehicle-interface/test/run_tests.sh
```

| 테스트 타깃 | 검증 내용 | 검증 항목 수 |
|---|---|---|
| `test_vehicle_interface_core` | 워치독(200ms), 비상제동, `!engaged` 직접 페달 차단, 조향 리미터(±0.6 rad, 1.5 rad/s), 기어 인터록(0.1 m/s) | 38 checks PASS |
| `test_plant_backends_mapping` | MORAI(deg/km·h/페달/모드 1·2·3), CARLA(조향 부호 반전/쿼터니언 RPY) 순수 매핑 | 33 checks PASS |
| `test_fastdds_integration` | InProcess, Mock MORAI Sim, Mock CARLA Sim 폐루프 및 3단계 도메인·`SILS_PERIOD_MS`·Lockstep 정리 통합 검증 | 47 checks PASS |
| **합계** | | **118 checks PASS (Failures: 0)** |

---

## 6. 관련 아키텍처 및 계약 문서

* `libsils_vecu` SDK(`sils::sils_vecu` INTERFACE 타깃)는 현재 `vehicle_interface` 실행기와 `sils_clock_master`를 위한 런타임·포트·IDL(`sils_tick_idl`, `sils_vehicle_idl`, `sils_ros2_idl`)에 집중되어 있으며, 과거 Phase 1 PoC(`RunProbe`, `sils_viss_idl`, `brake_ecu`, `SILS_ENABLE_FMU`)는 코드베이스에서 완전히 정리되었습니다.

- Lockstep ClockMaster 상세: [sils-clock-master.md](sils-clock-master.md)
- 타깃(ARM64) 동등성 검증: [sils-target-parity.md](sils-target-parity.md)
- JSONL trace v1 계약: [sils-trace-schema.md](sils-trace-schema.md)

---
*최신 개정: 2026-11-25 — 단일 `vehicle_interface` vECU + `sils_clock_master` 중심 정리, 3단계 도메인 우선순위(`SILS_DOMAIN_ID`), `SILS_PERIOD_MS` 개명, 레거시 `brake_ecu`·VISS PoC·FMU 로더 제거 반영.*
