# SiLS 문서 읽는 순서 (인덱스)

> SiLS 문서가 많아 **읽는 순서**를 잡기 위한 인덱스.
> `.md` = 본문(정확), `.html` = 시각 요약(다이어그램). **빠른 파악은 html, 정확한 내용은 md.**
>
> 모든 SiLS 문서는 **`docs/sils/`** 에 모여 있다 — 아래 파일명은 이 디렉터리 기준이다.

---

## 0. 한눈에 — 무엇을 읽나

| 문서 | 성격 | 한 줄 |
|---|---|---|
| `sils-configuration-map.md` | **★ 실행 직전 필독** | **구성 지도** — 잔존 SS_v2 브리지 3종(`adapters/ss2`) + **`vehicle_interface` 내장 `IPlantBackend` 4종(`inprocess`/`morai`/`carla`/`canonical`)** + 구성 4종(C0/C1/C2/C3) + ON/OFF 매트릭스 + 조용히 실패하는 함정 목록 |
| `sils-docker-runbook.md` | **★ 실행(복붙)** | **도커 런북** — **`oss-mmf-sils-vecu` 단독 이미지(`vehicle_interface` 단일 바이너리, `--sils-vecu-only`)** · MMF 코어/확장 분리 · 백엔드별(`C0`/`C1`/`C2`/`C3`) `docker run` 명령 · `vehicle_interface` 실제 env 한 장 표 |
| `sils-vecu-dev-environment.html` | 시각·오리엔테이션 | 전체 생태계 큰 그림 (제일 먼저 보기 좋음 — 단일 `vehicle_interface` vECU · 백엔드 4종 · 단독 패키징 반영) |
| `sils-virtual-ecu-architecture-v3` (.md/.html) | **개념·기준** | 충실도 L0~L4, 포트 5개, 경계, §16.1/§20 단일 vECU 진화 이력 |
| `sils-understanding` (.md/.html) | 현행·레퍼런스 | 실제 동작(DDS·tick·trace·conformance·단독 vECU 컨테이너) 전체 훑기(밀도 높음) |
| `sils-extension-model.md` | ADR·경계 | 확장 경계 ADR (P1~P5 SDK 및 단일 `vehicle_interface` 통합·빌드/패키징 분리 반영) |
| `sils-vecu-development-guide` (.md/.html) | **실무** | 내 `IPlantBackend` 작성 → `./build.sh --release --build-sils` 단일 바이너리 빌드 → `--sils-vecu-only` 단독 도커 배포 · 112 checks 회귀 검증 |
| `sils-trace-schema.md` | 계약 | vECU 가 내는 trace = 공개 conformance 경계(v1), 레거시 픽스처 `-DSILS_BUILD_LEGACY_TOOLS=ON` 안내 포함 |
| `sils-clock-master` (.md/.html) | 심화 | lockstep 시간 권위 — TickGrant/TickComplete barrier (`-DSILS_BUILD_LEGACY_TOOLS=ON` 포함) |
| `sils-fmu-plant` (.md/.html) | 심화 | FMU(in-process) 폐루프 결합 |
| `sils-target-parity.md` | 심화 | L4 ARM64 타깃 동등성 |
| `sils-morai-autoware-topology.html` | 시각 | MORAI/CARLA/InProcess/SS_v2 ↔ Autoware ↔ 단일 `vehicle_interface` vECU 데이터 흐름 |
| `sils-morai-simulator-integration-review` (.md/.html) | 연동 검토 | MORAI 연동 authority·센서 갭·시간 동기화 검토 (`MoraiBackend` 내장 완료 현행화 포함) |
| `sils-morai-plant-adapter-design` (.md/.html) | **설계→구현 완료** | 초기 버스 결합(Option 2) 검토 → 현 **`vehicle_interface` 내장 `MoraiBackend`**(`rt/ctrl_cmd`·`rt/lamps`·`rt/Ego_topic`) 구현 사양 |
| `sils-agent-automation` (.md/.html) | 제안·운영 | LLM 에이전트로 검증 자동화 — 판정은 kit, 에이전트는 앞뒤(트리아지·리포트) |
| `sils-tool-confidence.md` | 신뢰 근거 | 판정 도구 자체의 근거 자료집(dossier) — ISO 26262 qualification 아님 |
| `sils-simulator-loops` (.md/.html) | **운영 구조** | **두 검증 루프 + 직접 백엔드**(`InProcess`/`MORAI`/`CARLA` 내장 · `SS_v2` `adapters/ss2` 연동) — 삭제된 `aw_*_bridge` 정리 및 §7.1·§7.2 시간 전진 분석 |
| `sils-tieriv-evaluator-review.md` | **외부 자료 검토** | TIER IV E2E 구성(**AWSIM + SS_v2**) 비교 및 시계/에포크 앵커 분석 |
| `sils-morai-vendor-questions.md` | **발송용** | MORAI 벤더 확인 요청 — Q1(시간/Sync Mode)~Q5(배포). **§7 한 장 표** |
| `sils-autoware-partition-vendor-requests.md` | **발송용** | Autoware 파티션 이미지 요청 (`/localization/initialize` 서비스 서버). `aw_vehicle_status_bridge`는 `vehicle_interface` 내장 통합 완료 |
| `sils-vecu-arbitration.md` | **설계·현행 코어** | 초기 다중 vECU 단조 아비트레이션 실측(30 checks) → 현 **`VehicleInterfaceCore` 3단계 우선순위 안전 코어**(`Emergency > Safe-Stop > Control > Idle`, 상시 클램프/기어 인터록) |
| `sils-integration-topology.md` | **★ 배선 원리(정본)** | 시뮬레이터·Autoware·MMF·SiLS 연결 원리 — `vehicle_interface` FastDDS 직결 7 Sub / 7 Pub + 4종 백엔드 + 완수/잔여 과제 정리 |
| `sils-stage3-autoware-partition.md` | **실측 기록** | 2026-08 Autoware 파티션 실측 기록 (현행 `vehicle_interface` 통합 전환 안내 포함) |
| `evidence/*.md` | **원측정값** | 과거 실측 원기록(historical evidence). 원시 실측값은 불변 |
| `sils-ss2-bringup.md` | **실무·브링업** | SS_v2 (`adapters/ss2`) 이미지 빌드·실행 및 B1-3 interop 실측 |
| `sils-real-bridge-requirements` (.md/.html) | **요구→통합 완료** | 초기 BR-M/BR-A 외부 브리지 요구서 — 현재 `vehicle_interface` 내 `MoraiBackend` + `AutowareFastDdsAdapter`로 통합 완료 (`BR-C-1` Sync Mode 등 실환경 검증 항목 유지) |
| `sils-functional-verification-interop.md` | 요구 판정·표준 | `requirements.yaml` assert 엔진 + OpenSCENARIO/FMI/MF4/ReqIF 수용 범위 |
| `sils-vehicle-interface-autoware` (.md/.html) | **표준 연동 상세** | Autoware ROS 2 FastDDS 직결 7 Sub/7 Pub ↔ `VehicleInterfaceCore`(±0.6 rad, 1.5 rad/s, 200ms/-3.0 m/s², 0.1 m/s 인터록) ↔ 4종 `IPlantBackend` · 112 checks PASS |
| `sils-verifiable-digital-twin.md` | 포지셔닝 | "검증 가능한 디지털 트윈 코어" — Model/Shadow/Twin 대비 |
| `sils-implementation-brief.pptx` | **파트너 공유** | 구현 브리핑 슬라이드(26p). 정본은 각 .md — 충돌 시 .md 가 이긴다 |

**구버전 문서는 저장소에 남아 있지 않다** — v3 가 유일한 아키텍처 설계서다(과거 v2
`sils-virtual-ecu-architecture.md/.html` 와 `sils-virtual-ecu-architecture-review.md` 는 삭제됨).

---

## 1. 온보딩 순서 (처음 오는 사람)

1. **`sils-vecu-dev-environment.html`** — 큰 그림부터. 컴포넌트가 어디에 앉는지.
2. **`sils-virtual-ecu-architecture-v3.md`** — 개념·충실도·포트·경계. 정신 모델을 여기서.
   (급하면 `-v3.html` 로 다이어그램만 먼저)
3. **`sils-understanding.md`** — 실제로 어떻게 도는가(현행). 길지만 **레퍼런스**.
   특히 6장(trace→verdict) 은 검증 이해의 핵심.
4. **`sils-extension-model.md`** — 확장 경계와 이유. vECU 만들기 전에.
5. **`sils-vecu-development-guide.md`** — 내 vECU 만들기. 앞 내용을 실무로 엮음.

> 여기까지가 "SiLS 가 뭐고 어떻게 만드나"의 기본 5개. 이후는 목적별.

---

## 2. 목적별 빠른 경로

### 🔧 vECU 개발자
`architecture-v3`(개념) → **`vecu-development-guide`** → `trace-schema`(내가 낼 계약)
→ 폐루프면 `fmu-plant` → 타깃 검증이면 `target-parity`

### 🚗 MORAI/AWSIM·시뮬레이터 연동
**`configuration-map.md`**(★ 무엇을 켜고 끄나 — 여기서 시작) →
**`docker-runbook.md`**(★ 그래서 명령이 뭐냐 — 복붙) →
**`simulator-loops.md`**(두 루프 구조) → **`ss2-bringup.md`**(브링업 상세) → `architecture-v3`(개념)
→ **`morai-autoware-topology.html`**(데이터 흐름)
→ `morai-simulator-integration-review`(authority·시간·프로토콜)
→ **`morai-plant-adapter-design`**(버스 결합 Option 2, 채널맵·정규 계약)
→ `vecu-development-guide.md §7`(실제 만드는 법)

### ✅ conformance/검증
**`trace-schema.md`**(계약) → `understanding.md` 6장(trace→verdict) → **`clock-master`**(lockstep 시간 권위) → `target-parity.md`(L4)

### 🤖 검증 자동화·CI
`tool-confidence.md` §1(판정 경계) → **`agent-automation.md`**(에이전트 경계·단계별 계획)
→ `tools/sils/README.md`(도구 인덱스·`sils-ci.sh`)

### 🏛️ 아키텍트/의사결정 리뷰
`architecture-v3` → `extension-model`(ADR) → `morai-plant-adapter-design`(3안 비교)
→ `tool-confidence.md`(판정 신뢰 경계) → `verifiable-digital-twin.md`(포지셔닝)

### 🤝 파트너·외부 협의
`sils-implementation-brief.pptx`(개요) → **`real-bridge-requirements.md`**(맞춰야 할 항목)
→ `vehicle-interface-autoware.md`(Autoware 매핑) → `functional-verification-interop.md`(시나리오 자산 수용 범위)

---

## 3. 읽을 때 주의

- **plant 결합은 현재 단일 `vehicle_interface` vECU 내부 `IPlantBackend`로 통합됨**: `SILS_BACKEND`로 `inprocess`(2DOF 자체 모델)·`morai`(MORAI FastDDS 직결)·`carla`(CARLA Bridge 직결)·`canonical`(SS_v2 `adapters/ss2` 연동 `sils/ego/*`)을 전환한다. (과거 in-process `IPlant`/FMU 트랙은 `sils-fmu-plant.md`, 버스 결합 설계 배경은 `sils-morai-plant-adapter-design.md` 참고)
- **MORAI·Autoware 직결 내장 완료**: 과거 계획/검토 단계에서 외부 브리지(`MoraiContractAdapter`, `aw_control_target_bridge`, `aw_vehicle_status_bridge`, `aw_ego_state_bridge`) 및 중간 `ControlTarget.idl` 로 구상했던 부분은 **2026-11 기준 `vehicle_interface` 바이너리 내부로 통합 구현**되어 제거되었다.
- **단일 바이너리 빌드 및 Docker 분리 (2026-11-16)**: `./build.sh --release --build-sils` 기본 빌드는 `vehicle_interface` 바이너리 1개만 생성(`SILS_BUILD_LEGACY_TOOLS=OFF`, `SILS_BUILD_LEGACY_EXAMPLES=OFF`)하며, Docker 이미지 또한 MMF 코어(`oss-mmf-core`)와 분리된 단독 이미지 **`oss-mmf-sils-vecu`** (`--sils-vecu-only`)로 패키징된다.
- 버스 결합 trace 이벤트(`state_received` 등)는 **S4 에서 v1 스키마에 등록 완료**(producer `vecu`/`sim_fixture`).
  버스 결합 판정은 `analyze_vehicle`/`analyze_lockstep`/`analyze_staging`, 결함 주입은 `analyze_fault`.
- **`fidelity_evidenced` 는 누적 사다리가 아니다** — 자동 부여 레벨은 **L0·L1·L3** 뿐이고 **L2 는
  발급되지 않는다**(golden 비교는 gate 밖 스테이지). architecture-v3 §11 주의 박스 참조.
- **`.md`/`.html` 현행화 상태**: 주요 vECU/토폴로지/가이드/요구/검토 HTML(`sils-vecu-dev-environment.html`, `sils-vehicle-interface-autoware.html`, `sils-morai-autoware-topology.html`, `sils-morai-plant-adapter-design.html`, `sils-simulator-loops.html`, `sils-vecu-development-guide.html`, `sils-understanding.html`, `sils-real-bridge-requirements.html`, `sils-morai-simulator-integration-review.html`, `sils-virtual-ecu-architecture-v3.html`, `sils-clock-master.html`, `sils-fmu-plant.html`)은 `2026-11-16` 기준 정본 `.md` 및 코드 구조와 동기화되었다. 단, 일부 심화/제안 HTML이 뒤처질 경우 정본은 `.md` 이며 각 하단 스탬프 날짜를 확인한다.
- **`.pptx` 도 정본이 아니다** — 파트너 공유용 요약이며 각 슬라이드의 상태 배지
  (구현완료/스캐폴딩/실측미완/목표)를 함께 읽어야 한다.

---
*문서 추가/구조 변경 시 갱신. 마지막 정합성 점검: 2026-11-16
(단일 `vehicle_interface` vECU 통합[AutowareFastDdsAdapter 7 Sub/7 Pub · VehicleInterfaceCore · 4종 IPlantBackend · 112 checks PASS] · `SILS_BUILD_LEGACY_TOOLS=OFF` / `SILS_BUILD_LEGACY_EXAMPLES=OFF` 단일 바이너리 빌드 · `runtime-mmf-sils-vecu` 단독 도커 분리 및 MMF 이미지 분리 · 전체 `docs/sils/` 및 `README.md` 정합성 현행화 반영).*
