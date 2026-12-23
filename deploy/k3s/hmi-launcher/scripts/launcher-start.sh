#!/bin/bash
# launcher-start.sh — hmi-launcher 컨테이너의 시작 래퍼. 매 기동마다 돈다
# (Pod 재생성·OTA 교체뿐 아니라 같은 Pod 안의 컨테이너 재시작에서도 — initContainer 는 이 경우 안 돈다).
#
# 왜 필요한가 (63 실측 2026-10-25):
#   컴포지터가 띄운 agl-shell-grpc-server 가 agl_shell 을 대리(doas)로 잡는다. 컴포지터를 막 띄운
#   뒤에는 런처가 정상적으로 자리를 잡지만, grpc 서버가 살아 있는 동안 런처가 내려갔다 다시 뜨면
#   새 런처가 "agl_shell extension already in use" 로 거부돼 화면이 검게 남는다(3 회 재현).
#   OTA 의 Pod 교체가 정확히 이 경우다. → 런처를 띄우기 전에 컴포지터를 새로 시작한다.
#   (근본 수정은 AGL 컴포지터의 grpc 프록시 쪽이다 — 업체 요청 사항)
#
# 순서:
#   1. 하위 컨테이너(rviz2 등)를 멈춘다 — 컴포지터 재시작으로 끊길 창을 먼저 정리
#   2. 컴포지터가 active 가 될 때까지 기다린다 — 부팅 직후엔 k3s 가 먼저 뜰 수 있다
#   3. 컴포지터가 뜬 지 FRESH_SEC 이 지났으면 재시작한다. 막 뜬 컴포지터(부팅)는 그대로 둔다 —
#      그때는 아직 어떤 런처도 붙었다 떨어지지 않아 grpc 서버가 자리를 잡지 않았다.
#      혹시 그 사이에 실패해도 다음 재시작(크래시 백오프 ≥10s)에선 이 조건에 걸려 스스로 복구된다.
#   4. 새 Wayland 소켓을 기다린 뒤 원래 ENTRYPOINT(agl-run.sh)로 넘긴다
#
# 호스트 명령은 nsenter 로 PID 1 의 네임스페이스에서 실행한다(Pod 에 hostPID·privileged 필요).
set -u

SCRIPTS=$(dirname "$0")
FRESH_SEC=${FRESH_SEC:-30}
SOCKET="${XDG_RUNTIME_DIR}/${WAYLAND_DISPLAY}"

log()  { echo "[launcher-start] $*"; }
host() { nsenter -t 1 -m -u -i -n -p -- "$@"; }

# 1
"$SCRIPTS/stop-children.sh"

# 2 — 죽어 있으면(failed) 기다리지 않고 바로 살린다. 셸(런처)이 rviz2 같은 클라이언트를 남긴 채
#     내려가면 컴포지터가 SIGSEGV 로 죽는다(63 실측 2026-10-25 15:19:58). preStop 이 하위 컨테이너를
#     먼저 내려 이 경우를 막지만, 런처가 크래시하면 preStop 이 돌지 않는다 — 그 복구 경로다.
for _ in $(seq 1 120); do
  state=$(host systemctl is-active agl-compositor)
  [ "$state" = active ] && break
  if [ "$state" = failed ]; then
    log "컴포지터가 죽어 있다(failed) → 바로 시작"
    host systemctl restart agl-compositor
  fi
  sleep 1
done
[ "$(host systemctl is-active agl-compositor)" = active ] || log "경고: agl-compositor 가 120s 안에 active 가 아니다"

# 3
since_us=$(host systemctl show -p ActiveEnterTimestampMonotonic --value agl-compositor)
up_us=$(awk '{printf "%d", $1 * 1000000}' /proc/uptime)
age=$(( (up_us - ${since_us:-0}) / 1000000 ))
if (( age > FRESH_SEC )); then
  old_inode=$(stat -c %i "$SOCKET" 2>/dev/null || echo none)
  log "컴포지터가 ${age}s 전부터 떠 있다 → 재시작 (grpc 서버의 agl_shell 대리를 푼다)"
  host systemctl restart agl-compositor
  # 4 — 옛 소켓에 붙지 않도록 inode 가 바뀔 때까지 기다린다
  for _ in $(seq 1 60); do
    new_inode=$(stat -c %i "$SOCKET" 2>/dev/null || echo none)
    [ "$new_inode" != none ] && [ "$new_inode" != "$old_inode" ] && break
    sleep 1
  done
else
  log "컴포지터가 막 떴다(${age}s) → 그대로 둔다"
fi

for _ in $(seq 1 60); do
  [ -S "$SOCKET" ] && break
  sleep 1
done
[ -S "$SOCKET" ] || log "경고: $SOCKET 이 없다"

log "exec /usr/local/bin/agl-run.sh $*"
exec /usr/local/bin/agl-run.sh "$@"
