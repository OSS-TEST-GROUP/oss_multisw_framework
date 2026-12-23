# MMF 및 자율주행 SW 시스템 종합 통합 테스트 절차서

본 문서는 MMF(Multi-SW Framework), Autoware(자율주행 SW), Security/IDS(침입 감지) 및 HMI 앱 간의 종합 통합 테스트를 위한 표준 절차서 및 체크리스트입니다.

---

## 1. 개요 및 시스템 테스트 환경

### 1.1 개요
본 테스트는 공통 Docker Compose 구성을 기반으로 **Orin 타겟 보드(HMI/AGL)**, **2세부 HW(MMF Core/ROS2 Ext/Security/Autoware)**, 그리고 **EVB 보드(우분투 데스크탑/RViz)** 간의 상호 연동 및 동작을 검증하는 것을 목적으로 합니다.

### 1.2 공통 Compose 및 환경 설정 파일
- **레포지토리**: `https://github.com/OSS-TEST-GROUP/oss_multisw_framework.git`
- **컴포즈 파일**: `docker/compose/docker-compose-integration.yaml`
- **환경 변수 파일**: `docker/compose/.env.integration`
- **서비스 등록/설정 파일**: `docker/compose/saved-service-list.yaml`

### 1.3 하드웨어별 역할 분담 및 컴포넌트 구성

| 구분 | 대상 하드웨어 / 환경 | 구동 서비스 / 역할 | 비고 |
|---|---|---|---|
| **Orin 보드** | NVIDIA Jetson Orin (또는 대체 x86_64 환경) | • `mmf-ext-agl` (AGL Extension)<br>• `hmi-launcher` (HMI 애플리케이션 서비스) | `mmf-ext-agl` 기동 시 `hmi-launcher`가 자동 연동 실행됨<br>*(Orin 미보유 환경은 x86_64 데스크탑/노트북으로 대체 가능)* |
| **2세부 HW** | Main Computing HW (x86_64 / AADP 등) | • `mmf-core` (Framework Core)<br>• `mmf-ext-ros2` (ROS2 Extension)<br>• Security 3종 (`security_processor`, `attack_env`, `security_monitor`) <br>• Autoware 3종 (`oss-adsw-decision`, `oss-adsw-control`, `oss-adsw-perception`) | Autoware는 **이미지 다운로드(Pull)**만 완료하고 HMI 제어를 통해 동적 기동 |
| **EVB 보드** | Ubuntu Desktop 환경 보드 | • `oss-adsw-rviz` (RViz 시각화 서비스)<br>• 자율주행 시뮬레이션 | ROS2 토픽 및 주행 데이터 수발신 시뮬레이션 환경 |

> [!NOTE]
> **Orin 미보유 개발 환경 안내 (x86_64 지원)**
> Orin 타겟 보드가 없는 개발사/업체의 경우, 동일한 `docker-compose-integration.yaml` 및 AGL/HMI 구성을 일반 x86_64 우분투 데스크탑/노트북 환경에서 그대로 구동하여 동일하게 테스트를 수행할 수 있습니다.

---

## 2. 사전 준비 및 서비스 기동 절차

### Step 2.0: Orin 보드 이미지 플래싱 및 초기 셋업 (최초 1회)

> 이 단계는 **Orin 타겟 보드를 처음 준비할 때만** 수행한다. 이미 구동 중인 보드는 Step 2.3 으로 간다.
> x86_64 대체 환경에는 해당하지 않는다.

#### Step 2.0.1: 플래싱 · 프로비저닝 — **HMI 문서가 정본**

플래싱과 보드 브링업은 HMI 업무이며, 절차의 정본은 다음 문서다:

> 📄 **`oss_hmi_app/docs/board/flashing-setup.md`**

여기서는 통합 테스트에 필요한 전제만 요약한다 — 상세 명령·트러블슈팅은 위 문서를 본다.

| 알아야 할 것 | 요지 | 상세 |
|---|---|---|
| **이미지에 다 들어 있다** | AGL Yocto 이미지(`agl-ivi-demo-flutter`)에 통합 compose·서비스 목록·부팅 유닛·프로비저닝 CLI·NVIDIA GL 스테이징·**컨테이너 3종**이 베이크된다(`oss-integration-compose`). 따라서 Step 2.3 의 파일 배치·오버라이드 지정이 **보드에서는 불필요**하고, 부팅하면 스택이 자동 기동된다 | 해당 문서 2절 |
| **태그 정책** | 베이크는 `:provision`, 운영은 `:latest`. 첫 부팅에 `oss-container-preload` 가 `docker load` 후 `:latest` 로 태깅해 **오프라인 기동**을 만든다. compose·서비스 목록은 전부 `:latest` 참조 | 2-1 절 |
| **환경 의존 값은 하나** | rosbridge(MMF) 주소뿐이다 — `oss-provision --rosbridge <2세부HW-IP>`. 이미지 재빌드 없이 언제든 다시 실행 가능 (`oss-provision --status` 로 현재 값 확인) | 3절 |
| **레지스트리 자격증명** | `/etc/oss/registry-token`(0600, Harbor 로봇 `robot$oss+oss-ci`) 은 이미지에 굽지 않는다 → **매 플래시 후 보드에 1회 배치** | 3절 |
| **BACKGROUND 슬롯의 주인은 런처** | `flutter-ics-homescreen` 은 비활성 출하이고 런처가 `--window-type BG` 로 뜬다. 화면이 검거나 좌측 1080px 만 그리면 이 경합 문제다 | 2절 · 8-1 절 |
| **컨테이너 갱신은 재생성까지** | `oss-integration` 은 `up -d --no-recreate` 라 pull 만으로는 화면이 안 바뀐다 → `oss-provision` 이 제거·재생성·검증까지 한다 | 5절 |
| **원복** | `oss-provision --factory-reset` 이 프로비저닝이 바꾼 것만 되돌린다 — **재플래싱 불필요** | 6절 |

통합 테스트를 시작하기 전 최소 확인:

```bash
ssh root@<보드IP>
systemctl status oss-integration      # active (exited) 가 정상 (Type=oneshot)
docker ps                             # oss-mmf-ext-agl, hmi_launcher 가 running
oss-provision --status                # rosbridge URL 이 2세부 HW 를 가리키는지
```

#### Step 2.0.2: k3s 노드 역할 설정 (OTA 클러스터에 합류할 때)

이미지에는 k3s 바이너리(`v1.28.7+k3s1` 고정)와 **server/agent 유닛이 모두** 들어 있고
**둘 다 비활성(disabled)** 으로 출하된다 — 이미지는 역할 중립이다. 부팅만으로는 k3s 가
뜨지 않으므로, 노드 역할을 프로비저닝에서 정한다 (차량 1대 = 클러스터 1개, 151=server / 81=agent).

> 🔒 **join 토큰과 server 주소는 이미지에 넣지 않는다.** 유출 시 회수가 불가능하고 모든 보드가
> 같은 토큰을 갖게 된다. 아래처럼 보드에서 주입한다.

> ⭐ **AGL HMI 보드를 agent 로 붙일 때는 `oss-provision --k3s-agent <server-IP>` 를 쓴다** (v0.3.0 이미지부터).
> 조인 토큰을 `/etc/oss/k3s-token`(0600) 에 두고 실행하면 MMF 번들의 `oss-vehicle-setup.sh` 로
> 아래 ① 과 같은 설정(+ KillMode drop-in)을 해 준다. 토큰 배치·재플래싱 후 재조인 주의사항은
> `oss_hmi_app/docs/board/flashing-setup.md` **3-1절**. 아래 ① 은 그 옵션이 없는 이전 이미지·수동 절차다.

```bash
# ① agent 로 합류시킬 때 (예: HMI 보드) — 수동 절차
# 조인 정보는 /etc/rancher/k3s/config.yaml 에 쓴다 — k3s 본체가 직접 읽으므로 유닛 패키징과 무관하다.
# ⚠️ get.k3s.io 식 /etc/systemd/system/k3s-agent.service.env 는 **이 Yocto 이미지에선 읽히지 않는다**
#    (유닛에 EnvironmentFile= 이 없다 → "--token is required" 로 재시작 루프).
mkdir -p /etc/rancher/k3s
tee /etc/rancher/k3s/config.yaml >/dev/null <<'YAML'
server: https://<SERVER_IP>:6443
token: <server 의 /var/lib/rancher/k3s/server/node-token 값>
YAML
chmod 600 /etc/rancher/k3s/config.yaml
systemctl enable --now k3s-agent
# 여러 보드는 scripts/k3s-node-setup.sh 로 (kubernetes-k3s-guide.md §2-0) — 토큰을 손으로 옮기지 않는다

# ② server 로 쓸 때 (예: 컴퓨트 보드)
systemctl enable --now k3s          # 필요시 --disable traefik --disable servicelb 는 config.yaml 로

# 검증
systemctl is-enabled k3s k3s-agent  # 역할에 맞는 하나만 enabled
/usr/local/bin/k3s --version        # v1.28.7+k3s1 계열 (server 와 버전 스큐 금지)
ssh <server> 'kubectl get nodes'    # 노드가 Ready 로 보이면 합류 완료
```

> ⚠️ **버전은 이미지 단독으로 올리지 않는다.** server 보드와 스큐가 생기면 합류가 깨진다 —
> 올릴 때는 양쪽을 함께 올린다.

#### 이후 운영

보드 운영 명령(이미지 갱신 · rosbridge 주소 변경 · 토큰 교체 · 런처 태그 변경 · 수동 기동/중지)은
`oss_hmi_app/docs/board/flashing-setup.md` **7절** 표를 본다.
DDS/ROS 도메인 변경은 런처 Settings 에서 값만 바꾸면 각 보드가 컨테이너를 자동 재생성한다 —
[dds-ros-domain-guide.md](dds-ros-domain-guide.md).

---

### Step 2.1: 2세부 HW 대상 Docker 이미지 다운로드 (Pull)

**2세부 HW**에서 실행 및 동적 기동에 필요한 Docker 이미지들을 환경 변수 파일(`.env.integration`) 옵션과 함께 지정하여 다운로드합니다.

```bash
# 2세부 HW에서 실행
cd ~/source/oss_multisw_framework
docker compose --env-file docker/compose/.env.integration -f docker/compose/docker-compose-integration.yaml pull \
  mmf-core mmf-ext-ros2 security_processor attack_env security_monitor \
  oss-adsw-decision oss-adsw-control oss-adsw-perception
```

#### [터미널 실행 결과 첨부 양식]
```text
[+] pull 71/71
 ✔ Image ghcr.io/oss-test-group/oss-ids/security_processor:v0.1.0 Pulled          19.6s
 ✔ Image ghcr.io/oss-test-group/oss-ids/attack_env:v0.1.0         Pulled          20.8s
 ✔ Image registry.obigo.com/oss/oss-mmf-ext-ros2:latest           Pulled          64.8s
 ✔ Image junohb/autoware-partition:sample-adsw-control            Pulled          65.3s
 ✔ Image junohb/autoware-partition:sample-adsw-perception         Pulled          19.6s
 ✔ Image ghcr.io/oss-test-group/oss-ids/security_monitor:v0.1.0   Pulled          30.8s
 ✔ Image junohb/autoware-partition:sample-adsw-decision           Pulled          60.4s
 ✔ Image registry.obigo.com/oss/oss-mmf-core:latest               Pulled          31.1s
```

---

### Step 2.2: 2세부 HW 메인 프레임워크 및 보안 서비스 기동

2세부 HW에서는 MMF Core, ROS2 Extension 및 Security 서비스들을 기동합니다. (Autoware 서비스는 런타임 수동/HMI 제어를 위해 이미지 다운로드만 해두고 아직 기동하지 않음)

#### Step 2.2.0: 호스트 설정 디렉토리 준비 (최초 1회)

컨테이너가 보드 호스트에서 읽는 설정은 두 디렉토리뿐이다. **둘 다 없어도 컨테이너는 이미지 기본값으로
기동한다** — 아래는 보드별 값이 필요할 때의 준비다.

> [!NOTE]
> ext-ros2 는 기동할 때 `install-host-dirs.sh` 로 아래 디렉토리를 **없는 것만** 맞춘다(docker.sock 경유, 실패는 무시).
> docker 가 root 소유 빈 디렉토리를 만든 경우에도 그대로 동작한다.
>
> | 대상 | 자동으로 하는 일 |
> |---|---|
> | `SAVED_REGISTRY_BACKUP`(`/opt/mmf/adsw`) | root 소유면 uid 1000 으로 바꾸고, `saved-service-list.yaml` 이 없으면 이미지 기본 목록을 넣는다 — `OSS_KUBECONFIG` 가 있는 k3s 보드는 `saved-service-list.k3s.yaml` |
> | `/opt/mmf/config/domain.env`(도메인 override 를 붙인 보드) | 없으면 **지금 컨테이너의 도메인 값**으로 만든다(재생성 유발 없음) |
> | `/var/lib/oss-workload` | sticky `1777` 로 맞춘다 |
>
> 그래서 아래 1)·2) 의 `sudo` 준비는 **보드 고유 목록·도메인을 미리 넣을 때만** 필요하다. 이미 있는 파일은 건드리지 않는다.
> 손으로 남는 것: 보드용으로 고친 목록(예: 옛 `~/oss`)·k3s 보드의 `adsw-observer.kubeconfig`·VISS 인증서.

| 호스트 경로 | 컨테이너 경로 | 내용 | 안 붙일 때 |
|---|---|---|---|
| `/opt/mmf/config` (`MMF_DOMAIN_DIR`) — **`docker-compose-domain-host.override.yaml` 을 더할 때만 붙는다** | ext-ros2 `/mmf-config-host` | `domain.env` — DDS/ROS 도메인, 워크로드 모드 | 이미지 안의 `/mmf-config-host/domain.env`(42/42) 사용. Settings 변경은 그 컨테이너에만 남고 호스트 자동 반영(`oss-domain-apply`)은 없다 |
| `/opt/mmf/adsw` (`SAVED_REGISTRY_BACKUP`) | ext-ros2 `/config` | `saved-service-list.yaml`, (k3s 보드) `adsw-observer.kubeconfig` | 이미지의 기본 서비스 목록(`/oss/bin/config`) 사용 |
| `/opt/mmf/viss/security` (`VISS_SECURITY_DIR`) — **`docker-compose-viss-tls.override.yaml` 을 더할 때만 붙는다** | core `/oss/bin/config/security` (ro) | VISS TLS `cert.pem`, `key.pem` | VISS 가 인증서 없이 뜬다 — gRPC(5443)만, HTTPS(7443)/WSS(7444) 없음 |

```bash
# 1) 도메인 파일 — 도메인을 바꿔서 유지할 보드만(기본 42 그대로면 건너뛴다). 없으면 ext-ros2 가 만든다.
#    root 소유 그대로 둔다. 컨테이너는 docker.sock 헬퍼로 쓴다(applied(docker)).
#    compose 에 -f docker/compose/docker-compose-domain-host.override.yaml 을 더해야 붙는다.
sudo mkdir -p /opt/mmf/config
sudo install -m 644 docker/compose/domain.env.example /opt/mmf/config/domain.env

# 2) 서비스 목록 디렉토리 — adsw_manager(uid 1000)가 목록을 다시 저장하므로 1000 소유여야 한다.
#    없으면 ext-ros2 가 1000 소유로 만들고 기본 목록을 넣는다 — 보드 고유 목록을 쓸 때만 아래를 한다.
#    홈 디렉토리 통째(예: ~/oss)를 붙이지 않는다: .env 의 토큰·compose 파일까지 컨테이너에 노출된다.
sudo install -d -o 1000 -g 1000 /opt/mmf/adsw
cp <보드용 saved-service-list.yaml> /opt/mmf/adsw/saved-service-list.yaml
cp <adsw-observer.kubeconfig> /opt/mmf/adsw/            # k3s 보드만, chmod 600

# 3) VISS TLS 인증서 — HTTPS/WSS 를 쓰는 보드만. 개인키라 저장소·이미지에 없다(gen-dev-cert.sh 또는 정식 인증서).
#    compose 에 -f docker/compose/docker-compose-viss-tls.override.yaml 을 더해야 붙는다.
sudo install -d -o 1000 -g 1000 -m 700 /opt/mmf/viss/security
sudo install -o 1000 -g 1000 -m 644 cert.pem /opt/mmf/viss/security/
sudo install -o 1000 -g 1000 -m 600 key.pem  /opt/mmf/viss/security/

# 4) env 파일(.env.integration)
#    SAVED_REGISTRY_BACKUP=/opt/mmf/adsw
#    VISS_PROVIDER_GRPC_ADDRESS=<프로바이더-IP>:50052   # CARLA 브릿지 등 프로바이더가 다를 때만
```

- core 설정 폴더(`/oss/bin/config`)는 **마운트로 덮지 않는다.** 폴더째 덮으면 이미지의 다른 설정
  (`diagnostic_policy.yaml` 등) 갱신이 가려진다. 프로바이더 주소는 `VISS_PROVIDER_GRPC_ADDRESS` 로 준다.
- ext-ros2 는 첫 기동 때 `oss-domain-apply` 와 systemd 유닛을 호스트에 설치하지만 유닛은 다음 재부팅부터
  켜진다. 바로 켜려면 `sudo systemctl daemon-reload && sudo systemctl enable --now oss-domain-apply.path`.
- 확인:
  ```bash
  docker logs oss-mmf-ext-ros2 2>&1 | grep select-domain-file   # 마운트된 호스트 도메인 파일 사용 (오버라이드 없으면 "이미지 기본")
  docker exec oss-mmf-ext-ros2 printenv MMF_DOMAIN_ENV_FILE SAVED_REGISTRY_BACKUP
  systemctl status oss-domain-apply.path                         # active (waiting)
  ```

```bash
# 2세부 HW에서 실행
docker compose --env-file docker/compose/.env.integration -f docker/compose/docker-compose-integration.yaml up -d \
  mmf-core mmf-ext-ros2 security_processor attack_env security_monitor
# 호스트 domain.env 를 쓰는 보드: -f docker/compose/docker-compose-domain-host.override.yaml 을 더한다
```

#### [터미널 실행 결과 첨부 양식]
```text
[+] up 6/6
 ✔ Volume oss_monitor_db        Created             0.0s
 ✔ Container attack_env         Started             0.3s
 ✔ Container oss-mmf-core       Healthy             17.9s
 ✔ Container security_processor Started             0.3s
 ✔ Container security_monitor   Started             0.3s
 ✔ Container oss-mmf-ext-ros2   Started             18.1s
```

**실행된 컨테이너 상태 확인 명령어:**
```bash
docker ps
```

#### [터미널 실행 결과 및 스크린샷 첨부 양식]
```text
CONTAINER ID   IMAGE                                                      COMMAND                CREATED         STATUS                   NAMES
6a26e7b1e7eb   registry.obigo.com/oss/oss-mmf-ext-ros2:latest             "/oss/entrypoint.sh"   2 minutes ago   Up 2 minutes             oss-mmf-ext-ros2
c153f39fffcf   ghcr.io/oss-test-group/oss-ids/security_monitor:v0.1.0     "/entrypoint.sh"       2 minutes ago   Up 2 minutes             security_monitor
495a13bb6c37   registry.obigo.com/oss/oss-mmf-core:latest                 "/oss/entrypoint.sh"   2 minutes ago   Up 2 minutes (healthy)   oss-mmf-core
53ecbefd489c   ghcr.io/oss-test-group/oss-ids/security_processor:v0.1.0   "/entrypoint.sh"       2 minutes ago   Up 2 minutes             security_processor
f079e210a5c1   ghcr.io/oss-test-group/oss-ids/attack_env:v0.1.0           "/entrypoint.sh"       2 minutes ago   Up 2 minutes             attack_env
```

> [!NOTE]
> `docker/run-mmf.sh` 는 개발 PC 용 보조 수단이다. 통합 환경의 2세부 HW 는 **위 compose 로** 띄운다 —
> 도메인이 바뀔 때 `oss-domain-apply` 가 같은 compose 로 재생성하므로, 손으로 띄운 것과 재생성한 것이
> 달라지지 않는다.

#### Step 2.2a: Autoware 를 k3s(ArgoCD OTA)로 돌리는 2세부 HW (예: 151 AADP)

차량 클러스터의 server 이고 Autoware 3종을 **k3s Pod 로** 돌리는 보드는 위 명령에 세 가지가 더 필요하다.
Autoware 는 compose 로 띄우지 않는다(ArgoCD 가 Pod 로 배치하고, adsw_manager 가 k3s 가 없을 때만 docker 로 대신 띄운다).

1. **GPU 예약 제거** — nvidia device driver 가 없는 보드(`docker info` 의 Runtimes = runc 뿐)는
   `docker-compose-ros2-board.override.yaml` 을 함께 지정한다. 없으면
   `could not select device driver "nvidia"` 로 컨테이너 생성이 거부된다.
2. **env 파일** — `.env.integration` 의 주석 처리된 k3s 항목을 채운다. 보드에서는 compose 파일 둘과 같은
   디렉토리에 두고 `.env` 를 `.env.integration` 심링크로 만든다(`oss-domain-apply` 는 `--env-file` 없이 `.env` 를 읽는다).

   | 키 | 예시 값 | 의미 |
   |---|---|---|
   | `SAVED_REGISTRY_BACKUP` | `/opt/mmf/adsw` | 서비스 목록·kubeconfig 전용 디렉토리 (→ 컨테이너 `/config`, Step 2.2.0) |
   | `OSS_KUBECONFIG` | `/config/adsw-observer.kubeconfig` | k3s 상태를 읽는 kubeconfig (컨테이너 안 경로) |
   | `OSS_WORKLOAD_MODE` | (비움) | 보드 기본 모드 — 비우면 서비스 목록 항목의 `workload_mode` |
   | `OTAM_SERVER_URL` / `OTAM_SERVER_TOKEN` | `https://<OTA 서버 주소>` / (보드에만) | core 의 OTA(ArgoCD) 접속. **토큰은 저장소에 커밋하지 않는다.**<br>TLS 인증서 검증 비활성화: `OTAM_SERVER_TLS_VERIFY=0` (자체 서명 인증서 테스트 서버 전용 — 운영 환경 사용 금지). URL·토큰은 HMI 런처 Settings 에서 런타임 변경 가능하지만 core 컨테이너 재생성 시 초기화된다 — 영속화는 env 파일 값이 정본. `https://` 주소만 허용. |
   | `CORE_IMG` / `EXTROS2_IMG` | (필요 시) | 이미지 고정. 비우면 `:latest` |
3. **서비스 목록** — `SAVED_REGISTRY_BACKUP/saved-service-list.yaml` 은 `service/extension/ros2/adsw_manager/config/saved-service-list.k3s.yaml` 기준
   (Autoware 3종이 `docker_fallback` + `workload_mode: k3s`).

```bash
# 컴퓨트 보드(ROS2)에서 — compose 파일과 .env.integration 이 있는 디렉토리로 이동
cd <compose 디렉토리>          # compose 파일을 배치한 디렉토리 (예: ~/oss)
ln -sfn .env.integration .env  # oss-domain-apply 가 --env-file 없이 .env 를 읽으므로

# 도메인 호스트 오버라이드(`docker-compose-domain-host.override.yaml`)를 함께 지정한다.
# 이 파일이 있어야 호스트 /opt/mmf/config/domain.env 가 마운트되고 domain_agent 가 쓸 수 있다.
# (Step 2.2.0에서 /opt/mmf/config/domain.env 를 먼저 준비해야 한다.)
docker compose \
  --env-file .env.integration \
  --env-file /opt/mmf/config/domain.env \
  -f docker-compose-integration.yaml \
  -f docker-compose-ros2-board.override.yaml \
  -f docker-compose-domain-host.override.yaml \
  up -d mmf-core mmf-ext-ros2
```

`--env-file /opt/mmf/config/domain.env` 를 뒤에 두는 이유: 런처 Settings 가 바꾼 도메인이 `.env.integration` 의
`ROS_DOMAIN_ID` 보다 이겨야 한다(뒤의 env 파일이 이긴다). 이 파일은 Step 2.2.0 에서 준비하거나
`docker-compose-domain-host.override.yaml` 과 함께 ext-ros2 를 첫 기동할 때 `install-host-dirs.sh` 가 자동 생성한다. 확인:

```bash
docker exec oss-mmf-ext-ros2 printenv KUBECONFIG OSS_WORKLOAD_MODE   # /config/adsw-observer.kubeconfig, (빈 값)
docker exec oss-mmf-ext-ros2 ls /var/lib/oss-workload /mmf-config-host # 잠금 파일들 · domain.env
kubectl -n adsw get pods                                                # Autoware 3종 Running
```

> [!TIP]
> **워크로드 실행 모드(k3s | docker)는 런처 Settings → "Workload Mode" 에서 바꾼다.** 런처가 이 보드와
> 차량 컴퓨트(domain_agent 경유)의 `/opt/mmf/config/domain.env` 에 `OSS_WORKLOAD_MODE` 를 쓰고, 각 보드의 adsw_manager 가 매 주기
> 읽어 **컨테이너 재생성 없이** 넘겨받는다(돌던 Pod 는 guard 가 내리고 docker 가 이어받는다, 반대도 같다).
> 우선순위: `domain.env`(Settings) > `OSS_WORKLOAD_MODE`(env 파일) > 서비스 목록 `workload_mode` > docker.
> 모드만 바뀌면 `oss-domain-apply.path` 가 발화해도 도메인이 그대로라 재생성을 건너뛴다.
> 상세: [kubernetes-k3s-guide.md](kubernetes-k3s-guide.md) §8-3.

---

### Step 2.3: Orin 보드 (또는 x86_64 대체 환경) AGL 및 HMI 기동

Orin 타겟 보드 또는 대체 x86_64 데스크톱에서 AGL Extension 서비스(`mmf-ext-agl`)를 기동합니다.
`mmf-ext-agl` 서비스가 정상 기동되면 내부 `agl_adsw_manager`를 통해 `oss-hmi-launcher` (HMI 앱 서비스)가 자동으로 연동 기동됩니다.

#### x86_64 대체 PC에서 기동할 때

x86_64 환경에서는 GTK/X11 기반으로 런처 창이 뜨므로 호스트 X11 디스플레이 접근 권한과 설정 디렉토리 사전 준비가 필요합니다.

```bash
# 1) 호스트 디렉토리 준비 (런처 설정 및 DDS 도메인 영속화)
mkdir -p /opt/mmf/config /opt/mmf/hmi_launcher_cfg 2>/dev/null \
  || sudo mkdir -p /opt/mmf/config /opt/mmf/hmi_launcher_cfg

# 2) X11 디스플레이 접근 권한 허용 (필수)
#    컨테이너 내부(root)에서 호스트 X 서버(DISPLAY)에 창을 띄울 수 있도록 허용합니다.
#    누락 시 "cannot open display: Authorization required" 오류로 런처가 크래시합니다.
xhost +local:

# 3) 기동
#    NVIDIA GPU 가 없는 x86 PC: docker-compose-nogpu.override.yaml 을 더한다 (v0.3.0부터 mmf-ext-agl 도 지원).
#    누락 시 "could not select device driver 'nvidia'" 오류로 컨테이너 생성이 거부된다.
docker compose \
  -f docker/compose/docker-compose-integration.yaml \
  -f docker/compose/docker-compose-nogpu.override.yaml \
  up -d mmf-ext-agl
#    NVIDIA GPU 가 있는 PC 는 nogpu 오버라이드 없이 사용한다:
#    docker compose -f docker/compose/docker-compose-integration.yaml up -d mmf-ext-agl
```

> [!NOTE]
> **DOCKER_GID**: 컨테이너가 `docker.sock` 에 접근하려면 DOCKER_GID 가 호스트의 docker 그룹 GID 와 일치해야 한다. 기본값은 999 이며, 다른 경우 `.env.integration` 또는 환경 변수로 지정한다.
> ```bash
> stat -c %g /var/run/docker.sock   # 현재 호스트의 docker.sock GID 확인
> DOCKER_GID=$(stat -c %g /var/run/docker.sock) docker compose -f ... up -d mmf-ext-agl
> ```

> [!TIP]
> `docker/run-ext-agl.sh` 스크립트를 사용할 경우 위 디렉토리 생성 및 `xhost +local:` 처리가 스크립트 내에 자동 포함되어 있습니다:
> ```bash
> bash docker/run-ext-agl.sh
> ```

#### Orin 보드(arm64/AGL)에서 기동할 때 — 오버라이드 + 사전 준비 필요

> [!NOTE]
> **Step 2.0 의 이미지로 플래싱한 보드는 이 절의 수동 절차가 필요 없다.**
> compose·오버라이드·서비스 목록이 `/etc/oss/compose`, `/opt/adsw/config` 에 이미 설치돼 있고
> `oss-integration.service` 가 부팅 시 기동한다. 아래는 **구 이미지 보드**(베이크 이전)나
> 이미지 없이 수동 구성할 때의 참조 절차다.

보드는 base compose 만으로는 기동되지 않는다(2026-08-06 실측). **오버라이드 파일과
호스트 준비 3종**이 필요하다.

```bash
# 0) 파일 배치 (보드에서)
mkdir -p /root/oss /opt/adsw/config
cp docker/compose/docker-compose-integration.yaml            /root/oss/
cp docker/compose/docker-compose-agl-board.override.yaml     /root/oss/
cp docker/compose/.env.integration.agl-board.example         /root/oss/.env.integration
cp service/extension/agl/adsw_manager/config/agl-service-list.yaml /opt/adsw/config/

# 1) 런처가 쓰는 호스트 디렉토리 — **AGL 런타임 uid(1001) 소유**여야 한다
mkdir -p /root/oss/hmi_launcher_cfg /opt/mmf/config /tmp/models
chown -R 1001:1001 /root/oss/hmi_launcher_cfg /opt/mmf/config
#    root 소유면 flutter-auto 가 XDG_CONFIG_HOME 하위 생성에 실패해 앱이 죽고,
#    /opt/mmf/config 는 런처 Settings 의 도메인 파일 기록이 실패한다.

# 2) 런처 config (rosbridge = 2세부 HW IP)
cat > /root/oss/hmi_launcher_config.json <<'JSON'
{ "rosbridge": { "url": "ws://<2세부HW-IP>:9090" },
  "statusTopic": "/app_status/hmi_launcher",
  "rosReconnectIntervalSec": 2, "heartbeatIntervalSec": 1 }
JSON
cp /root/oss/hmi_launcher_config.json /root/oss/hmi_launcher_cfg/hmi_launcher/config.json  # (디렉토리 먼저 생성)
chown -R 1001:1001 /root/oss/hmi_launcher_cfg

# 2-1) rviz2_panel 설정 — **따로 둘 파일이 없다**
#      패널이 첫 실행에 기기 기본값 `$XDG_CONFIG_HOME/rviz2_panel/config_def.json`
#      (보드: /root/oss/hmi_launcher_cfg/rviz2_panel/config_def.json) 을 스스로 만든다.
#      화면에서 저장한 값은 같은 디렉토리의 config.json 에 쌓이고, "기본값으로" 를
#      누르면 config_def.json 으로 돌아간다. 기기 기본값을 바꾸고 싶으면 이미지를
#      다시 굽지 말고 config_def.json 을 고치면 된다.

# 3) 기동 — **오버라이드와 env 파일을 함께** 지정한다
cd /root/oss
docker compose -f docker-compose-integration.yaml \
               -f docker-compose-agl-board.override.yaml \
               --env-file .env.integration up -d mmf-ext-agl

# 4) rviz2 이미지 프로비저닝 (약 2GB — 패널 Start 전에 미리 받아 둔다)
#    rviz2-agl 은 `profiles: [rviz2]` 라서 위 `up` 에 포함되지 않는다. 서비스 이름을
#    지목하면 해당 profile 이 자동 활성돼 pull 만 수행된다(compose v2).
docker compose -f docker-compose-integration.yaml \
               -f docker-compose-agl-board.override.yaml \
               --env-file .env.integration pull rviz2-agl
```

##### 보드에서 실제로 걸렸던 3 가지 (모두 위 절차에 반영돼 있다)

| 증상 | 원인 | 해결 |
|---|---|---|
| `could not select device driver "nvidia" with capabilities: [[gpu]]` 로 컨테이너 생성 거부 | base 의 `deploy.resources.reservations.devices`(nvidia GPU 예약). 보드 docker 런타임은 `runc` 뿐이다 | 보드 오버라이드가 `deploy: !reset null` 로 제거한다. `devices: []` 로는 지워지지 않는다(compose 가 빈 시퀀스를 미설정으로 보고 base 유지) |
| 런처가 `flutter-auto 를 찾을 수 없습니다: /usr/bin/flutter-auto` 로 즉시 종료 → 무한 재시작 | flutter-auto 는 **호스트 바이너리**를 쓰는데 마운트가 없었다 | AGL 서비스 목록에 `-v /usr/bin/flutter-auto:/usr/bin/flutter-auto:ro` 추가 |
| 런처가 `번들 디렉토리를 찾을 수 없습니다: /usr/share/flutter/hmi_launcher/<ver>/release` | 호스트 `/usr/share/flutter` 를 통째로 ro 마운트해 **이미지 안의 앱 번들**을 가렸다(호스트엔 엔진만, 이미지엔 번들만 있다) | 엔진 버전 디렉토리만 마운트: `-v /usr/share/flutter/<ver>:/usr/share/flutter/<ver>:ro` |

##### rviz2 컨테이너의 위치 — compose 에 있지만 `up` 대상은 아니다

`docker-compose-integration.yaml` 에 **`rviz2-agl` 서비스**가 있다(2026-08-07 추가).
다만 `profiles: [rviz2]` 로 게이트돼 **`up` 으로 자동 기동되지 않는다**. 생명주기는
HMI 의 **rviz2_panel 이 소유**하기 때문이다 — 패널이 `docker run/stop/rm -f rviz2` 로
직접 제어하고(F010 direct-docker) agl-shell gRPC(:14005) 로 화면을 전환한다. compose 가
부팅 때 함께 띄우면 ① 이름 충돌(패널 Start 가 `rm -f` 로 지운다) ② rviz2 가 런처를 덮은
상태로 부팅되는 문제가 생긴다.

| 용도 | 명령 |
|---|---|
| 이미지 프로비저닝(권장) | `docker compose … pull rviz2-agl` — 위 절차 4) |
| 런처 없이 rviz2 만 스모크 | `docker compose … --profile rviz2 up -d rviz2-agl` → 확인 후 `docker stop rviz2 && docker rm rviz2` 로 패널에 넘긴다 |

서비스 파라미터(net/ipc host, uid 1001, `/run/user/1001` 마운트, `LIBGL_ALWAYS_SOFTWARE`)는
패널의 docker run 인자(`app_config.dart` → `dockerRunArgs`)와 **동일하게 유지**한다.
갈라지면 "패널로 띄운 rviz2" 와 "compose 로 띄운 rviz2" 가 다르게 동작한다.

compose 의 `oss-adsw-rviz` 는 EVB 보드(x86 데스크탑)용 Autoware 파티션 rviz 로 별개 서비스다.

#### [터미널 실행 결과 및 스크린샷 첨부 양식]
```text
[+] up 15/15
 ✔ Image registry.obigo.com/oss/oss-mmf-ext-agl:v0.3.0 Pulled    17.4s
 ✔ Container oss-mmf-ext-agl                           Started     0.2s
```

수초 후 `docker ps` 실행 시 아래와 같이 hmi_launcher가 기동됨을 확인.
```text
CONTAINER ID   IMAGE                                             COMMAND                   CREATED         STATUS         NAMES
7d1698495106   registry.obigo.com/oss/oss-hmi-launcher:latest    "/app/entrypoint"         3 minutes ago   Up 3 minutes   hmi_launcher
41e4fcf91a60   registry.obigo.com/oss/oss-mmf-ext-agl:v0.3.0    "/bin/bash -c 'if [ …"   3 minutes ago   Up 3 minutes   oss-mmf-ext-agl
```
![alt text](image.png)
---

## 3. 세부 테스트 절차 및 검증 항목

### 테스트 1: Orin HMI 앱 네트워크 IP 설정, 초기 상태 및 모니터링 수신 검증

**목적**: HMI 앱 구동 후 2세부 HW(MMF ROS2 Ext 구동 타겟)와의 데이터 통신을 위한 Bridge IP를 설정하고 모니터링 표출 상태를 검증합니다.

1. Orin 디스플레이(또는 x86_64 화면)에서 자동 실행된 HMI 화면으로 접속합니다.
2. HMI 화면 내 **[Settings (설정)]** 메뉴에 진입합니다.
3. **Bridge IP 주소** 입력란에 `mmf-ext-ros2` 서비스가 구동 중인 **2세부 HW의 실제 IP 주소**를 입력하고 저장합니다.
4. HMI 메인 대시보드 화면에서 Life Cycle Monitor로 이동하여 다음 상태를 확인합니다:
   - **Bridge Network 상태**: 정상 (Connected)
   - **Autoware 상태**: RUNNING / Stopped (미기동 상태)
   - **Event 수신 상태**: Received / No Event

#### [결과 확인 스크린샷 첨부 양식]
![alt text](settings.png) 

![alt text](life_cycle.png)

- [ ] **체크사항 1.1**: HMI 앱 Settings 메뉴에서 2세부 HW의 Bridge IP 주소가 정상 설정되고 저장되는가?
- [ ] **체크사항 1.2**: IP 설정 후 2세부 HW의 MMF Core 및 ROS2 Extension과의 통신 상태가 '정상(Active/Connected)'으로 표시되는가?

---

### 테스트 2: Orin HMI 앱에서의 Autoware 제어(실행/중지) 검증

**목적**: Orin HMI 앱의 버튼 조작으로 2세부 HW상의 Autoware 도커 컨테이너 3종이 동적으로 실행 및 중지되는지 검증합니다.

#### 2.1 Autoware 실행 검증
1. Orin HMI 앱에서 **[Start]** 버튼을 클릭합니다.
2. 2세부 HW 터미널에서 아래 명령을 실행하여 Autoware 도커 컨테이너 3종이 새로 기동되었는지 확인합니다:
   ```bash
   # 2세부 HW 터미널에서 실행
   docker ps
   ```

##### [터미널 실행 결과 첨부 양식]
```text
CONTAINER ID   IMAGE                                          COMMAND                  CREATED         STATUS         NAMES
a1b2c3d4e5f6   ghcr.io/oss-test-group/autoware-partition:adsw-decision   "/autoware/start_sc…"   5 seconds ago   Up 4 seconds   oss-adsw-decision-container
b2c3d4e5f6a1   ghcr.io/oss-test-group/autoware-partition:adsw-control    "/autoware/start_sc…"   5 seconds ago   Up 4 seconds   oss-adsw-control-container
c3d4e5f6a1b2   ghcr.io/oss-test-group/autoware-partition:adsw-perception "/autoware/start_sc…"   5 seconds ago   Up 4 seconds   oss-adsw-perception-container
```

#### 2.2 Autoware 중지 검증
1. Orin HMI 앱에서 **[Stop]** 버튼을 클릭합니다.
2. 2세부 HW 터미널에서 Autoware 도커 컨테이너들이 정상 종료되었는지 확인합니다:
   ```bash
   # 2세부 HW 터미널에서 실행
   docker ps
   ```

##### [터미널 실행 결과 첨부 양식]
```text
CONTAINER ID   IMAGE     COMMAND   CREATED   STATUS   PORTS   NAMES
(출력 결과 없음 - 컨테이너 정상 종료됨)
```

- [ ] **체크사항 2.1**: HMI 앱에서 '실행' 조작 시 2세부 HW에서 `oss-adsw-decision`, `oss-adsw-control`, `oss-adsw-perception` 컨테이너가 생성 및 Up 상태가 되는가?
- [ ] **체크사항 2.2**: HMI 앱 화면의 Autoware 상태 표시가 'Running'으로 변경되는가?
- [ ] **체크사항 2.3**: HMI 앱에서 '중지' 조작 시 2세부 HW의 Autoware 컨테이너 3종이 정상적으로 Exited/Down 처리되는가?

---

### 테스트 3: Orin HMI 앱 진단 화면 및 침입 감지(Security/IDS) 팝업 검증

**목적**: HMI 진단(Diagnostics) 화면 진입 시 침입 감지 보안 팝업이 1회 정상 발생하고 닫히는지 검증합니다.

1. Orin HMI 앱의 메뉴에서 **[진단 (Diagnostics)]** 화면으로 이동합니다.
2. 진단 화면 진입 즉시 침입 감지 팝업(Security/IDS Alert)이 **1회** 팝업되는지 확인합니다.
3. 팝업 메시지 내용 및 확인 버튼 클릭 시 정상 닫힘 동작을 확인합니다.

#### [스크린샷 첨부 양식]
<!-- 스크린샷: HMI 진단 화면 침입 감지 팝업 화면 -->

- [ ] **체크사항 3.1**: 진단 화면 이동 시 침입 감지 팝업이 지연 없이 **1회만** 표출되는가? (중복/무한 팝업 방지 확인)
- [ ] **체크사항 3.2**: 팝업창 닫기/확인 버튼 클릭 시 정상적으로 닫히고 진단 데이터 표출 화면으로 돌아가는가?

---

### 테스트 4: EVB 보드 RViz 시뮬레이션 및 HMI 자율주행 데이터 연동 검증

**목적**: EVB 보드(우분투 데스크탑)에서 `oss-adsw-rviz` 컴포즈 서비스를 구동하여 RViz 시뮬레이션을 실행하고, 자율 주행이 시뮬레이션 되는지 검증합니다.

1. **EVB 보드 (Ubuntu Desktop)** 환경에서 Compose를 사용하여 RViz 서비스(`oss-adsw-rviz`)를 기동합니다:
   ```bash
   # EVB 보드 터미널에서 실행.
   # sudo docker compose 는 DISPLAY 환경 변수를 잃을 수 있다 — RViz GUI 를 띄울 때는
   # sudo -E 또는 DISPLAY 를 명시적으로 넘겨야 한다:
   DISPLAY=$DISPLAY sudo -E docker compose \
     -f docker/compose/docker-compose-integration.yaml up -d oss-adsw-rviz
   ```
2. RViz 화면에서 차량의 시작/목표 위치를 지정하여 주행 시뮬레이션을 구동합니다.
3. 차량이 목표 위치까지 정상적으로 자율 주행되는지 점검합니다:

#### [HMI 주행 데이터 연동 스크린샷 첨부 양식]
<!-- 스크린샷: Orin HMI 자율주행 데이터 실시간 수신 화면 -->

- [ ] **체크사항 4.1**: EVB 보드에서 `oss-adsw-rviz` 서비스 실행 시 RViz2 환경이 정상 오픈되는가?
- [ ] **체크사항 4.2**: RViz 주행 시뮬레이션시 주행 궤적이 정상적으로 계산이 되고, 자율 주행이 목표 위치까지 수행되는가?

---

## 4. 종합 테스트 결과 체크리스트 요약표

| 번호 | 검증 항목 | 세부 확인 내용 | 결과 (P/F) | 비고 / 첨부 자료 |
|---|---|---|---|---|
| 1 | **이미지 준비** | `--env-file` 옵션 포함 2세부 HW 대상 이미지 명시적 `pull` 완료 여부 | [ ] Pass / [ ] Fail | 터미널 로그 확인 |
| 2 | **2세부 HW 서비스** | `mmf-core`, `mmf-ext-ros2`, Security 3종 컨테이너 `Up` 상태 | [ ] Pass / [ ] Fail | `docker ps` 확인 |
| 3 | **Orin/x86_64 HMI** | `mmf-ext-agl` 기동 시 `oss-hmi-launcher` 자동 로딩 및 연동 | [ ] Pass / [ ] Fail | AGL/HMI 스크린샷 |
| 4 | **Bridge IP 설정** | HMI Settings 메뉴에서 2세부 HW의 Bridge IP 설정 후 연결 확인 | [ ] Pass / [ ] Fail | Settings 스크린샷 |
| 5 | **Autoware 동적 기동** | HMI '실행' 클릭 시 2세부 HW Autoware 3종 컨테이너 기동 | [ ] Pass / [ ] Fail | `docker ps` 및 스크린샷 |
| 6 | **Autoware 동적 중지** | HMI '중지' 클릭 시 2세부 HW Autoware 3종 컨테이너 종료 | [ ] Pass / [ ] Fail | `docker ps` 로그 |
| 7 | **진단 및 보안 팝업** | HMI 진단 화면 접속 시 침입 감지 팝업 1회 발생 확인 | [ ] Pass / [ ] Fail | IDS 팝업 스크린샷 |
| 8 | **RViz 컴포즈 실행** | EVB 보드에서 `oss-adsw-rviz` 컴포즈 서비스 정상 실행 | [ ] Pass / [ ] Fail | RViz 구동 스크린샷 |
| 9 | **주행 데이터 연동** | RViz 주행 시뮬레이션 데이터가 HMI 화면에 실시간 표출 | [ ] Pass / [ ] Fail | HMI 데이터 연동 스크린샷 |

---

