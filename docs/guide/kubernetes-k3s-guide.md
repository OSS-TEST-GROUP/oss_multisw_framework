# Kubernetes(k3s) 가이드 — 차량 보드 운영 레퍼런스

> 작성일: 2026-10-22
> 대상 독자: MMF/HMI 개발자, 보드 운영·인프라 담당. **k8s 를 처음 다루는 사람 기준**으로 적었다.
> 범위: 이 프로젝트에서 k3s 를 **어떻게 설치·설정·운영·진단하는가**. 개념 → 설정 → 변환 규칙 →
>       운영 명령 → 트러블슈팅 순서.
> 관련 문서 (중복을 피하려고 역할을 나눠 두었다):
> - `deploy/k3s/README.md` — **이 저장소의 매니페스트** 자체(앱별 구성, 등재 현황)
> - `docs/guide/argocd-account-token-guide.md` — ArgoCD 계정·토큰·Application 등록
> - `docs/guide/ota-deployment-target-architecture.md` — 왜 차량 k3s 인가(결정 기록)
> - `docs/guide/integration-test-procedure-guide.md` §2.0.2 — 이미지 플래싱 후 노드 역할 설정

---

## 0. 30초 요약

- 차량 1대 = **k3s 클러스터 1개**. 새 차량의 server 구축 순서는 §2-1.
- 차량 안의 **argocd-agent** 가 hub(`<HUB_DOMAIN>`:8443)로 먼저 접속해 **pull** 방식으로 매니페스트를
  받아 적용한다. hub 가 차량 6443 에 직접 들어오지 않는다 (§8-2). 차량에서 hub 방향 아웃바운드만 열면 된다.
- **이미지는 ArgoCD 가 아니라 보드의 containerd 가 받는다.** ArgoCD 는 매니페스트만 적용한다.
- autoware 파티션은 DDS 때문에 **`hostNetwork` + `hostPID` + `privileged`** 로 돈다. 일반적인
  k8s 워크로드와 다르니, "왜 이렇게 특권이 많냐"는 질문에는 §4 를 보여주면 된다.
- 가장 많이 당한 함정 3 개: **`command` vs `args`**(§4-1), **Namespace 는 cluster-scoped**(§7-2),
  **Pod Running ≠ 동작 중**(§7-3).

---

## 1. k3s 가 k8s 와 다른 점 (알아야 하는 것만)

k3s 는 Rancher 가 만든 **경량 Kubernetes 배포판**이다. API 는 표준 k8s 와 같으므로 `kubectl`
지식은 그대로 쓰인다. 실무에서 걸리는 차이는 다음 네 가지다.

| 항목 | 표준 k8s | k3s | 실무 영향 |
|---|---|---|---|
| 컨테이너 런타임 | 보통 containerd (docker 아님) | **containerd 내장** | `docker ps` 로 Pod 컨테이너가 안 보인다. `k3s ctr` 를 쓴다 |
| 설치 형태 | 컴포넌트 다수 | **단일 바이너리 + systemd 유닛 1개** | `systemctl status k3s` 하나로 끝 |
| 레지스트리 설정 | containerd `config.toml` 직접 | **`/etc/rancher/k3s/registries.yaml`** | `config.toml` 을 직접 고치면 **재시작 때 덮어써진다** (§3-2) |
| 기본 애드온 | 없음 | traefik·servicelb·local-path·metrics-server **자동 설치** | 차량 보드엔 불필요한 게 섞인다 (§3-1) |

> **server 와 agent 는 같은 바이너리다.** 역할은 실행 인자(`k3s server` / `k3s agent`)와 유닛
> 이름(`k3s.service` / `k3s-agent.service`)으로만 갈린다. 그래서 보드 이미지에는 역할 구분 없이
> k3s 만 넣고, 역할은 프로비저닝에서 정한다.

---

## 2. 노드 설치와 역할 설정

보드 이미지에는 k3s 바이너리(**`v1.28.7+k3s1` 고정**)와 server/agent 유닛이 **모두** 들어 있고
**둘 다 비활성(disabled)** 으로 출하된다. 부팅만으로는 k3s 가 뜨지 않는다.

### 2-0. 여러 보드에 맞추기 — `scripts/k3s-node-setup.sh` (권장)

아래 §2 의 수동 절차와 §3-1 의 `config.yaml` 을 **보드 N 대에 같은 결과로** 적용하는 스크립트다.
운영자 PC 에서 ssh 로 돌리고, 몇 번 돌려도 같은 결과가 나온다(멱등).

```bash
S=scripts/k3s-node-setup.sh

# 먼저 무엇이 다른지만 본다 — 아무것도 바꾸지 않는다. 다르면 exit 3
$S --role server --host beyhpc@172.16.10.151 --check
$S --role agent  --host root@<보드IP> --server-host beyhpc@172.16.10.151 --check

# 무엇을 바꿀지 출력만
$S --role agent  --host root@<보드IP> --server-host beyhpc@172.16.10.151 --dry-run

# 적용
$S --role agent  --host root@<보드IP> --server-host beyhpc@172.16.10.151
```

| 노드 상태 | 스크립트 동작 |
|---|---|
| 미설치 (바이너리 없음) | **멈춘다** — 설치는 보드 이미지의 몫이다 |
| 설치·비활성 (이미지 출하 상태) | 설정을 먼저 쓰고 `enable --now` — **재시작 없음** |
| 가동 중 | 설정이 바뀐 경우에만 재시작 (API 가 잠깐 끊긴다) |

- **join 토큰은 파일로 남지 않는다** — server 의 `node-token` 을 읽어 agent 의
  `/etc/rancher/k3s/config.yaml`(0600, `server:`·`token:`)로 바로 흘려 쓴다. 운영자 PC 에도
  저장하지 않는다. 쓴 뒤 0 바이트면 멈춘다(ssh 가 stdin 을 먹어 빈 파일이 쓰인 적이 있다).
- **명령 종료 코드를 믿지 않는다** — 적용 후 유닛이 active 인지, server 에서 노드가 Ready 인지
  직접 확인하고, 아니면 최근 로그를 보여주고 exit 6.
- **버전 스큐를 막는다** — server 와 semver 핵심(`vX.Y.Z+k3sN`)이 다르면 drift 로 보고한다.
  Yocto 소스 빌드는 `v1.28.7+k3s1+git051b14b…` 처럼 `+git<sha>` 를 덧붙이므로 그 부분은
  떼고 비교한다(괄호 안 업스트림 커밋이 같으면 같은 소스다).
- 역할 유닛이 **둘 다 enabled** 면 멈춘다 — 한 노드는 한 역할만 가진다.

> ⚠️ **Yocto(AGL) 빌드의 k3s 는 업스트림과 세 군데가 다르다** (63 실측 2026-10-25):
> - `k3s kubectl` 하위 명령이 깨져 있다(`unknown command "kubectl" for "kubectl"`). **`/usr/local/bin/kubectl`
>   링크로 부른다** — get.k3s.io 설치본에도 같은 링크가 있어 스크립트는 링크를 쓴다.
> - 유닛이 시스템 containerd 에 묶여 있지만(`Requires=containerd.service`) 워크로드는 **k3s 내장 containerd**
>   (`/run/k3s/containerd`, k3s 프로세스의 자식)가 돌린다 — 이미지 저장소도 docker 와 따로다(63 실측 2026-10-27,
>   예전 판의 "시스템 containerd 공유" 는 틀렸다). 다만 `k3s-killall.sh` 는 모든 `containerd-shim` 을 `kill -9`
>   해 **docker 컨테이너까지 죽인다** — HMI 보드에서 쓰지 말 것.
>   `systemctl restart k3s` 는 docker 컨테이너에 영향이 없다.
> - kube-router 가 쓰는 iptables 확장(physdev·NFLOG)이 커널에 없어 네트워크 정책 컨트롤러가 실패를
>   반복한다 → server 설정에 `disable-network-policy: true` (스크립트 기준값에 포함).

> ⚠️ **`which k3s` 로 설치 여부를 판단하지 말 것.** AGL 보드의 root ssh PATH 는
> `/usr/bin:/bin:/usr/sbin:/sbin` 이라 `/usr/local/bin/k3s` 가 있어도 안 보인다. 그걸 보고
> "k3s 미설치" 로 오판한 적이 있다(63 보드, 2026-10-24). 스크립트는 절대경로로 확인한다.

**실측 (2026-10-24)**

| 보드 | 역할 | `--check` 결과 |
|---|---|---|
| 151 | server | 가동 중 · 버전 `v1.28.7+k3s1 (051b14b2)` · 2026-10-27 표준 config 적용(traefik/servicelb/netpol 비활성) → "기준과 일치" |
| 63 (AGL) | **agent** | 10-25 agent → 같은 날 독립 server(결정 B) → **2026-10-27 다시 agent**(차량당 클러스터 1 개 — `ota-deployment-target-architecture.md` §2.7). KillMode drop-in 적용, Ready |

> ⚠️ **Yocto 의 `k3s-agent.service` 는 `KillMode=control-group` 이다.** agent 를 재시작하면 그 노드의
> 워크로드 컨테이너가 전부 죽는다 — server 가 닿지 않으면 agent 가 다시 뜨지 못하므로 HMI 런처라면
> 화면이 검게 남는다(63 실측 2026-10-27). 스크립트가 `/etc/systemd/system/k3s-agent.service.d/10-killmode.conf`
> 로 `KillMode=process` 를 맞춘다(server 유닛·get.k3s.io 유닛과 같은 값). 수정 후엔 151:6443 을 막고
> agent 를 재시작해도 런처가 같은 PID 로 남았고, 재연결 때 kubelet 이 그대로 넘겨받았다.
>
> **agent 로 쓰는 AGL 보드가 있으면 server 에 `disable-network-policy: true` 가 필요하다.** 이 값은
> server 옵션인데, NetworkPolicy 컨트롤러는 agent 에서도 돌고 AGL 커널에 그 iptables 확장이 없다.

> **조인하면 DaemonSet 이 새 노드에도 뜬다.** k3s 의 `svclb-traefik` 가 63(HMI 보드)에 배치돼
> 80/443 을 잡으려 했다. servicelb 는 라벨 `svccontroller.k3s.cattle.io/enablelb=true` 가 붙은
> 노드가 하나라도 있으면 그 노드에만 뜨므로, 151 에 라벨을 붙여 재시작 없이 151 로 되돌렸다:
> `k3s kubectl label node beyhpc svccontroller.k3s.cattle.io/enablelb=true`.
> (§3-1 대로 servicelb 자체를 끄면 이 라벨은 필요 없다.)

```bash
# ── server 로 쓸 때 (예: 151) ──────────────────────────────────────────
sudo systemctl enable --now k3s

# ── agent 로 합류시킬 때 (예: 81) ─────────────────────────────────────
# ⭐ AGL HMI 보드(v0.3.0 Yocto 이미지부터)는 아래 대신:
#    /etc/oss/k3s-token(0600) 배치 → oss-provision --k3s-agent <server-IP>
#    (oss_hmi_app/docs/board/flashing-setup.md 3-1절, 재플래싱 보드 재조인 실측은 3-2절). 아래는 수동 절차다.
# 🔒 join 토큰과 server 주소는 **이미지에 넣지 않는다**. 유출 시 회수가 불가능하고
#    모든 보드가 같은 토큰을 갖게 된다. 보드에서 주입한다.
# 조인 정보는 /etc/rancher/k3s/config.yaml 에 쓴다 — k3s 본체가 직접 읽으므로 유닛 패키징과 무관하다.
# ⚠️ get.k3s.io 식 /etc/systemd/system/k3s-agent.service.env 는 **이 Yocto 이미지에선 읽히지 않는다**
#    (유닛에 EnvironmentFile= 이 없다 → "--token is required" 로 재시작 루프. 63 보드 실측 2026-10-25).
sudo mkdir -p /etc/rancher/k3s
sudo tee /etc/rancher/k3s/config.yaml >/dev/null <<'YAML'
server: https://172.16.10.151:6443
token: <server 의 /var/lib/rancher/k3s/server/node-token 값>
YAML
sudo chmod 600 /etc/rancher/k3s/config.yaml
sudo systemctl enable --now k3s-agent

# ── 검증 ──────────────────────────────────────────────────────────────
systemctl is-enabled k3s k3s-agent    # 역할에 맞는 하나만 enabled 여야 한다
/usr/local/bin/k3s --version          # server 와 같은 계열인지
ssh <server> 'k3s kubectl get nodes'  # Ready 로 보이면 합류 완료
```

> ⚠️ **버전을 한쪽만 올리지 않는다.** server 와 스큐가 생기면 합류가 깨진다. 올릴 때는 양쪽을
> 함께 올린다.

> ⚠️ **151 의 k3s 는 `get.k3s.io` 수동 설치본이다**(§2-1 ①). 재플래싱하면 사라진다. 양산·재현성을
> 위해서는 보드 이미지에 포함되어야 한다(업체 요청 사항:
> `ota-deployment-target-architecture.md` §2.5.4).

### 2-1. server 새로 구축 — 설치부터 운영 투입까지 (새 차량)

차량 1 대 = 클러스터 1 개라 **차량마다 server 보드 1 대에 한 번** 하는 일이다. 151(Ubuntu 22.04
arm64)이 이 순서로 구성된 기준 노드다. Yocto(AGL) 보드는 k3s 가 이미지에 들어 있으므로 ① 을
건너뛰고 ② 부터 한다.

| 단계 | 무엇을 | 어떻게 | 어디서 |
|---|---|---|---|
| ① | k3s 설치 (버전 고정, 아직 기동하지 않음) | `get.k3s.io` | server 보드 (sudo) |
| ② | 노드 설정 + 기동 | `scripts/k3s-node-setup.sh --role server` | 운영자 PC (ssh) |
| ③ | 포트·인증서 주소 확인 | ufw / `tls-san` | server 보드 |
| ④ | 네임스페이스 `adsw`, `hmi` | `kubectl create ns` | server 보드 |
| ⑤ | adsw_manager 읽기 전용 계정 | `scripts/adsw-observer-kubeconfig.sh` | 운영자 PC (ssh) |
| ⑥ | HMI 보드 agent 조인 | `scripts/k3s-node-setup.sh --role agent` | 운영자 PC (ssh) |
| ⑦ | OTA(pull 형) — argocd-agent 설치·등록 + Application | `oss-vehicle-setup.sh argocd-agent`, `scripts/argocd-agent-register.sh` | server 보드(root) + 운영자 PC — **hub 관리자 kubeconfig** |
| ⑧ | 워크로드 모드를 k3s 로 | 런처 Settings → Workload Mode | HMI 화면 |

#### ① 설치

```bash
# server 보드에서. 버전은 Yocto 보드와 같은 v1.28.7+k3s1 로 고정한다 (버전 스큐 → 조인 실패)
curl -sfL https://get.k3s.io | sudo INSTALL_K3S_VERSION=v1.28.7+k3s1 INSTALL_K3S_SKIP_START=true \
  sh -s - server --write-kubeconfig-mode 644
```

- **`INSTALL_K3S_SKIP_START=true`** — 설정(②)을 쓰기 전에 기동하면 traefik·servicelb 가 먼저 깔려
  지우는 일이 생긴다. 유닛은 enabled 로 설치되고, ② 의 스크립트가 설정을 쓴 뒤 띄운다.
- **`--write-kubeconfig-mode 644`** — 151 과 같다. 일반 계정(`beyhpc`)이 sudo 없이 `kubectl` 을
  쓰게 하는 값이고, 이 문서와 스크립트의 `ssh beyhpc@<server> /usr/local/bin/kubectl …` 이 이것을
  전제한다. ⚠️ admin kubeconfig(`/etc/rancher/k3s/k3s.yaml`)를 **보드의 모든 계정이 읽는다** —
  여러 사람이 로그인하는 보드면 이 옵션을 빼고(0600) 쓸 계정에 `~/.kube/config` 로 복사한다.
- 설치 결과: `/usr/local/bin/{k3s,kubectl,crictl,k3s-killall.sh,k3s-uninstall.sh}`, 유닛 `k3s.service`
  (`KillMode=process`). `k3s-uninstall.sh` 는 **클러스터 데이터까지 지운다** — 재설치 때만 쓴다.
- **외부망이 없을 때**: GitHub 릴리스 `v1.28.7+k3s1` 에서 `k3s-arm64`, `k3s-airgap-images-arm64.tar.zst`,
  그리고 `get.k3s.io` 의 `install.sh` 를 받아 옮긴 뒤
  ```bash
  sudo install -m 755 k3s-arm64 /usr/local/bin/k3s
  sudo mkdir -p /var/lib/rancher/k3s/agent/images
  sudo cp k3s-airgap-images-arm64.tar.zst /var/lib/rancher/k3s/agent/images/
  sudo INSTALL_K3S_SKIP_DOWNLOAD=true INSTALL_K3S_SKIP_START=true sh install.sh server --write-kubeconfig-mode 644
  ```

#### ② 노드 설정 + 기동

```bash
S=scripts/k3s-node-setup.sh
$S --role server --host beyhpc@<server IP> --dry-run   # 무엇을 쓸지
$S --role server --host beyhpc@<server IP>             # config.yaml 작성 → enable --now
$S --role server --host beyhpc@<server IP> --check     # "기준과 일치" 여야 한다
```

- ssh 계정이 root 가 아니면 **비밀번호 없는 sudo**(`sudo -n`)가 필요하다 (151 의 `beyhpc` 는 된다).
- 쓰는 설정은 §3-1 의 `config.yaml` — traefik·servicelb 비활성 + `disable-network-policy: true`
  (AGL agent 가 붙으면 필요하다, §2 주의).
- 확인: `kubectl get nodes` 에 server 가 `Ready`, `kubectl get pods -n kube-system` 에 coredns ·
  local-path-provisioner · metrics-server 만 있으면 된다.

#### ③ 포트 · 인증서 주소

| 포트 | 누가 쓰나 |
|---|---|
| `6443/tcp` | agent 조인, 운영자 kubectl (pull 형에서는 hub 가 이 포트로 들어오지 않는다) |
| `10250/tcp` | kubelet — `kubectl logs/exec` |
| `8472/udp` | flannel VXLAN — 노드 간 Pod 네트워크 |

방화벽을 켠 보드면 위 세 포트를 연다 (`sudo ufw allow 6443/tcp` …).
k3s 서버 인증서에는 보드 IP 가 자동으로 들어간다. 운영자가 **다른 주소**(NAT·DNS 이름)로 접속한다면
`config.yaml` 에 `tls-san: [<그 주소>]` 를 더해야 하는데, 그러면 ② 스크립트 기준값과 달라지므로
스크립트의 `SERVER_CONFIG` 도 같이 고친다.

#### ④ 네임스페이스

```bash
/usr/local/bin/kubectl create ns adsw
/usr/local/bin/kubectl create ns hmi
```

ArgoCD project 가 Namespace(cluster-scoped) 생성을 막고 `CreateNamespace` 도 쓰지 않으므로
(§7-2, §8-2) **보드에서 미리 만든다.**

#### ⑤ adsw_manager 읽기 전용 계정

```bash
scripts/adsw-observer-kubeconfig.sh --host <user>@<server IP> \
  --out /opt/mmf/adsw/adsw-observer.kubeconfig
```

ext-ros2 의 adsw_manager 가 k3s 워크로드 상태를 보는 계정이다.
저장 위치는 `${SAVED_REGISTRY_BACKUP}` 디렉토리(예: `/opt/mmf/adsw`)다 — compose 가 그 디렉토리를
컨테이너 `/config` 로 마운트하므로 컨테이너 안 경로는 `/config/adsw-observer.kubeconfig` 가 된다.
env 파일에 `OSS_KUBECONFIG=/config/adsw-observer.kubeconfig` 를 추가하면 compose 가 `KUBECONFIG`
환경변수로 컨테이너에 넘긴다 (`deploy/k3s/README.md` §6-3).

#### ⑥ HMI 보드 agent 조인

```bash
scripts/k3s-node-setup.sh --role agent --host root@<HMI 보드 IP> --server-host beyhpc@<server IP>
```

§2-0 그대로다. join 토큰은 server → agent 로 바로 흘러가고 파일로 남지 않는다. AGL 보드의
`KillMode=process` drop-in 도 이 스크립트가 맞춘다.

#### ⑦ OTA 등록 (pull 형 — argocd-agent)

2026-12-03 부터 push 형(ArgoCD → 차량 6443)은 쓰지 않는다. 차량이 hub(cd.obigo.com:8443)로 먼저 접속한다.
자세한 절차·배경은 `docs/guide/ota-pull-argocd-agent.md`.

```bash
# server 보드에서 (MMF extension 이 /opt/mmf/k3s 에 번들을 둔다)
sudo /opt/mmf/k3s/oss-vehicle-setup.sh argocd-agent --hub cd.obigo.com:8443
# 운영자 PC 에서 — hub 에 agent 등록 + 차량에 mTLS 인증서
scripts/argocd-agent-register.sh --vehicle vehicle-NN --server-host beyhpc@<server IP> --hub-context <cd.obigo.com ctx>
# hub 에서 Application: destination.name=vehicle-NN, 라벨 argocd-agent=true, project partner
```

- 앱 이름 = `deploy/k3s/` 디렉토리 이름 = ota_client 가 등록하는 앱 이름 (`deploy/k3s/README.md` §2).
  ArgoCD 하나에 여러 차량을 붙이면 앱 이름이 겹치므로, 차량이 둘 이상이 되면 이름 규칙부터 정한다.
- 등록은 sync 하지 않는다. 첫 sync 는 OTA Manager 또는 ArgoCD UI 에서 한다.

#### ⑧ 워크로드 모드를 k3s 로

보드 기본 모드는 **docker** 다. 런처 Settings → **Workload Mode → k3s** 를 누르면 두 보드의
`/opt/mmf/config/domain.env` 에 `OSS_WORKLOAD_MODE=k3s` 가 써지고 adsw_manager 가 k3s 워크로드로
넘긴다 (§8-3).

> ⚠️ **모드 선택이 재시작 후에도 유지되려면** compose 스택에 `docker-compose-domain-host.override.yaml`
> 이 포함되어야 한다. 이 파일이 없으면 `/opt/mmf/config` 가 마운트되지 않아 모드 변경이 컨테이너
> 레이어 안에만 남고, 컨테이너 재생성 시 초기화된다 (§8-3 "바꾸는 법" 참조).

#### 다 됐는지 확인

```bash
scripts/k3s-node-setup.sh --role server --host beyhpc@<server IP> --check     # 기준과 일치
ssh beyhpc@<server IP> /usr/local/bin/kubectl get nodes                        # server·agent Ready
ssh beyhpc@<server IP> "/usr/local/bin/kubectl get deploy -A -o custom-columns=NS:.metadata.namespace,NAME:.metadata.name,READY:.status.readyReplicas,ARGO:.metadata.annotations.argocd\.argoproj\.io/tracking-id"
```

마지막 명령의 `ARGO` 열은 첫 sync 뒤에 채워진다 — 채워져 있으면 ArgoCD 가 관리하는 것이다.

---

## 3. 노드 설정 — `/etc/rancher/k3s/` 아래 두 파일

k3s 의 노드 설정은 사실상 이 두 파일이 전부다.

| 파일 | 용도 | 151 현재 |
|---|---|---|
| `config.yaml` | k3s 자체 기동 옵션 (애드온 비활성 등) | §3-1 기준값 적용됨 (2026-10-27, `k3s-node-setup.sh`) |
| `registries.yaml` | 레지스트리 인증·미러·자체서명 인증서 | **없음** → §3-2, 지금은 불필요 |

### 3-1. 불필요한 기본 애드온 끄기 — `config.yaml`

k3s 는 기본으로 ingress(traefik)와 LoadBalancer(servicelb)를 설치한다. **차량 보드에는 둘 다
필요 없고**, traefik 이 호스트 80/443 을 점유하므로 `hostNetwork` 워크로드와 다툴 소지가 있다.

```bash
sudo tee /etc/rancher/k3s/config.yaml >/dev/null <<'YAML'
disable:
  - traefik
  - servicelb
YAML
sudo systemctl restart k3s

# 확인
k3s kubectl get pods -n kube-system     # traefik / svclb-traefik 이 사라졌는지
k3s kubectl get pods -n adsw            # 워크로드가 그대로 Running 인지
```

- 이미 설치된 traefik 은 HelmChart CR 로 깔려 있어 남을 수 있다 →
  `k3s kubectl -n kube-system delete helmchart traefik`
- `metrics-server`(=`kubectl top`), `local-path-provisioner`(=PVC)는 남겨도 무해하다.
- `systemctl restart k3s` 는 API 서버를 잠깐 내린다. 그 사이 ArgoCD sync 는 실패하므로 재시작
  후 다시 sync 한다. 컨테이너는 보통 살아남지만 **재시작 후 워크로드 상태를 반드시 확인**한다.

### 3-2. 레지스트리 — `registries.yaml`

k3s 가 이 파일을 읽어 containerd 설정을 **자동 생성**한다. `config.toml` 을 직접 고치면
**재시작 때 덮어써진다.**

```yaml
# /etc/rancher/k3s/registries.yaml
configs:
  "registry.obigo.com":            # ① 사설 레지스트리 인증
    auth:
      username: ossuser
      password: <비밀번호 또는 로봇 계정 토큰>
  "registry.local:5000":           # ③ 자체서명 인증서
    tls:
      ca_file: /etc/rancher/k3s/ca.crt

mirrors:
  "ghcr.io":                       # ② 미러 — 매니페스트는 ghcr.io 그대로 두고 사내에서 받게 한다
    endpoint:
      - "https://registry.obigo.com/v2/ghcr-proxy"
```

```bash
sudo chmod 600 /etc/rancher/k3s/registries.yaml   # 자격증명 포함 시 필수
sudo systemctl restart k3s                        # agent 노드면 k3s-agent
sudo grep -A5 registry /var/lib/rancher/k3s/agent/etc/containerd/config.toml   # 반영 확인
```

**언제 필요한가** — 지금(2026-10-22) 151 에는 없고, 그래도 동작한다. autoware 파티션 3 개가
**public `ghcr.io`** 라 containerd 가 그대로 받기 때문이다. 아래 둘 중 하나가 생기면 설정한다:

- `registry.obigo.com` 의 `oss-mmf-core` / `oss-mmf-ext-ros2` 를 k3s 로 올릴 때 (①)
- 차량 외부망이 막힐 때 (② 미러, 또는 §3-3 프리로드)

### 3-3. 에어갭(외부망 없음) — 이미지 프리로드

```bash
# (a) 부팅 때마다 자동 적재 — 재부팅 후에도 유지된다
sudo mkdir -p /var/lib/rancher/k3s/agent/images/
docker save ghcr.io/oss-test-group/autoware-partition:adsw-decision \
  | sudo tee /var/lib/rancher/k3s/agent/images/autoware-decision.tar >/dev/null
sudo systemctl restart k3s

# (b) 즉시 적재 — 재시작 불필요, 다만 일회성(재플래싱하면 사라진다)
docker save <image> | sudo k3s ctr images import -
```

---

## 4. docker → k8s 변환 규칙

기존 `saved-service-list.yaml` 의 docker 인자를 k8s 필드로 옮기는 규칙. **새 앱을 추가할 때
이 표를 따른다.**

> #### ⚠️ 반드시 자기 환경 값으로 바꿀 항목
>
> `deploy/k3s/` 의 매니페스트에는 Obigo 내부 환경 기준 값이 들어 있다.
> 새 보드·새 차량에 적용하기 전에 아래 필드를 찾아 교체한다.
>
> | 필드 | 위치 (파일) | 현재 값(Obigo 내부 기준) | 교체 방법 |
> |---|---|---|---|
> | `nodeSelector: kubernetes.io/hostname` | `deploy/k3s/<앱>/deployment.yaml` | `beyhpc` (server 노드 호스트명) | `kubectl get nodes --show-labels` 로 자기 노드 호스트명 확인 후 교체 |
> | `hostPath.path` (맵 경로) | `deploy/k3s/autoware-*/deployment.yaml` | `/home/beyhpc/autoware_map` | 보드에 실제로 맵이 있는 경로로 교체 |
> | `sourceRepos` / `repoURL` | AppProject·Application (ArgoCD 에서 직접 생성) | `git@github.com:obigo-gov/oss_multisw_framework.git` | 자기 조직 저장소 URL |
> | `destinations.name` | AppProject (ArgoCD 에서 직접 생성) | `vehicle-01` | argocd-agent 등록 시 사용한 차량 이름 |
>
> 변경 후 `kubectl kustomize deploy/k3s/<앱 디렉토리>` 로 렌더 결과를 확인한다.

| docker | k8s (Pod spec) | 이유 |
|---|---|---|
| `--network host` | `hostNetwork: true` + `dnsPolicy: ClusterFirstWithHostNet` | **DDS 는 호스트 네트워크여야 한다.** flannel 오버레이를 타면 멀티캐스트 디스커버리가 끊긴다 |
| `--pid=host` | `hostPID: true` | `launch_ros_<PID>` 노드명을 유일하게 만들어 autoware `duplicated_node_checker` 중복 경고 제거 |
| `--ipc=host` | `hostIPC: true` | 공유메모리 전송을 호스트와 공유할 때 |
| `-e KEY=V` | `env: [{name, value}]` | — |
| `-v /dev/shm:/dev/shm` | `hostPath` volume | Fast-DDS 공유메모리 — 호스트와 같은 세그먼트를 봐야 한다 |
| `-v <host>:<ctr>` | `hostPath` volume (`readOnly` 권장) | **보드별 경로가 다르다**(§7-4) |
| `--privileged` | `securityContext.privileged: true` | host network/PID + 공유메모리 조합에 필요 |
| `--restart unless-stopped` | `restartPolicy: Always` (Deployment 기본) | — |
| **이미지 뒤 인자**(docker 의 CMD) | **`args:`** (❌ `command:` 아님) | §4-1 |

`replicas: 1` + `strategy: Recreate` 를 기본으로 한다 — 롤링 중 두 인스턴스가 동시에 뜨면 같은
`ROS_DOMAIN_ID` 에서 ROS 노드 이름이 충돌한다.

### 4-1. ⚠️ `command` 와 `args` 를 헷갈리면 안 된다

이 프로젝트에서 **가장 많이 시간을 날린 함정**이다.

| | docker | k8s |
|---|---|---|
| ENTRYPOINT 교체 | `--entrypoint` | **`command:`** |
| CMD(= 이미지 뒤 인자) | 이미지명 뒤 인자 | **`args:`** |

docker 에서 `docker run <image> /autoware/start_script/adsw-decision.sh` 는 **CMD** 를 주는
것이므로, k8s 에서는 **`args`** 로 옮겨야 한다. `command` 에 넣으면 이미지 ENTRYPOINT
(`/ros_entrypoint.sh`)를 덮어쓴다. 그 ENTRYPOINT 가 ROS 환경을 source 하고 있어서, 덮어쓰면:

```
ros2: command not found          → CrashLoopBackOff (실측 2026-10-20, 4 일간 방치됐다)
```

### 4-2. `args` 안에서 환경변수 치환 — `$(VAR)`

k8s 는 `command`/`args` 안의 **`$(ENV_NAME)`** 을 그 컨테이너의 env 로 치환한다(셸이 아니라
kubelet 이 한다 — `${VAR}` 나 `$VAR` 는 **안 된다**). 런타임에 바뀌는 값을 인자에 끼울 때 쓴다.

```yaml
env:
  - name: AUTOWARE_MAP_SET
    value: "sample-map-planning"        # ← 여기 한 줄만 바꾸면 맵이 교체된다
args:
  - ros2
  - launch
  - obigo_launch
  - sample_adsw_perception_run.launch.xml
  - map_path:=/autoware_map/$(AUTOWARE_MAP_SET)
  - rviz:=false
```

이렇게 해두면 **마운트는 부모 디렉토리 하나로 고정**하고(맵 세트가 전부 보인다), 어느 맵을
쓸지는 인자로 고른다. 맵 세트를 마운트에 박으면 교체할 때마다 볼륨을 바꿔야 한다.

> **`$(VAR)` 에는 기본값 문법이 없다.** "오버라이드가 있으면 그것, 없으면 디폴트" 가 필요하면
> `args: [bash, -c, '... ${OVERRIDE:-$DEFAULT} ...']` 처럼 셸에 맡긴다(ENTRYPOINT 가 환경을
> source 한 뒤 `exec "$@"` 하는 이미지라면 bash 가 그 환경을 물려받는다). autoware 파티션이
> 실제로 이렇게 한다 — `deploy/k3s/README.md` §6-2.

### 4-3. ⚠️ 런타임에 바꾸는 값은 **ArgoCD 가 관리하지 않는 곳**에 둔다

ArgoCD 가 관리하는 리소스(git 에 있는 것)는 sync 때마다 git 상태로 되돌아간다. sync 정책이
Manual 이어도 **OTA 업데이트가 곧 sync** 이므로, `kubectl set env` / `kubectl edit` 으로 바꾼 값은
다음 OTA 때 조용히 사라진다(실측 2026-10-22).

운영자가 바꾸고 그 선택이 유지돼야 하는 값은 **git 에 없는 ConfigMap** 에 두고 Pod 가
`configMapKeyRef: {optional: true}` 로 읽게 한다. ArgoCD 는 자기가 만들지 않은 리소스를 건드리지
않는다. 값을 바꾼 뒤에는 `rollout restart` 대신 **Pod 를 지운다** — restart 는 Pod 템플릿에
애노테이션을 넣어 ArgoCD 가 OutOfSync 로 보게 만든다.

---

## 5. 이미지는 누가 가져오나 — **ArgoCD 가 아니라 containerd**

| 주체 | 하는 일 |
|---|---|
| ArgoCD | git 의 **매니페스트**를 클러스터에 적용한다. 이미지는 만지지 않는다 |
| kubelet / **containerd** | 매니페스트에 적힌 이미지 레퍼런스를 보고 **보드에서 직접 pull** 한다 |

따라서 **차량 보드가 레지스트리에 닿을 수 있어야 한다.** ArgoCD 가 대신 받아서 밀어주지 않는다.

### 5-1. ⚠️ 가변 태그 + `IfNotPresent` = 업데이트가 안 일어난다

`imagePullPolicy: IfNotPresent` 는 **같은 태그가 이미 있으면 받지 않는다.** 그래서 레지스트리의
`:adsw-decision` 을 새로 올려도 보드는 옛 이미지를 계속 쓴다. 게다가 GitOps 에서 가변 태그는
"git 은 안 바뀌었는데 내용이 달라지는" 상태라 sync·롤백이 의미를 잃는다.

→ **digest 로 고정**한다(2026-10-25 부터 모든 앱). `kustomization.yaml` 의 `images:` 에서 `newTag`(사람이
읽는 출처)와 `digest`(실제로 받는 것)를 같은 이미지로 함께 갱신한다. 렌더 결과는 `이름:태그@sha256:…`.

```yaml
# deploy/k3s/autoware-decision/kustomization.yaml
images:
  - name: ghcr.io/oss-test-group/autoware-partition     # 바꾸지 않는다 (deployment.yaml 의 이름과 같아야 치환)
    newTag: adsw-decision                               # ← 갱신
    digest: sha256:b5f7c6e6…                            # ← 갱신 (imagetools inspect 의 index digest)
```

수정 절차·렌더 확인·롤백은 `kubernetes-ota-setup-guide.md` §8.

### 5-2. 현재 받고 있는 이미지 확인

```bash
sudo k3s ctr images ls | awk '{print $1}' | grep autoware
```

---

## 6. 운영 명령 모음

k3s 는 `kubectl` 을 내장한다(`k3s kubectl`). 별도 설치 없이 쓸 수 있고, kubeconfig 는
`/etc/rancher/k3s/k3s.yaml` 이다.

```bash
# ── 상태 ──────────────────────────────────────────────────────────────
k3s kubectl get nodes -o wide
k3s kubectl get all -n adsw
k3s kubectl get pods -A --field-selector=status.phase!=Running   # 안 뜨는 것만

# ── 로그 / 진입 ───────────────────────────────────────────────────────
k3s kubectl logs -n adsw deploy/autoware-perception --tail=100
k3s kubectl logs -n adsw deploy/autoware-perception -f
k3s kubectl exec -n adsw deploy/autoware-perception -- bash -lc 'ros2 topic list'

# ── 왜 안 뜨는지 (Pending/ContainerCreating 진단의 1 순위) ─────────────
k3s kubectl describe pod -n adsw <pod>        # 맨 아래 Events 를 본다

# ── 재기동 / 롤백 ─────────────────────────────────────────────────────
k3s kubectl rollout restart -n adsw deploy/autoware-perception
k3s kubectl rollout undo    -n adsw deploy/autoware-perception
k3s kubectl rollout status  -n adsw deploy/autoware-perception

# ── 임시 값 변경 (GitOps 밖 — 다음 sync 때 되돌아간다) ────────────────
k3s kubectl set env -n adsw deploy/autoware-perception AUTOWARE_MAP_SET=KCity_map_251231

# ── ArgoCD 가 관리하는 것인지 확인 ────────────────────────────────────
k3s kubectl get deploy -n adsw -o jsonpath='{range .items[*]}{.metadata.name}{"\t"}{.metadata.annotations.argocd\.argoproj\.io/tracking-id}{"\n"}{end}'
```

> ⚠️ **`kubectl edit` / `set env` 로 고친 것은 영구적이지 않다.** ArgoCD 가 관리하는 리소스는
> 다음 sync 때 git 상태로 되돌아간다(그게 GitOps 의 요점이다). 영구 변경은 git 에 한다.

---

## 7. 트러블슈팅 — 실제로 겪은 것들

### 7-1. `CrashLoopBackOff` + `ros2: command not found`

`command:` 로 ENTRYPOINT 를 덮어썼다. → §4-1. `args:` 로 옮긴다.

### 7-2. sync 실패 — `Namespace is not permitted in project`

k8s 리소스는 **네임스페이스에 속하는 것(namespaced)** 과 **클러스터 전체 것(cluster-scoped)**
으로 나뉜다. `Namespace` 자체는 cluster-scoped 다.

ArgoCD AppProject 의 허용 목록은 **빈 값의 의미가 둘에서 반대**다:

| 필드 | 비어 있을 때 |
|---|---|
| `clusterResourceWhitelist` | **cluster-scoped 전면 금지** |
| `namespaceResourceWhitelist` | namespaced **전부 허용** |

→ 매니페스트에서 `namespace.yaml` 을 **빼고**, Application 에
`syncOptions: [CreateNamespace=true]` 를 켠다(UI 라면 **AUTO-CREATE NAMESPACE** 체크).

### 7-3. ⚠️ **Pod 가 `Running` 인데 동작하지 않는다**

가장 속기 쉬운 상태다. k8s 의 `RESTARTS` 는 **컨테이너의 메인 프로세스**가 죽을 때만 올라간다.
`ros2 launch` 처럼 **자식 노드를 여럿 띄우는** 워크로드는, 자식이 죽어도 런처가 살아 있으면
Pod 는 `Running` / `RESTARTS 0` 으로 멀쩡해 보인다.

```
$ k3s kubectl get pods -n adsw
autoware-perception-7b5649747-xqphv   1/1   Running   0   2d22h   ← 멀쩡해 보인다

$ k3s kubectl logs -n adsw deploy/autoware-perception | grep -i died
[ERROR] [rviz2-5]: process has died ... exit code -6                ← 실제로는 무한 재시작 중
```

→ **Pod 상태만 보지 말고 로그와 토픽을 확인한다.**

```bash
k3s kubectl logs -n adsw deploy/<app> | grep -iE "died|error|failed"
k3s kubectl exec -n adsw deploy/<app> -- bash -lc 'ros2 topic info /map/vector_map'
#   Publisher count: 0  → 아무도 발행하지 않는다 = 사실상 동작 안 함
```

### 7-4. `hostPath` 로 **부모 디렉토리**를 마운트해 생긴 문제

`-v /home/beyhpc/autoware_map:/autoware_map` 로 **맵 세트들의 부모**를 마운트하면, 컨테이너
안에서 `/autoware_map` 바로 아래에 맵 파일이 없고 디렉토리만 보인다:

```
/autoware_map/
  KCity_map_251231/        ← 실제 맵은 한 겹 더 안
  sample-map-planning/
  autoware_data/
```

맵 로더가 파일을 못 찾아 `/map/vector_map` publisher 가 0 이 된다.

→ **마운트는 부모 그대로 두고**(맵 전환을 위해 전부 보여야 한다) **인자로 맵 세트를 지정**한다:
`map_path:=/autoware_map/$(AUTOWARE_MAP_SET)` (§4-2).

### 7-5. `ContainerCreating` 에서 멈춤

대개 `hostPath` 경로가 **보드에 없는** 경우다. `describe pod` 의 Events 에 이유가 나온다.
`hostPath.type: DirectoryOrCreate` 는 없으면 만들어 주지만, **빈 디렉토리**가 생길 뿐이라
"마운트는 됐는데 데이터가 없는" 더 헷갈리는 상태가 된다.

### 7-6. 같은 `ROS_DOMAIN_ID` 에서 노드 이름 충돌

k3s 로 옮긴 워크로드와 **기존 docker 인스턴스가 동시에** 뜨면 같은 도메인(42)에서 ROS 노드가
중복된다. k3s 로 전환한 앱은 docker 쪽을 **정지 상태로 유지**한다. 매니페스트의
`strategy: Recreate` 도 같은 이유다(롤링 중 두 개가 겹치지 않게).

---

## 8. ArgoCD 와의 경계 (k8s 쪽에서 알아야 할 것)

- **매니페스트 ≠ Application.** 매니페스트는 git 안의 YAML(배포될 리소스), Application 은
  ArgoCD 안의 객체(배포 지시서: 어느 repo·어느 path → 어느 클러스터·어느 네임스페이스).
- **`sync` 는 "새 버전 배포" 가 아니라 "클러스터를 git 상태로 수렴"** 이다. git 이 그대로면
  sync 해도 아무 일도 안 일어나는 게 정상이다. 이미지를 바꾸고 싶으면 **git 의 태그를 바꾼다**.
- ArgoCD 가 관리 중인지는 리소스의 `argocd.argoproj.io/tracking-id` 애노테이션으로 확인한다
  (§6 명령). 이 애노테이션이 붙어 있으면 **ArgoCD 가 이 클러스터에 실제로 배포한 것**이다.
- 차량 등록은 §8-2 (pull 형, argocd-agent). OTA Manager 의 project role 토큰으로는 등록할 수 없다 —
  hub 관리자 kubeconfig 가 필요하다.

### 8-2. 차량을 OTA 대상으로 등록 — pull 형 (argocd-agent)

**2026-12-03 push 형 폐지.** 예전에는 ArgoCD 가 차량 k3s API(6443)로 직접 들어갔다
(`scripts/argocd-register-cluster.sh` 가 차량에 `argocd-manager` SA 를 심고 클러스터를 등록). 차량이
사내망 밖에 있으면 닿지 않아, 차량이 hub 로 먼저 접속하는 argocd-agent(managed 모드)로 바꿨다.
옛 등록(`vehicle-01` = 151:6443)과 223 의 `argocd-manager` SA·cluster-admin 바인딩은 지웠고 스크립트도 삭제했다.

| 단계 | 어디서 | 필요한 권한 |
|---|---|---|
| 1. 차량에 Argo CD(경량) + argocd-agent, hub 주소 설정 — `oss-vehicle-setup.sh argocd-agent --hub cd.obigo.com:8443` | server 보드 | 보드 root |
| 2. hub 에 agent 등록(`cluster-<차량>`, skip-reconcile) + 차량에 mTLS 클라이언트 인증서 — `scripts/argocd-agent-register.sh` | 운영자 PC | hub 관리자 kubeconfig + 보드 ssh |
| 3. Application: `destination.name: <차량>`, 라벨 `argocd-agent=true`, project `partner` (destinations 에 차량 이름) | hub | hub 관리자 |

차량 쪽에 인바운드 포트가 필요 없다(아웃바운드 hub:8443, git, 이미지 레지스트리만). 이미 kubectl 로 띄워 둔
워크로드를 넘겨받는 경우, `kubectl kustomize deploy/k3s/<app> | kubectl diff -f -` 가 비어 있으면 첫 sync 에서
Pod 가 재시작되지 않는다. 자세한 절차는 `docs/guide/ota-pull-argocd-agent.md`.

### 8-1. k3s 설정을 OTA Manager 가 맡으면 안 되는 이유

core 컨테이너는 `Privileged=true` 이지만 bind mount 가 `/dev/shm` 하나뿐이라 `/etc/rancher` 도
`kubectl`/`systemctl` 도 없다 — 지금은 물리적으로 불가능하고, 가능하게 하려면 호스트 systemd
제어권을 줘야 한다. 그러면:

1. **최소권한 붕괴** — "업데이트 실행자" 가 클러스터 자체를 바꿀 수 있는 주체가 된다. 토큰이
   오가는 rosbridge 는 인증 없는 `ws://` 다.
2. **부트스트랩 역설** — k3s 가 설정돼야 OTA 가 도는데 OTA 가 k3s 를 설정한다면 닭-달걀이다.
3. **정한 책임 분리와 불일치** — adsw_manager = docker·네이티브·k3s *관리* /
   ota_manager = k3s *업데이트만*.

→ k3s 설치·레지스트리·클러스터 등록은 **프로비저닝(이미지·보드 셋업) 책임**으로 유지한다.

---

### 8-3. k3s 우선 · docker 대체 — 클러스터가 없어도 워크로드를 띄운다

차량당 클러스터 1 개에서 agent 보드(63)는 server(151) 없이 부팅하면 kubelet 이 뜨지 못한다. 그때만
보드의 adsw_manager 가 docker 로 대신 띄운다. 151 의 autoware 도 같은 규약이다. 규약 원문은
`deploy/k3s/_components/workload-guard/guard.sh` 머리 주석, 설계·실측은
`ota-deployment-target-architecture.md` §2.7.

새 k3s 앱에 붙이려면:
1. kustomization 에 `components: [../_components/workload-guard]` + `replacements`(이미지 → `OSS_WORKLOAD_IMAGE`,
   hmi-launcher 의 것을 복사). replacements 를 component 안에 두면 `images` 보다 먼저 돌아 digest 가 빠진다.
2. 컨테이너 명령을 `/opt/oss-workload/guard.sh <원래 명령>` 으로 감싼다. 대체가 같은 스크립트·환경으로
   뜨게 하려면 `OSS_WORKLOAD_START`·`OSS_WORKLOAD_ENV` 를 준다(autoware 참고).
3. 보드 서비스 목록에 대체를 켠다 — AGL: `k3s_workload`/`k3s_grace_sec`/`entrypoint`/`workload_mode`,
   ROS2: `docker_fallback`/`fallback_grace_sec`/`entrypoint`/`workload_mode` + docker 인자.

**모드 선택 — `k3s` | `docker`** (2026-10-27). 우선순위:
**런처 Settings 의 모드** — Domain ID 와 같은 도메인 파일의 `OSS_WORKLOAD_MODE` 줄
(`/opt/mmf/config/domain.env`, 컨테이너 `/mmf-config/domain.env`) >
보드 환경 `OSS_WORKLOAD_MODE` > 서비스 목록 항목의 `workload_mode` > **`docker`(기본)**. k3s 는 명시한 보드만 쓴다.

> ⚠️ **`/opt/mmf/config/domain.env` 는 compose 스택에 `docker-compose-domain-host.override.yaml`
> 이 포함된 보드에서만 호스트에 유지된다.** 이 파일이 없으면 `/opt/mmf/config` 가 마운트되지 않아
> 모드 변경이 컨테이너 레이어 안에만 남고 재생성 시 초기화된다.

**바꾸는 법 — 런처 Settings → "Workload Mode"** (Domain ID 와 같은 방식):
1. 런처가 차량 컴퓨트(151)에 먼저 요청한다 — rosbridge 의 `/mmf/domain/set` 으로 `OSS_WORKLOAD_MODE=<모드>`,
   151 의 domain_agent 가 그쪽 `domain.env` 의 모드 줄을 쓰고 `/mmf/domain/state` 의 `file_mode=` 로 확인해 준다.
2. 그다음 자기 보드(63)의 `domain.env` 를 쓴다. 순서가 반대면 런처 자신이 먼저 내려가 요청을 못 보낼 수 있다.
3. 각 보드의 adsw_manager 가 **매 주기** 이 파일을 읽어 `<W>.mode` 로 Pod 에 알린다 — **컨테이너 재생성 없음**.
   domain.env 가 바뀌어 `oss-domain-apply.path` 가 발화해도, 돌고 있는 플랫폼 컨테이너의 도메인이 파일과 같으면
   oss-domain-apply 는 재생성을 건너뛴다(`--force` 로 강제). 도메인 줄과 모드 줄은 쓰는 쪽(런처·domain_agent)이
   서로 지우지 않게 합쳐서 쓴다.
   - k3s → docker: 돌던 Pod 의 guard.sh 가 1 초 안에(`OSS_WORKLOAD_POLL_SEC`) 워크로드를 내리기 시작한다 → claim 이
     풀리면 adsw_manager 가 docker 로 바로 띄운다. 다시 뜬 Pod 는 기다리기만 한다(Running). 런처 화면은 잠깐 다시 뜬다.
   - docker → k3s: 기다리던 Pod 가 1 초 안에 claim 을 잡고, adsw_manager 가 docker 쪽을 내린다.
   - lfc_monitor 의 Stop/Start(`<W>.hold`)도 같은 주기로 반영된다.

손으로 바꿀 때(런처가 없는 보드): `/opt/mmf/config/domain.env` 의 `OSS_WORKLOAD_MODE=` 줄을 고친다(다른 줄은 두고).
줄을 지우거나 값을 비우면 보드 환경 > 서비스 목록으로 돌아간다. 2026-10-27 하루 동안 쓰던 옛 위치
`/opt/mmf/config/workload.env` 는 domain.env 에 키가 없을 때만 읽는다(옮긴 뒤 지워도 된다).
플래싱(또는 `oss-provision` 공장 초기화)하면 domain.env 가 이미지 기본값(모드 줄 없음)으로 돌아가 docker 가 된다. 보드 기본값을 두는 곳:
- 63(AGL): `/etc/oss/compose/board.env` 의 `OSS_WORKLOAD_MODE` (oss-integration.service 가 compose 에 넘긴다).
- 151(ROS2): 보드 서비스 목록(`/home/beyhpc/oss/saved-service-list.yaml`, 원본 `config/saved-service-list.k3s.yaml`)
  의 autoware 항목 `workload_mode: k3s`. env 로 덮으려면 `/home/beyhpc/oss/.env.integration` 의 `OSS_WORKLOAD_MODE`
  (compose — integration-test-procedure-guide.md Step 2.2a).

| | k3s 모드 | docker 모드 |
|---|---|---|
| 부팅 | Pod 를 grace 동안 기다리고, 없으면 docker 대체 | adsw_manager 가 바로 docker 로 |
| 이미지 | Pod 가 남긴 마지막 OTA 이미지(`oss-fallback/<W>:current`) | 서비스 목록의 `image` |
| 이 보드에 배치된 Pod | 정상 실행, 대체를 내리고 넘겨받음 | `<W>.mode` 가 `docker` 이거나 **파일이 없으면** **기다리기만** (Running, 아무것도 안 돌림). 돌던 중이면 내려간다 |
| lfc_monitor Start/Stop | 대체에만 걸림. k3s 가 돌리는 중엔 Stop 거부 | docker start/stop |

ROS2 docker 모드는 Pod 가 한 번은 남긴 `<W>.start.sh`/`.env` 를 쓴다 — 처음부터 docker 로만 쓸 보드는 docker
목록(`saved-service-list.yaml`)을 쓴다. 구버전 guard(실행 중 모드를 보지 않는 Pod)는 k3s → docker 때 스스로
내려가지 않는다 — Pod 를 지우면 넘어간다.

⚠️ 디렉토리는 sticky 1777 이어야 한다 — ext 컨테이너는 ossuser(uid 1000)라 root 0755 면 `.synced` 를 못 써서
이미지 동기화를 10 분마다 반복한다(ext-ros2 의 install-host-dirs.sh 와 guard.sh 가 기동 때 맞춘다).

## 9. 클러스터 현황 (실측 2026-10-22)

| 보드 | 역할 | 버전 | 상태 |
|---|---|---|---|
| **151** (`beyhpc`, Ubuntu 22.04, aarch64) | server(master) | v1.28.7+k3s1 | `Ready`(73일). kubeconfig `644` |
| **81** (`p3737-0000-p3701-0005`, AGL) | agent (예정) | v1.28.7+k3s1 (이미지 내장) | 조인 시 기존 server 를 `k3s-uninstall.sh` 로 제거 후 agent 재설치 필요 |

151 에서 도는 워크로드: `adsw` 네임스페이스의 `autoware-{decision,perception,control}`
(모두 ArgoCD 관리). 앱별 구성은 `deploy/k3s/README.md` 를 본다.

---

## 10. 참고

- k3s 공식: [설치 옵션](https://docs.k3s.io/installation/configuration) ·
  [private registry](https://docs.k3s.io/installation/private-registry) ·
  [airgap](https://docs.k3s.io/installation/airgap)
- Kubernetes 공식: [command/args 와 ENTRYPOINT/CMD 의 관계](https://kubernetes.io/docs/tasks/inject-data-application/define-command-argument-container/) ·
  [환경변수 의존 설정](https://kubernetes.io/docs/tasks/inject-data-application/define-interdependent-environment-variables/)
- 이 저장소: `deploy/k3s/README.md`(매니페스트) ·
  `docs/guide/argocd-account-token-guide.md`(ArgoCD) ·
  `docs/guide/ota-deployment-target-architecture.md`(결정 기록)
