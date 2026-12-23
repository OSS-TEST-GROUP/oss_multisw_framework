# SiLS vECU Examples (`service/sils/examples`)

> **2026-11 아키텍처 정리 완료**: 과거 분산되어 있던 레거시 서브 ECU 예제(`brake-ecu`, `brake-ecu-native`, `steer-ecu`, `plainc-ecu`, `adaptive-ecu`, `classic-vecu`)와 Phase 1 VISS PoC 프로브는 모두 제거되었으며, **단일 `vehicle_interface` vECU**와 Lockstep 외부 클록 마스터(`sils_clock_master`)만 유지됩니다.

## 디렉터리 구성

| 디렉터리 | 상태 | 설명 |
|---|---|---|
| [`vehicle-interface/`](vehicle-interface/README.md) | ✅ **Active (표준 vECU)** | Autoware FastDDS 직결 7 Sub / 7 Pub + `VehicleInterfaceCore` 제어 코어 + 4종 `IPlantBackend` (`inprocess`, `morai`, `carla`, `canonical`). 단일 바이너리 `vehicle_interface` 생성 |

## 빌드 방법 (`service/sils/examples/CMakeLists.txt`)

```bash
# 기본 SiLS 빌드 — vehicle_interface 및 Lockstep용 sils_clock_master 생성
./build.sh --release --build-sils

# (선택) 테스트 스위트 포함
./build.sh --release --build-sils --build-unittest
```

산출물 바이너리 위치:
- `output/<arch>/<BuildType>/core/bin/vehicle_interface`
- `output/<arch>/<BuildType>/core/bin/sils_clock_master`

## 관련 문서

- [vECU 통합 가이드 (`docs/sils/sils-vehicle-interface-autoware.md`)](../../../docs/sils/sils-vehicle-interface-autoware.md)
- [vECU 개발자 가이드 (`docs/sils/sils-vecu-development-guide.md`)](../../../docs/sils/sils-vecu-development-guide.md)
- [Docker 빌드 및 실행 런북 (`docs/sils/sils-docker-runbook.md`)](../../../docs/sils/sils-docker-runbook.md)
