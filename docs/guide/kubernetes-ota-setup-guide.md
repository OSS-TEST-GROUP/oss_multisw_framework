# Kubernetes OTA 구성 가이드 — hub · 차량 k3s · argocd-agent · OTA Manager

> 작성일: 2026-12-05 · 기준: cd.obigo.com hub + vehicle-01(223 server, 63 HMI agent) 실운영 구성
> 대상 독자: 새 차량/새 hub 에 OTA 를 **처음부터 끝까지** 구성하는 운영·인프라 담당
> 버전: k3s **v1.28.7+k3s1** · argocd-agent **v0.11.0** · Argo CD hub **v3.6.3** / 차량 **v3.6.1**
>
> 이 문서는 한 번에 따라 할 수 있도록 순서대로 모은 **절차서**다. 배경·실측·결정 기록은 아래 문서에 있다.
> - `ota-pull-argocd-agent.md` — pull 형 전환 배경, PoC 수치, hub 렌더 세부, 이미지 역할
> - `kubernetes-k3s-guide.md` — k3s 개념·노드 설정·docker→k8s 변환·트러블슈팅
> - `argocd-account-token-guide.md` — OTA Manager 토큰, private repo deploy key
> - `ota-deployment-target-architecture.md` — 왜 차량 k3s + pull 형인가 (결정 기록)
> - `deploy/k3s/README.md` — 앱 매니페스트 구조

---

## 0. 전체 그림

```
 운영 PC (개발 PC)                    hub: cd.obigo.com (kubeadm, 172.16.10.215)
 ─ git push (매니페스트/digest)        ─ Argo CD v3.6.3 (UI·API·기존 앱)
 ─ argocd-agentctl / register.sh  ──▶  ─ argocd-agent principal  :8443 (gRPC, mTLS)
 ─ kubectl (hub 관리자)                ─ Application (destination.name=vehicle-NN, 라벨 argocd-agent=true)
                                                 ▲  차량 → hub 아웃바운드만 (인바운드 불필요)
 OTA Manager (차량 core) ──REST──▶ hub         │
                                                 │
 차량 클러스터 (차량 1 대 = k3s 클러스터 1 개)
   server 보드 (예: 223)  argocd ns: argocd-agent · application-controller · repo-server · redis
                          adsw ns:   autoware-{perception,decision,control}
   agent 보드  (예: 63)   hmi ns:    hmi-launcher (nodeSelector 로 HMI 보드에만)
```

**OTA 한 번의 흐름**: 새 이미지 빌드·push → git 매니페스트의 digest 변경 커밋 → hub 가 `OutOfSync` 계산
→ OTA Manager(또는 UI)가 `sync` → 차량 agent 가 받아 **차량 안에서** 적용 → 상태를 hub 로 보고.

| 어디서 | 무엇을 | 절 |
|---|---|---|
| hub (cd.obigo.com) | Argo CD + principal + PKI | §2 |
| 차량 server/agent 보드 (root) | k3s, 네임스페이스, argocd-agent 설치 | §3, §4 |
| 운영 PC | 차량 등록(mTLS 인증서), Application 등록 | §5, §6 |
| 차량 core | OTA Manager 토큰 | §7 |
| 운영 PC → git | 새 버전 배포 | §8 |

---

## 1. 사전 준비

### 1-1. 네트워크

| 방향 | 포트 | 용도 |
|---|---|---|
| 차량 → hub | **8443/tcp** | argocd-agent → principal (내부 172.16.10.215, 외부는 공인 IP NAT) |
| 차량 → github.com | 22/tcp (ssh) | 차량 repo-server 가 git 을 직접 받는다 |
| 차량 → registry | 443/tcp | registry.obigo.com(앱 이미지), quay.io·public.ecr.aws(Argo CD 이미지 — 미러 시 불필요, §9) |
| OTA Manager → hub | 443/tcp | Argo CD REST (`server.url`) |
| 차량 노드 간 | 6443/tcp, 10250/tcp, 8472/udp | k3s agent 조인, kubelet, flannel |

**hub → 차량 방향 연결은 없다.** hub 의 6443(kube API)은 사내 대역만 허용한다(서버 `obigo-apiserver-guard.service`).

### 1-2. 운영 PC 도구

| 도구 | 버전 | 비고 |
|---|---|---|
| `kubectl` | 1.28+ | hub 관리자 kubeconfig (`/etc/kubernetes/admin.conf` 를 받아 context 로 등록) |
| `argocd-agentctl` | **v0.11.0** (principal 과 같은 버전) | GitHub 릴리스에서 받는다. `ARGOCD_AGENTCTL` 로 경로 지정 가능 |
| `docker buildx` | — | 이미지 digest 조회·미러 |
| ssh | — | 차량 server 보드에 `sudo -n` 가능한 계정 (예: `beyhpc@223`) |

### 1-3. 이름 규칙 (처음에 정한다)

- **차량 이름** = agent 이름 = Application `destination.name` = 클라이언트 인증서 CN. 예: `vehicle-01`.
- **앱 이름** = `deploy/k3s/<디렉토리>` = Application 이름 = ota_client 가 등록하는 앱 이름 (3 중 일치).
  hub 하나에 차량이 둘 이상 붙으면 앱 이름이 겹치므로 그 전에 차량 접미사 규칙을 정한다.

---

## 2. hub 구성 (한 번만)

> **이 절의 플레이스홀더 — 아래 명령을 실행하기 전에 자기 환경 값으로 교체한다.**
>
> | 플레이스홀더 | 의미 | 예시 (Obigo 내부) |
> |---|---|---|
> | `<HUB_DOMAIN>` | hub 의 DNS 이름 (차량이 접속하는 호스트명) | `cd.obigo.com` |
> | `<HUB_IP>` | hub 노드 내부 IP | `172.16.10.215` |
> | `<HUB_PUBLIC_IP>` | 공인 IP (NAT 경유 시) — 없으면 생략 | `210.216.54.215` |
>
> render.sh 는 `HUB_NODE_IP` 가 미설정이면 Obigo 내부 IP(172.16.10.215)를 기본값으로 쓴다.
> **반드시 `HUB_NODE_IP=<HUB_IP>` 를 명시해 실행한다.**

기존 Argo CD 는 그대로 두고 principal 만 더하는 **hybrid** 구성이다. 차량 앱과 기존 앱은
① agent 클러스터 시크릿의 `skip-reconcile`(hub controller 가 건너뜀, **Argo CD v3.4+ 필요**)과
② 라벨 `argocd-agent=true`(principal·agent 가 이 라벨만 다룸)로 갈린다.

```bash
export KUBECONFIG=<hub 관리자 kubeconfig>; CTX=<hub context>

# 2-1) Argo CD 업그레이드 — 반드시 server-side (ApplicationSet CRD 가 client-side 한도 초과)
kubectl apply -n argocd --server-side --force-conflicts \
  -f https://raw.githubusercontent.com/argoproj/argo-cd/v3.6.3/manifests/install.yaml

# 2-2) principal — 저장소의 렌더 결과
#   반드시 HUB_NODE_IP 를 자기 hub 내부 IP 로 설정 후 실행한다:
HUB_NODE_IP=<HUB_IP> deploy/argocd-hub/render.sh
kubectl apply --server-side -f deploy/argocd-hub/argocd-agent-principal-hybrid.yaml

# 2-3) PKI — principal 인증서에 차량이 접속하는 이름·주소(내부 IP + 공인 IP)를 넣는다
P="--principal-context $CTX --principal-namespace argocd"
argocd-agentctl pki init $P
argocd-agentctl pki issue principal $P --dns <HUB_DOMAIN>,argocd-agent-principal.argocd.svc \
    --ip <HUB_IP>[,<HUB_PUBLIC_IP>] --days 730
argocd-agentctl pki issue resource-proxy $P \
    --dns argocd-agent-resource-proxy,argocd-agent-resource-proxy.argocd.svc --days 730
argocd-agentctl jwt create-key $P
kubectl -n argocd rollout restart deploy argocd-agent-principal

# 2-4) argocd-server 가 redis proxy 를 거치게 (차량 앱의 리소스 트리·로그를 UI 에서 보려면 필수)
kubectl -n argocd patch cm argocd-cmd-params-cm --type merge \
  -p '{"data":{"redis.server":"argocd-agent-redis-proxy:6379"}}'
kubectl -n argocd rollout restart deploy argocd-server
```

확인:

```bash
kubectl -n argocd get pods | grep -E 'agent-principal|argocd-server'     # Running
kubectl -n argocd get svc argocd-agent-principal                         # ClusterIP 8443 + externalIPs <HUB_IP>
nc -vz <HUB_DOMAIN> 8443                                                 # 차량 쪽 망에서 열려야 한다
```

**렌더가 upstream 에 더한 것** (손으로 바꾸지 말 것): listen.host `0.0.0.0`, label-selector,
destination-based-mapping, Service 를 `ClusterIP 8443 + externalIPs`로, principal gRPC netpol,
redis→principal netpol, argocd-server RBAC. 이유는 `ota-pull-argocd-agent.md` §4 표.

> ⚠️ **upstream principal Service 는 `LoadBalancer 443→8443`** 이다. 거기에 externalIPs 만 달면 노드의
> **443(Argo CD UI)을 가로챈다**(2026-12-03 약 2 분 장애). 반드시 렌더 결과를 쓴다.

---

## 3. 차량 k3s 구성 (차량마다)

MMF extension 이미지(ext-ros2 / ext-agl)가 기동할 때 설치 번들을 호스트 `/opt/mmf/k3s/` 로 복사한다.
**실행은 보드 호스트에서 root 로** 한다(컨테이너는 호스트 systemd 를 다룰 수 없다).

```
/opt/mmf/k3s/oss-vehicle-setup.sh          진입점 (k3s | argocd-agent | version)
/opt/mmf/k3s/k3s-node-setup.sh             k3s 설정 기준 (멱등, --check)
/opt/mmf/k3s/argocd-agent/argocd-agent-vehicle.yaml
/opt/mmf/k3s/k3s/{k3s,install.sh,VERSION}  ext-ros2 만 (AGL 은 Yocto 내장 k3s)
```

### 3-1. server 보드 (예: 223)

```bash
sudo /opt/mmf/k3s/oss-vehicle-setup.sh k3s --role server --tls-san <server IP> --dry-run   # 무엇을 바꿀지
sudo /opt/mmf/k3s/oss-vehicle-setup.sh k3s --role server --tls-san <server IP>
sudo /opt/mmf/k3s/oss-vehicle-setup.sh k3s --role server --tls-san <server IP> --check     # exit 0 이어야 한다
```

- k3s 가 없으면 번들 바이너리로 설치 → `config.yaml`(traefik·servicelb 끔, `disable-network-policy`) → enable → Ready 확인.
- pull 형은 hub 가 6443 으로 오지 않으므로 `tls-san` 은 보드 자신의 주소면 된다.
- 번들이 없는 보드는 운영 PC 에서 `scripts/k3s-node-setup.sh --role server --host <user>@<IP>` 로 같은 일을 한다
  (설치는 `kubernetes-k3s-guide.md` §2-1 ①).

### 3-2. 네임스페이스 (server 보드)

```bash
sudo k3s kubectl create ns adsw
sudo k3s kubectl create ns hmi
```

AppProject 가 cluster-scoped 리소스(Namespace)를 막으므로 미리 만든다.

### 3-3. HMI agent 보드 (예: 63)

AGL HMI 보드(v0.3.0 Yocto 이미지부터)는 프로비저닝 CLI 가 아래 번들 호출을 대신한다:

```bash
# 조인 토큰을 보드 /etc/oss/k3s-token(0600) 에 둔 뒤 (개발 PC 에서 파이프로 — 화면에 남기지 않는다)
ssh <user>@<server IP> 'sudo cat /var/lib/rancher/k3s/server/node-token' | ssh root@<HMI IP> 'umask 077; cat > /etc/oss/k3s-token'
ssh root@<HMI IP> 'oss-provision --k3s-agent <server IP>'      # 런처 실행 모드는 바꾸지 않는다
```

- 런처 실행 모드는 그대로다 — docker 면 화면은 docker 런처가 유지하고, 이미 k3s 면 연결 직후 런처 Pod 가 넘겨받는다.
- 재플래싱한 보드는 server 에 옛 노드가 남아 있어 조인이 거절될 수 있다 → 먼저
  `sudo k3s kubectl delete node <보드 호스트명>`.
- 상세: `oss_hmi_app/docs/board/flashing-setup.md` 3-1절, 실측(63 → 223 재조인, 2026-12-20)은 3-2절.

번들을 직접 부를 때:

```bash
# server 의 /var/lib/rancher/k3s/server/node-token 을 0600 파일로 옮긴 뒤 (화면·git 에 남기지 않는다)
sudo /opt/mmf/k3s/oss-vehicle-setup.sh k3s --role agent \
    --server-url https://<server IP>:6443 --token-file /root/k3s-join-token
# 또는 운영 PC 에서 — 토큰이 파일로 남지 않는다
scripts/k3s-node-setup.sh --role agent --host root@<HMI IP> --server-host <user>@<server IP>
```

> AGL 보드는 root ssh PATH 에 `/usr/local/bin` 이 없다 — `which k3s` 가 실패해도 `/usr/local/bin/k3s` 로 확인한다.

### 3-4. 레지스트리 (필요할 때만)

`registry.obigo.com/oss` 는 public 이라 인증 없이 받는다. 사설 프로젝트를 쓰거나 외부망이 막히면
`/etc/rancher/k3s/registries.yaml`(0600) 을 쓰고 k3s 를 재시작한다 — `kubernetes-k3s-guide.md` §3-2·§3-3.

확인 (server 보드):

```bash
sudo k3s kubectl get nodes -o wide        # server + HMI agent 둘 다 Ready
```

---

## 4. 차량에 argocd-agent 설치 (server 보드)

```bash
sudo /opt/mmf/k3s/oss-vehicle-setup.sh argocd-agent --hub <HUB_DOMAIN>:8443
sudo /opt/mmf/k3s/oss-vehicle-setup.sh argocd-agent --hub <HUB_DOMAIN>:8443 --check
```

- `argocd` 네임스페이스에 39 개 리소스를 server-side apply 하고 principal 주소를 넣는다.
- 파드 4 개(agent, application-controller, repo-server, redis)가 **server 노드에만** 뜬다(합계 약 150 MiB).
  argocd-server(UI)·dex 는 차량에 없다.
- 인증서가 아직 없으면 "등록 필요" 를 알리고, agent 는 접속을 재시도하며 §5 를 기다린다.
- 이미지는 k3s containerd 가 직접 받는다 — `docker images` 가 아니라 `sudo k3s crictl images` 로 본다.

---

## 5. 차량 등록 (운영 PC — 차량마다 1 회)

```bash
export KUBECONFIG=<hub 관리자 kubeconfig>
scripts/argocd-agent-register.sh --vehicle vehicle-NN \
    --server-host <user>@<server IP> --hub-context <hub context> --cert-days 730
scripts/argocd-agent-register.sh --vehicle vehicle-NN \
    --server-host <user>@<server IP> --hub-context <hub context> --check
```

하는 일: ① hub 에 agent 등록(`cluster-vehicle-NN` 시크릿, `skip-reconcile` 포함) ② 차량 argocd ns 에
클라이언트 인증서(CN=vehicle-NN)·CA ③ agent 재시작 → 연결 확인. 다시 돌리면 인증서가 연장된다.

- hub 에 **같은 이름의 클러스터**(옛 push 등록 등)가 있으면 거부된다 — 먼저 정리한다.
- 차량 관리자 kubeconfig 는 임시 파일(0600)로만 쓰고 지운다.

확인:

```bash
# 차량
sudo k3s kubectl -n argocd logs deploy/argocd-agent-agent | grep -E 'Connected to|Auth failure|handshake' | tail -1
# hub
kubectl -n argocd get secret cluster-vehicle-NN -o jsonpath='{.metadata.annotations}'   # skip-reconcile "true"
```

---

## 6. Application 등록 (hub)

### 6-1. git 매니페스트 (`deploy/k3s/<앱>/`)

```yaml
# deploy/k3s/hmi-launcher/kustomization.yaml (요지)
namespace: hmi                      # Namespace 리소스는 선언하지 않는다 (§3-2)
resources: [deployment.yaml]
images:
  - name: registry.obigo.com/oss/oss-hmi-launcher
    newTag: develop-20261201-40a6e92-arm64       # 불변 스냅샷 태그 — :latest 금지
    digest: sha256:e37e7b62…                      # digest 고정 = OTA 버전
components: [../_components/workload-guard]
```

- 이미지는 **불변 태그 + digest** 로 고정한다. `:latest` 는 정식 배포(docker 경로) 전용이라 여기 쓰지 않는다.
- HMI 보드 앱은 `nodeSelector` 로 agent 노드에 고정, autoware 는 `hostNetwork/hostPID/privileged`
  (DDS) — 변환 규칙은 `kubernetes-k3s-guide.md` §4.

### 6-2. private repo (차량 repo-server 가 직접 받는다)

hub 의 repository 시크릿을 **project 범위**(`project: partner`)로 만들고 라벨 `argocd-agent=true` 를 붙여야
차량으로 전파된다. deploy key 는 read-only (`argocd-account-token-guide.md` §13).

### 6-3. AppProject `partner`

```yaml
apiVersion: argoproj.io/v1alpha1
kind: AppProject
metadata:
  name: partner
  namespace: argocd
  labels: {argocd-agent: "true"}
spec:
  description: oss project
  sourceNamespaces: [argocd]
  sourceRepos:
    - git@github.com:obigo-gov/oss_multisw_framework.git
    - https://github.com/obigo-gov/oss_multisw_framework.git
  destinations:                      # 차량을 늘리면 여기에 추가
    - {name: vehicle-01, namespace: adsw}
    - {name: vehicle-01, namespace: hmi}
  roles:
    - name: ota-manager              # OTA Manager 토큰 (§7)
      policies:
        - p, proj:partner:ota-manager, applications, get,    partner/*, allow
        - p, proj:partner:ota-manager, applications, sync,   partner/*, allow
        - p, proj:partner:ota-manager, applications, update, partner/*, allow
```

hub 의 `default` AppProject 는 차량에 이미 있는 것과 충돌하므로 전용 project 를 쓴다.

### 6-4. Application (앱마다)

```yaml
apiVersion: argoproj.io/v1alpha1
kind: Application
metadata:
  name: autoware-decision            # = deploy/k3s 디렉토리 이름 = ota_client 앱 이름
  namespace: argocd                  # OTA Manager 가 appNamespace 없이 조회한다
  labels: {argocd-agent: "true"}
spec:
  project: partner
  source:
    repoURL: git@github.com:obigo-gov/oss_multisw_framework.git
    path: deploy/k3s/autoware-decision
    targetRevision: HEAD
  destination:
    name: vehicle-01                 # server: 는 쓰지 않는다
    namespace: adsw
  syncPolicy:
    syncOptions: [CreateNamespace=true]
```

현재 vehicle-01 의 앱: `autoware-{perception,decision,control}`(adsw), `hmi-launcher`(hmi).
**등록만 하고 sync 는 하지 않는다** — 첫 sync 는 OTA Manager 또는 UI 에서 한다.

확인:

```bash
kubectl -n argocd get applications.argoproj.io -l argocd-agent=true \
  -o custom-columns=NAME:.metadata.name,DEST:.spec.destination.name,SYNC:.status.sync.status,HEALTH:.status.health.status
```

차량이 계산한 `OutOfSync/Synced` 가 hub 에 보이면 연결·repo·project 가 모두 맞은 것이다.

---

## 7. OTA Manager 연결 (차량 core)

OTA Manager 코드·API 는 push 형과 같다 — 같은 hub REST(`GET /api/v1/applications/<app>`, `POST …/sync`,
`PATCH …`)를 부른다.

1. hub UI → Settings → Projects → `partner` → Roles → `ota-manager` → **Create token**
   (만료일 지정. 현재 토큰 만료 2027-10-15). 토큰은 화면·채팅·git 에 남기지 않는다.
2. OTA Manager 에 주입 — 런처 Settings 화면(운영 중 교체) 또는 배포 환경변수.
   주입 경로(core 핸들러 · ext IDL · dds_bridge 등재)가 하나라도 빠지면 **조용히 타임아웃**된다 —
   `argocd-account-token-guide.md` §7.3 점검 명령.
3. OtaManager 프로세스가 core 컨테이너에서 살아 있는지 확인한다(2026-12-03 꺼져 있던 사례가 있다).

검증 (운영 PC, 토큰만으로):

```bash
read -rs TOKEN   # 붙여 넣기 — 히스토리·화면에 남기지 않는다
curl -s -H "Authorization: Bearer $TOKEN" https://cd.obigo.com/api/v1/applications/autoware-decision \
  | python3 -c 'import json,sys; s=json.load(sys.stdin)["status"]; print(s["sync"]["status"], s["health"]["status"])'
unset TOKEN
```

---

## 8. OTA 수행 — 새 버전 배포

**버전을 정하는 곳은 앱마다 `deploy/k3s/<앱>/kustomization.yaml` 의 `images:` 블록 하나다.**
`deployment.yaml` 의 `image:` 는 이름(·태그)만 두고 손대지 않는다 — 렌더할 때 kustomization 의 값이
`이름:태그@sha256:…` 로 덮어쓴다.

| 앱 (= Application) | 파일 | 이미지 이름 (`name:`) | 현재 값 (2026-12-07) |
|---|---|---|---|
| hmi-launcher | `deploy/k3s/hmi-launcher/kustomization.yaml` | `registry.obigo.com/oss/oss-hmi-launcher` | `develop-20261201-40a6e92-arm64` @ `e37e7b62…` |
| autoware-perception | `deploy/k3s/autoware-perception/kustomization.yaml` | `ghcr.io/oss-test-group/autoware-partition` | `adsw-perception` @ `bee12b6c…` |
| autoware-decision | `deploy/k3s/autoware-decision/kustomization.yaml` | 〃 | `adsw-decision` @ `b5f7c6e6…` |
| autoware-control | `deploy/k3s/autoware-control/kustomization.yaml` | 〃 | `adsw-control` @ `d50bd6d8…` |

### 8-1. 절차 (예: hmi-launcher)

아래 태그 `develop-20261207-abc1234-arm64` 와 digest `sha256:1111…` 은 **설명용 값**이다.

```bash
# 1) 이미지 빌드·push — 불변 스냅샷 태그(develop-YYYYMMDD-<sha>-arm64). :latest 는 정식 배포 때만
# 2) 그 태그의 digest 조회
docker buildx imagetools inspect registry.obigo.com/oss/oss-hmi-launcher:develop-20261207-abc1234-arm64 | grep -m1 Digest
# Digest:    sha256:1111111111111111111111111111111111111111111111111111111111111111
```

3) `kustomization.yaml` 의 **`newTag`·`digest` 두 줄만** 바꾼다:

```diff
 images:
   - name: registry.obigo.com/oss/oss-hmi-launcher
-    newTag: develop-20261201-40a6e92-arm64
-    digest: sha256:e37e7b62629457532e74fae3c8ab7832a2ee9dfa09643ef5068281d0019afed5
+    newTag: develop-20261207-abc1234-arm64
+    digest: sha256:1111111111111111111111111111111111111111111111111111111111111111
```

4) 커밋 전에 렌더를 확인한다 — `image:` 와 workload-guard 의 `OSS_WORKLOAD_IMAGE` 가 둘 다 새 `태그@digest` 여야 한다:

```bash
kubectl kustomize deploy/k3s/hmi-launcher | grep -E 'image:|OSS_WORKLOAD_IMAGE' -A1
#         - name: OSS_WORKLOAD_IMAGE
#           value: registry.obigo.com/oss/oss-hmi-launcher:develop-20261207-abc1234-arm64@sha256:1111…
#         image: registry.obigo.com/oss/oss-hmi-launcher:develop-20261207-abc1234-arm64@sha256:1111…
```

```bash
# 5) 브랜치 → 커밋 → PR → develop 머지
git checkout -b chore/hmi-launcher-abc1234
git commit -am "chore(hmi-launcher): 런처 이미지 develop-20261207-abc1234 로 갱신"
git push -u origin chore/hmi-launcher-abc1234 && gh pr create --base develop
# 6) hub 에서 해당 앱이 OutOfSync 로 바뀐다 (수 초)
# 7) sync — OTA Monitor(Actor SetAppUpdate) / OTA Manager 자동 sync / hub UI
# 8) 확인: hub Synced/Healthy + 차량 Pod 이미지가 새 digest
sudo k3s kubectl -n hmi get pods -o jsonpath='{range .items[*]}{.metadata.name}{"\t"}{.spec.containers[0].image}{"\n"}{end}'
```

### 8-2. 고칠 때 규칙

- **`name:` 은 바꾸지 않는다.** `deployment.yaml` 의 이미지 이름과 같아야 치환된다. 다르면 조용히 무시되고 옛 이미지가 남는다.
- **`newTag` 와 `digest` 는 같은 이미지**를 가리켜야 한다. 실제로 받는 것은 digest 다 — `newTag` 는 사람이 읽는 출처 표시.
- **digest 를 빼지 않는다.** 태그만 두면 `imagePullPolicy: IfNotPresent` 때문에 같은 태그가 이미 있는 보드는 새로 받지 않고,
  git 은 그대로인데 내용이 바뀌는 상태가 돼 sync·롤백이 의미를 잃는다.
- digest 는 **multi-arch index 의 digest**(`imagetools inspect` 첫 `Digest:` 줄)를 쓴다 — 플랫폼별 매니페스트 digest 가 아니다.
- 앱 하나당 PR 하나를 권한다 — OTA 는 Application(앱) 단위로 sync 된다.

### 8-3. 롤백

git 이력이 곧 배포 이력이다. 이전 커밋을 되돌리는 PR 을 머지한 뒤 sync 하면 된다.

```bash
git log --oneline -- deploy/k3s/hmi-launcher/kustomization.yaml     # 되돌릴 커밋 찾기
git revert <커밋>                                                    # newTag·digest 가 이전 값으로
# → PR → develop 머지 → OutOfSync → sync
```

이전 이미지가 보드에 남아 있으면 pull 없이 바로 교체된다.

### 8-4. 주의

- **sync 는 "새 버전 배포" 가 아니라 "git 상태로 맞추기" 다.** 버전을 바꾸는 것은 git 커밋이다.
- 보드에서 `kubectl set image`·수동 `docker run` 으로 바꾸지 않는다 — git 과 어긋나 다음 sync 에 되돌아가거나
  git 이 낡은 채로 남는다(2026-12 hmi-launcher 사례).
- `operationState.phase` 는 **마지막 작업** 결과다. sync 직후 이전 `Succeeded` 가 잠깐 보일 수 있다.
- 실측: sync 요청 → 차량 Deployment 갱신 1.4 s, `Synced/Healthy` 8.7 s(이미지 pull 포함).

---

## 9. (선택) Argo CD 이미지 사내 미러

차량이 quay.io·public.ecr.aws 에 못 닿으면 upstream 이미지를 **digest 그대로** 복사한다(빌드 아님).

```bash
docker login registry.obigo.com -u ossuser
scripts/argocd-images-mirror.sh                    # images.txt → registry.obigo.com/oss/mirror/… (멱등)
scripts/argocd-images-mirror.sh --check            # 없거나 다르면 exit 3
MIRROR=registry.obigo.com/oss/mirror deploy/vehicle-k3s/argocd-agent/render.sh   # → 커밋
# ext 이미지 재빌드 → 보드에서 §4 재실행
```

순서는 **미러 → 렌더**. 거꾸로면 `ImagePullBackOff`. 세부는 `ota-pull-argocd-agent.md` §3-4.

---

## 10. 점검 명령 모음

| 대상 | 명령 | 정상 |
|---|---|---|
| 차량 k3s 기준 | `oss-vehicle-setup.sh k3s --role server --tls-san <IP> --check` | exit 0 |
| 노드 | `sudo k3s kubectl get nodes` | server·agent Ready |
| 차량 argocd | `sudo k3s kubectl -n argocd get pods -o wide` | 4 개 Running, server 노드 |
| agent 설치 기준 | `oss-vehicle-setup.sh argocd-agent --hub cd.obigo.com:8443 --check` | exit 0 |
| hub 연결 | agent 로그 `Connected to` | 최근 줄이 연결 |
| 등록·인증서 | `scripts/argocd-agent-register.sh … --check` | 만료일 표시, exit 0 |
| 앱 상태 | hub `get applications -l argocd-agent=true` | Synced/Healthy (또는 의도한 OutOfSync) |
| 워크로드 | `sudo k3s kubectl get deploy -A` | READY, tracking-id 주석 있음 |

---

## 11. 트러블슈팅

| 증상 | 원인 | 조치 |
|---|---|---|
| agent `handshake failed: EOF` | hub netpol 이 8443 을 막음 | `principal-grpc-netpol.yaml` 적용 확인 (§2-2 렌더) |
| agent `Auth failure` / 인증서 오류 | 인증서 없음·만료·CA 불일치 | `argocd-agent-register.sh --check` → 재실행 |
| hub UI(443) 끊김 | principal Service 가 443 LoadBalancer | 렌더 결과(ClusterIP 8443)로 다시 적용 |
| hub 에 앱이 안 보이거나 차량에 전파 안 됨 | 라벨 `argocd-agent=true` 누락, `destination.server` 사용, project destinations 누락 | §6-3·§6-4 확인 |
| 차량에서 `ComparisonError` (git) | repo 시크릿이 project 범위가 아니거나 라벨 없음 | §6-2 |
| `ImagePullBackOff` | 외부 registry 불가·ECR 429·미러 순서 | §9 미러 또는 프리로드. 429 는 대기 |
| 앱이 `Unknown` 으로 남음 | k3s 재시작 뒤 상태 미갱신 | Application 에 `argocd.argoproj.io/refresh=hard` 주석 |
| OTA Manager 무응답 | 토큰 주입 경로 누락 / OtaManager 꺼짐 | `argocd-account-token-guide.md` §7.3, core 프로세스 확인 |
| `agent create` 거부 | hub 에 같은 이름 클러스터 | 옛 클러스터 시크릿 정리 후 재등록 |
| AGL agent 재시작 루프 `--token is required` | `k3s-agent.service.env` 는 이 이미지에서 안 읽힘 | 조인 정보는 `/etc/rancher/k3s/config.yaml` (§3-3 스크립트가 쓴다) |

---

## 12. 정기 관리

| 항목 | 만료/주기 | 조치 |
|---|---|---|
| hub kubeadm 인증서 | 1 년 — 다음 2027-12-03 | `kubeadm certs renew all` (2026-11 만료로 한 달 멈춘 적 있음) |
| principal·resource-proxy·vehicle 인증서 | 2028-12-02 (CA 2036) | `argocd-agent-register.sh --cert-days 730` 재실행 / `pki issue … --upsert` |
| OTA Manager 토큰 | 2027-10-15 | §7 재발급 → 화면에서 교체 |
| 운영 PKI | — | 지금은 argocd-agentctl 자체 CA("DO NOT USE IN PRODUCTION") — 양산 전 교체 필요 |
| 버전 업 | 필요 시 | agent 는 hub·차량 **같은 버전**, Argo CD 는 agent 지원 계열(v0.11 → 3.6) 안에서만 |
