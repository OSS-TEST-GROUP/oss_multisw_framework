# ros2 ota_client 설정

## ota_client_config.json

OTA Client 가 OTA Manager 에 **등록할 app 목록**이다. 여기 적힌 이름이 그대로
`SetOtaClientRegistration` 의 `app_list` 로 발행된다.

```json
{
  "client_name": "ros2_ota_client",
  "apps": [ { "name": "autoware-decision", "status": "installed" } ]
}
```

### ⚠️ 이름은 세 곳이 반드시 같아야 한다

| 곳 | 값 |
|---|---|
| 이 파일의 `apps[].name` | `autoware-decision` |
| `deploy/k3s/<디렉토리>` | `autoware-decision` |
| ArgoCD Application 이름 | `autoware-decision` |

하나라도 다르면 OTA Manager 의 `GET/POST /api/v1/applications/{name}` 이 **404** 로 실패한다
(`docs/guide/argocd-account-token-guide.md` §12.2).

## ⚠️ 배치 — 이 파일이 실제로 읽히게 해야 한다

`main.cc` 의 탐색 순서:

```
--config <path>  >  $OTA_CLIENT_CONFIG  >  config/ota_client_config.json (cwd 기준)
```

컨테이너에서 `ota_client` 의 **cwd 는 `/oss`** 이므로 기본 경로는 `/oss/config/ota_client_config.json`
이다. **이 디렉토리는 런타임 이미지에 없다** — 실측(2026-10-20, 151 보드):

```
/oss/config/            → 디렉토리 없음
OTA_CLIENT_CONFIG       → 미설정
실행 인자               → --config 없음
```

이 상태면 `Initialize()` 가 실패해 **등록이 일어나지 않는다.** Manager 쪽
`otam_client_apps.json` 에 보이는 내용은 **과거에 저장된 영속 기록**이지 현재 client 가 보낸
것이 아니므로, 그 파일만 보고 "등록이 동작한다"고 판단하면 안 된다.

### 배치 방법 (둘 중 하나)

```bash
# (a) env 주입 — 이미지 변경 없이. 호스트 마운트(/config)를 활용한다
#     ext-ros2 는 <호스트>/oss → /config 로 마운트돼 있다
cp ota_client_config.json <호스트>/oss/viss-config/
docker run ... -e OTA_CLIENT_CONFIG=/config/viss-config/ota_client_config.json ...

# (b) 이미지에 포함 — 정식 경로
#     Dockerfile 이 이 파일을 /oss/config/ 로 복사하도록 한다
```

(a)는 검증용으로 빠르고, (b)가 양산 경로다. 어느 쪽이든 기동 로그의
`[ota_client] config path: ...` 줄로 실제 사용된 경로를 확인한다.
