# 구성 지도 — 어떤 구성에서 어떤 어댑터·백엔드가 도는가 ★

> 작성 2026-08-12 · **2026-11-16 현행화 (단일 `vehicle_interface` vECU 및 다중 백엔드 전환 반영)**
> **배선의 원리**는 [`sils-integration-topology.md`](sils-integration-topology.md),
> 이 문서는 **"오늘 무엇을 켜고 무엇을 꺼야 하는가"** 를 다룹니다.
> **복붙 가능한 실행 명령**은 [`sils-docker-runbook.md`](sils-docker-runbook.md) §3 참조.
>
> > **★ 2026-11 단일 vECU 아키텍처 전환 요약:**
> > 과거의 **어댑터 6종 + `ControlTarget.idl` + 분산 vECU 5기** 체제는 **단일 `vehicle_interface` vECU**로 통합되었습니다.
> > - `② aw_control_target_bridge` · `③ aw_vehicle_status_bridge` · `⑥ aw_ego_state_bridge` 및 `ControlTarget.idl` 은 **영구 삭제**되고, `vehicle_interface` 내부의 `AutowareFastDdsAdapter`가 Autoware 토픽(<code>rt/*</code>)을 FastDDS로 직접 구독·발행합니다.
> > - MORAI·CARLA·InProcess 연동은 외부 어댑터 컨테이너 없이 `vehicle_interface` 내부 `IPlantBackend`(`SILS_BACKEND`)로 **구현 완료**되었습니다.
> > - `adapters/ss2/`에는 SS_v2(루프 B) 호환용 어댑터 3종(`① ss2_ego_bridge`, `④ aw_localization_bridge`, `⑤ ss2_control_bridge`)만 남아 있습니다.

---

## 0. 왜 이 문서가 필요한가 — 누가 `vehicle_interface` 좌석에 앉느냐

Autoware 는 플랜트가 누구인지 모른다. 아는 것은 `/control/command/*` 출력과 `/vehicle/status/*`, `/localization/*` 입력 두 갈래뿐이다.

```
              ┌──────────── Autoware 파티션 3종 ────────────┐
              │      Perception ─▶ Decision ─▶ Control      │
              └──┬──────────────────────────────────▲──────┘
   rt/control/   │                                  │  rt/vehicle/status/* (직접 Pub)
   command/*     ▼                                  │  /localization/*
             ╔══════════════════════════════════════════════╗
             ║        vehicle_interface 좌석 (단일 vECU)     ║
             ║   ★ AutowareFastDdsAdapter + Core + Backend  ║
             ╚══════════════════════════════════════════════╝
                            ▲             ▼
                     (EgoStatus)    (CtrlCmd / Control)
                            └── Plant (MORAI/CARLA/InProcess) ──┘
```

**좌석에 앉을 수 있는 후보는 넷이고, 서로를 배제한다:**

| 좌석 주인 | 언제 | vECU (`vehicle_interface`) Status 발행 |
|---|---|---|
| `simple_planning_simulator` (Autoware 내장) | 벤더 기본 구성 | ❌ 꺼야 한다 (라이터 둘) |
| **`concealer`** (SS_v2 가 데려온다) | 시나리오에 `isEgo` 가 있을 때 (C2) | ❌ vECU status/SS_v2 브리지 충돌 주의 |
| **단일 `vehicle_interface` vECU (`AutowareFastDdsAdapter`)** | InProcess(C0) · MORAI · CARLA(C3) | ✅ **직접 좌석 점유 (구현 완료)** |
| 실차 CAN 드라이버 | 실차 | (해당 없음) |

> **한 좌석에 둘이 앉으면 DDS 는 막지 않는다.** 같은 토픽에 라이터가 둘이 되면 Autoware 는 두 차량의 상태를 번갈아 읽는다.

---

## 1. 어댑터 및 백엔드 전수표 ★ (현행화)

과거 `adapters/ss2/src/`의 6종 브리지 중 Autoware 직접 통신분(`② aw_control_target_bridge`, `③ aw_vehicle_status_bridge`, `⑥ aw_ego_state_bridge`)은 **영구 삭제**되어 `vehicle_interface` 단일 vECU 내부로 흡수되었습니다. 현재 구성 요소는 다음과 같습니다.

### 1.1 `vehicle_interface` 단일 vECU 내장 어댑터 & 백엔드 (외부 브리지 0)
| 모듈 (`service/sils/vecu/src/`) | 방향 | 읽는 것 | 내는 것 |
|---|---|---|---|
| `AutowareFastDdsAdapter` | Autoware ↔ vECU | DDS `rt/control/command/*`, `rt/autoware/engage` (7종) | DDS `rt/vehicle/status/*` (7종) |
| `InProcessPlantBackend` (`inprocess`) | 내장 2DOF 물리 | 내부 적분 (`VehicleActuationCommand`) | `EgoStateSample` |
| `MoraiBackend` (`morai`) | MORAI ↔ vECU | DDS `rt/Ego_topic` (`EgoVehicleStatus`) | DDS `rt/ctrl_cmd` (`CtrlCmd`), `rt/lamps` (`Lamps`) |
| `CarlaBackend` (`carla`) | CARLA ↔ vECU | DDS `rt/carla/<role>/vehicle_status` | DDS `rt/carla/<role>/vehicle_control_cmd` |
| `CanonicalDdsBackend` (`canonical`) | SS_v2 정준 버스 | DDS `sils/ego/state` (`EgoState`) | DDS `sils/ego/cmd` (`VehicleControl`) |

### 1.2 잔존 `adapters/ss2/src/` (루프 B · `scenario_simulator_v2` 전용 3종)
| # | 어댑터 | 방향 | 읽는 것 | 내는 것 |
|---|---|---|---|---|
| ① | [`ss2_ego_bridge`](../../adapters/ss2/src/ss2_ego_bridge.cpp) | SS_v2 → 정준 | ROS `/entity/status` | DDS `sils/ego/state` (`EgoState`) |
| ④ | [`aw_localization_bridge`](../../adapters/ss2/src/aw_localization_bridge.cpp) | 정준 → Autoware | DDS `sils/ego/state` | ROS `/localization/kinematic_state`, `/acceleration`, `/initialpose3d` |
| ⑤ | [`ss2_control_bridge`](../../adapters/ss2/src/ss2_control_bridge.cpp) | 정준 → SS_v2 | DDS `sils/ego/cmd` (`VehicleControl`) | ROS `/control/command/control_cmd` + `gear_cmd` |
| ~~②③⑥~~ | ~~`aw_control_target` / `aw_vehicle_status` / `aw_ego_state`~~ | *(영구 삭제됨)* | — | *(단일 `vehicle_interface` vECU로 통합 완료)* |

---

## 2. 구성 넷 — 그림과 함께 (2026-11 현행화)

### C0 · 단독 검증 — `InProcessPlantBackend` (플랜트/어댑터 0 의존)

> 목적: **외부 시뮬레이터·어댑터 없이** Autoware 제어·안전 코어·상태 피드백 전 구간을 가장 빠르게 검증.
> 과거 `sils_ego_source` + `aw_control_target` + `aw_vehicle_status` 3종 브리지 조합을 대체합니다.

```
  Autoware Universe ──▶ rt/control/command/* ──▶ ┌─────────────────────────────┐
   (ROS 2 / FastDDS)                             │   vehicle_interface (vECU)  │
                    ◀── rt/vehicle/status/*  ◀── │  SILS_BACKEND=inprocess     │
                                                 │  (내장 2DOF 자전거 모델)    │
                                                 └─────────────────────────────┘
```

| 좌석 주인 | **단일 `vehicle_interface` vECU (`AutowareFastDdsAdapter`)** |
|---|---|
| 켜는 것 | `vehicle_interface` (`SILS_BACKEND=inprocess`, 기본값) + (필요 시 ④ `aw_localization_bridge`) |
| 끄는 것 | ① ⑤ · `simple_planning_simulator` |
| 검증 방법 | `bash service/sils/examples/vehicle-interface/test/run_tests.sh` (112 checks PASS) 또는 `SILS_TICKS=10 bin/vehicle_interface` |

---

### C1 · SS_v2 를 플랜트로 (`isEgo` 없음) — 좌석은 `vehicle_interface`

> 목적: **맵 좌표를 아는 SS_v2 플랜트**로 좌석 배선을 검증 (`CanonicalDdsBackend` + `adapters/ss2` 사용).
> 증거: [`evidence/autoware-return-path-2026-08-11.md` §11](evidence/autoware-return-path-2026-08-11.md)

```
   ┌── SS_v2 (isEgo 없음 → concealer 안 뜬다) ────────────────┐
   │  /entity/status ──▶ ① ss2_ego_bridge ──▶ sils/ego/state ─┼──┬──▶ ④ aw_localization ──▶ /localization/*
   └──────────────────────────────────────────────────────────┘  ▼
                                                ┌──────────────────────────────────────┐
   Autoware ──▶ rt/control/command/* ─────────▶ │ vehicle_interface (SILS_BACKEND=     │
            ◀── rt/vehicle/status/*  ◀───────── │ canonical) → sils/ego/cmd ──▶ ⑤ (X) │
                                                └──────────────────────────────────────┘
```

| 좌석 주인 | **단일 `vehicle_interface` vECU (`CanonicalDdsBackend`)** |
|---|---|
| 켜는 것 | ① (`ss2_ego_bridge`) + ④ (`aw_localization_bridge`) + `vehicle_interface` (`SILS_BACKEND=canonical`) |
| 끄는 것 | ⑤ (`isEgo` 없는 엔티티는 제어 모델이 없음) |
| 구조 참고 | `simple_sensor_simulator.cpp` 가 `req.is_ego()` 일 때만 `EgoEntitySimulation` 을 생성하므로, SS_v2 에서는 "우리 명령으로 차량 이동" 과 "concealer 없는 좌석 독점" 을 동시에 만족할 수 없음 (MORAI/CARLA 에서는 이 제약이 없음) |

---

### C2 · SS_v2 EgoEntity 주행 — **좌석을 `concealer` 가 점유**

> 목적: **Autoware 가 SS_v2 `EgoEntity` 를 실제로 주행**하고 시나리오를 판정 (루프 B).
> 증거: [`evidence/ss2-autoware-driving-2026-08-12.md`](evidence/ss2-autoware-driving-2026-08-12.md)

```
   ┌────────────── SS_v2 (isEgo 있는 시나리오) ──────────────┐
   │   EgoEntity ◀── concealer ◀── control_cmd ◀────────────┼─── ┌──────────┐
   │      │              └──▶ /vehicle/status/*, /loc ──────┼──▶ │ Autoware │
   │      ▼                                                 │    └────┬─────┘
   │  /entity/status ──▶ ① ss2_ego_bridge ──▶ sils/ego/state┼───┐     │ rt/control/command/*
   └────────────────────────────────────────────────────────┘   ▼     ▼
                                                ┌───────────────────────────────────────┐
                                                │ vehicle_interface (관측/안전 검증용)   │
                                                │ (※ concealer 와 status 충돌 시 pub 꺼둠)│
                                                └───────────────────────────────────────┘
```

| 좌석 주인 | **`concealer`** |
|---|---|
| 켜는 것 | ① (`ss2_ego_bridge`) + `localization_initialize_shim.py` + `deprecated_api.launch.xml` |
| **끄는 것** | ④ (`aw_localization_bridge`) · ⑤ (`ss2_control_bridge`) — `concealer` 와 토픽 충돌 |

---

### C3 · MORAI / CARLA 본선 (구현 완료 ✅) — `vehicle_interface` 단독 폐루프

> 목적: **제품/실 시뮬레이터 통합 구성.** 외부 브리지 프로세스 없이 `vehicle_interface` 가 직접 좌석을 점유하고 시뮬레이터와 통신합니다.

```
   ┌── MORAI Sim (또는 CARLA Sim) ──┐
   │                                │
   │  rt/Ego_topic (또는 vehicle_status) ──▶ ┌──────────────────────────────────┐
   │                                         │  vehicle_interface (단일 vECU)   │
   │  rt/ctrl_cmd, rt/lamps                  │  - AutowareFastDdsAdapter        │ ◀── rt/control/command/*  ┌──────────┐
   │  (또는 carla/vehicle_control_cmd)  ◀──  │  - VehicleInterfaceCore (ASIL B) │ ──▶ rt/vehicle/status/* ──▶ │ Autoware │
   └─────────────────────────────────────────│  - MoraiBackend / CarlaBackend   │                            └──────────┘
                                             └──────────────────────────────────┘
```

| 좌석 주인 | **단일 `vehicle_interface` vECU (`MoraiBackend` 또는 `CarlaBackend`)** |
|---|---|
| 켜는 것 | `vehicle_interface` (`SILS_BACKEND=morai` 또는 `carla`) + MORAI/CARLA Sim (+ 필요 시 `/localization/*` 공급) |
| 끄는 것 | ① ④ ⑤ (`adapters/ss2` 는 SS_v2 전용) · `simple_planning_simulator` |
| 구현 상태 | ✅ **`MoraiBackend`, `CarlaBackend` 모두 구현 및 FastDDS 폐루프 통합 테스트(112 checks PASS) 완료** |

---

## 3. 매트릭스 — 한 장으로 ★

| 구성 | `vehicle_interface` (`SILS_BACKEND`) | ① `ss2_ego` | ④ `aw_localization` | ⑤ `ss2_control` |
|---|---|---|---|---|
| **C0** 단독 물리 검증 | ✅ `inprocess` (기본) | — | (선택) | — |
| **C1** SS_v2 (`isEgo` 없음) | ✅ `canonical` | ✅ | ✅ | ⛔ 소비자 없음 |
| **C2** SS_v2 `EgoEntity` | 🟡 `canonical` (관측) | ✅ | **⛔ 끈다** (`concealer` 점유) | **⛔ 끈다** |
| **C3** **MORAI / CARLA 본선** | ✅ **`morai` / `carla`** | — | (시뮬/센서 연동 시 불필요) | — |

⛔ = **켜면 조용히 깨진다** (동일 토픽 라이터 둘). — = 해당 구성에 불필요.
*(과거 표의 ② `aw_control_target`, ③ `aw_vehicle_status`, ⑥ `aw_ego_state` 는 단일 `vehicle_interface` vECU로 통합되며 영구 삭제되었습니다.)*

---

## 4. 어느 구성을 골라야 하나

```
   무엇을 검증하려는가?
        │
        ├─ 시뮬레이터 없이 안전 코어·매핑·Autoware 직접 통신  ─▶ C0 (`SILS_BACKEND=inprocess`)
        ├─ SS_v2 맵 좌표 위 좌석 배선 리허설                 ─▶ C1 (`SILS_BACKEND=canonical`)
        ├─ SS_v2 OpenSCENARIO 차량 주행 판정                  ─▶ C2 (`isEgo` + `concealer`)
        └─ 실 MORAI / CARLA 시뮬레이터 통합 폐루프            ─▶ C3 (`SILS_BACKEND=morai` | `carla`)
```

---

## 5. 단일 vECU 아키텍처 — 과거 다중 ECU 5기에서의 통합

과거에는 `steer_ecu`, `adaptive_ecu`, `classic_vecu`, `plainc_ecu`, `brake_ecu` 와 VCU 가 분리되어 `sils/ego/cmd_*` 토픽을 여러 프로세스가 주고받았으나, **현재는 단일 프로세스 `vehicle_interface` 로 통합**되었습니다:
- 과거 분산 다중 ECU 간 피어 아비트레이션 로직(`vehicle_interface_behavior.hpp` · `test_arbitration.cpp` · `peer_requests`)과 레거시 예제(`brake_ecu`)·Phase 1 PoC 프로브 6종은 코드에서 정리·제거되었습니다. 현재 `VehicleInterfaceCore::Step()`은 `Emergency > Watchdog(200ms)/!engaged > Normal` 3단계 우선순위 및 상시 안전 제한(±0.6 rad, 1.5 rad/s, 기어 인터록)으로 단순화되어 `test_vehicle_interface_core` (38 checks)에서 검증됩니다.
- 기본 SiLS 빌드(`./build.sh --build-sils`)에서는 **`vehicle_interface`**와 Lockstep 외부 클록 마스터(**`sils_clock_master`**)만 생성됩니다. (단독 vECU 도커 이미지는 `vehicle_interface`만 패키징)

---

## 6. 조용히 실패하는 것들 ★

| # | 함정 | 증상 | 방지 |
|---|---|---|---|
| 1 | **좌석에 둘** (`vehicle_interface` 와 `concealer`/`sps` 동시 status 발행) | Autoware 가 두 차량 상태를 번갈아 읽음 | `ros2 topic info -v` 로 발행자 수 확인 |
| 2 | **도메인 불일치** | 매칭 자체가 안 되어 무반응 | `SILS_DOMAIN_ID` (`DDS_DOMAIN_ID` / `ROS_DOMAIN_ID`) 통일 |
| 3 | **백엔드 환경변수 오기** | 의도치 않게 `inprocess` 로 동작 | `SILS_BACKEND=morai\|carla\|canonical` 명시 및 ready 로그 확인 |
| 4 | **`ss2_topic` 네임스페이스** (루프 B) | `/entity/status` vs `/simulation/entity/status` 불일치 | 런처에 맞춰 `-p ss2_topic:=` 지정 |
| 5 | **`ros2 param set` 이 안 먹는 파라미터** | `check_footprint_inside_lanes` 캐시 | 목표를 10~30 m 앞으로 |
| 6 | **파티션 3종은 ROS 그래프 하나** | 개별 이미지에 패키지 부재 오판 | `ros2 topic info -v` 로 전체 그래프 확인 |

---

## 7. 구현 완료 이력 및 남은 외부 과제

| 항목 | 현재 상태 |
|---|---|
| **Autoware FastDDS 직접 통신 (`②③` 대체)** | ✅ **구현 완료** (`AutowareFastDdsAdapter` 7종 Sub / 7종 Pub) |
| **비계 어댑터 `⑥ aw_ego_state_bridge` 철거** | ✅ **철거 완료** (`ControlTarget.idl` 및 레거시 브리지 함께 제거) |
| **MORAI · CARLA · InProcess 백엔드** | ✅ **구현 완료** (`MoraiBackend`, `CarlaBackend`, `InProcessPlantBackend`, 112 checks PASS) |
| **단일 바이너리 & 단독 컨테이너 분리** | ✅ **구현 완료** (`runtime-mmf-sils-vecu`, `vehicle_interface` 단독 패키징) |
| `/localization/initialize` 서비스 서버 (벤더 이미지) | ⏸ 벤더 요청 유효 ([문서](sils-autoware-partition-vendor-requests.md)), `localization_initialize_shim.py` 로 우회 가능 |
| 안전 제어 불변식(워치독·비상·기어·직접페달 차단) 검증 | `test_vehicle_interface_core` 38 checks PASS (conformance 게이트 확장은 향후 과제) |

---

*관련: [`sils-docker-runbook.md`](sils-docker-runbook.md) · [`sils-integration-topology.md`](sils-integration-topology.md) · [`sils-vehicle-interface-autoware.md`](sils-vehicle-interface-autoware.md) · [`sils-vecu-arbitration.md`](sils-vecu-arbitration.md) · [`sils-simulator-loops.md`](sils-simulator-loops.md)*
