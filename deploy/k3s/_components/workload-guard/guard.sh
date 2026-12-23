#!/bin/bash
# guard.sh — k3s 워크로드의 "k3s 우선 · docker 대체" 규약 (Pod 쪽). 사용법: guard.sh <원래 명령...>
#
# 보드의 adsw_manager 는 k8s API 가 아니라 이 디렉토리의 파일 잠금으로 판단한다. 대체가 필요한
# 순간(차량 클러스터의 server 가 없어 kubelet 이 못 뜸)에는 API 도 없기 때문이다. 잠금은 쥔
# 프로세스가 죽으면 커널이 풀어 준다. 디렉토리는 디스크라 재부팅해도 남는다 — 대체 기동이
# 필요한 것이 바로 재부팅 직후라서, 마지막 OTA 버전의 정보가 거기 있어야 한다.
#
#   <W>.claim   Pod 가 사는 동안 배타로 쥔다       → adsw_manager: "k3s 가 맡았다, 대체를 내려라"
#   <W>.run     실제로 도는 쪽이 배타로 쥔다       → 커널이 Pod 와 docker 대체의 동시 실행을 막는다
#   <W>.image   이 Pod 의 이미지(digest)           → adsw_manager 가 docker 에 같은 버전을 받아 둔다
#   <W>.start.sh / <W>.env   (선택) 대체가 실행할 스크립트와 환경 — 마지막 OTA 버전 그대로
#   <W>.mode    adsw_manager 가 남기는 보드의 모드(k3s|docker) — k3s 일 때만 Pod 가 돌린다. docker 거나
#               파일이 없으면 기다리기만 한다(기본은 docker — k3s 는 명시한 보드만)
#               (돌던 중에 docker 로 바뀌면 워크로드를 내리고 기다린다 — Settings 의 모드 전환)
#   <W>.hold    adsw_manager 가 남기는 운영자 정지(lfc_monitor Stop). 있으면 워크로드를 내리고 기다리고,
#               지워지면(Start) 다시 넘겨받는다. Pod 는 그대로 Running — ArgoCD 는 Synced 를 유지한다
#   <W>.pod     이 스크립트가 사는 동안(기다리는 중 포함) 배타로 쥔다 → adsw_manager: "Pod 는 있다".
#               hold 로 기다리는 Pod 와, Pod 가 아예 없는 경우(server 다운 → docker 대체)를 가른다
#
# 환경: OSS_WORKLOAD(워크로드 이름) OSS_WORKLOAD_IMAGE(자기 이미지, kustomize 가 채움)
#       OSS_WORKLOAD_START(대체에 넘길 스크립트 경로, 선택) OSS_WORKLOAD_ENV(넘길 변수 이름들, 선택)
#       OSS_FALLBACK_CONTAINER(docker 대체 컨테이너 이름 — docker.sock 이 있을 때 직접 내린다, 선택)
set -u
D="${OSS_WORKLOAD_DIR:-/var/lib/oss-workload}"
W="${OSS_WORKLOAD:?OSS_WORKLOAD 가 없다}"
log() { echo "[k3s-guard] $W: $*"; }
# hold·mode 파일을 보는 주기(초). lfc_monitor 의 Start/Stop 이 이만큼 늦게 반영된다 — 10 초였을 때
# Stop 이 최대 13 초 걸려 lfc 가 응답을 기다리다 요청을 두세 번 다시 보냈다(151 실측 2026-10-28).
# 파일 두 개를 보는 것뿐이라 1 초로 둬도 부담이 없다.
POLL="${OSS_WORKLOAD_POLL_SEC:-1}"

# 보드의 adsw_manager(ext 컨테이너)는 root 가 아니라 ossuser(uid 1000)로 돈다 — 이 디렉토리에
# <W>.synced·<W>.hold 를 써야 하는데 hostPath DirectoryOrCreate 는 root 0755 로 만든다(151 실측 2026-10-27).
# /tmp 와 같은 sticky 1777 로 둔다: 누구나 만들 수 있고 남의 파일은 지울 수 없다.
chmod 1777 "$D" 2>/dev/null || log "경고: $D 권한을 바꾸지 못했다 — 대체 이미지 동기화가 반복될 수 있다"

# 임시 파일 → mv 로 바꿔 반쯤 쓴 파일을 읽지 않게
publish() { printf '%s' "$2" > "$D/$1.tmp.$$" && mv -f "$D/$1.tmp.$$" "$D/$1"; }

# 워크로드를 지금 돌리면 안 되는 이유. 비면 돌려도 된다. 모드를 모르면(파일이 없거나 비었다) docker 로 본다 —
# adsw_manager 가 k3s 라고 적어 줄 때까지 기다린다.
# $1=running: 이미 돌리는 중. 이때는 모드를 모르는 것만으로 내리지 않는다 — adsw_manager 는 파일을 비우고
# 다시 쓰므로(재시작 때마다) 그 순간을 읽으면 멀쩡한 워크로드가 내려간다.
hold_reason() {
  local mode
  mode="$(cat "$D/$W.mode" 2>/dev/null)"
  if [ "$mode" = docker ]; then echo "보드가 docker 모드다 — docker 가 돌린다"
  elif [ "$mode" != k3s ] && [ "${1:-}" != running ]; then echo "모드를 모른다($W.mode 없음) — docker 모드로 본다"
  elif [ -e "$D/$W.hold" ]; then echo "운영자가 멈췄다(lfc_monitor Stop)"
  fi
}

# Pod 가 있다는 표시 — 기다리는 동안에도 쥔다. 잠금은 이 스크립트(PID 1)가 죽을 때 풀린다.
exec 7>>"$D/$W.pod"
flock -n 7 || log "경고: <W>.pod 를 다른 인스턴스가 쥐고 있다"

# 워크로드는 setsid 로 자기 프로세스 그룹에 띄운다 — 내릴 때 손자(ros2 launch 의 노드들)까지 한 번에
# 신호를 보내야, 잠금을 물려받은 프로세스가 남아 claim·run 을 계속 쥐는 일이 없다.
stop_child() {
  kill -TERM -- "-$child" 2>/dev/null || kill -TERM "$child" 2>/dev/null
  for _ in $(seq 30); do
    kill -0 "$child" 2>/dev/null || break
    sleep 1 7>&- 8>&- 9>&-
  done
  kill -KILL -- "-$child" 2>/dev/null
  wait "$child" 2>/dev/null
}

while true; do
  # 0) 기다림 — docker 모드이거나 운영자가 멈췄으면 claim 을 잡지 않고 기다린다. 끝나 버리면
  #    CrashLoopBackOff 가 된다. 조건이 풀리면 이어서 넘겨받는다.
  why="$(hold_reason)"
  if [ -n "$why" ]; then
    log "$why. 풀릴 때까지 기다린다"
    # PID 1 의 bash 는 SIGTERM 기본 동작이 없다 — Pod 삭제가 grace 끝까지 걸리지 않게 직접 끝낸다
    trap 'exit 0' TERM INT
    while [ -n "$(hold_reason)" ]; do sleep "$POLL" 7>&- & wait $!; done
    trap - TERM INT
    log "풀렸다 — 넘겨받는다"
  fi

  # 1) claim — 다른 Pod 가 쥐고 있으면(Recreate 라 정상이라면 없다) 잠깐 기다린 뒤 포기한다.
  #    adsw_manager 의 확인은 공유 잠금을 아주 잠깐 잡으므로 바로 실패하지 않게 -w 를 둔다.
  exec 8>>"$D/$W.claim"
  flock -w 10 8 || { log "claim 을 잡지 못했다 — 다른 인스턴스가 있다"; exit 1; }

  # 2) 대체가 쓸 정보를 남긴다
  publish "$W.image" "${OSS_WORKLOAD_IMAGE:-}"$'\n'
  if [ -n "${OSS_WORKLOAD_START:-}" ]; then
    publish "$W.start.sh" "$(cat "$OSS_WORKLOAD_START")"$'\n'
  fi
  if [ -n "${OSS_WORKLOAD_ENV:-}" ]; then
    envfile=""
    # 이 Pod 에 정의된 변수만 남긴다 — 빈 값으로 넘기면 "없음" 과 "빈 문자열" 이 달라진다
    for name in $OSS_WORKLOAD_ENV; do
      [ -n "${!name+x}" ] && envfile+="$name=${!name}"$'\n'
    done
    publish "$W.env" "$envfile"
  fi

  # 3) docker 대체가 돌고 있으면 내린다. docker.sock 이 없는 Pod 는 adsw_manager 가 claim 을 보고 내린다.
  #    멈춰 있는 컨테이너에도 docker stop 은 0 을 돌려준다 — 돌고 있을 때만 내리고 알린다.
  if [ -n "${OSS_FALLBACK_CONTAINER:-}" ] && [ -S /var/run/docker.sock ] &&
     [ "$(docker inspect -f '{{.State.Running}}' "$OSS_FALLBACK_CONTAINER" 2>/dev/null)" = true ]; then
    docker stop -t 10 "$OSS_FALLBACK_CONTAINER" >/dev/null 2>&1 && log "docker 대체를 내렸다"
  fi

  # 4) run — 대체가 쥐고 있으면 내려갈 때까지 기다린다. 이 잠금 덕에 두 벌이 동시에 돌 수 없다.
  exec 9>>"$D/$W.run"
  if ! flock -n 9; then
    log "docker 대체가 아직 돈다 — 내려가기를 기다린다"
    flock 9
  fi
  log "시작 (image=${OSS_WORKLOAD_IMAGE:-?})"

  # 5) 실행 — exec 하지 않고 자식으로 둔다. 운영 중에 보드가 docker 모드로 바뀌거나(HMI Settings)
  #    운영자가 멈추면(lfc_monitor Stop) 워크로드만 내리고 잠금을 놓은 뒤 0) 으로 돌아간다 — claim 이
  #    풀려야 adsw_manager 가 docker 로 넘겨받거나 STOPPED 로 보고한다. 컨테이너를 끝내지 않으므로
  #    kubelet 재시작 횟수·백오프가 늘지 않는다. sleep 에는 잠금 fd 를 넘기지 않는다.
  setsid "$@" &
  child=$!
  # Pod 삭제·교체 때 받은 신호를 워크로드에 넘긴다
  trap 'stop_child; exit 143' TERM INT
  why=""
  while kill -0 "$child" 2>/dev/null; do
    why="$(hold_reason running)"
    if [ -n "$why" ]; then
      log "$why — 워크로드를 내린다"
      stop_child
      break
    fi
    sleep "$POLL" 7>&- 8>&- 9>&- & wait $!
  done
  trap - TERM INT
  if [ -z "$why" ]; then
    # 워크로드가 스스로 끝났다 — 종전처럼 그 코드로 끝내 kubelet 이 다시 띄우게 한다
    wait "$child"
    exit $?
  fi
  exec 8>&- 9>&-
done
