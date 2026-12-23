# OTA 배포 대상 아키텍처 — 차량 k3s + ArgoCD (결정됨)

> 작성일: 2026-08-08 · 개정: 2026-08-10 (**결정 반영**)
> 상태: **결정됨 — A안(차량 k3s + ArgoCD)**. 클러스터 구성·역할·책임 분리 확정 (§2.5)
> 대상 독자: OTA 아키텍처 결정권자, MMF/HMI 개발자, 인프라 담당
> 계기: ArgoCD(`cd.obigo.com`) 연동·토큰 발급까지 완료한 뒤, **"그래서 sync 하면 차량이 업데이트
>       되는가?"** 를 따라가 보니 경로가 없다는 것을 발견
> 관련: `docs/guide/argocd-account-token-guide.md`(토큰 발급·주입, §12 Application 모델),
>       `docs/guide/ota-client-autosar-integration-guide.md`(Client↔Manager 계약)

---

## 0. 요약 (TL;DR)

> ### ✅ 결정 (2026-08-10)
> - **A안 채택** — 차량 보드를 k3s 로 구성하고 ArgoCD 가 그 클러스터에 배포한다.
> - **차량 1대 = 보드 2개 = k3s 클러스터 1개** (단일 클러스터). 10-25 에 보드별 독립 클러스터(결정 B,
>   §2.6)로 바꿨다가 **2026-10-27 다시 차량당 1 개로 되돌렸다** (§2.7).
>   - **151 = server** — 설치 완료(2026-08-10, v1.28.7+k3s1)
>   - **63 = agent** (HMI 보드, 구 81 자리) — 2026-10-27 재조인. hmi-launcher 는 nodeSelector 로 63 에만 뜬다
> - **책임 분리**: `adsw_manager` 는 **docker · 비-docker(네이티브) · k3s** 서비스를 모두 관리한다.
>   `ota_manager` 는 **k3s 로 구성된 서비스만** 업데이트를 지원한다.
> - 상세: **§2.5 결정 사항**

> ### ✅ A안 경로 검증 완료 (2026-10-22)
> 결정 당시 "K3S 경로 **미검증**"(§3 비교표)이었던 항목이 실측으로 닫혔다.
> - **ArgoCD → 151 배포 확인** — `adsw` 네임스페이스의 세 Deployment 가
>   `argocd.argoproj.io/tracking-id` 를 달고 있다 (ArgoCD 자기 클러스터가 아니라 **차량 보드**에
>   배포되고 있다는 뜻).
> - **OTA Manager 가 주체인 sync 확인** — 토큰 주입(`SetOtaServerConfig`) → `SetAppUpdate` 로
>   `sync=Synced / phase=Succeeded`, **`initiatedBy = proj:partner:ota-manager`**.
>   상세: `argocd-account-token-guide.md` §13.6.
>
> ⚠️ 단 **"배포 경로가 통했다" ≠ "autoware 가 동작한다"**. 처음 배포된 perception Pod 은
> `RESTARTS 0` 으로 뜬 채 내부 rviz2 가 무한 재시작하고 `/map/vector_map` publisher 가 0 이었다
> (이미지 스크립트의 `rviz:=true` 와 부모 디렉토리를 가리킨 `map_path`).
> → **같은 날 수정·검증 완료**(`434ca75`): 맵을 인자로 고르게 바꿔 sample·KCity 모두
> `vector_map` 발행, 세 파티션 노드 사망 0. 원인과 검증표는 `deploy/k3s/README.md` §4-1·§6.

- **ArgoCD 는 Kubernetes 클러스터에만 배포한다.** Application 의 `destination.server` 가 그 대상이다.
- **차량 보드는 현재 docker 로 돈다.** `saved-service-list.yaml` 의 컨테이너 3개가 전부
  `container-type: "docker"` 이고 **`k3s` 는 0개**다.
- 따라서 **지금 상태로는 ArgoCD 에서 sync 를 눌러도 차량 보드는 아무 영향을 받지 않는다.**
  OTA Manager ↔ ArgoCD 연동(인증·토큰·sync 호출)은 정상 동작하지만, **그 sync 의 효과가 차량에
  도달할 경로가 설계되어 있지 않다.**
- 즉 **"매니페스트를 git 에 두는 작업(1단계)"을 시작하기 전에 "어디에 배포하는가" 를 먼저 결정**해야
  한다. 결정 없이 매니페스트를 만들면 방향이 틀렸을 때 전부 버려야 한다.
- adsw_manager 에는 이미 **`ContainerType::K3S` 경로가 구현되어 있다**(`kubectl apply -f`). 즉
  A안(차량 k3s)은 코드 관점에서 가장 적은 신규 구현으로 갈 수 있는 선택지다. 단 **설정에서 한 번도
  사용된 적이 없어 미검증**이다.

---

## 1. 실측 근거 (2026-08-08)

| 확인 항목 | 결과 | 확인 방법 |
|---|---|---|
| ArgoCD 배포 대상 모델 | k8s 클러스터 (`spec.destination.server`) | `service/core/ota_mgr/test/mock_data/sample-app.json` |
| 차량 컨테이너 타입 | **docker 3개 / k3s 0개** | `service/extension/ros2/adsw_manager/config/saved-service-list.yaml` |
| adsw_manager k3s 지원 | **구현 있음** — start=`kubectl apply -f <deploy-filepath>`, stop=`kubectl delete pod <name> -n <ns>`, restart=delete+apply, 상태=`kubectl get pod`, 로그=`kubectl logs` | `control/ContainerController.cpp` (`StartK3sContainer` 등) |
| repo 내 k8s 매니페스트 | **없음** (Deployment/kustomization/Chart 0건) | `find src -name '*deployment*.yaml' -o -name kustomization.yaml -o -name Chart.yaml` |
| OTA 배포 아키텍처 문서/ADR | **없음** | `docs/`, `docs/adr/` 검색 |
| ArgoCD `partner` project | 존재. role `ota-manager`(get/sync/update) 정상. **등록된 Application 0개** | `GET /api/v1/projects/partner`, `GET /api/v1/applications?projects=partner` |
| 개발 PC kubectl 컨텍스트 | `minikube`(현재), **`k3d-vehicle-01`, `k3d-vehicle-02`** | `kubectl config get-contexts` |

> `k3d-vehicle-01/02` 컨텍스트의 **의도가 확인되지 않았다.** 차량을 k3s 로 모델링하려던 흔적일 수
> 있으나(그렇다면 A안), 누가 언제 어떤 목적으로 만든 것인지 확인이 필요하다. → §4 질문 1

---

## 2. 현재 구조 (As-Is) 와 끊긴 지점

```
[ArgoCD  cd.obigo.com]  ── sync ──▶  ??? (k8s 클러스터)
        ▲                                   ✗ 차량과 연결 없음
        │ REST (인증 OK, 토큰 OK)
[OTA Manager (core, ota_mgr)]
        │ DDS
[ota_client] ── 등록/상태 ──▶ OTA Manager
        │
[adsw_manager]  ── docker run/stop ──▶  차량 컨테이너 (autoware-perception/decision/control …)
                                          ↑ 여기가 실제 업데이트 대상
```

- **검증된 부분**: OTA Manager → ArgoCD 인증(토큰), `get`/`sync`/`update` 권한, 실패 판정.
- **끊긴 부분**: ArgoCD 의 sync 결과가 **adsw_manager 가 관리하는 docker 컨테이너**에 반영되는 경로.
- 부가로, **GitOps 특성**상 sync 는 "git 의 desired 상태로 수렴" 이므로 **git 의 image tag 가 먼저
  바뀌어야** 한다(누가 바꾸는지도 미정 — §5 3단계).

---

## 2.5 결정 사항 (2026-08-10)

### 2.5.1 채택: A안 — 차량 k3s + ArgoCD

```
[ArgoCD cd.obigo.com]
   │ sync (project: partner)
   ▼
[차량 k3s 클러스터 1개]                     ← 차량 1대 = 클러스터 1개
   ├── 151 = server(master)  172.16.10.151  ← 설치 완료 2026-08-10
   └── 81  = agent           172.16.10.81   ← 조인 예정
          │
   adsw_manager 가 kubectl 경유로 k3s 서비스도 관리(ContainerType::K3S)
```

- **차량 1대 = 보드 2개 = k3s 클러스터 1개**(단일 클러스터). 노드가 2개이므로 어느 보드에 배치할지는
  **`nodeSelector`/label** 로 지정한다.
- **master 를 151 에 둔다.** (151 은 core/ext-ros2 가 있는 컴퓨트 보드)

### 2.5.2 책임 분리 (중요)

| 컴포넌트 | 관리 대상 | 비고 |
|---|---|---|
| **adsw_manager** | **docker · 비-docker(네이티브) · k3s** 서비스 **전부** | 기존 docker/native 구성은 그대로 유지. k3s 는 `ContainerType::K3S` 경로 |
| **ota_manager** | **k3s 로 구성된 서비스만** | OTA(ArgoCD sync) 대상은 k3s 워크로드로 한정. docker/native 서비스는 OTA 대상이 아니다 |

→ 따라서 **OTA 를 받아야 하는 서비스는 k3s 로 구성**해야 한다. 반대로 docker/native 로 남기는 서비스는
   adsw_manager 가 계속 관리하되 OTA 범위 밖이다. (기존 docker 구성을 전부 마이그레이션할 필요는 없다)

### 2.5.3 클러스터 구축 현황 (실측 2026-08-10)

| 보드 | 역할 | k3s | 상태 |
|---|---|---|---|
| **151** (`beyhpc`, Ubuntu 22.04, aarch64) | **server(master)** | **v1.28.7+k3s1** | 노드 `Ready`. kube-system(coredns/local-path/traefik/svclb) 정상. kubeconfig `644` |
| **81** (`p3737-0000-p3701-0005`, AGL) | **agent** (예정) | v1.28.7+k3s1 (**이미지 내장**, 현재 단독 server 로 동작) | 조인 시 기존 server 를 `k3s-uninstall.sh` 로 제거 후 agent 재설치 필요 |

**151 설치 시 검증한 것** — k3s 도입이 기존 서비스를 깨지 않음을 확인:
- ROS2 토픽 수 **설치 전 60 → 후 60** (DDS 회귀 없음)
- `oss-mmf-core` / `oss-mmf-ext-ros2` **healthy 유지**
- iptables filter 규칙 22 → 67 (k3s 추가분, DDS 영향 없음)
- 포트 충돌 없음 (6443/80/443/10250 설치 전 전부 여유)

> **151 의 k3s 는 개발 편의를 위한 수동 설치**(`get.k3s.io`)다. 재플래싱하면 사라지므로 **양산·재현성을
> 위해 보드 이미지에 포함**되어야 한다 → §2.5.4

### 2.5.4 보드 제공 업체 요청 사항 (151 이미지에 k3s 포함)

**server 와 agent 는 바이너리가 동일하다** — 역할은 실행 인자(`k3s server` / `k3s agent`)와 유닛
이름(`k3s.service` / `k3s-agent.service`)으로만 갈린다. 따라서 업체에는 **역할 구분 없이 k3s 만
포함**해 달라고 요청하면 되고, 역할은 우리가 프로비저닝 시 정한다.

| | server(master) | agent |
|---|---|---|
| 실행 | `k3s server` | `k3s agent` (+`K3S_URL`,`K3S_TOKEN` 필수) |
| 구동 | apiserver·scheduler·controller·**데이터스토어** + kubelet+containerd+CNI | kubelet+containerd+CNI **만** |
| 네트워크 | **6443 인바운드** 개방 | master:6443 **아웃바운드**만 |
| kubectl | 있음(kubeconfig 보유) | 없음 |
| 장애 영향 | 클러스터 제어 불가(기존 pod 는 계속 실행) | 그 노드 pod 만 영향 |
| 디스크 | 큼 — 81 실측 `/var/lib/rancher/k3s` **758M** | 상대적으로 작음 |

요청 항목:
1. **바이너리** `/usr/local/bin/k3s` + `kubectl`·`crictl` 심링크, **버전 `v1.28.7+k3s1` 고정**
   (81 과 동일해야 함 — 버전 스큐 방지)
2. **systemd 유닛** `k3s.service` — 81 의 `/usr/lib/systemd/system/k3s.service` 와 동일 형태.
   `ExecStartPre=-/sbin/modprobe br_netfilter`, `ExecStartPre=-/sbin/modprobe overlay` **필수**
3. **커널 요건**: `br_netfilter`, `overlay`, cgroup v2, iptables/nftables
4. **쓰기 가능 경로**: `/var/lib/rancher`, `/etc/rancher` (rootfs read-only 면 별도 파티션/오버레이.
   81 은 `/` 가 rw ext3)
5. **에어갭 대비**: 인터넷 없는 환경용 이미지 프리로드(`/var/lib/rancher/k3s/agent/images/`) 가능 여부
6. (선택) traefik/servicelb 등 기본 애드온 비활성 옵션

> 참고: 81 은 k3s 바이너리 날짜가 **이미지 빌드일(2025-12-11)과 동일** → 이미 이미지에 내장 배포되고
> 있다. 151 도 같은 방식이면 된다.

### 2.6 개정 (2026-10-25) — HMI 보드는 독립 클러스터로 (결정 B) — ⛔ §2.7 로 대체

**계기**: hmi_launcher(차량 HMI 의 첫 화면)를 OTA 대상으로 삼기로 했다. 정한 책임 분리상
**OTA Client 는 앱 등록·업데이트 모니터링만, 실제 업데이트(sync)는 OTA Manager 가** 하고,
**OTA Manager 는 k3s 서비스만** 업데이트한다 → hmi_launcher 는 k3s 워크로드여야 한다.

**문제 (실측)**: 63 을 151 클러스터에 agent 로 붙인 상태에서 63 → 151:6443 만 막고 k3s-agent 를
재시작하자 60 초가 지나도 `activating` 에서 `failed to get CA certs` 만 반복했다. **HMI 보드의 k3s 가
151 없이는 기동하지 못한다** — hmi_launcher 를 그 위에 두면 151 이 늦게 뜨거나 죽을 때 **차량 화면이
검게 남는다.** 단일 클러스터 결정(§2.5) 당시엔 HMI 첫 화면이 k3s 에 올라간다는 전제가 없었다.

**결정**: 보드마다 독립 k3s server. ArgoCD 는 차량당 클러스터 2 개를 등록한다.

| | 단일 클러스터 (§2.5) | **보드별 독립 클러스터 (채택)** |
|---|---|---|
| 151 이 없을 때 HMI | 검은 화면 (실측) | 정상 — 63 이 자기 클러스터로 기동 |
| OTA Manager → sync | ✓ | ✓ — Application 의 대상만 다르다(Manager 코드 변경 없음) |
| 장애 격리 | Compute·HMI 가 묶임 | 분리 |
| ArgoCD | 클러스터 1 개 | 차량당 2 개 (63:6443 등록 — admin) |

**흐름**: agl_ota_client 가 앱 `hmi-launcher` 등록·모니터링 → 릴리스 = `deploy/k3s/hmi-launcher`
의 digest 갱신 커밋 → OTA Monitor → OtaManager → ArgoCD sync → 63 의 k3s 가 Recreate.

**2026-10-25 실측 결과**
- 63 단일 노드 server 기동, `deploy/k3s/hmi-launcher` 를 적용해 **k3s 위의 런처가 화면을 그림**
  (UI·ROS 연결 정상). 레지스트리는 익명 pull 로 충분(인증 설정 불필요).
- ✅ **런처 교체 시 검은 화면 — 해결(안 A, 2026-10-25).** 컴포지터가 띄운 `agl-shell-grpc-server` 가
  `agl_shell` 을 대리(doas)로 잡아, grpc 서버가 살아 있는 동안 런처가 내려갔다 다시 뜨면 새 런처가
  `agl_shell extension already in use` 로 거부됐다(3 회 재현) — OTA 의 Pod 교체가 이 경우다.
  → 런처 컨테이너의 **시작 래퍼**(`deploy/k3s/hmi-launcher/scripts/launcher-start.sh`, 매 기동마다)가
  하위 컨테이너를 정리하고, 뜬 지 30 초가 지난 컴포지터를 재시작한 뒤 원래 ENTRYPOINT 로 넘긴다.
  막 뜬 컴포지터(부팅)는 건드리지 않는다. **preStop** 은 런처가 내려갈 때 하위 컨테이너(rviz2 등)를 먼저 내린다.
  근본 수정은 AGL 컴포지터 grpc 프록시 쪽이다(업체 요청).
- ⚠️ **AGL 컴포지터 결함: 셸(런처)이 rviz2 같은 클라이언트를 남긴 채 사라지면 SIGSEGV** (2 회 재현, core 있음).
  그래서 순서가 중요하다 — preStop 이 런처가 살아 있는 동안 하위 컨테이너를 먼저 내린다. 런처가
  크래시하면 preStop 이 돌지 않아 컴포지터가 죽는데, 시작 래퍼가 `failed` 를 보고 바로 살린다.
  실측(63): OTA 식 교체 — rviz2 1 초 만에 정지, 크래시 없음, 화면 공백 약 4 초 /
  크래시(flutter-auto SIGKILL) — 컴포지터 SIGSEGV 후 자동 복구, 공백 약 5 초.
- AGL 보드의 k3s 워크로드는 k3s 내장 containerd 가 돌린다(이미지 저장소도 docker 와 따로) — 그래도 `k3s-killall.sh` 는 모든
  containerd-shim 을 `kill -9` 해 docker 컨테이너(런처·ext-agl)까지 죽인다. **HMI 보드에서 쓰지 말 것.**
- 63 의 ext-agl(2026-08-25 빌드)에는 agl_adsw_manager 의 `observe_only`(2026-09-07 추가)가 없다 —
  설정에 넣어도 무시하고 docker 런처를 되살렸다. 그래서 hmi_launcher 항목을 목록에서 뺐다.
- ✅ **agl_ota_client 등록 앱 = `hmi-launcher`** (2026-10-26). 151 OtaManager 레지스트리
  (`otam_client_apps.json`)에 `agl_ota_client → [hmi-launcher]` 반영 확인. 이전 값 `adsw_monitor` 는
  ArgoCD Application 이 없는(=sync 할 대상이 없는) 자리표시였으므로 대체했다.
  repo 기본값(`service/extension/agl/ota_client/config/ota_client_config.json`)도 바꿨지만 63 의
  ext-agl 이미지는 옛 빌드라, 이미지 갱신 전까지는 보드 compose override 가
  `/opt/adsw/config/ota_client_config.json` 을 마운트하고 `OTA_CLIENT_CONFIG` 로 가리킨다
  (이미지 내장본을 가리지 않는 명시적 예외 — entrypoint 가 이 변수를 존중한다).
- ~~ArgoCD 에 63 등록~~ — §2.7 로 불필요해졌다 (63 은 151 클러스터의 agent).

### 2.7 재개정 (2026-10-27) — 차량당 클러스터 1 개로 되돌린다

**결정**: 차량 1 대 = 클러스터 1 개. 151 = server, 63 = agent. hmi-launcher 는 151 클러스터의 ns `hmi`
에 두고 nodeSelector 로 63 에만 띄운다. ArgoCD 등록·관리 대상이 차량 수와 같아진다(결정 B 는 2 배).

결정 B 를 택한 이유("151 없이는 63 의 k3s 가 못 뜬다")는 사라지지 않았다. 대신 **경우를 나눠** 막는다:

| 경우 | 결과 (실측 2026-10-27) | 대책 |
|---|---|---|
| 운행 중 151 이 죽거나 63↔151 이 끊김 | 런처 계속 동작 — 컨테이너는 k3s 내장 containerd(+shim)가 돌린다 | tolerations 로 축출 방지(아래) |
| 그 상태에서 63 의 k3s-agent 가 재시작 | **처음엔 런처가 죽었다** → KillMode 수정 후 같은 PID 로 유지, 재연결 때 kubelet 이 그대로 넘겨받음 | `KillMode=process` drop-in |
| 151 이 없는 채 **63 이 부팅** | kubelet 이 뜨지 못해 Pod 가 없다 → 화면 없음 | **미해결 — 보드의 대체 기동 필요** |

- **KillMode (새 발견)**: Yocto 이미지의 `k3s-agent.service` 는 `KillMode=control-group` 이다(server 유닛과
  get.k3s.io 유닛은 `process`). 그래서 agent 재시작이 워크로드 컨테이너까지 죽였다 — 151 이 닿지 않으면
  agent 가 다시 뜨지 못하므로 화면이 그대로 검게 남는다(63 실측: 차단 해제까지 약 25 초 검은 화면).
  `scripts/k3s-node-setup.sh` 가 이제 역할 유닛을 `KillMode=process` drop-in 으로 맞춘다. 수정 후 같은
  시험(151:6443 차단 약 3 분 + agent 재시작)에서 런처 PID 가 끝까지 같았다.
- **tolerations**: 기본값이면 노드가 끊긴 지 5 분 뒤 control plane 이 Pod 를 지우고, 재연결 순간
  kubelet 이 런처를 내린다. `deploy/k3s/hmi-launcher/deployment.yaml` 에 unreachable/not-ready 무기한
  toleration 을 넣었다(갈 수 있는 노드가 63 하나라 옮길 이득도 없다).
- **151 server 설정**: `disable-network-policy: true` 가 필요하다 — 이 설정은 server 옵션인데, agent(63)의
  AGL 커널에 kube-router 용 iptables 확장이 없다. 151 에 표준 config(traefik/servicelb/netpol 비활성)를
  적용했다(재시작 중 autoware 3 Pod 영향 없음).
- **전환 절차(63 server → agent)**: `systemctl disable --now k3s` → `/var/lib/rancher/k3s`·`/etc/rancher/node`
  를 `*.bak-server-hmi-<ts>` 로 옮김 → 10-25 agent 시절 백업을 제자리로 → `k3s-node-setup.sh --role agent`.
  151 에는 `kubectl create ns hmi` + 매니페스트 적용. 교체 중 런처가 한 번 다시 떴다.

**부팅 시 151 이 없을 때의 화면 — "k3s 우선 · docker 대체" 로 해결 (2026-10-27, 안 A).** 151 의
autoware 에도 같은 규약을 적용했다.

- **판단은 k8s API 가 아니라 호스트 파일 잠금**(`/var/lib/oss-workload`). 대체가 필요한 순간(63: server 가
  없어 kubelet 이 못 뜸)엔 API 도 없고, 151 에선 k3s server 가 죽어도 Pod 가 계속 돌아 "API 무응답" 을
  "안 돎" 으로 읽으면 autoware 가 두 벌 뜬다.
  - `<W>.claim` — Pod 가 사는 동안 쥔다 → adsw_manager 는 docker 대체를 내린다
  - `<W>.run` — 실제로 도는 쪽이 쥔다 → **커널이 Pod 와 대체의 동시 실행을 막는다**(Pod 는 대체가 내려갈 때까지 기다린다)
  - `<W>.image` / `.start.sh` / `.env` — Pod 가 남긴 마지막 OTA 버전 → 대체도 같은 이미지·스크립트·맵
  - 디스크에 둔다: 대체가 필요한 것이 바로 재부팅 직후라서
- Pod 쪽: `deploy/k3s/_components/workload-guard/guard.sh`(kustomize component). autoware 는 실행 스크립트를
  `scripts/start.sh` 로 빼 Pod 와 대체가 같은 파일을 실행한다.
- 보드 쪽: AGL adsw_manager(`k3s_workload`, board.env `OSS_WORKLOAD_MODE=k3s`) /
  ROS2 adsw_manager(`docker_fallback: true`, `config/saved-service-list.k3s.yaml`). claim 이 grace(63: 90 초,
  151: 120 초) 동안 비면 대체 기동. **lifecycle_mgr 의 복구 Start 도 grace 를 지킨다** — 첫 배포에서 부팅 7 초,
  Pod 교체 중에도 대체가 끼어들었다(실측). 운영자가 Stop 후 Start 할 때만 즉시 띄운다.

| 실측 (2026-10-27) | 결과 |
|---|---|
| 63 정상 부팅(151 있음) | k3s 런처 부팅 +32 s, 대체 0 회 |
| 63 OTA 식 Pod 교체 | 대체 0 회 |
| **151 k3s server 정지 + 63 재부팅** | 대체 런처 부팅 +132 s(ext-agl +38 s + grace 90 s), 마지막 OTA 이미지, ROS 연결 정상 |
| 그 상태에서 151 k3s 기동 | 25 초 뒤 대체 정지 → k3s 런처(컴포지터 재시작 포함) |
| 151 autoware-control 0 으로 축소 | 123 초 뒤 docker 대체(동기화한 이미지·KCity) → 1 로 복구 시 3 초 만에 Pod 가 넘겨받음, 동시 실행 0 |
| 151 k3s server 정지 동안 | autoware Pod 계속 동작(claim 유지) — 대체 안 뜸 |

- **모드 선택(같은 날 추가)**: 보드마다 `OSS_WORKLOAD_MODE=k3s|docker`. docker 모드는 adsw_manager 가 서비스
  목록의 이미지로 바로 docker 로 돌리고(종전 방식), 그 보드에 배치된 Pod 는 `<W>.mode` 를 보고 기다리기만
  한다. 표와 전환 절차: `kubernetes-k3s-guide.md` §8-3.
- **grace 는 트레이드오프다.** 짧으면 151 없이 부팅할 때 화면이 빨리 뜨지만, OTA 로 새 이미지를 받는 동안
  (Recreate → pull 동안 claim 이 빈다) 대체가 끼어들 수 있다. 지금 값은 pull 을 고려해 보수적으로 잡았다.

**ArgoCD**: 63 클러스터 등록은 필요 없다. admin 이 할 일은 project `partner` destinations 에
`(https://172.16.10.151:6443, hmi)` 추가와 Application `hmi-launcher`(destination 151/hmi) 생성뿐이다.
`vehicle-01` 이 namespaces 를 제한해 등록돼 있다면 `hmi` 를 더해야 한다.

### 2.8 재개정 (2026-12-02) — pull 형(C안, argocd-agent)으로 전환

**결정**: ArgoCD 가 차량 k3s API 로 들어가는 push 형을 버리고, 차량이 hub 로 나가는 **argocd-agent
(managed 모드)** 로 바꾼다. 차량이 사내망을 벗어나면 push 형은 동작하지 않는다(§4-2 의 답이 "불가").

- §3-C 의 단점 "즉시 sync 와 궁합이 나쁘다" 는 **argocd-agent 에선 해당 없다** — hub 의 sync 가 gRPC
  스트림으로 바로 전달된다(PoC 실측 1.4 s). 결과 상태도 hub 로 보고된다.
- **OTA Manager 코드·설정은 그대로**(같은 REST, 같은 hub 주소). 바뀌는 것은 hub 구성과 차량 설치뿐.
- 차량 설치는 **MMF extension 번들**(`/opt/mmf/k3s/oss-vehicle-setup.sh`)로 한다 — k3s 자체 설치도 포함.
  §2.5.4 의 "보드 이미지에 k3s 포함" 업체 요청은 필요 없어졌다.
- hub 결정(2026-12-03): **cd.obigo.com 에 hybrid** — 기존 Argo CD(v3.6.3 으로 업그레이드) 옆에 principal.
  `skip-reconcile`(Argo CD v3.4+) + 라벨 `argocd-agent=true` 로 차량 앱과 기존 앱을 가른다.
  실 앱 4 개를 옮기고 push 형 등록·스크립트는 삭제했다.

절차·검증·남은 일: **`ota-pull-argocd-agent.md`**.

---

## 3. 선택지 (검토 기록 — A안 채택으로 종결)

> 아래는 결정 과정의 근거 기록이다. **A안이 채택**되었으므로 B/C 는 참고용.

### A. 차량 보드를 k3s 로 전환 — ArgoCD 가 각 차량 클러스터에 배포

```
[ArgoCD] ──sync──▶ [차량 k3s 클러스터] ──▶ Pod(=앱 컨테이너)
                          ▲
                    adsw_manager 는 ContainerType::K3S 로 kubectl 경유 관리
```

- **구조**: 차량마다 k3s(또는 k3d) 클러스터. ArgoCD 에 각 차량 클러스터를 destination 으로 등록.
  앱 = k8s 매니페스트(Deployment/Pod).
- **필요 작업**: ① 보드에 k3s 설치·운영 ② 앱별 매니페스트 작성(git) ③ `saved-service-list.yaml` 을
  `container-type: "k3s"` + `deploy-filepath` 로 전환 ④ ArgoCD 에 차량 클러스터 등록 ⑤ K3S 경로 검증
  (현재 미검증)
- **장점**: **adsw_manager 코드 재사용**(K3S 경로 이미 구현). ArgoCD 의 sync/rollback/health 를
  그대로 활용. 앱 단위 = Application 단위로 깔끔히 매핑.
- **단점**: 보드에 k8s 런타임 상주(리소스·복잡도). 기존 docker 구성 마이그레이션. 차량이 늘면
  **차량 수 = 클러스터 수** 로 ArgoCD 등록 관리 비용. 차량이 네트워크에서 ArgoCD 에 **도달 가능**해야
  함(또는 pull 형 agent 필요 — C안).

### B. 차량은 docker 유지 — ArgoCD 는 중앙(백오피스) 배포용, 차량 OTA 는 별도 경로

```
[ArgoCD] ──sync──▶ [중앙 k8s]        (차량과 무관)
[OTA Manager] ──▶ 차량 업데이트는 별도 메커니즘(이미지 pull 등)
```

- **구조**: ArgoCD 는 중앙 서비스 배포/관제용. 차량 컨테이너 갱신은 **별도 설계**(예: OTA Manager 가
  이미지 태그를 받아 adsw_manager 에 재기동 지시, registry 에서 pull).
- **필요 작업**: **차량 OTA 메커니즘을 새로 설계·구현**(가장 큼). ArgoCD 연동의 역할을 "관제/버전
  소스" 로 재정의.
- **장점**: 차량 런타임 변경 없음(docker 유지, 리소스 부담 최소). 차량이 k8s 를 몰라도 됨.
- **단점**: **OTA 의 핵심 기능을 자체 구현**해야 함(배포·롤백·헬스·재시도). ArgoCD 를 쓰는 이점이
  크게 줄어든다. 현재 `RunOtaUpdate`(=sync 호출)의 의미가 차량 업데이트가 아니게 되어 **계약 재정의**
  필요.

### C. 차량 = k3s 이지만 ArgoCD 가 차량에 직접 붙지 않음 (pull 형)

```
[ArgoCD/중앙 git] ◀──pull── [차량 내 agent (argocd-agent / 자체 puller)]
                                     └──▶ 차량 k3s
```

- **구조**: 차량이 **바깥에서 접근 불가**한 전제(NAT/이동체)에 맞춰, 차량 쪽이 주기적으로 당겨온다.
- **필요 작업**: pull 형 컴포넌트 도입·운영, 차량-중앙 인증 설계.
- **장점**: 차량이 인바운드 접근을 열지 않아도 됨(현실적인 차량 네트워크 조건). 차량 확장에 유리.
- **단점**: 구성요소 추가. **ArgoCD 의 즉시 sync 트리거(=OTA Manager 의 `RunOtaUpdate`)와 궁합이
  나쁘다** — 트리거해도 차량이 다음 pull 주기에 반응. OTA Manager 계약(즉시 실행·결과 보고)과 어긋남.

### 비교 요약

| 기준 | A (차량 k3s, push) | B (docker 유지, 별도 OTA) | C (차량 k3s, pull) |
|---|---|---|---|
| 신규 구현량 | 작음(코드 재사용) | **큼**(OTA 자체 구현) | 중간 |
| 차량 런타임 부담 | k8s 상주 | 없음 | k8s 상주 + agent |
| ArgoCD 활용도 | **높음** | 낮음 | 중간 |
| `RunOtaUpdate`(즉시 sync) 정합 | **좋음** | 계약 재정의 필요 | 나쁨(주기 지연) |
| 차량 네트워크 조건 | ArgoCD→차량 도달 필요 | 무관 | **차량→중앙만 필요** |
| 검증 상태 | K3S 경로 **미검증** | 미설계 | 미설계 |

---

## 4. 남은 확인 사항 (결정 후에도 답이 필요한 항목)

> 1·2·3 은 결정으로 해소됐다(§2.5). **4·5 는 여전히 미정이며 진행 전 확정 필요.**

1. **`k3d-vehicle-01` / `k3d-vehicle-02` 컨텍스트의 의도** — 차량을 k3s 로 모델링하려던 것인가?
   누가/언제/무슨 목적으로 만들었는가? (A안 채택의 강한 근거가 됨)
2. **차량 네트워크 조건** — 중앙(ArgoCD)에서 차량 보드로 **인바운드 접근이 가능**한가? 불가하면
   A안은 성립하지 않고 C안이 강제된다.
3. **차량에 k8s 런타임 상주가 허용되는가** — Orin 보드 리소스·안정성·양산 정책 관점.
4. **OTA 의 대상 범위** — autoware 3종 같은 **워크로드 컨테이너만**인가, MMF core/ext 자체와
   hmi_launcher 도 포함인가? (포함이면 "자기를 업데이트하는" 순서 문제까지 설계 필요)
5. **이미지 태그를 git 에 반영하는 주체** — CI 인가, ArgoCD Image Updater 인가, 수동인가?
   (어느 안을 택하든 필요. 미정이면 sync 를 눌러도 아무 것도 바뀌지 않는다)

---

## 5. 진행 순서 (A안 확정 — 이 순서로 진행한다)

1. **매니페스트를 git 에 배치**
   - 앱별로 디렉토리 분리(예: `deploy/<app>/`) — Application 의 `source.path` 가 될 경로
   - 최소 구성: `Deployment`(또는 `Pod`) + 필요 시 `Service`/`ConfigMap`
   - `image:` 는 **불변 태그**(스냅샷 태그)로 고정 — `:latest` 는 GitOps 에서 desired 상태가 흐려진다
2. **ArgoCD Application 등록** (project=`partner`)
   - `name` = **ota_client 가 등록하는 `app_names` 와 정확히 동일**(불일치 시 `404`)
   - `source` = 위 repo/path, `destination` = 해당 차량 클러스터/네임스페이스
3. **이미지 태그 갱신 주체 확정** (§4-5)
   - CI 가 빌드 후 매니페스트의 태그를 커밋 / 또는 ArgoCD Image Updater 도입
4. **차량 측 정합**
   - `saved-service-list.yaml` → `container-type: "k3s"`, `deploy-filepath` 지정
   - adsw_manager K3S 경로 실검증(start/stop/restart/상태/로그)
5. **OTA Manager 연동 검증**
   - 토큰 주입(런처 Settings) → `GetOtaUpdateState` 조회 → `RunOtaUpdate` → 실제 Pod 갱신 확인
   - 참고: 토큰·권한·주입은 `argocd-account-token-guide.md` 로 이미 완료 상태

---

## 6. 지금 시점의 사실 정리 (오해 방지)

- ✅ **완료**: ArgoCD 서버 확인, project/role/토큰 발급·검증, OTA Manager 의 REST 연동(TLS·타임아웃·
  401 재인증·실패 판정), 토큰 런타임 주입(런처/ota_monitor Settings, 0600 영속화),
  **배포 대상 아키텍처 결정(§2.5)**, **151 k3s server 설치 + DDS 무회귀 검증**
- ❌ **미완**: 81 agent 조인, 매니페스트, ArgoCD Application 등록, ArgoCD 에 차량 클러스터 등록,
  이미지 태그 갱신 파이프라인(§4-5), adsw_manager K3S 경로 실검증, 151 이미지에 k3s 포함(업체, §2.5.4)
- ⚠️ **주의**: `partner` project 에 Application 이 0개이므로, 현재 토큰으로 `sync` 를 호출할 대상 자체가
  없다. 토큰 검증은 `get`(200) 까지만 수행했다.

---

## 7. 참고

- ArgoCD Application 모델·OTA 매핑: `docs/guide/argocd-account-token-guide.md` §12
- 토큰 발급·주입: 같은 문서 §3~§7
- OTA Client 계약: `docs/guide/ota-client-autosar-integration-guide.md`
- adsw_manager 컨테이너 제어: `service/extension/ros2/adsw_manager/control/ContainerController.cpp`
- 차량 서비스/컨테이너 선언: `service/extension/ros2/adsw_manager/config/saved-service-list.yaml`
- ArgoCD 공식: [Declarative Setup](https://argo-cd.readthedocs.io/en/stable/operator-manual/declarative-setup/) ·
  [Image Updater](https://argocd-image-updater.readthedocs.io/) ·
  [Cluster 등록](https://argo-cd.readthedocs.io/en/stable/operator-manual/declarative-setup/#clusters)
