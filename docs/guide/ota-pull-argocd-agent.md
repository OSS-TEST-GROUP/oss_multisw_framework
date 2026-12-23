# OTA pull 형 전환 — argocd-agent (hub-spoke, managed 모드)

> 작성일: 2026-12-02 · 상태: **cd.obigo.com 에 hybrid 로 적용 (2026-12-03), push 형 폐지**
> 결정 배경: `ota-deployment-target-architecture.md` §2.8 (C안 — pull 형 채택)
> 버전: argocd-agent **v0.11.0** · Argo CD hub **v3.6.3** / 차량 **v3.6.1** · k3s **v1.28.7+k3s1**
> 처음부터 끝까지 구성 절차만 순서대로 보려면 → `kubernetes-ota-setup-guide.md`

---

## 1. 무엇이 바뀌나

```
[push 형 — 2026-12-03 폐지]
  OTA Manager ──REST──▶ cd.obigo.com(ArgoCD) ──6443──▶ 차량 k3s API      ✗ 차량이 사내망 밖이면 못 닿음

[pull 형 — 현재]
  OTA Manager ──REST──▶ cd.obigo.com(ArgoCD + principal)
                                   ▲  gRPC 8443 (차량 → hub, 아웃바운드만)
                                   │
          차량 k3s: argocd-agent + application-controller + repo-server + redis
                    (sync 실행은 차량 안에서, 결과 상태는 hub 로 보고)
```

| 구성요소 | 바뀌나? | 내용 |
|---|---|---|
| **OTA Manager 코드** | **아니오** | 같은 API(`GET /applications/<app>`, `POST …/sync`, `PATCH …`) 를 같은 hub 로 호출 |
| OTA Manager 설정 | 아니오 | `server.url` 그대로. 앱 이름도 그대로 |
| hub (cd.obigo.com) | **예** | 기존 Argo CD 옆에 principal(hybrid), 8443 공개, 차량별 agent 등록. Application 은 `destination.name: <차량>` + 라벨 `argocd-agent=true` |
| 차량 (server 보드) | **예** | argocd-agent + Argo CD 경량 구성(약 140 MiB) — MMF extension 번들로 설치 |
| 차량 (agent 보드, 예: 63) | 아니오 | k3s agent 그대로. Argo CD 구성요소는 server 노드에만 뜬다 |
| 차량 네트워크 | **예** | 인바운드 불필요. 아웃바운드: hub:8443, git, 이미지 레지스트리 |

## 2. PoC 결과 (2026-12-02)

환경: hub = 개발 PC 의 k3d(`ota-hub`, 172.16.10.166), 차량 = 223(server) + 63(agent).
OTA Manager 가 보내는 요청을 그대로 재현했다(`otam_server_service.cc` 와 같은 경로·본문·Bearer 토큰).

| 시험 | 결과 |
|---|---|
| hub 에 Application 생성 → 차량에 전파 | 즉시. 차량이 계산한 `OutOfSync/Missing` 이 hub 에 보임 |
| 새 버전 게시 → hub 상태 `OutOfSync` | 1.1 s |
| `POST /api/v1/applications/<app>/sync` → 차량 Deployment 갱신 | **1.4 s** (§3-C 의 "다음 pull 주기 지연" 없음) |
| hub 에서 `Synced / Succeeded / Healthy` | 8.7 s (이미지 pull 포함) |
| `PATCH` 자동 sync on/off (SetOtaSettings) | HTTP 200, 차량 syncPolicy 반영 |
| 권한 밖 앱 sync | HTTP 403 (role 범위 `ota-poc/*`) |
| hub 40 s 단절 후 복구 | agent 9 s 만에 재연결, 상태 정상 |
| 차량 자원 (agent+controller+repo+redis) | 메모리 약 137 MiB, CPU 수 m |
| 새 시스템에서 번들로 k3s 설치 → Ready | 통과 (systemd 컨테이너, 재실행 시 "바꿀 것 없음") |

**주의 — operationState.phase 는 마지막 작업의 결과다.** sync 직후 조회하면 이전 작업의
`Succeeded` 가 잠깐 보일 수 있다. push 형과 같은 성질이며 OTA Manager 판정 로직은 그대로 둔다.

### 2-1. 실 앱 OTA (cd.obigo.com hub, 2026-12-03)

OTA Monitor 의 Actor `SetAppUpdate` 와 같은 rosbridge 메시지(`{id, app_name}` →
`/mmf/otamanager/otaactor_service/SetAppUpdate`)를 223 rosbridge(9090)로 보냈다. 대상 `autoware-decision`.

| 단계 | 시각(KST) | 결과 |
|---|---|---|
| GetAppUpdateState | 18:53:21 | `OutOfSync`, revision 64582f6 |
| SetAppUpdate → SetAppUpdateResponse | +2 s | `ret_code 1` |
| NotifyAppUpdateStatus (client_id 1 = ros2_ota_client) | +3~5 s | `Running` → `Succeeded` |
| hub operationState | 09:53:23→25Z | `Succeeded`, `Synced/Healthy` |
| GetAppUpdateState (이후 10 s 주기) | +11 s | `Synced` |

이 sync 는 내용이 이미 git 과 같아(push 시절 리소스에 tracking 메타데이터만 없었다) Pod 교체는 없었다
(generation 15→16). 이미지가 바뀌는 OTA 는 git 의 태그를 바꾼 뒤 같은 절차로 본다.
**OtaManager 가 core 컨테이너에서 꺼져 있었다**(12 일 사이 종료, 로그 회전으로 원인 불명) — 시험 전에 다시 띄웠다.

## 3. 차량 쪽 — MMF extension 번들

ext 이미지(ext-ros2 / ext-agl)에 설치 번들이 들어 있고, 컨테이너가 뜰 때
`install-k3s-bundle.sh` 가 호스트 **`/opt/mmf/k3s/`** 로 복사한다(같은 버전이면 건너뜀).
**실행은 운영자가 호스트에서 root 로 한다** — 컨테이너는 호스트 systemd 를 다룰 수 없고,
k3s 역할·조인 토큰은 보드별 운영 정보다.

```
/opt/mmf/k3s/
  oss-vehicle-setup.sh        진입점
  k3s-node-setup.sh           k3s 설정 기준(멱등, --check)
  argocd-agent/argocd-agent-vehicle.yaml   버전 고정 렌더 매니페스트
  k3s/{k3s,install.sh,VERSION}             ext-ros2 만 (AGL 은 Yocto 의 k3s 사용)
  VERSION                     번들 내용 해시
```

### 3-1. k3s (보드마다)

```bash
# server 보드 (예: 223). pull 형은 hub 가 6443 으로 오지 않으므로 tls-san 은 보드 자신의 주소면 된다
sudo /opt/mmf/k3s/oss-vehicle-setup.sh k3s --role server --tls-san 172.16.10.223

# agent 보드 (예: 63). 토큰 파일은 server 의 /var/lib/rancher/k3s/server/node-token (0600 으로 전달)
sudo /opt/mmf/k3s/oss-vehicle-setup.sh k3s --role agent \
    --server-url https://172.16.10.223:6443 --token-file /root/k3s-join-token

# 점검만 (다르면 exit 3)
sudo /opt/mmf/k3s/oss-vehicle-setup.sh k3s --role server --tls-san 172.16.10.223 --check
```

- k3s 가 없으면 번들 바이너리로 설치(유닛 생성, 아직 켜지 않음) → 설정 작성 → enable → Ready 확인.
- 있으면 설치는 건너뛰고 설정 기준만 맞춘다(`k3s-node-setup.sh` 와 같은 동작).
- 운영 PC 에서 ssh 로 하던 방식(`scripts/k3s-node-setup.sh --host …`)도 그대로 쓸 수 있다.

### 3-2. argocd-agent (server 보드에서)

```bash
sudo /opt/mmf/k3s/oss-vehicle-setup.sh argocd-agent --hub <HUB_DOMAIN>:8443
sudo /opt/mmf/k3s/oss-vehicle-setup.sh argocd-agent --hub <HUB_DOMAIN>:8443 --check
```

argocd 네임스페이스에 39 개 리소스를 server-side apply 하고 principal 주소를 넣는다.
모든 파드는 server 노드(`node-role.kubernetes.io/control-plane`)에만 뜬다.
인증서가 아직 없으면 "등록 필요" 를 알리고, agent 는 접속을 재시도하며 기다린다.

### 3-3. 등록 (운영 PC 에서, 차량마다 1 회)

```bash
export KUBECONFIG=<hub 관리자 kubeconfig>   # 관리자 kubeconfig (서버 /etc/kubernetes/admin.conf)
scripts/argocd-agent-register.sh --vehicle <VEHICLE_NAME> \
    --server-host <user>@<SERVER_IP> --hub-context <hub context>
```

hub 에 agent(`cluster-vehicle-01` 시크릿)를 만들고, 차량 argocd 네임스페이스에 클라이언트
인증서(CN=vehicle-01)와 CA 를 넣은 뒤 연결을 확인한다. `--check` 로 상태만 볼 수 있다.
필요: `argocd-agentctl` v0.11.0 (principal 과 같은 버전).

### 3-4. 이미지 사내 registry 미러 (차량이 외부 registry 에 못 닿을 때)

번들 매니페스트는 기본으로 upstream 에서 받는다. 차량이 quay.io·public.ecr.aws 에 못 닿거나
외부 의존을 끊으려면 이미지를 `registry.obigo.com/oss/mirror/` 로 복제하고 매니페스트를 그쪽으로 바꾼다.

**이미지는 빌드하지 않는다.** upstream multi-arch index(arm64·amd64)를 **digest 그대로 복사**한다 —
내용이 바이트 단위로 같아 검증·보안 패치 추적이 upstream 기준 그대로다. 이름은 호스트만 바꾼다.

| upstream (images.txt) | 사내 미러 | arm64 |
|---|---|---|
| `quay.io/argoprojlabs/argocd-agent:v0.11.0` | `registry.obigo.com/oss/mirror/argoprojlabs/argocd-agent:v0.11.0` | 53 MiB |
| `quay.io/argoproj/argocd:v3.6.1` | `registry.obigo.com/oss/mirror/argoproj/argocd:v3.6.1` | 207 MiB |
| `public.ecr.aws/docker/library/redis:8.10.1-alpine` | `registry.obigo.com/oss/mirror/docker/library/redis:8.10.1-alpine` | 36 MiB |

hub(cd.obigo.com)는 인터넷에 닿으므로 미러가 필요 없다(principal 이미지는 위 argocd-agent 와 같다).

```bash
# 0) 운영 PC — registry 로그인은 ossuser (oss 프로젝트는 public 이라 차량은 인증 없이 pull)
docker login registry.obigo.com -u ossuser

# 1) 복제 — images.txt 의 이미지를 src@digest 로 복사하고 복사본 digest 가 같은지 확인한다(멱등)
scripts/argocd-images-mirror.sh
scripts/argocd-images-mirror.sh --check          # 상태만 (없거나 다르면 exit 3)

# 2) 매니페스트를 미러로 다시 렌더 → 커밋 (image: 6 줄만 바뀐다)
MIRROR=registry.obigo.com/oss/mirror deploy/vehicle-k3s/argocd-agent/render.sh

# 3) ext 이미지 재빌드(번들 VERSION 이 바뀐다) → 보드에서 다시 적용
sudo /opt/mmf/k3s/oss-vehicle-setup.sh argocd-agent --hub cd.obigo.com:8443
sudo k3s kubectl -n argocd get pods -o jsonpath='{range .items[*]}{.spec.containers[0].image}{"\n"}{end}'
```

- 순서를 지킨다: **미러 → 렌더**. 미러보다 렌더 결과가 먼저 배포되면 파드가 `ImagePullBackOff` 다.
- 버전을 올릴 때(render.sh 의 `AGENT_VERSION`/`ARGOCD_VERSION`): upstream 으로 렌더 → `images.txt`
  갱신 → 미러 → `MIRROR=…` 렌더. `images.txt` 는 `MIRROR` 를 줘도 upstream 이름으로 남는다.
- 태그는 upstream 의 불변 버전 태그만 쓴다. `:latest` 는 만들지 않는다.
- 필요: `docker buildx`(crane·skopeo 불필요). public.ecr.aws 는 익명 호출 한도가 낮아
  `429 Too Many Requests` 가 나면 잠시 뒤 다시 돌린다(스크립트는 그 이미지만 건너뛰고 exit 3).
- Harbor 에 프록시 캐시 프로젝트가 생기면(관리자 권한 필요) 복제 대신 그쪽을 쓸 수 있다 — 2026-12-03
  현재 ossuser 에게 보이는 프로젝트는 `aidev`·`library`·`oss` 뿐이다.

### 3-5. 차량 이미지 — 무엇이 어디서 돌고, 어떻게 설치·사용하나

차량 server 보드의 `argocd` 네임스페이스에 이미지 3 개로 파드 4 개가 뜬다(223 실측 2026-12-03).

| 이미지 | 파드 / 컨테이너 | 하는 일 | 포트 | 실측 |
|---|---|---|---|---|
| `argocd-agent:v0.11.0` | `argocd-agent-agent` | hub principal(cd.obigo.com:8443)에 mTLS 로 **차량이 먼저 접속**해 Application 을 받아 오고 상태를 올려 보낸다. OTA pull 의 핵심 | 8000(gRPC)·8002(healthz)·8181(metrics) | 20 MiB |
| `argocd:v3.6.1` | `argocd-application-controller-0` | 받은 Application 을 차량 k3s 에 실제로 적용(sync)·감시 | 8082(metrics) | 79 MiB |
| 〃 | `argocd-repo-server` (+ init `copyutil`) | 차량이 git(develop)을 **직접** 받아 kustomize 렌더 — repo 키는 hub 가 내려 준다 | 8081·8084 | 50 MiB |
| 〃 | `argocd-redis` 의 init `secret-init` | 처음 뜰 때 redis 비밀번호를 만들어 시크릿 `argocd-redis` 에 넣는다 | — | — |
| `redis:8.10.1-alpine` | `argocd-redis` | 위 셋이 쓰는 **캐시**(렌더 결과·앱 상태). 디스크 저장 끔(`--save '' --appendonly no`) | 6379 (클러스터 안) | 6 MiB |

argocd-server(UI/API)·dex 는 **차량에 없다** — UI 와 OTA Manager REST 는 hub 쪽이다.
CPU 는 평소 각 2~4 m.

**설치 — 손으로 `docker pull`·`kubectl apply` 하지 않는다.** 경로는 하나다.

1. 이미지 목록·버전은 `deploy/vehicle-k3s/argocd-agent/render.sh` 가 고정한다(`AGENT_VERSION`, `ARGOCD_VERSION`, redis 는 upstream 이 고정).
2. 렌더 결과 `argocd-agent-vehicle.yaml` 이 ext 이미지 번들에 들어가 보드 `/opt/mmf/k3s/` 로 복사된다(§3).
3. `oss-vehicle-setup.sh argocd-agent --hub …`(§3-2)가 적용하면 **k3s containerd 가 registry 에서 직접 받는다.**
   받을 곳은 매니페스트의 `image:` — 기본 upstream, 미러를 쓰면 `registry.obigo.com/oss/mirror`(§3-4).
   외부망이 전혀 없으면 tar 프리로드(`deploy/k3s/README.md` §5-3).

> k3s 는 docker 가 아니라 containerd 를 쓴다 — 보드의 `docker images` 에는 안 보인다. `sudo k3s crictl images` 로 본다.

**redis 사용 규칙**

- Argo CD 내부 캐시 전용이다. MMF·앱이 쓰는 저장소가 아니고, 클러스터 밖으로 열지 않는다(ClusterIP).
- 데이터는 모두 만료 시간이 있는 캐시다(실측: 키 18 개 전부 TTL). redis 파드가 다시 떠도 agent·controller 가
  다시 채운다 — 백업·영속 볼륨 불필요.
- 비밀번호는 `secret-init` 이 자동 생성한다. 사람이 만들거나 꺼내 쓸 일이 없다. 시크릿 `argocd-redis` 를
  지우면 다음 기동 때 새로 만들고 세 파드가 그 값을 읽는다(그때는 redis·controller·repo-server·agent 를 함께 재시작).
- hub(cd.obigo.com)의 redis 와는 별개다. hub 쪽은 principal 의 redis proxy 를 거친다(§4).

**점검 (server 보드에서)**

```bash
sudo k3s kubectl -n argocd get pods -o wide                 # 4 개 Running, 모두 server 노드
sudo k3s kubectl -n argocd get pods \
  -o jsonpath='{range .items[*]}{.metadata.name}{"\t"}{.spec.containers[0].image}{"\n"}{end}'
sudo k3s kubectl -n argocd top pods                         # 메모리 합 약 150 MiB
sudo /opt/mmf/k3s/oss-vehicle-setup.sh argocd-agent --hub <HUB_DOMAIN>:8443 --check

# agent — hub 연결 (마지막 연결/실패 줄)
sudo k3s kubectl -n argocd logs deploy/argocd-agent-agent | grep -E 'Connected to|Auth failure|handshake' | tail -1

# redis — 비밀번호는 컨테이너 환경변수로만 쓰고 화면에 내지 않는다
sudo k3s kubectl -n argocd exec deploy/argocd-redis -c redis -- \
  sh -c 'redis-cli --no-auth-warning -a "$REDIS_PASSWORD" ping'      # PONG
```

**자주 보는 문제**

| 증상 | 원인 | 조치 |
|---|---|---|
| `ImagePullBackOff` | 차량이 quay.io·public.ecr.aws 에 못 닿음, 또는 ECR 익명 한도(429) | 미러(§3-4) 또는 프리로드. 일시적 429 는 기다리면 kubelet 이 재시도 |
| agent `Auth failure`/`handshake failed` | 인증서 없음·만료·CA 불일치 | 운영 PC 에서 `argocd-agent-register.sh --check` → 재발급(§3-3) |
| 앱이 hub 에서 `Unknown` 으로 남음 | k3s 재시작 뒤 상태 미갱신 | hub 에서 Application 에 `argocd.argoproj.io/refresh=hard` 주석 |
| redis 파드 재시작 | 메모리·노드 재부팅 | 조치 불필요 — 캐시가 다시 채워진다 |

**버전 올리기**: `render.sh` 의 버전 변경 → 렌더 → (미러 쓰면 §3-4 순서) → ext 재빌드 → 보드 재적용.
agent 버전은 hub principal(`deploy/argocd-hub/render.sh`)과 **같게** 올린다. Argo CD 는 agent 릴리스가
지원하는 계열(v0.11 → 3.6) 안에서만 올린다.

## 4. hub 쪽 — 적용 절차 (참고: 2026-12-03 Obigo 환경에 적용)

> **이 절의 플레이스홀더 — 아래 명령을 실행하기 전에 자기 환경 값으로 교체한다.**
>
> | 플레이스홀더 | 의미 | Obigo 적용 예시 (참고) |
> |---|---|---|
> | `<HUB_DOMAIN>` | hub DNS 이름 | `cd.obigo.com` |
> | `<HUB_IP>` | hub 노드 내부 IP | `172.16.10.215` |
> | `<HUB_PUBLIC_IP>` | 공인 IP (NAT 경유 시) — 없으면 생략 | `210.216.54.215` |
> | `<ctx>` | hub 관리자 kubeconfig 의 context 이름 | 운영자 환경마다 다름 |
>
> render.sh 는 `HUB_NODE_IP` 가 미설정이면 Obigo 내부 IP(172.16.10.215)를 기본값으로 쓴다.
> **반드시 `HUB_NODE_IP=<HUB_IP>` 를 명시해 실행한다.**

hub 는 kubeadm 단일 노드 위의 일반 Argo CD 다(application-controller 있음).
upstream **Hybrid Architecture** 절차대로 기존 Argo CD 는 그대로 두고 principal 만 더했다.
차량 앱과 기존 앱은 이렇게 갈린다:

- agent 클러스터 시크릿(`cluster-<차량>`)에 `argocd.argoproj.io/skip-reconcile: "true"` —
  hub controller 는 그 클러스터를 대상으로 하는 앱을 건너뛴다(**Argo CD v3.4 이상 필요** — 그래서 v3.6.3 으로 올렸다).
  `argocd-agentctl agent create` 가 붙인다.
- principal·agent 모두 라벨 `argocd-agent=true` 인 Application/AppProject/Repository 만 다룬다.

```bash
# 0) Argo CD 업그레이드는 반드시 server-side (3.3 부터 ApplicationSet CRD 가 client-side 한도를 넘는다).
#    사용자 설정(server.insecure, redis.server, argocd-server NodePort)은 install.yaml 에 없는 필드라 보존된다
kubectl apply -n argocd --server-side --force-conflicts -f https://raw.githubusercontent.com/argoproj/argo-cd/v3.6.3/manifests/install.yaml

# 1) principal (렌더 결과)
#   반드시 HUB_NODE_IP 를 자기 hub 내부 IP 로 설정 후 실행한다:
HUB_NODE_IP=<HUB_IP> deploy/argocd-hub/render.sh
kubectl apply --server-side -f deploy/argocd-hub/argocd-agent-principal-hybrid.yaml

# 2) PKI — principal 인증서에 차량이 접속하는 이름·주소를 넣는다 (내부 IP + 공인 IP)
P="--principal-context <ctx> --principal-namespace argocd"
argocd-agentctl pki init $P
argocd-agentctl pki issue principal $P --dns <HUB_DOMAIN>,argocd-agent-principal.argocd.svc \
    --ip <HUB_IP>[,<HUB_PUBLIC_IP>] --days 730
argocd-agentctl pki issue resource-proxy $P --dns argocd-agent-resource-proxy,argocd-agent-resource-proxy.argocd.svc --days 730
argocd-agentctl jwt create-key $P
kubectl -n argocd rollout restart deploy argocd-agent-principal

# 3) argocd-server 가 redis proxy 를 거치게 (agent 앱의 리소스 트리·로그를 UI 에서 보려면 필수)
kubectl -n argocd patch cm argocd-cmd-params-cm --type merge -p '{"data":{"redis.server":"argocd-agent-redis-proxy:6379"}}'
kubectl -n argocd rollout restart deploy argocd-server
```

렌더(`argocd-agent-principal-hybrid.yaml`)가 upstream principal 에 더한 것 — 전부 별도 리소스라
Argo CD 를 다시 올려도 남는다:

| 무엇 | 왜 |
|---|---|
| `principal.listen.host: 0.0.0.0` | 기본 `127.0.0.1` 이면 Service 로 못 닿는다 |
| `principal.label-selector: argocd-agent=true`, `destination-based-mapping`, `allowed-namespaces: argocd` | hybrid 격리 + destination.name 으로 차량 선택 |
| principal Service → **ClusterIP 8443 + externalIPs 172.16.10.215** | 노드 8443 으로 바로 받는다(nginx stream 모듈·패키지 불필요). 공인 IP 8443 은 NAT 로 이미 들어온다 |
| `principal-grpc-netpol.yaml` | upstream `argocd-agent-redis-proxy` netpol 이 8443 을 agent 파드에만 연다 → 외부 차량 `handshake failed: EOF` |
| `redis-allow-principal-netpol.yaml` | Argo CD 의 redis netpol 이 principal 을 막는다 (upstream 은 그 netpol 을 직접 고침) |
| `argocd-server-agent-rbac.yaml` | argocd-server 가 agent 앱 Application 을 update (upstream 은 기존 ClusterRole 에 덧붙임) |

함정 (실제로 겪음):

1. **upstream principal Service 는 `LoadBalancer 443→8443`** 이다. 거기에 externalIPs 만 달면 kube-proxy 가
   노드의 **443(nginx → Argo CD UI)을 가로챈다** — 2026-12-03 UI 가 약 2 분 끊겼다. 렌더에서 포트를 8443 으로 바꾼다.
2. hub 에 같은 이름의 클러스터가 있으면 `agent create` 가 거부된다 — 옛 push 등록(`vehicle-01` = 151:6443)을 먼저 지웠다.
3. k3s 재시작 같은 순간적인 Unknown 이 hub 에 남을 수 있다 — `argocd.argoproj.io/refresh=hard` 로 다시 받는다.

### 4-1. Application 규칙

- Application 은 hub 의 **`argocd` 네임스페이스**에 둔다 — OTA Manager 가 `appNamespace` 없이 조회한다.
- `spec.destination.name: <차량 이름>` (예: `vehicle-01`). `server:` 는 쓰지 않는다. 라벨 `argocd-agent=true`.
- AppProject(`partner`): 라벨 `argocd-agent=true`, `sourceNamespaces: ["argocd"]`, destinations 는 `name: <차량>` + 네임스페이스(adsw, hmi).
- hub 의 기본 `default` AppProject 는 차량에 이미 있는 것과 충돌한다 — 전용 project(`partner`)를 쓴다.
- OTA Manager 권한: project role `ota-manager` (`applications get/sync/update` on `partner/*`) — 그대로.
- private repo: repository 시크릿이 project 범위(`project: partner`)이고 라벨이 붙어야 차량으로 전파된다.
  차량 repo-server 가 그 키로 git 을 직접 받는다 (2026-12-03 확인 — 차량이 develop 최신 리비전을 계산).

옮긴 방법(앱마다):

```bash
kubectl -n argocd patch applications.argoproj.io <app> --type merge -p '{"spec":{"destination":{"server":null,"name":"vehicle-01"}}}'
kubectl -n argocd label applications.argoproj.io <app> argocd-agent=true
```

## 5. 남은 일

| 항목 | 담당 | 비고 |
|---|---|---|
| ~~hmi-launcher git 갱신~~ | — | 2026-12-03 git 이미지를 차량 배포본 `develop-20261201-40a6e92`(digest `e37e7b62…`)로 맞춤. 남은 차이는 workload-guard 뿐인데 **git 쪽이 새것**(POLL 1 초, 2026-10-28) — sync 하면 guard 만 바뀌고 Pod 가 한 번 다시 뜬다 |
| 보드에서 이미지를 직접 바꾸지 않기 | 팀 | 위 차이는 보드에서 `kubectl set image` 류로 바꾸고 git 에 안 올려 생겼다. 업데이트는 git(digest) 커밋 → OTA 로만 |
| Argo CD/agent 이미지 사내 레지스트리 미러 | 팀 | 절차·스크립트 준비됨(§3-4). 아직 미러 안 함 — 지금은 quay.io / public.ecr.aws 에서 받는다 |
| 운영 PKI(지금은 argocd-agentctl 자체 CA, "DO NOT USE IN PRODUCTION") | 인프라 | principal·resource-proxy·vehicle-01 인증서 2028-12-02 (CA 2036). 연장은 `argocd-agent-register.sh` 재실행(`--cert-days`) |
| ~~cd.obigo.com 6443 인터넷 노출~~ | — | 2026-12-03 차단: 서버 `obigo-apiserver-guard.service` 가 6443 을 127/8·10/8·172.16/12·192.168/16 출발지만 허용 (NAT 가 외부 출발지 IP 를 보존) |
| OTA Manager 토큰(`ota-manager` role) 만료 | 운영 | 2027-10-15 |
| cd.obigo.com kubeadm 인증서 갱신 | 인프라 | 1 년 주기 — 다음 만료 2027-12-03 (2026-11-05 만료로 한 달 멈췄었다) |

## 6. 참고

- argocd-agent 문서: <https://argocd-agent.readthedocs.io/latest/>
- 릴리스: <https://github.com/argoproj-labs/argocd-agent/releases/tag/v0.11.0>
- 렌더 재생성: 차량 `deploy/vehicle-k3s/argocd-agent/render.sh`, hub `deploy/argocd-hub/render.sh`
- upstream hybrid 문서: `docs/user-guide/managed-agent/hybrid-architecture.md` (argocd-agent v0.11.0)
- 검증 기록: agentos_agent `docs/validation/2026-12-02-ota-pull-argocd-agent-poc.md`
