# ArgoCD API 토큰 발급 가이드 (`cd.obigo.com` → MMF OTA Manager)

> 작성일: 2026-08-07 · 개정: 2026-08-08 (실서버 실측 반영)
> 대상 독자: OTA Manager 를 실 OTA 서버(ArgoCD)에 연결하려는 운영자/개발자
> 범위: `cd.obigo.com` 에서 **OTA Manager 용 API 토큰을 발급 → 주입 → 검증**
> 기준 소스: `service/core/ota_mgr/otam_server_service/*`, `idl/dds/ota_mgr/OtamActorServiceMsg.idl`

---

## 0. 요약 (TL;DR)

- OTA Manager 에 넣을 것은 **비밀번호가 아니라 API 토큰**이다.
- **이 서버(`cd.obigo.com`)에서 `argocd` CLI 는 동작하지 않는다.** 앞단 nginx 가 gRPC/gRPC-Web
  의 요청 본문을 전달하지 못해 `argocd login` 이 30초 만에 `context deadline exceeded` 로 죽는다
  (§5 참조). **토큰 발급은 웹 UI 또는 REST(curl) 로 한다.**
- 토큰 발급에는 **admin 웹 로그인**만 있으면 된다. **계정 추가(`argocd-cm`)는 필요 없다** —
  **project role 토큰**을 쓰면 계정 생성도, kubectl 도, CLI 도 필요 없다. (§3 = 권장 경로)
- 토큰에 필요한 권한은 딱 3개: **`get` + `sync` + `update`**. `update` 를 빼면 조회·동기화는
  되는데 **자동동기화 설정 변경만 403** 으로 실패한다.
- 발급한 토큰은 **런처 Settings(운영 중 교체) 또는 `OTAM_SERVER_TOKEN` 환경변수(초기 배포)** 로
  주입한다. **`otam_config.json` 에 적어 커밋하면 안 된다.**
- **admin 토큰은 쓰지 않는다.** 이 경로(rosbridge/DDS)는 평문이라 유출 시 피해가 클러스터 전체로 번진다.
- 토큰이 있어도 **대상 Application 이 없거나 단위가 잘못 잡히면 OTA 는 동작하지 않는다.**
  Application 을 어떤 단위로 만들지, 왜 sync 만으로는 새 이미지가 안 올라가는지는 **§12** 참조.
- private repo 를 ArgoCD 에 붙이는 방법은 **SSH deploy key(읽기 전용)** 다 — 단 `obigo-gov` 는
  **조직 설정으로 deploy key 가 꺼져 있어 먼저 켜야 한다**(§13.1). 키 생성·등록·검증은 §13.2.
- **repo 등록과 Application 생성은 admin 이 필요하다** — OTA Manager 토큰(project role)은
  `get`/`sync`/`update` 뿐이라 `POST /repositories` 가 **403** 이다 (§13.3).

---

## 1. 대상 서버 확인 (2026-08-08 실측)

| 항목 | 값 | 의미 |
|---|---|---|
| 주소 | `https://cd.obigo.com` (→ 210.216.54.215) | **반드시 `https://`** — OTA Manager 는 리다이렉트를 따라가지 않는다 |
| ArgoCD 버전 | **v3.2.0** | 이 문서의 UI·REST 는 v2.x~v3.x 공통 |
| TLS 인증서 | GlobalSign 공인 (`*.obigo.com`, ~2026-11-22) | 사설 CA 불필요. 컨테이너에 `ca-certificates` 만 있으면 검증 통과 |
| SSO(dex/oidc) | **미구성** | → 로컬 계정 방식 (admin 로그인으로 진행) |
| 앞단 프록시 | **nginx/1.24.0, HTTP/1.1 전용(ALPN h2 없음)** | **CLI(gRPC/gRPC-Web) 불가.** REST 는 정상 |
| REST `POST /api/v1/session` | 401 정상 응답 0.8초 | 로그인·토큰 로직 자체는 정상 → UI/REST 로 진행 |

확인 명령 (자격증명 불필요):

```bash
curl -s https://cd.obigo.com/api/version           # {"Version":"v3.2.0+..."}
curl -s -o /dev/null -w '%{http_code}\n' \
     https://cd.obigo.com/api/v1/applications        # 401 = 인증 필요(정상)
```

---

## 2. 어느 경로로 갈지 (의사결정)

```
목적이 "OTA Manager 용 토큰" 이다
        │
        ├─ admin 웹 로그인 가능?
        │     ├─ 예 → §3 project role 토큰 (웹 UI, 권장)  또는  §4 REST(curl)
        │     └─ 아니오 → 관리자에게 §6 문구로 요청 → 토큰만 전달받아 §7 주입
        │
        └─ 굳이 "로컬 계정" 을 만들어야 한다 (머신 계정 분리 등)
              → §8 (그 클러스터 kubectl 필요 — 이 PC 에서는 안 닿음)
```

> **핵심**: 대부분은 §3(웹 UI) 한 페이지로 끝난다. §8(계정 추가)은 특수 상황에서만.

---

## 3. 【권장】 project role 토큰 — 웹 UI

계정 추가·kubectl·CLI 없이, **admin 웹 로그인만으로** 끝난다.

1. 브라우저로 **`https://cd.obigo.com`** → admin 으로 로그인.
2. 대상 앱이 속한 **project 이름 확인**: 좌측 **Applications** → 대상 앱 클릭 → 상세의 `PROJECT`
   값 (OTA 경로는 `partner` 프로젝트 사용 — `default` 는 차량 argocd-agent 와 충돌한다).
3. 좌측 톱니바퀴 **Settings → Projects → (그 project 클릭)**.
4. **Roles** 섹션 → **Add Role** → 이름 `ota-manager` → 저장.
5. 그 role 에 **Policy 3개 추가** (Applications = `*`, Permission = `allow`):
   - Action **`get`**
   - Action **`sync`**
   - Action **`update`**
6. 같은 role 화면의 **JWT Tokens → Generate New**:
   - Expires In: 예 `90d` (**무기한 금지**)
   - **Generate** → 표시된 토큰을 **그 자리에서 복사**(다시 볼 수 없음).
7. → **§7 주입** 으로 이동.

> 왜 필요한 권한이 get/sync/update 인가 — OTA Manager 의 실제 호출:
> | 동작 | HTTP | RBAC |
> |---|---|---|
> | 상태/설정 조회 (`GetOtaUpdateState`/`GetOtaSettings`) | `GET /api/v1/applications/{app}` | `get` |
> | **OTA 실행** (`RunOtaUpdate`) | `POST /api/v1/applications/{app}/sync` | `sync` |
> | 자동동기화 on/off (`SetOtaSettings`) | `PATCH /api/v1/applications/{app}` | `update` |

---

## 4. project role 토큰 — REST(curl)

UI 대신 스크립트로. **CLI 가 안 되는 이 서버의 정식 대체 경로.**
role 생성은 project spec 수정이라 **최초 1회는 UI(§3 3~5단계)로 만드는 편이 쉽다**; 이후 **토큰
재발급은 REST 로** 반복한다.

```bash
# 1) admin 세션 토큰 획득 — 비밀번호는 화면/히스토리에 남기지 않는다
read -s -p "admin password: " PW; echo
SESSION=$(curl -s -X POST https://cd.obigo.com/api/v1/session \
  -H 'Content-Type: application/json' \
  -d "{\"username\":\"admin\",\"password\":\"$PW\"}" \
  | python3 -c 'import json,sys;print(json.load(sys.stdin).get("token",""))')
unset PW
[ -n "$SESSION" ] && echo "로그인 성공" || { echo "로그인 실패"; }

# 2) project 목록 확인 (대상 앱의 project 파악)
curl -s -H "Authorization: Bearer $SESSION" https://cd.obigo.com/api/v1/projects \
  | python3 -c 'import json,sys;print([i["metadata"]["name"] for i in json.load(sys.stdin).get("items",[])])'

# 3) 토큰 발급 (role 은 §3 에서 만들어 둔 상태)   expiresIn: 초 단위(7776000 = 90일)
curl -s -X POST -H "Authorization: Bearer $SESSION" -H 'Content-Type: application/json' \
  -d '{"expiresIn":7776000}' \
  https://cd.obigo.com/api/v1/projects/<PROJECT>/roles/ota-manager/token \
  | python3 -c 'import json,sys;print(json.load(sys.stdin).get("token","<발급 실패>"))'
```

- 마지막 출력이 **OTA Manager 에 넣을 토큰**이다. 안전한 곳(사내 비밀 관리소)에 보관.
- 세션 토큰(`$SESSION`)은 임시다. 셸을 닫으면 사라진다.

---

## 5. `argocd` CLI 가 왜 안 되나 (참고)

`cd.obigo.com` 앞단 nginx 가 **HTTP/1.1 전용(ALPN h2 없음)** 이고 **gRPC-Web POST 의 요청 본문을
백엔드로 전달하지 못한다.** 그래서:

| 명령 | 결과 |
|---|---|
| `argocd version --server cd.obigo.com --grpc-web` | ✅ 성공 (본문 없는 호출) |
| `argocd login cd.obigo.com [--grpc-web]` | ❌ **30초 후 `context deadline exceeded`** — 비밀번호 프롬프트에도 도달 못 함 |
| REST `curl POST /api/v1/session` | ✅ 정상 (0.8초, 401/200) |

→ **CLI 로 우회 옵션을 찾지 말고 UI/REST 를 쓴다.** (인프라 팀이 nginx 를 gRPC 통과하도록 고치면
CLI 도 정상화되지만, 토큰 발급에는 불필요.)

---

## 6. admin 로그인이 안 될 때 — 관리자 요청 문구

admin 비밀번호가 없으면 그 서버(210.216.54.215 클러스터) 관리자에게 아래를 요청한다.
**클러스터 접근을 공유받을 필요 없이 토큰만 받으면 된다.**

> cd.obigo.com ArgoCD 에서 OTA Manager 용 토큰이 필요합니다.
> `<PROJECT>` project 에 `ota-manager` role 을 만들고 `applications: get / sync / update`
> 권한을 준 뒤, 만료 90일 JWT 토큰을 발급해 전달해 주세요.
> (또는 admin 비밀번호나 해당 클러스터 kubeconfig 를 주시면 직접 진행하겠습니다.)

---

## 7. OTA Manager 에 주입

토큰을 **파일에 적어 커밋하지 않는다.** 주입 경로는 두 가지.

### 7.1 화면에서 주입 (운영 중 교체 — 권장)

| 실행 형태 | 위치 |
|---|---|
| **런처(hmi_launcher) 임베드** = 실차 HMI | 런처 **Settings → `OTA server (ArgoCD)`** |
| ota_monitor standalone | ota_monitor **Settings → `OTA server (ArgoCD)`** |

- `Server URL` = `https://cd.obigo.com`, `API token` = 발급받은 JWT → **Apply**.
- **빈 칸은 "변경 없음"**. 토큰만 교체할 때는 URL 을 비워 둔다.
- Manager 가 **실제로 재인증까지 마친 뒤** 결과를 돌려주므로 **Apply 성공 = 그 토큰이 동작함**.
- 적용값은 보드에 `otam_server_runtime.json`(소유자 전용 `0600`)으로 저장된다.
- 화면은 현재 토큰을 되돌려 보여주지 않는다(입력란은 항상 비어 시작).

> ⚠️ **영속화는 재시작까지만이다 — 재배포는 못 견딘다.** 저장 위치가
> `/oss/bin/config/otam_server_runtime.json` 인데 core 컨테이너의 bind mount 는 `/dev/shm`
> 하나뿐이라 **컨테이너 레이어 안**에 쓰인다. `docker restart` 는 견디지만 이미지를 바꿔
> `docker rm` 후 재생성하면 토큰이 사라지므로 **재배포 때마다 다시 주입**해야 한다
> (151 실측 2026-10-22). 재배포까지 견디게 하려면 호스트 경로를 bind mount 해야 한다.

### 7.2 배포 시 주입 (초기 설치)

```bash
# docker / systemd 환경변수
OTAM_SERVER_URL=https://cd.obigo.com
OTAM_SERVER_TOKEN=<발급받은 JWT>
```

| 환경변수 | 용도 |
|---|---|
| `OTAM_SERVER_URL` | OTA 서버 base url — **반드시 `https://`** |
| `OTAM_SERVER_TOKEN` | API 토큰. 설정 시 `/api/v1/session` 로그인을 생략 |
| `OTAM_SERVER_USERNAME` / `OTAM_SERVER_PASSWORD` | 대체 경로(local 계정 로그인). 토큰이 있으면 쓰지 않는다 |
| `OTAM_SERVER_TLS_VERIFY` | 자체서명 인증서 lab 서버에서만 `0`. `cd.obigo.com` 은 공인 인증서라 불필요 |

**우선순위**: `otam_config.json` < 환경변수 < **화면 주입(런타임)**. 운영자가 방금 교체한 토큰이
배포 환경의 낡은 값에 덮이지 않도록 런타임 주입이 최우선이다.

### 7.3 ⚠️ 주입 경로 전체 — `dds_bridge` 등재가 빠지면 **조용히 타임아웃**된다

화면 주입은 UI 혼자 하는 일이 아니라 **4 계층**을 지난다. 하나라도 빠지면 에러 없이
무응답으로 끝난다.

```
런처 Settings (Dart)
  → rosbridge  ws://<MMF 보드>:9090        (ext-ros2 컨테이너)
  → dds_bridge  rt/<topic>(ROS) ↔ <topic>(raw IDL)
  → OtaManager  SetOtaServerConfig 핸들러   (core 컨테이너)
  → ArgoCD      /api/v1/session 재인증 후 ret_code 회신
```

`dds_bridge` 는 **`AddPair` 로 명시 등재한 토픽만** 중계한다
(`service/extension/ros2/ext_comm/dds_bridge/main.cc`). 토픽을 새로 추가할 때 IDL·핸들러·UI 만
갖추고 이 등재를 빠뜨리면, rosbridge 는 publish 를 받아주지만 DDS 로 넘어가지 않아 요청이
그대로 타임아웃된다.

**실제로 그랬다 (151 실측 2026-10-22)** — `SetOtaServerConfig` 는 IDL·Manager·HMI 를 모두
갖췄는데 브릿지 등재만 빠져 있었고, 그래서 이 기능은 **처음부터 E2E 로 동작한 적이 없었다.**

계층별 진단 (같은 방법으로 다른 토픽도 점검할 수 있다):

```bash
# ① Manager 핸들러      — 0 이면 core 이미지가 옛 빌드
docker exec oss-mmf-core     sh -lc 'grep -c SetOtaServerConfig /oss/bin/OtaManager'
# ② 런타임 IDL          — 0 이면 ext-ros2 이미지가 옛 빌드 (IDL 은 런타임 로드)
docker exec oss-mmf-ext-ros2 sh -lc 'grep -c SetOtaServerConfig /oss/bin/idl/ota_mgr/OtamActorServiceMsg.idl'
# ③ 브릿지 등재          — 0 이면 AddPair 누락. ①②가 1 이상인데 무응답이면 여기다
docker exec oss-mmf-ext-ros2 sh -lc 'grep -c SetOtaServerConfig /oss/bin/dds_bridge'
```

③ 만 0 이면 `dds_bridge` 재빌드로 복구된다 — IDL 은 런타임 로드라 이미지의 것이 이미 맞다.

---

## 8. 【특수】 로컬 계정을 꼭 추가해야 할 때 — `argocd-cm` (kubectl 필요)

> project role(§3) 로 충분하면 이 절은 건너뛴다. 여기는 "머신 계정을 별도로 두어야 한다" 같은
> 경우다. **ArgoCD 에는 계정 생성 UI/CLI/API 가 없다 — `argocd-cm` ConfigMap 선언이 유일하다.**
>
> ⚠️ ArgoCD 는 원격 클러스터(210.216.54.215)에 있고, 개발 PC 의 kubectl 컨텍스트
> (`minikube`/`k3d-*`)는 그 클러스터에 **닿지 않는다.** 그 클러스터의 kubeconfig 를 확보했거나
> 관리자가 대신 실행할 때만 가능하다.

```bash
# 1) 계정 선언 (apiKey = 토큰 전용, 웹 로그인 불가한 머신 계정)
kubectl -n argocd patch configmap argocd-cm --type merge \
  -p '{"data":{"accounts.ota-manager":"apiKey"}}'

# 2) RBAC 부여 — 기존 policy.csv 가 있으면 edit 로 append (patch 는 덮어씀)
kubectl -n argocd get configmap argocd-rbac-cm -o yaml > argocd-rbac-cm.backup.yaml
kubectl -n argocd edit configmap argocd-rbac-cm
#   data.policy.csv 에 아래 4줄 추가:
#     p, role:ota-manager, applications, get,    default/*, allow
#     p, role:ota-manager, applications, sync,   default/*, allow
#     p, role:ota-manager, applications, update, default/*, allow
#     g, ota-manager, role:ota-manager

# 3) 토큰 발급 — CLI 는 이 서버에서 불가(§5) → REST 로
read -s -p "admin password: " PW; echo
SESSION=$(curl -s -X POST https://cd.obigo.com/api/v1/session \
  -H 'Content-Type: application/json' \
  -d "{\"username\":\"admin\",\"password\":\"$PW\"}" \
  | python3 -c 'import json,sys;print(json.load(sys.stdin).get("token",""))'); unset PW
curl -s -X POST -H "Authorization: Bearer $SESSION" -H 'Content-Type: application/json' \
  -d '{"name":"vehicle-fleet-01","expiresIn":"7776000s"}' \
  https://cd.obigo.com/api/v1/account/ota-manager/token \
  | python3 -c 'import json,sys;print(json.load(sys.stdin).get("token","<발급 실패>"))'
```

`default/*` 의 `default` 는 project 이름, `*` 는 앱 이름. 대상을 좁힐수록 안전하다.

---

## 9. 검증

### 9.1 토큰 단독 검증 (보드 없이, 로컬 PC 에서)

```bash
TOKEN='<발급받은 JWT>'
APP='<앱 이름>'

curl -s -o /dev/null -w 'get:  %{http_code}\n' \
  -H "Authorization: Bearer $TOKEN" \
  https://cd.obigo.com/api/v1/applications/$APP

# sync 는 실제로 동기화를 실행하니 확인용 앱에서만
curl -s -o /dev/null -w 'sync: %{http_code}\n' -X POST \
  -H "Authorization: Bearer $TOKEN" -H 'Content-Type: application/json' \
  -d '{}' https://cd.obigo.com/api/v1/applications/$APP/sync
```

`200` = 정상. `401` = 토큰 무효/만료, `403` = RBAC 부족(특히 `update` 누락), `404` = 앱 이름
오타 또는 project 불일치.

### 9.2 통합 검증

1. 화면(§7.1)에서 Apply → **성공 메시지 확인**
2. OTA Manager 로그: `Using configured API token.` 또는 `Server config updated (url=..., token=set)`
3. lfc/ota monitor 에서 대상 앱 상태가 갱신되는지 확인

> 앱 이름은 **ota_client 가 등록한 `app_names` 와 ArgoCD Application 이름이 정확히 같아야** 한다.
> Application 을 어떤 단위로 만들지는 **§12** 참조.

---

## 10. 트러블슈팅

| 증상 | 원인 / 조치 |
|---|---|
| `argocd login` 이 30초 후 `context deadline exceeded` | 이 서버는 CLI 불가(§5). **UI/REST 사용** |
| REST `/api/v1/session` 가 `401` | admin 비밀번호 불일치 또는 계정 비활성 |
| 화면 Apply 가 `401` | 토큰 만료/무효 → 재발급 후 재주입 |
| 조회·sync 는 되는데 **설정 변경만 `403`** | RBAC 에 **`update`** 누락 (§3 표) |
| `404 application not found` | 앱 이름 불일치 또는 다른 project 소속 (UI Applications 에서 정확한 이름 확인) |
| Manager 로그 `Redirect not followed — configure server.url with https://` | URL 을 `http://` 로 넣음 → `https://` |
| Manager 로그 SSL/CA 오류 | 컨테이너에 `ca-certificates` 부재. core 이미지는 이미 포함(2026-08) — 구 이미지면 갱신 |
| `kubectl ... connection refused 192.168.49.2` | 로컬 minikube 를 가리킴. ArgoCD 는 원격 클러스터라 로컬 kubectl 로는 §8 불가 |
| 화면에 `OTA Monitor 를 먼저 열었는지…`(런처) | 런처에서 OTA Monitor 패널을 한 번도 안 열어 컨트롤러 미등록 → 패널 열고 재시도 |

---

## 11. 보안 수칙 (요약)

1. **admin 계정/토큰 금지.** project role(또는 `apiKey` 머신 계정) + 최소 RBAC.
2. **만료를 반드시 설정**(예 90일). 무기한 토큰 금지.
3. 토큰은 **저장소 파일(`otam_config.json`)에 쓰지 않는다** — 환경변수 또는 화면 주입만.
4. 대상 범위를 좁힌다 — project·앱 단위로 최소화.
5. **이 경로는 평문이다.** ota_monitor/런처 → rosbridge(`ws://`, 비인증) → DDS(보안 미설정)
   구간에 토큰이 그대로 흐른다. 같은 망에서 관측 가능하다는 전제로 **범위·만료로 피해를 제한**한다.
   (중장기 과제: rosbridge `wss`+인증 또는 DDS Security)
6. 문제 시 즉시 폐기 — UI 의 해당 토큰 삭제, 또는 REST `DELETE`. 발급 시 식별자(`--id`/`name`)를
   차량·플릿별로 달리 두면 문제된 토큰만 골라 폐기할 수 있다.

---

## 12. ArgoCD Application 구조와 OTA 매핑 (앱을 어떤 단위로 만들 것인가)

토큰을 받았어도 **대상 Application 이 없거나 단위가 잘못 잡히면** OTA 가 동작하지 않는다.
자주 나오는 질문부터 정리한다.

### 12.1 Application 의 단위는 "git repo" 도 "도커 이미지" 도 아니다

ArgoCD Application 의 실제 단위는 **`source`(매니페스트) → `destination`(클러스터/네임스페이스) 매핑**이다:

```yaml
spec:
  source:                                  # 무엇을
    repoURL: https://github.com/<org>/<repo>.git
    path: <앱 매니페스트 경로>              # ← repo 안의 경로까지가 source 다
    targetRevision: HEAD
  destination:                             # 어디에
    server: https://kubernetes.default.svc
    namespace: default
  syncPolicy:
    automated: { prune: true, selfHeal: true }
```

- **git repo 당 하나가 아니다.** `repoURL` + **`path`** 조합이므로 **한 repo 안에서 path 만 달리해
  Application 을 여러 개** 만들 수 있고(모노레포), 반대로 여러 Application 이 같은 repo 를 봐도 된다.
  repo ↔ app 은 **N:M**.
- **도커 이미지 당 하나도 아니다.** ArgoCD 는 **이미지를 직접 배포하지 않는다.** 배포 대상은 git 안의
  **Kubernetes 매니페스트**이고, 이미지는 그 매니페스트 안의 한 필드(`image: repo:tag`)일 뿐이다.
- 실질적인 단위는 **"한 번에 함께 배포/롤백되는 워크로드 묶음"** 이다. 워크로드 1개 = 주 이미지 1개인
  경우가 많아 결과적으로 "앱 하나 = 이미지 하나" 처럼 보이지만, **묶는 기준은 이미지가 아니라 매니페스트**다.

### 12.2 OTA Manager 는 Application **이름** 단위로 동작한다

OTA Manager 의 호출은 전부 `/api/v1/applications/{name}` 이다(§3 표). 따라서:

- **OTA 로 개별 업데이트하고 싶은 단위마다 Application 을 하나씩** 만든다.
  이미지별로 따로 롤아웃하고 싶으면 → **이미지별 워크로드를 각각 별도 Application** 으로 분리한다.
  한 Application 에 여러 워크로드를 묶으면 그 앱의 sync 는 **묶인 것 전체**를 한 번에 맞춘다.
- Application 이름은 **ota_client 가 등록하는 `app_names` 와 정확히 같아야 한다.** 다르면 `404`.

```
OTA 대상 앱 1개
  └─ ArgoCD Application 1개 (project: partner)
       source: <repo>/<그 앱 경로>     ← 매니페스트가 image:tag 를 고정
       name  : ota_client 의 app_names 와 동일 ★
```

### 12.3 ⚠️ sync 는 "새 버전 배포" 가 아니라 "git 상태로 맞추기" 다

GitOps 모델이라 **여기서 오해가 가장 많다.**

- `RunOtaUpdate` → `POST /applications/{app}/sync` 의 의미는 **"클러스터를 git 의 현재 desired 상태로
  맞춰라"** 다.
- 그러므로 **새 이미지로 올리려면 git 매니페스트의 `image:` 태그가 먼저 바뀌어 있어야 한다.**
  git 이 그대로면 이미 `Synced` 라 sync 는 사실상 no-op 이고, **OTA 를 눌러도 아무 것도 안 바뀐다.**
- 이미지 태그를 자동으로 git 에 반영하려면 **ArgoCD Image Updater**(별도 컴포넌트)가 필요하다.
  없으면 태그 변경은 **CI 또는 사람이 git 에 커밋**해야 한다.

정리하면 OTA 흐름은 이렇게 된다:

```
새 이미지 빌드/푸시
      → (CI 또는 Image Updater) git 매니페스트의 image:tag 갱신
            → OTA Manager 가 sync 호출
                  → ArgoCD 가 클러스터를 git 상태로 수렴
```

### 12.4 체크리스트 (앱 등록 시)

- [ ] Application 이 **`partner`** project 에 있는가 (토큰 RBAC 범위가 `partner/*`)
- [ ] Application **이름 == ota_client `app_names`**
- [ ] `source.path` 가 그 앱의 매니페스트만 가리키는가 (다른 워크로드가 딸려오지 않는가)
- [ ] 업데이트 시 **git 의 image tag 를 바꾸는 주체**가 정해져 있는가 (CI / Image Updater / 수동)
- [ ] 자동동기화(`syncPolicy.automated`) 를 쓸지 — OTA Manager 가 `SetOtaSettings` 로 on/off 가능

---

## 13. private repo 연결 — Application 생성의 전제 (2026-10-15 실측)

토큰이 있어도 **Application 을 만들려면 ArgoCD 가 매니페스트 git repo 를 읽을 수 있어야** 한다.
매니페스트(`deploy/k3s/`)는 **private repo**(`obigo-gov/oss_multisw_framework`) 안에 있으므로
자격증명이 필요하다. **채택: SSH deploy key (읽기 전용)**.

### 13.1 먼저 막혔던 것 — 조직 정책으로 deploy key 비활성

처음 등록을 시도하면 다음과 같이 거부된다:

```bash
gh api repos/obigo-gov/oss_multisw_framework/keys -X POST --input dk.json
# → HTTP 422
# {"resource":"PublicKey","code":"custom",
#  "message":"Deploy keys are disabled for this repository"}
```

repo 개별 설정이 아니라 **조직 설정**이다. 확인·해제 방법:

```bash
# 확인 — false 면 막힌 상태
gh api orgs/obigo-gov --jq '.deploy_keys_enabled_for_repositories'

# 해제 (org owner/admin + 토큰에 admin:org 스코프 필요)
gh auth refresh -h github.com -s admin:org          # 브라우저 승인 (대화형)
gh api orgs/obigo-gov -X PATCH -F deploy_keys_enabled_for_repositories=true
```

> ⚠️ **조직 전체에 적용된다** — `obigo-gov` 의 모든 repo 에서 deploy key 가 가능해진다.
> 기본 gh 토큰 스코프(`gist, read:org, repo, workflow`)에는 **`admin:org` 가 없어** 그대로
> 실행하면 실패한다. UI 경로는 공식 문서에 명시돼 있지 않아 **API 방식이 확실하다.**

### 13.2 deploy key 생성·등록 (읽기 전용)

```bash
# 1) 키쌍 생성 — 개인키는 ArgoCD 에만 넣고, 어디에도 커밋하지 않는다
ssh-keygen -t ed25519 -f ./argocd-mmf-deploykey -N "" -C "argocd-readonly@cd.obigo.com"
chmod 600 ./argocd-mmf-deploykey

# 2) 공개키를 repo 에 read-only deploy key 로 등록
python3 - <<'EOF' > dk.json
import json; print(json.dumps({
  "title":"ArgoCD read-only (cd.obigo.com) - OTA GitOps",
  "key":open("argocd-mmf-deploykey.pub").read().strip(),
  "read_only":True}))
EOF
gh api repos/obigo-gov/oss_multisw_framework/keys -X POST --input dk.json

# 3) 검증 — 읽기는 되고 쓰기는 막혀야 정상
export GIT_SSH_COMMAND="ssh -i ./argocd-mmf-deploykey -o IdentitiesOnly=yes"
git ls-remote git@github.com:obigo-gov/oss_multisw_framework.git refs/heads/develop   # SHA 출력 = OK
git push --dry-run git@github.com:obigo-gov/oss_multisw_framework.git HEAD:refs/heads/__probe__
# → "Please make sure you have the correct access rights" = 쓰기 차단 확인(정상)
```

> **`read_only: true` 를 반드시 준다.** 빠뜨리면 쓰기 가능한 키가 되어, ArgoCD 가 탈취될 경우
> 소스 저장소까지 위험해진다. 등록 후 **위 3) 쓰기 차단 검증까지** 하는 것을 절차로 둔다.

**실측 기록(2026-10-15)**: org 설정 해제 후 등록 성공 — key id `166493028`, `read_only=true`.
읽기 `refs/heads/develop` 조회 성공, 쓰기 거부 확인.

### 13.3 ⚠️ project role 토큰으로는 등록·생성을 할 수 없다 (실측)

`ota-manager` role 의 정책은 **`applications` 의 `get`/`sync`/`update` 뿐**이다.
repo 등록과 Application **생성**은 범위 밖이라 **admin 이 필요**하다.

```bash
curl -X POST -H "Authorization: Bearer $OTA_TOKEN" https://cd.obigo.com/api/v1/repositories
# → HTTP 403
```

| 작업 | 필요 권한 | 누가 |
|---|---|---|
| repo 등록 (`POST /repositories`) | `repositories, create` | **admin** |
| Application 생성 (`POST /applications`) | `applications, create` | **admin** |
| 앱 조회·sync·설정변경 | role 정책(get/sync/update) | OTA Manager 토큰 ✅ |

> 즉 **초기 구축(repo 등록 + Application 생성)은 admin 이 1회** 수행하고, 이후 **운영(조회·OTA
> 실행)은 좁은 role 토큰**이 담당한다. 이 분리가 의도된 설계다 — 차량에 배포되는 토큰에
> 생성 권한을 주지 않는다.

### 13.4 repo 등록 (admin, 최초 1회)

**UI**
1. `https://cd.obigo.com` → admin 로그인
2. **Settings → Repositories → CONNECT REPO → VIA SSH**
   - Repository URL: `git@github.com:obigo-gov/oss_multisw_framework.git`
   - Project: `partner`
   - SSH private key data: `argocd-mmf-deploykey` **파일 내용 전체** 붙여넣기
   - **CONNECT** → 상태가 `Successful` 인지 확인

**REST**
```bash
read -s -p "admin password: " PW; echo
ADMIN=$(curl -s -X POST https://cd.obigo.com/api/v1/session \
  -H 'Content-Type: application/json' \
  -d "{\"username\":\"admin\",\"password\":\"$PW\"}" \
  | python3 -c 'import json,sys;print(json.load(sys.stdin)["token"])'); unset PW

# argocd-repo.json — SSH deploy key 를 사용하는 repository credential JSON
# jq 가 있으면 아래 명령으로 조립한다 (키 파일의 개행이 \n 으로 올바르게 치환된다):
jq -n --arg repo "git@github.com:<ORG>/<REPO>.git" \
      --arg key "$(cat ~/.ssh/argocd-mmf-deploykey)" \
      '{repo:$repo,type:"git",sshPrivateKey:$key,project:"partner"}' > argocd-repo.json
# jq 가 없을 때는 직접 작성 (개행을 \n 으로 치환 필수):
# {
#   "repo": "git@github.com:<ORG>/<REPO>.git",
#   "type": "git",
#   "sshPrivateKey": "-----BEGIN OPENSSH PRIVATE KEY-----\n<키 내용>\n-----END OPENSSH PRIVATE KEY-----\n",
#   "project": "partner"
# }

# sshPrivateKey 는 파일에서 읽어 JSON 으로 — 셸 히스토리에 평문으로 남기지 않는다
curl -s -X POST -H "Authorization: Bearer $ADMIN" -H 'Content-Type: application/json' \
  --data @argocd-repo.json https://cd.obigo.com/api/v1/repositories
```

repo 가 연결되면 Application 의 `status.sync.revision` 에 git 커밋 SHA 가 해석돼 들어온다 —
**deploy key 가 실제로 동작하는지의 증거**다(해석 실패면 `ComparisonError` 가 뜬다).

### 13.5 Application 등록 (admin, 앱마다 1회)

#### ⚠️ 먼저 — 두 가지를 빠뜨리면 반드시 실패한다

**(1) `CreateNamespace=true` 를 켠다.** AppProject 의 리소스 허용 목록은 **비대칭**이다:

| 목록 | 비어 있을 때 |
|---|---|
| `clusterResourceWhitelist` | **cluster-scoped 전면 금지** |
| `namespaceResourceWhitelist` | namespaced **전부 허용** |

`Namespace` 는 cluster-scoped 라 **project 가 만들 수 없다.** 실측(2026-10-15):

```
Namespace/adsw  status=SyncFailed
  "resource :Namespace is not permitted in project partner"
→ 앱 전체가 phase=Failed, "one or more synchronization tasks are not valid"
```

대상 namespace 생성은 **Application 의 syncOptions** 에 맡긴다(ArgoCD 관용 패턴).

**(2) 매니페스트에 `Namespace` 를 선언하지 않는다.** `deploy/k3s/<app>/` 에 `namespace.yaml` 을
두면 (1)을 켜도 **그 리소스 자체가 sync 대상**이 되어 같은 이유로 거부된다.

> project 에 `clusterResourceWhitelist` 를 추가하는 방법도 있지만 **권장하지 않는다** — 차량
> project 가 cluster-scoped 리소스를 만들 수 있게 되어 최소권한이 넓어진다. OTA 가 다루는 것은
> 워크로드(namespaced)뿐이다.

#### UI — Applications → **+ NEW APP**

| 필드 | 값 |
|---|---|
| Application Name | `autoware-decision` ← **디렉토리명·`app_names` 와 동일**(§12.2) |
| Project | `partner` |
| SYNC POLICY | **Manual** (OTA Manager 가 트리거하는 설계 — Automatic 이면 중복) |
| **☑ AUTO-CREATE NAMESPACE** | **반드시 체크** ← 빠뜨리면 위 (1) 로 실패 |
| Repository URL | `git@github.com:obigo-gov/oss_multisw_framework.git` |
| Revision | `HEAD` (= default 브랜치 `develop`) |
| Path | `deploy/k3s/autoware-decision` |
| Cluster / Destination Name | `vehicle-NN` (argocd-agent 등록 이름 — URL 이 아닌 **이름**으로 선택) |
| Namespace | `adsw` ← **project `destinations` 와 일치해야 생성이 허용된다** |

> ⚠️ **pull 형(argocd-agent)에서는 `destination.server` (URL)를 쓰지 않는다.** `destination.name`
> (agent 이름)으로 차량을 선택해야 한다. `server:` 에 URL 을 넣으면 hub controller 가 직접
> 차량 6443 에 접속을 시도하다 실패한다.

#### REST

```bash
cat > app.json <<'EOF'
{
  "metadata": { "name": "autoware-decision" },
  "spec": {
    "project": "partner",
    "source": {
      "repoURL": "git@github.com:obigo-gov/oss_multisw_framework.git",
      "path": "deploy/k3s/autoware-decision",
      "targetRevision": "HEAD"
    },
    "destination": {
      "name": "vehicle-NN",
      "namespace": "adsw"
    },
    "syncPolicy": { "syncOptions": ["CreateNamespace=true"] }
  }
}
EOF
curl -s -X POST -H "Authorization: Bearer $ADMIN" -H 'Content-Type: application/json' \
  --data @app.json https://cd.obigo.com/api/v1/applications
```

앱이 여러 개면 `name` 과 `path` 만 바꿔 반복한다 (`autoware-control`, `autoware-perception` …).

#### 왜 admin 이어야 하나 (실측)

OTA Manager 토큰(project role)으로 생성하면 거부된다:

```
POST /api/v1/applications → HTTP 403
"permission denied: applications, create, partner/autoware-control,
 sub: proj:partner:ota-manager"
```

role 에 `create` 를 추가하면 가능해지지만 **권장하지 않는다** — 이 토큰은 **차량에 배포**되므로,
유출 시 임의의 Application 을 만들 수 있게 된다. 앱이 자주 늘어난다면 `create` 를 여는 대신
**App-of-Apps**(Application 정의를 git 에 두고 상위 앱 하나만 admin 이 생성)를 검토한다.

### 13.6 sync 실행과 검증 (E2E)

등록이 끝나면 **OTA Manager 와 같은 경로**로 동작을 확인한다.

```bash
# 토큰은 화면/히스토리에 남기지 않는다 — read -rs 로 붙여넣기
read -rs OTA; echo
APP=autoware-decision

# 1) git 최신 상태를 다시 읽게 한다(선택) — 방금 push 했다면
curl -s -o /dev/null -w 'refresh: %{http_code}\n' -H "Authorization: Bearer $OTA" \
  "https://cd.obigo.com/api/v1/applications/$APP?refresh=hard"

# 2) sync 트리거 — RunOtaUpdate 가 호출하는 바로 그 엔드포인트
curl -s -o /dev/null -w 'sync:    %{http_code}\n' -X POST \
  -H "Authorization: Bearer $OTA" -H 'Content-Type: application/json' -d '{}' \
  "https://cd.obigo.com/api/v1/applications/$APP/sync"

# 3) 결과 확인 — GetOtaUpdateState 가 읽는 필드들
curl -s -H "Authorization: Bearer $OTA" "https://cd.obigo.com/api/v1/applications/$APP" \
 | python3 -c 'import json,sys; a=json.load(sys.stdin); st=a["status"]; op=st.get("operationState",{})
print("sync    =", st.get("sync",{}).get("status"))
print("health  =", st.get("health",{}).get("status"))
print("phase   =", op.get("phase"), op.get("message",""))
print("revision=", st.get("sync",{}).get("revision","")[:8])
for r in (op.get("syncResult",{}) or {}).get("resources",[]):
    print(" ", r["kind"]+"/"+r["name"], r["status"], r.get("message","")[:100])'

# 4) 클러스터에서 실물 확인
ssh <board> 'kubectl get deploy,pod -n adsw -o wide'
```

**판정 기준**

| 값 | 의미 |
|---|---|
| `sync=Synced` + `phase=Succeeded` | **매니페스트 적용 성공** — OTA 경로가 통했다 |
| `health=Progressing` | 리소스는 만들어졌고 Pod 가 뜨는 중(이미지 pull 등). 정상 경과 |
| `health=Missing` | 아직 아무것도 안 만들어짐 — sync 가 실패했는지 `phase` 를 본다 |
| `phase=Failed` + `not valid` | 리소스가 project 정책에 걸렸다 → `syncResult.resources[].message` 를 본다 |

**실측 기록(2026-10-15)**: `autoware-decision` — 1차 sync 는 Namespace 거부로 `Failed`,
매니페스트에서 Namespace 를 빼고 `CreateNamespace=true` 를 켠 뒤 재시도해
`sync=Synced / phase=Succeeded / revision=7bb7e49`, 클러스터에 `Deployment` + `Pod` 생성 확인
(`nodeSelector` 대로 `beyhpc` 노드 배치).

**실측 기록(2026-10-22) — 토큰 주입부터 sync 까지 한 흐름으로 검증**:
`SetOtaServerConfig`(토큰 주입) → `SetAppUpdate`(업데이트 트리거) 를 **런처 Settings 와 같은
rosbridge 와이어**로 보내 양쪽 `ret_code=1` 확인. 부수 효과 3 중 확인:

| 증거 | 값 |
|---|---|
| 보드 영속화 | `-rw------- ossuser 304B otam_server_runtime.json` @ 15:44 |
| Application | `sync=Synced` / `health=Healthy` / `phase=Succeeded` |
| **sync 주체·시각** | **`initiatedBy.username = proj:partner:ota-manager`**, `startedAt 15:44:52Z` |

`initiatedBy` 가 project role 계정으로 찍히는 것이 "주입한 토큰으로 Manager 가 직접 인증해
sync 를 돌렸다"는 결정적 증거다 — 사람이 curl 로 돌린 sync 와 구분된다.

> 이때 `dds_bridge` 등재 누락(§7.3)을 먼저 고쳐야 했다. 고치기 전에는 1 단계에서 30 초 무응답.

> ⚠️ **여러 앱을 동시에 sync 하지 않는다.** autoware 파티션은 같은 `ROS_DOMAIN_ID`(42)를 쓰므로
> 기존 docker 인스턴스나 다른 파티션과 겹치면 ROS 노드 이름이 충돌한다. 등록은 한꺼번에 해도
> **sync 는 하나씩** 확인하며 진행한다.

### 13.7 deploy key 를 못 쓰는 환경이라면 (대안)

조직 정책을 풀 수 없을 때의 선택지. 권장 순서는 **GitHub App → fine-grained PAT**.

| 방식 | ArgoCD 설정 | 장점 | 단점 |
|---|---|---|---|
| **GitHub App** | `appId`+`installationId`+privateKey | 조직 표준, 개인 계정 비의존, 감사 용이 | 초기 설정이 무겁다 |
| **fine-grained PAT** | HTTPS + username(아무 값) + PAT | 설정 간단 | **개인 계정에 묶임**, 만료 관리 |
| 전용 public repo | URL 만 (자격증명 0) | 가장 단순 | `obigo-gov` 는 **public repo 생성 차단**(실측, public 0개) — 사실상 불가 |
| Harbor(OCI) 소스 | OCI + 레지스트리 자격증명 | GitHub 무관 | kustomize→Helm 전환 필요, git 정본 성질 약화 |

---

## 14. 참고

- OTA Manager ↔ ArgoCD 연동: `service/core/ota_mgr/otam_server_service/otam_server_service.cc`
- 토큰 주입 DDS 계약: `idl/dds/ota_mgr/OtamActorServiceMsg.idl` (`SetOtaServerConfig`)
- OTA Client 연동 계약: `docs/guide/ota-client-autosar-integration-guide.md`
- ArgoCD 공식 문서: [User Management](https://argo-cd.readthedocs.io/en/stable/operator-manual/user-management/) ·
  [RBAC](https://argo-cd.readthedocs.io/en/stable/operator-manual/rbac/) ·
  [Project Roles](https://argo-cd.readthedocs.io/en/stable/user-guide/projects/#project-roles)
