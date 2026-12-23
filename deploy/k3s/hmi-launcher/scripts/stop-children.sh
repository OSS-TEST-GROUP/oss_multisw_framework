#!/bin/bash
# stop-children.sh — 런처가 docker 로 띄운 하위 컨테이너(rviz2 등)를 멈춘다.
#
# 부르는 곳 (deployment.yaml):
#   - preStop      런처가 내려갈 때 (OTA 교체·정지)
#   - launcher-start.sh  런처가 뜰 때 — 크래시처럼 preStop 이 돌지 못한 경우의 남은 것까지
#
# 하위 컨테이너는 런처 안의 앱(rviz2_panel 등)이 docker.sock 으로 띄운 것이라 런처와 생명주기가
# 따로다. 런처만 바뀌면 옛 셸에 붙어 있던 창이 고아로 남고, 컴포지터를 재시작하면 연결이 끊긴 채
# 남는다. 그래서 런처를 다시 띄우기 전에 함께 내린다.
#
# 식별:
#   1) 라벨 org.obigo.hmi.owner=hmi_launcher — 하위 컨테이너를 띄우는 쪽이 붙인다
#   2) 라벨 도입 전 컨테이너: rviz2_panel 설정의 containerName (기본 rviz2)
set -u

OWNER_LABEL="org.obigo.hmi.owner=hmi_launcher"
RVIZ_CFG="${XDG_CONFIG_HOME:-/cfg}/rviz2_panel/config_def.json"

log() { echo "[stop-children] $*"; }

ids=$(docker ps -q --filter "label=${OWNER_LABEL}")

rviz_name=$(sed -n 's/.*"containerName"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' "$RVIZ_CFG" 2>/dev/null | head -1)
rviz_name=${rviz_name:-rviz2}
ids="$ids $(docker ps -q --filter "name=^/${rviz_name}\$")"

ids=$(echo $ids | tr ' ' '\n' | sort -u | tr '\n' ' ')
if [ -z "${ids// /}" ]; then
  log "실행 중인 하위 컨테이너 없음"
  exit 0
fi

# 이름을 먼저 남긴다 — 멈춘 뒤엔 docker ps 에 안 나온다
log "멈춤: $(docker inspect --format '{{.Name}}' $ids | tr -d '/' | tr '\n' ' ')"
# docker stop: SIGTERM 후 5초. 지우지는 않는다 — rviz2_panel 이 다음 기동 때 rm -f 후 새로 만든다
docker stop -t 5 $ids >/dev/null || log "일부 컨테이너를 멈추지 못했다"
