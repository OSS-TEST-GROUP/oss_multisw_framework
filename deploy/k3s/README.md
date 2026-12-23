# 차량 k3s 배포 매니페스트 (ArgoCD GitOps source)

> 📘 **k3s/k8s 자체**(설치·노드 역할·레지스트리·에어갭·운영 명령·트러블슈팅)는
> **[`docs/guide/kubernetes-k3s-guide.md`](../../docs/guide/kubernetes-k3s-guide.md)** 에 모아
> 두었다. 이 문서는 **이 디렉토리의 매니페스트**(앱별 구성과 등재 현황)만 다룬다.

> 작성일: 2026-08-10 · 개정: 2026-10-15 (control/perception 추가 + X11 사실 정정)
> 역할: **ArgoCD Application 의 `source.path` 가 되는 디렉토리들**. OTA 대상 서비스를
>       k3s 워크로드로 선언한다.
> 결정 근거: `docs/guide/ota-deployment-target-architecture.md` §2.5 (A안 — 차량 k3s + ArgoCD)
> 토큰·repo 연결: `docs/guide/argocd-account-token-guide.md` (§7 주입, §13 private repo)

---

## 1. 전체 구성 — 무엇이 어디에 있나

OTA 가 동작하려면 **세 곳**이 맞물려야 한다. 각각 사는 곳이 다르다.

```
 ┌───────────────────────────────────────────────────────────────────────┐
 │ [ArgoCD]  cd.obigo.com                                                │
 │                                                                       │
 │   project: partner                                                    │
 │     ├ sourceRepos  : git@github.com:obigo-gov/oss_multisw_framework   │ ← 허용 repo
 │     ├ destinations : vehicle-01 / adsw                                │ ← 허용 배포처
 │     └ role ota-manager : applications get/sync/update  ← OTA Manager 토큰│
 │                                                                       │
 │   Application "autoware-decision"      ← ArgoCD 안에만 존재(repo 아님) │
 │     repoURL + path + destination 을 가리키는 "배포 지시서"             │
 └───────────────┬───────────────────────────────────────────────────────┘
                 │ ① deploy key(읽기 전용)로 clone
                 ▼
 ┌───────────────────────────────────────────────────────────────────────┐
 │ [git repo]  obigo-gov/oss_multisw_framework  (private, develop)       │
 │                                                                       │
 │   deploy/k3s/<app>/          ← Application 1개당 디렉토리 1개          │
 │     ├ namespace.yaml                                                  │
 │     ├ deployment.yaml        ← image:tag 가 desired 상태              │
 │     └ kustomization.yaml     ← 태그는 여기 images[].newTag 한 곳에서   │
 └───────────────┬───────────────────────────────────────────────────────┘
                 │ ② sync — "클러스터를 git 상태로 맞춰라"
                 ▼
 ┌───────────────────────────────────────────────────────────────────────┐
 │ [k3s vehicle-01]  차량 클러스터 (151 master + 81 agent)                │
 │                                                                       │
 │   namespace adsw                                                      │
 │     └ Deployment/Pod (nodeSelector 로 어느 보드인지 지정)              │
 │                                                                       │
 │   adsw_manager 가 ContainerType::K3S 로 kubectl 경유 관리              │
 └───────────────────────────────────────────────────────────────────────┘

        ▲ OTA Manager 는 ①②를 직접 하지 않는다 —
          ArgoCD REST 로 **sync 를 트리거**하고 상태를 조회할 뿐이다.
```

### 1-1. ⚠️ 매니페스트와 Application 은 다른 것이다

가장 헷갈리는 지점이라 먼저 못 박는다.

| | **매니페스트** | **Application** |
|---|---|---|
| 무엇 | `Deployment`/`Namespace` 등 **배포될 k8s 리소스** | ArgoCD CRD — **"어느 repo의 어느 path를 어디에 맞춰라"** 는 지시서 |
| 사는 곳 | **git repo 안** (여기 `deploy/k3s/`) | **ArgoCD 안** (UI/API 로 생성) |
| 이 디렉토리에 | ✅ 있다 | ❌ **없다 — 정상이다** |

Application 은 repo 를 *가리키는* 포인터라, 그 포인터 자신이 repo 안에 있을 필요가 없다.
(앱이 늘어나면 Application 정의도 git 에 두는 **App-of-Apps** 패턴을 검토한다 — 그때는
`deploy/k3s/apps/<앱>.yaml` 을 추가하는 것만으로 앱이 늘어나 admin 개입이 최초 1회로 끝난다.)

---

## 2. 구조 규약

```
deploy/k3s/
  <app-name>/                 ← ArgoCD Application 1개당 디렉토리 1개
    kustomization.yaml        ← images: 로 태그를 한 곳에서 관리
    deployment.yaml
```

> ⚠️ **`namespace.yaml` 을 두지 않는다.** `Namespace` 는 cluster-scoped 라 AppProject 의
> `clusterResourceWhitelist`(기본 비어 있음 = 전면 금지)에 걸려 **sync 전체가 실패**한다.
> 실측(2026-10-15): `"resource :Namespace is not permitted in project partner"` →
> `phase=Failed, "one or more synchronization tasks are not valid"`.
> 대상 namespace 는 **Application 의 `syncOptions: CreateNamespace=true`** 가 만든다
> (UI 의 **AUTO-CREATE NAMESPACE** 체크박스). 자세한 경위는
> `docs/guide/argocd-account-token-guide.md` §13.5.

**디렉토리 이름 = ArgoCD Application 이름 = ota_client 의 `app_names`** — 세 개가 반드시 같아야
한다. 하나라도 다르면 OTA Manager 의 호출이 `404` 로 실패한다 (`/api/v1/applications/{name}`).

| 항목 | 규약 |
|---|---|
| Application 이름 | 디렉토리명과 동일 (`autoware-decision`) |
| project | `partner` (토큰 RBAC 범위가 `partner/*`) |
| namespace | `adsw` — **project `destinations` 와 일치해야 생성이 허용된다** |
| 노드 배치 | `nodeSelector: kubernetes.io/hostname: <노드>` **필수** — 2노드라 미지정 시 엉뚱한 보드로 간다 |
| 이미지 태그 | **불변 태그 또는 `@sha256:`** — 파이프라인이 `kustomization.yaml` 의 `images[].newTag` 만 갱신 |

### ⚠️ 반드시 자기 환경 값으로 바꿀 항목

매니페스트에는 Obigo 내부 환경 값이 들어 있다. 새 보드·새 차량에 적용하기 전에 아래 필드를 확인하고 교체한다.
매니페스트 파일 자체를 직접 수정하고, 변경 후 `kubectl kustomize <앱 디렉토리>` 로 렌더 결과를 확인한다.

| 필드 | 위치 (파일) | 현재 값 (Obigo 내부) | 교체 방법 |
|---|---|---|---|
| `nodeSelector: kubernetes.io/hostname` | `deploy/k3s/<앱>/deployment.yaml` | `beyhpc` (server 노드 호스트명) | `kubectl get nodes --show-labels` 로 자기 노드 호스트명 확인 후 교체 |
| `hostPath.path` (맵 경로) | `deploy/k3s/autoware-*/deployment.yaml` | `/home/beyhpc/autoware_map` | 보드에 실제로 맵이 있는 경로로 교체 |
| `sourceRepos` / `repoURL` | AppProject·Application (ArgoCD 에서 직접 생성) | `git@github.com:obigo-gov/oss_multisw_framework.git` | 자기 조직의 저장소 URL |
| `destinations.name` | AppProject (ArgoCD 에서 직접 생성) | `vehicle-01` | argocd-agent 등록 시 사용한 차량 이름 |

---

## 3. docker → k3s 변환 대응표

기존 `service/extension/ros2/adsw_manager/config/saved-service-list.yaml` 의 docker 인자를
k8s 필드로 옮긴 규칙. 새 앱을 추가할 때 이 표를 따른다.

| docker (`extra_args`) | k8s (Pod spec) | 이유 |
|---|---|---|
| `--network host` | `hostNetwork: true` + `dnsPolicy: ClusterFirstWithHostNet` | **DDS 는 호스트 네트워크여야 한다.** flannel 오버레이를 타면 멀티캐스트 디스커버리가 끊긴다 |
| `--pid=host` | `hostPID: true` | `launch_ros_<PID>` 노드명을 유일하게 만들어 autoware `duplicated_node_checker` 중복 경고 제거 |
| `-e KEY=V` | `env: [{name,value}]` | — |
| `-v /dev/shm:/dev/shm` | `hostPath` volume | Fast-DDS 공유메모리 — 호스트와 같은 세그먼트를 봐야 한다 |
| `-v <map>:/autoware_map` | `hostPath` volume (`readOnly`) | **보드별 경로가 다르다**(§5 주의) |
| `--privileged` 수준 동작 | `securityContext.privileged: true` | host network/PID + 공유메모리 조합에 필요 |
| `command_args` | **`args:`** (❌ `command:` 아님) | **k8s `command` 는 이미지 ENTRYPOINT 를 덮어쓴다.** 이 이미지의 ENTRYPOINT(`/ros_entrypoint.sh`)가 ROS 환경을 source 하므로 덮어쓰면 `ros2: command not found` 로 CrashLoopBackOff (실측 2026-10-20). docker 는 이미지명 뒤 인자를 **CMD** 로 넘기므로 k8s 에선 `args` 가 맞다 |
| **X11 인자** (`DISPLAY`, `QT_X11_NO_MITSHM`, `/tmp/.X11-unix`) | **옮기지 않는다** | §4 참조 |

`replicas: 1` + `strategy: Recreate` 를 기본으로 한다 — 롤링 중 두 인스턴스가 동시에 뜨면
같은 `ROS_DOMAIN_ID` 에서 ROS 노드 이름이 충돌한다.

---

## 4. X11 에 대한 사실 정정 (2026-10-15 실측)

초판에는 "perception·control 은 DISPLAY 의존이라 k3s 전환을 미룬다"고 적었는데 **틀렸다.**
실측으로 바로잡는다.

| 파티션 | docker 의 X11 인자 | 사실 |
|---|---|---|
| `autoware-perception` | `DISPLAY=:1`, `QT_X11_NO_MITSHM`, `LIBGL_ALWAYS_SOFTWARE`, `/tmp/.X11-unix` | **유일하게 있다** |
| `autoware-decision` | 없음 | headless |
| **`autoware-control`** | **없음** | **headless** — 초판 기술이 오류였다 |

그리고 **perception 의 `DISPLAY=:1` 은 151 에서 가리킬 대상이 없다**:

```
151 실측 — X 서버 프로세스 0개(Xorg/Xvfb), /tmp/.X11-unix 비어 있음
```

`saved-service-list.yaml` 주석이 `# 인지(perception) — 시뮬레이터 + rviz(:1)` 인 것으로 보아
파티션 안에서 자체 rviz 를 `:1` 에 띄우려던 설정이나, **그 X 서버가 151 에 없다** — 다른 보드
기준의 잔재로 보인다.

> **우리 `rviz2-agl` 패널은 X 서버를 쓰지 않는다.** 패널로 띄우는 `rviz2-agl` 컨테이너는
> entrypoint 가 표시 경로를 런타임에 고른다 — **보드에서는 호스트 `agl-compositor` 의 Wayland
> 소켓 + cage**(키오스크)이고, X11 은 agl-compositor 가 없는 **x86 개발 PC 폴백**일 뿐이다.
> 즉 우리 시각화는 파티션 밖에서 Wayland 로 처리되므로, 파티션 매니페스트에 X11 을 옮길 이유가 없다.

### 4-1. ⚠️ 위 결론의 정정 — **파티션 *안*의 rviz2 는 별개다** (2026-10-22 실측)

§4 는 "X11 인자를 빼면 된다"로 끝났는데 **그것만으로는 부족하다.** 패널의 `rviz2-agl` 과
**파티션 이미지 안에서 launch 가 띄우는 rviz2** 는 다른 프로세스이고, 후자는 X 를 요구한다.

```bash
# 이미지 안의 기동 스크립트 — rviz 가 하드코딩돼 있다
$ docker run --rm --entrypoint cat \
    ghcr.io/oss-test-group/autoware-partition:adsw-perception \
    /autoware/start_script/adsw-perception.sh
args_perception+=("rviz:=true")          # ← 여기
ros2 launch obigo_launch sample_adsw_perception_run.launch.xml ${args_perception[@]}
```

그 결과 X11 인자를 모두 뺀 k3s Pod 에서도 rviz2 가 **무한 재시작**한다:

```
[rviz2-5] qt.qpa.xcb: could not connect to display
[rviz2-5] This application failed to start because no Qt platform plugin could be initialized.
[ERROR] [rviz2-5]: process has died ... exit code -6
```

Pod 는 `RESTARTS 0` 으로 멀쩡해 보인다 — 죽는 것은 **컨테이너가 아니라 그 안의 자식 노드**라
k8s 의 재시작 카운터에 잡히지 않는다. 겉보기 정상에 속지 말 것.

**이미지가 우리 것이 아니므로**(`ghcr.io/oss-test-group`) 스크립트를 고칠 수 없다. 따라서
`args` 로 **launch 를 직접 호출**하며 `rviz:=false` 를 넘기는 것이 유일한 경로다. 컨테이너
entrypoint 가 `/opt/ros/$ROS_DISTRO/setup.bash` 와 `/opt/autoware/setup.bash` 를 모두 source 한 뒤
`exec "$@"` 하므로 `obigo_launch` 패키지는 정상적으로 찾아진다(실측 2026-10-22).

**적용 범위는 perception 하나뿐이다** — `adsw-decision.sh` / `adsw-control.sh` 를 확인한 결과
`rviz` 인자가 아예 없다(원래 헤드리스).

**결론(개정)**: X11 인자 제거는 *필요조건일 뿐 충분조건이 아니다.* perception 은 X11 트리오를
빼는 것에 더해 **`rviz:=false` 로 launch 를 직접 호출**해야 한다. `LIBGL_ALWAYS_SOFTWARE=1` 은
방어적으로 남긴다(GL 을 쓰는 코드가 있어도 소프트웨어 렌더로 떨어진다).

---

## 5. 이미지는 누가 가져오나 — ArgoCD 가 아니라 containerd

가장 오해하기 쉬운 지점이다. **ArgoCD 는 도커 이미지를 동기화하지 않는다.**

```
[ArgoCD]  git 의 k8s 매니페스트만 적용      ← 이미지 바이트는 건드리지 않는다
    │       (Deployment 의 image: 줄은 "텍스트"일 뿐)
    ▼
[k3s / containerd]  그 Deployment 를 보고 이미지를 pull
    │
    ▼
[레지스트리]  ghcr.io/oss-test-group/autoware-partition:adsw-decision
```

| 주체 | 하는 일 |
|---|---|
| **ArgoCD** | 클러스터 리소스를 **git 상태로 수렴**. 레지스트리에 접속하지 않는다 |
| **k3s(containerd)** | Pod 을 띄울 때 **노드가 직접 레지스트리에서 pull** |

**레지스트리가 두 곳**이라는 점도 기억한다:

| 대상 | 레지스트리 |
|---|---|
| autoware 파티션 | **`ghcr.io`** (외부, OSS-TEST-GROUP) |
| MMF core/ext/launcher | **`registry.obigo.com`** (사내 Harbor) |

### 5-1. ⚠️ 가변 태그 + `IfNotPresent` = 업데이트가 안 일어난다

~~현재 매니페스트는 가변 태그(`adsw-decision`)에 `imagePullPolicy: IfNotPresent` 다.~~
→ **2026-10-25 에 digest 고정으로 해결했다** (아래 "해결" 참고). 가변 태그 + `IfNotPresent` 조합에서는:

| 상황 | 결과 |
|---|---|
| 레지스트리에 새 `adsw-decision` 이 올라감 | **아무 일도 없음** — git 이 그대로라 ArgoCD 는 `Synced` |
| sync 를 눌러도 | Deployment 가 동일 → Pod 재생성 없음 |
| Pod 을 강제로 지워도 | `IfNotPresent` + 캐시 → **옛 이미지로 다시 뜸** |

→ **새 버전을 배포하려면 git 의 태그가 먼저 바뀌어야 한다.**

```yaml
# kustomization.yaml — 여기 한 곳만 갱신하면 된다
images:
  - name: ghcr.io/oss-test-group/autoware-partition
    newTag: adsw-decision-20261020-abc1234   # 불변 태그로
```

갱신 주체(CI / ArgoCD Image Updater / 수동)를 정하는 것이 OTA 의 마지막 퍼즐이다
(`docs/guide/ota-deployment-target-architecture.md` §4-5).

#### 해결 — digest 고정 (2026-10-25)

autoware 이미지는 외부(`oss-test-group`)가 만들고 **버전 태그가 없다**(`adsw-<역할>` 은 역할 이름).
그래서 불변 태그 대신 kustomize 의 `digest:` 로 고정했다 — 만드는 쪽의 협조 없이 바로 된다.

```yaml
images:
  - name: ghcr.io/oss-test-group/autoware-partition
    newTag: adsw-perception        # 출처 표시(사람용)
    digest: sha256:bee12b6c…       # 실제로 쓰이는 것 → 렌더링: …:adsw-perception@sha256:bee12b6c…
```

**OTA 업데이트 = digest 를 바꿔 커밋하는 것.** git 이 바뀌므로 ArgoCD 가 diff 를 보고, 처음 보는
digest 라 `IfNotPresent` 여도 containerd 가 받아 온다. git 이력이 곧 배포 이력이라 롤백도 된다.

```bash
# 새 digest 확인 → kustomization.yaml 의 digest 갱신 → 커밋·push → OTA(sync)
docker buildx imagetools inspect ghcr.io/oss-test-group/autoware-partition:adsw-perception | awk '/^Digest:/{print $2}'
```

> 우리가 만드는 MMF/HMI 이미지는 `build_multiarch.sh` 가 이미 **불변 스냅샷 태그**
> (`develop-YYYYMMDD-<sha>`)를 함께 push 하므로, 그쪽을 k3s 로 올릴 때는 `newTag` 에 그 태그를
> 쓰면 된다. `:latest` 는 docker 경로(보드가 직접 pull)용으로 기존 규칙대로 두고, **k3s 매니페스트는
> `:latest` 를 가리키지 않는다.**

### 5-2. k3s 레지스트리 설정 — `registries.yaml`

사설 레지스트리 인증·미러·자체서명 인증서는 **`/etc/rancher/k3s/registries.yaml`** 하나로 설정한다.
k3s 가 이 파일을 읽어 containerd 설정을 **자동 생성**하므로, `config.toml` 을 직접 고치면
**k3s 재시작 때 덮어써진다.**

```yaml
# ① 사설 레지스트리 인증 + ③ 자체서명 인증서 — configs: 블록은 하나로 합친다 (두 개면 무효 YAML)
configs:
  "registry.obigo.com":
    auth:
      username: ossuser
      password: <비밀번호 또는 로봇 계정 토큰>
  "registry.local:5000":
    tls:
      ca_file: /etc/rancher/k3s/ca.crt

# ② 미러 — 매니페스트는 ghcr.io 그대로 두고 사내에서 받게 한다(차량 외부망 제한 시)
mirrors:
  "ghcr.io":
    endpoint:
      - "https://registry.obigo.com/v2/ghcr-proxy"
```

```bash
sudo chmod 600 /etc/rancher/k3s/registries.yaml   # 자격증명 포함 시 필수
sudo systemctl restart k3s                        # agent 노드면 k3s-agent
sudo grep -A5 registry /var/lib/rancher/k3s/agent/etc/containerd/config.toml   # 반영 확인
```

**151 현재 상태(실측 2026-10-20)**: `registries.yaml` **없음** = 모든 레지스트리에 직접 접속.
그래서 공개 레지스트리(`ghcr.io`)만 받을 수 있고, 사내 Harbor 에서 받으려면 ① 설정이 필요하다.

### 5-3. 에어갭(외부망 없음) — 이미지 프리로드

```bash
# (a) 부팅 때마다 자동 적재 — 재부팅·재플래싱 후에도 유지된다
sudo mkdir -p /var/lib/rancher/k3s/agent/images
docker save <이미지> | sudo tee /var/lib/rancher/k3s/agent/images/<이름>.tar > /dev/null
sudo systemctl restart k3s

# (b) 즉시 적재 — 재시작 불필요, 다만 일회성
docker save <이미지> | sudo k3s ctr images import -
```

> ⚠️ **k3s 는 docker 가 아니라 containerd 를 쓴다.** 보드의 `docker images` 에 이미지가 있어도
> k3s 는 못 본다 — 위 방법으로 containerd 쪽에 넣어야 한다(실측: perception 을 (b)로 적재해
> 네트워크 pull 없이 2분 만에 기동).

### 5-4. 차량 외부망이 제한될 때 — 선택지

| 선택 | 방법 | 평가 |
|---|---|---|
| **A. 미러 설정** | §5-2 ② — 차량마다 `registries.yaml` 배포 | ⭐ **매니페스트 수정 불필요**. git 은 `ghcr.io` 로 통일하고 환경 차이를 설정으로 흡수 |
| B. 매니페스트를 사내 레지스트리로 | `image:` 를 `registry.obigo.com/...` 으로 + 이미지 사내 복제 | git 이 환경에 묶인다 |
| C. 에어갭 프리로드 | §5-3 — 업데이트마다 tar 배포 | OTA 의 의미가 약해진다 |

A 가 GitOps 와 가장 잘 맞는다.

---

## 6. 현재 등재된 앱

| 앱 | 노드 | 상태 (2026-10-22) | 비고 |
|---|---|---|---|
| `autoware-decision` | 151 (`beyhpc`) | **Application 등록 + sync 완료 · Pod Running** | 헤드리스 |
| `autoware-control` | 151 (`beyhpc`) | **Application 등록 + sync 완료 · Pod Running** | 헤드리스 |
| `autoware-perception` | 151 (`beyhpc`) | **Application 등록 + sync 완료 · Pod Running · 맵 발행 확인** | X11 인자 제외 + `rviz:=false`(§4-1) |

세 Deployment 모두 `argocd.argoproj.io/tracking-id` 를 달고 있어 **ArgoCD(cd.obigo.com)가 151
클러스터에 실제로 배포하고 있음**이 확인된다(ArgoCD 자기 클러스터가 아니다).

> ⚠️ **Pod 가 Running 이라고 동작하는 것은 아니다** — 수정 전 perception 은 `RESTARTS 0` 으로 뜬
> 채 내부 rviz2 가 무한 재시작하고 `/map/vector_map` publisher 가 0 이었다. 판정은 Pod 상태가
> 아니라 아래 지표로 한다.

#### ✅ 수정 검증 (2026-10-22, revision `434ca75`, ArgoCD sync 로 배포)

| 지표 | 수정 전 | sample-map-planning | KCity_map_251231 |
|---|---|---|---|
| `map_container` 컴포넌트 | 2·3·4 (**1 결번**) | **1·2·3·4** | 2·3·4 (pointcloud 로더 실패 — 예상대로) |
| `/map/map_projector_info` publisher | **0** | 1 (yaml) | 1 (lanelet2 에서 유도, `52SCG`) |
| `/map/vector_map` publisher / 구독자 | **0** / 9 | **1** / 17 | **1** / 17 |
| `/map/pointcloud_map` publisher | — | 1 (구독자 0) | 토픽 없음 |
| `process has died` (세 파티션 합) | rviz2 반복 | **0** | **0** |
| `Succeeded to load lanelet2_map. Map is published.` | 없음 | ✅ | ✅ |

맵 전환은 `kubectl set env ... AUTOWARE_MAP_SET=KCity_map_251231` (세 파티션) 로 확인했고,
그 상태에서 ArgoCD 가 세 앱 모두 **`OutOfSync`** 로 보고했다. sync 하자 git 값
(`sample-map-planning`)으로 돌아왔다 — §6-1 에 적은 "OTA sync 가 맵 선택을 되돌린다"의 실측이다.

**아직 안 만든 것**
- MMF `core`/`ext-ros2`, `hmi_launcher` — OTA 범위 포함 여부 미정
  (`ota-deployment-target-architecture.md` §4-4). 자기를 업데이트하는 순서 문제가 있어 별도 설계가 필요하다.

### 배포 전 확인 (실측 2026-10-15, 151)

- ✅ `adsw` namespace 존재
- ✅ 3개 앱 모두 `kubectl apply --dry-run=server --validate=strict` 통과
- ✅ hostPath 존재: `/dev/shm`, `/home/beyhpc/autoware_map`
  (맵 데이터: `KCity_map_251231`, `sample-map-planning`, `autoware_data`)
- ⚠️ **맵 경로가 보드마다 다르다** — docker 구성은 `/home/goasp/autoware_map`(67 보드 사용자),
  151 은 `/home/beyhpc/autoware_map`. 노드를 늘리거나 보드를 교체할 때 반드시 맞춘다
  (경로가 없으면 Pod 가 `ContainerCreating` 에서 멈춘다).

- ✅ **`autoware-decision` 은 ArgoCD sync E2E 통과**(2026-10-15) — `sync=Synced`,
  `phase=Succeeded`, `revision=7bb7e49`, 클러스터에 `Deployment`+`Pod` 생성(`beyhpc` 배치).
- ✅ **control/perception 도 Application 등록·sync 완료**(2026-10-22). 기존 docker 로 도는
  `autoware-*` 와 **동시에 띄우면 같은 `ROS_DOMAIN_ID`(42)에서 ROS 노드가 중복**되므로,
  docker 쪽 인스턴스는 계속 정지 상태로 둔다.

### 6-1. 맵 — 마운트는 부모, 선택은 인자 (2026-10-22 실측)

**마운트는 부모 디렉토리(`/home/beyhpc/autoware_map`) 하나로 둔다.** 맵은 실행할 때 바꾸는
대상이라(sample ↔ KCity 등) 맵 세트를 마운트에 박으면 바꿀 때마다 볼륨을 고쳐야 한다. 대신
런치 인자로 고른다:

```
맵 = ConfigMap adsw/autoware-map 의 map_set   (있으면 — 런타임 오버라이드, git 밖)
   ∨ 매니페스트의 AUTOWARE_MAP_SET           (없으면 — git 디폴트 = KCity_map_251231)

map_path:=/autoware_map/<맵>
data_path:=/autoware_map/autoware_data         # 인식 모델 — 부모를 마운트해야 보인다
```

**바꾸는 법은 §6-2.** 세 파티션은 항상 같은 값을 본다(같은 ConfigMap·같은 디폴트).

#### 이전 매니페스트가 실패한 이유

이미지 스크립트가 `map_path:=/autoware_map`(= 부모)을 넘겼고, 그 바로 아래에는 맵 파일이
하나도 없다:

```
/autoware_map/                 lanelet2_map.osm ❌  pointcloud_map.pcd ❌  map_projector_info.yaml ❌
  KCity_map_251231/            ← 실제 맵은 한 겹 아래
  sample-map-planning/
  autoware_data/
```

실패는 **연쇄적이고 조용하다** — 어디에도 에러가 남지 않는다:

```
map_projection_loader    yaml 도 lanelet2 도 없어 사망 (yaml 이 없으면 lanelet2 에서 유도하는데, 둘 다 없었다)
  → /map/map_projector_info  Publisher 0
  → lanelet2_map_loader 는 떠 있지만 projector info 를 기다리며 publisher 를 만들지 않는다
  → /map/vector_map          Publisher 0 · 구독자 9 개 대기
```

`map_container` 프로세스는 살아 있고, 그 안의 컴포넌트 로드 실패는 컨테이너를 죽이지 않는다.
진단은 `ros2 component list /map/map_container` (결번이 있으면 로드 실패) 와
`ros2 node info /map/lanelet2_map_loader` (Publishers 가 비어 있으면 projector 대기) 로 한다.

`data_path` 도 같은 종류다 — 기본값 `$(env HOME)/autoware_data` 는 Pod 에서 `/root/autoware_data`
가 되는데 그런 디렉토리는 없다. 그래서 명시한다.

#### 151 의 맵 세트 — 격리 컨테이너에서 맵 컴포넌트만 띄워 실측

| 디렉토리 | lanelet2 | pointcloud | projector_info | `vector_map` | `pointcloud_map` | projector |
|---|---|---|---|---|---|---|
| `sample-map-planning` | 1.0 MB | 28 MB | ✅ yaml | **1** | **1** | MGRS `54SVE` (yaml) |
| `KCity_map_251231` | 1.2 MB | ❌ | ✅ yaml ¹ | **1** | ❌ 로더 실패 | MGRS `52SCG` |
| `Town04` | ✅ | 549 MB | ✅ yaml | (미측정) | (미측정) | — |
| `/home/goasp/autoware_map` | 66 KB | 197 B | ✅ | — | — | ❌ 스텁, 쓰지 않는다 |

**KCity 는 이 구성에서 동작한다.** yaml 이 없어도 projector 로더가 lanelet2 맵에서 유도하고
(`52SCG` = 한반도 그리드, K-City 위치와 맞는다), pointcloud 로더 실패는 **현 구성(planning
simulator, localization off)에서 `/map/pointcloud_map` 구독자가 0** 이라 무해하다.

¹ **2026-10-24 에 고정했다.** 처음엔 yaml 이 없어 projector 를 lanelet2 에서 유도했는데
(`DEPRECATED WARNING: ... may soon be deleted`), Autoware 를 올리면 그 경로가 사라질 수 있어
유도된 값을 그대로 파일로 남겼다. 이후 로더는 `Load .../KCity_map_251231/map_projector_info.yaml`
로 읽고 경고가 사라졌다(같은 `52SCG`):

```yaml
# /home/beyhpc/autoware_map/KCity_map_251231/map_projector_info.yaml
projector_type: MGRS
vertical_datum: WGS84
mgrs_grid: 52SCG
```

> ⚠️ **실차 센서 + NDT 로컬라이제이션으로 가면 pointcloud 가 필요해진다.** 그때 KCity 는
> `pointcloud_map.pcd` 를 확보해야 한다.

> **`/home/goasp/autoware_map` 의 정체**: 151 에 실제로 존재하지만 root 가 2026-07-25 에 만든
> **껍데기**(pointcloud 197 바이트 = 헤더뿐)다. repo `saved-service-list.yaml` 의 하드코딩
> 경로를 맞추려고 보드에 디렉토리를 만든 것으로, **설정이 환경을 따라간 게 아니라 환경을
> 설정에 맞춘** 역전이다. 맵을 인자로 고르게 되면 이 스텁은 불필요하다.

### 6-2. 맵 바꾸기 — `scripts/autoware-map.sh`

```bash
S=scripts/autoware-map.sh; H="--host beyhpc@172.16.10.151"   # k3s server 노드에서 직접 돌리면 --host 생략

$S $H list                        # 쓸 수 있는 맵 세트 (lanelet2 있는 것만, pointcloud/projector 유무 표시)
$S $H get                         # git 디폴트 · 오버라이드 · 각 파티션이 실제로 띄운 맵
$S $H set sample-map-planning     # 전환 → 세 파티션 재생성 → /map/vector_map 발행까지 확인
$S $H reset                       # 오버라이드 제거 → git 디폴트(KCity)로
```

| 바꾸는 방법 | 유지 기간 | 쓰임 |
|---|---|---|
| **`autoware-map.sh set`** (ConfigMap 오버라이드) | **OTA sync 를 견딘다** — ArgoCD 가 관리하지 않는 리소스 | 운영 중 맵 전환 |
| 매니페스트의 `AUTOWARE_MAP_SET` 수정 + git push + sync | 영구 (git 이 정본) | **디폴트** 자체를 바꿀 때 |
| ~~`kubectl set env`~~ | 다음 sync 까지 — **OTA 가 되돌린다**(실측) | 쓰지 않는다 |

스크립트가 지키는 것:

- **없는 맵은 거부한다** — 노드에 `<맵>/lanelet2_map.osm` 이 없으면 바꾸기 전에 멈춘다. 매니페스트도
  같은 검사를 해서, 누가 ConfigMap 을 직접 잘못 고쳐도 파티션이 **기동을 거부**한다
  (`[autoware-map] FATAL: ...` 로그 + CrashLoopBackOff). 맵 로더가 조용히 죽고 Pod 는 Running 으로
  보이던 2026-10-22 의 상황을 다시 만들지 않기 위해서다.
- **`rollout restart` 를 쓰지 않는다** — Pod 템플릿에 `restartedAt` 이 들어가 ArgoCD 가 OutOfSync 로
  본다. Pod 만 지우면 Deployment 가 같은 템플릿으로 다시 만든다.
- **Running 이 아니라 `vector_map` 발행으로 판정한다.**

> ⚠️ ConfigMap `autoware-map` 을 **git 에 넣지 말 것.** 넣는 순간 ArgoCD 가 관리하게 되어 OTA sync 가
> 운영자의 선택을 덮어쓴다 — 이 설계의 요점이 사라진다. 스크립트가 만든 것은
> `app.kubernetes.io/managed-by=autoware-map.sh` 라벨로 구분된다.

### 6-3. lfc_monitor 에서 k3s 파티션 보기 — adsw_manager 관찰 전용 (2026-10-25)

151 은 autoware 를 k3s 로 띄우는데, adsw_manager(ext-ros2)의 보드 로컬 서비스 목록에는 **docker 로
띄우는 autoware 항목**이 남아 있었다. 그 항목을 lfc_monitor 에서 Start 하면 adsw_manager 가 먼저
`docker start <이름>` 을 시도해 **9/9 에 만들어 둔 옛 컨테이너(옛 인자·`rviz:=true`)를 그대로 살리고**,
k3s 파티션과 같은 `ROS_DOMAIN_ID` 에 두 벌이 뜬다. 그래서:

1. 151 보드 로컬 목록에서 docker autoware 항목을 빼고 옛 컨테이너 3개를 지웠다
2. 대신 **k3s 항목을 관찰 전용**으로 등록했다 — lfc_monitor 에 상태는 보이고 Start/Stop 은 막힌다

```yaml
# /home/beyhpc/oss/saved-service-list.yaml (151 보드 로컬)
- name: autoware-perception          # = Deployment 이름
  image: "ghcr.io/oss-test-group/autoware-partition"
  container-type: "k3s"
  namespace: "adsw"
  observe_only: true                 # 시작·정지·업데이트는 ArgoCD(OTA)·autoware-map.sh 가 맡는다
```

adsw_manager 의 k3s 경로는 원래 **bare Pod** 를 전제로 짜여 있었다 — Pod 이름을 컨테이너 이름으로
조회했는데, Deployment 의 Pod 는 `autoware-perception-777c57cd7b-ftrtt` 처럼 해시가 붙어 **한 번도
맞은 적이 없다.** 상태·종료코드·exec·로그를 Deployment 기준으로 바꿨다(`ContainerController`):

| 조회 | 명령 | lfc_monitor 에 보이는 값 |
|---|---|---|
| 상태 | `kubectl get deploy <이름> -o jsonpath='{readyReplicas}/{replicas}'` | `1/1`→running, `/1`→pending, `/0`→exited, 없음→unknown |
| 종료코드 | `kubectl get pods -l app.kubernetes.io/name=<이름>` 의 `lastState.terminated.exitCode` | 크래시 루프의 직전 종료 코드 |
| exec·로그 | `kubectl exec/logs deploy/<이름>` | — |

ext-ros2 가 kubectl 을 쓰려면:

- **kubectl** — 이미지에 v1.28.7 을 sha256 검증해 넣었다(`docker/Dockerfile.rel`). 호스트의 k3s 바이너리를
  `kubectl` 이름으로 마운트하는 방법은 첫 실행마다 ~200MB 를 컨테이너 안에 풀어 쓰지 않는다
- **kubeconfig** — admin 이 아니라 **adsw 네임스페이스 읽기 전용** 계정(`_provision/adsw-observer.yaml`).
  `scripts/adsw-observer-kubeconfig.sh` 가 만들고 권한을 확인한다(조회 yes / 삭제·exec·변경 no).
  파일 위치는 `${SAVED_REGISTRY_BACKUP}` 디렉토리(예: `/opt/mmf/adsw/adsw-observer.kubeconfig`).
  compose 가 그 디렉토리를 `/config` 로 마운트하므로 컨테이너 안 경로는 `/config/adsw-observer.kubeconfig`.
  env 파일에 `OSS_KUBECONFIG=/config/adsw-observer.kubeconfig` 를 추가하면
  compose 가 `KUBECONFIG` 환경변수로 컨테이너에 전달한다(`-e KUBECONFIG` 직접 지정은 쓰지 않는다).

> ⚠️ **Start/Stop 은 아직 Deployment 를 모른다**(`kubectl apply -f` / `kubectl delete pod <이름>` — bare Pod
> 전제). 그래서 k3s 항목은 반드시 `observe_only: true` 로 등록한다. 제어까지 하려면 별도 설계가 필요하다
> (scale 1/0, 매니페스트에서 `replicas` 제거, 쓰기 권한) — 설계 검토 문서 참고.

---

### 6-4. k3s 우선 · docker 대체 (2026-10-27)

네 앱(autoware 3 종 + hmi-launcher)은 `_components/workload-guard` 로 감싸져 있다 — Pod 가 호스트
`/var/lib/oss-workload` 에 잠금과 "마지막 OTA 버전" 정보를 남기고, 보드의 adsw_manager 가 k3s 를 못 쓸 때
그것으로 docker 대체를 띄운다. autoware 의 실행 스크립트는 각 디렉토리의 `scripts/start.sh` 다(대체도 같은
파일을 실행한다). 보드마다 모드(k3s|docker)를 고른다 — 런처 Settings "Workload Mode"(Domain ID 와 같은
`/opt/mmf/config/domain.env` 의 `OSS_WORKLOAD_MODE`) > `OSS_WORKLOAD_MODE`(board env) > 서비스 목록 > docker. docker 모드 보드(`<W>.mode` 파일이 없는 보드 포함)에 배치된 Pod 는 기다리기만 하고, 돌던 중에 docker 로 바뀌면
워크로드를 내리고 끝낸다(guard.sh 가 `<W>.mode` 를 본다 — guard 를 바꾸면 Pod 를 다시 만들어야 적용된다).
상세: `docs/guide/kubernetes-k3s-guide.md` §8-3.

## 7. 151 노드 k3s 설정

→ **[`docs/guide/kubernetes-k3s-guide.md`](../../docs/guide/kubernetes-k3s-guide.md) §3 으로
이전했다.** 요약만 적으면:

| 설정 | 151 현재 | 해야 하나 |
|---|---|---|
| 노드 역할 (`k3s server`, v1.28.7+k3s1) | ✅ `Ready` | — |
| ArgoCD destination 등록 (`vehicle-01`) | ✅ pull 형(argocd-agent)으로 전환 — 2026-12-03, 보드는 223 | — (등록 절차: `docs/guide/ota-pull-argocd-agent.md`) |
| `config.yaml` (traefik/servicelb 비활성) | ❌ 없음 → 둘 다 기동 중 | **권장** (§3-1) |
| `registries.yaml` | ❌ 없음 | **지금은 불필요** — 이미지가 public `ghcr.io` (§3-2) |
| 에어갭 이미지 프리로드 | ❌ | 양산 단계에서 결정 (§3-3) |

k3s 설정을 OTA Manager 가 맡으면 안 되는 이유도 같은 문서 §8-1 에 있다.

---

## 8. 다음 단계

1. ✅ **perception 의 내부 rviz2 + 맵 경로 수정 완료**(2026-10-22, `434ca75`) — §6 검증표.
   이어서(2026-10-24) **디폴트를 KCity 로** 바꾸고, KCity 의 projector 를 yaml 로 고정했으며,
   **OTA sync 에 지워지지 않는 런타임 맵 전환**(`scripts/autoware-map.sh`, §6-2)을 넣었다.
2. **이미지 태그를 불변 태그로 고정** — 지금은 가변 태그(`adsw-decision` 등). 갱신 주체(CI /
   ArgoCD Image Updater / 수동)를 정한다 → `ota-deployment-target-architecture.md` §4-5
3. **`saved-service-list.yaml` 정합** — `container-type: "k3s"` + `deploy-filepath` 로 전환해
   adsw_manager 가 이 워크로드를 관리하게 한다. 더불어 하드코딩된 맵 경로를
   `${AUTOWARE_MAP_DIR:-…}` 로 환경변수화한다 (`ContainerController::RunCommand` 가 `system()`
   이라 셸이 확장한다 — `${ROS_DOMAIN_ID:-42}` 로 이미 쓰고 있는 방식).
4. ✅ **OTA 경로 검증 완료**(2026-10-22) — 토큰 주입(`SetOtaServerConfig`) → `SetAppUpdate` →
   ArgoCD `sync=Synced/Succeeded`, `initiatedBy=proj:partner:ota-manager` 확인.
   상세: `argocd-account-token-guide.md` §13.6. 이때 `dds_bridge` 브릿지 쌍 누락을 먼저
   고쳐야 했다 (§7.3 같은 문서).
