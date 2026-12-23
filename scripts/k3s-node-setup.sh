#!/usr/bin/env bash
# k3s-node-setup.sh — 차량 보드를 k3s 노드(server/agent)로 맞춘다. 여러 번 돌려도 같은 결과(멱등).
#
# 사용법:
#   scripts/k3s-node-setup.sh --role server [--host USER@IP] [--tls-san IP,..] [--check | --dry-run]
#   scripts/k3s-node-setup.sh --role agent  [--host USER@IP] --server-host USER@IP [--check | --dry-run]
#   scripts/k3s-node-setup.sh --role agent  --server-url URL --token-file FILE   (보드에서 직접)
#
#   --check     바꾸지 않고 기준과 다른 점(드리프트)만 보고한다. 다르면 exit 3
#   --dry-run   무엇을 바꿀지 출력만 한다
#   --host      대상 노드에 ssh 로 실행. 없으면 지금 머신이 대상
#   --server-host  agent 조인 시 join 토큰을 읽어 올 server (USER@IP). 토큰은 파일로 남기지 않고
#                  server → agent 로 바로 흘려 보낸다
#   --server-url   agent 가 붙을 API 주소 (기본 https://<server-host 의 IP>:6443)
#   --token-file   join 토큰을 server 대신 이 파일에서 읽는다 (보드에서 직접 돌릴 때 — ssh 가 없다)
#   --tls-san      server API 인증서에 더할 주소 (쉼표 구분). 보드 IP 를 바꿀 때 옛·새 주소를 함께
#   --registries FILE  /etc/rancher/k3s/registries.yaml 로 둘 파일 (사설 레지스트리·미러가 필요할 때만)
#
#   예) scripts/k3s-node-setup.sh --role server --host beyhpc@172.16.10.223 --check
#       scripts/k3s-node-setup.sh --role agent  --host root@172.16.10.63 --server-host beyhpc@172.16.10.223
#
# 노드 상태별 동작:
#   미설치          k3s 바이너리가 없다 → 멈춘다. 설치는 MMF extension 번들의 oss-vehicle-setup.sh 가
#                   한다(이 스크립트를 감싸 부른다 — docs/guide/ota-pull-argocd-agent.md)
#   설치·비활성     이미지 출하 상태 → 설정을 먼저 쓰고 enable 한다 (재시작 없음)
#   가동 중         설정이 바뀌었을 때만 재시작한다
#
# 맞추는 것 (기준):
#   server  /etc/rancher/k3s/config.yaml : disable traefik, servicelb (차량엔 ingress/LB 불필요)
#   agent   /etc/rancher/k3s/config.yaml (0600) : server, token
#           k3s 본체가 직접 읽는 설정이라 유닛 패키징과 무관하다. (Yocto 이미지의 k3s-agent.service
#           에는 EnvironmentFile= 이 없어 get.k3s.io 식 k3s-agent.service.env 는 읽히지 않는다)
#   공통    역할에 맞는 유닛 **하나만** enabled, server 와 버전 일치,
#           유닛 KillMode=process (k3s 재시작이 워크로드 컨테이너를 죽이지 않게 — drop-in)
set -euo pipefail

ROLE="" HOST="" SERVER_HOST="" SERVER_URL="" TOKEN_FILE="" TLS_SAN="" REGISTRIES="" MODE=apply
CONFIG=/etc/rancher/k3s/config.yaml
REG=/etc/rancher/k3s/registries.yaml
# 옛 방식(get.k3s.io 유닛 전용)의 파일. 이 이미지의 유닛은 읽지 않으므로 있으면 알려만 준다.
LEGACY_AGENT_ENV=/etc/systemd/system/k3s-agent.service.env
SUDO=()          # 대상 노드에서 root 가 아니면 (sudo -n). main 에서 한 번만 정한다
DRIFT=0

SERVER_CONFIG='# k3s-node-setup.sh 가 관리한다 — 차량 보드에는 ingress/LoadBalancer 가 필요 없다.
disable:
  - traefik
  - servicelb
# NetworkPolicy 를 쓰지 않는다. AGL(Yocto) 커널에는 kube-router 가 쓰는 iptables 확장(physdev,
# NFLOG)이 없어 네트워크 정책 컨트롤러가 iptables-restore 실패를 무한 반복한다(63 실측 2026-10-25).
disable-network-policy: true
'

usage() {
  # 파일 머리 주석을 사용법으로 출력한다.
  sed -n '2,33p' "$0" | sed 's/^# \{0,1\}//'
  exit "${1:-0}"
}

on() {
  # $1 의 노드에서 stdin 이 필요 없는 명령을 실행한다 — 비어 있으면 로컬. printf %q 로 인용한다.
  # ssh -n: 호출자의 stdin 을 읽지 않게 한다. 이게 없으면 파이프로 넘기던 내용을 엉뚱한 ssh 가
  # 먼저 먹어 버린다(실제로 조인 토큰 파일이 0 바이트로 쓰였다 — 63 보드 2026-10-25).
  local target="$1"; shift
  if [[ -n "$target" ]]; then
    ssh -n -o BatchMode=yes -o ConnectTimeout=10 "$target" "$(printf '%q ' "$@")"
  else
    "$@" </dev/null
  fi
}

on_stdin() {
  # on() 과 같지만 stdin 을 원격 명령으로 넘긴다(파일 쓰기 전용).
  local target="$1"; shift
  if [[ -n "$target" ]]; then
    ssh -o BatchMode=yes -o ConnectTimeout=10 "$target" "$(printf '%q ' "$@")"
  else
    "$@"
  fi
}

node() { on "$HOST" "$@"; }

as_root() {
  # 대상 노드에서 root 로 실행한다. root 가 아니면 sudo -n (비밀번호 프롬프트로 멈추지 않게).
  node ${SUDO[@]+"${SUDO[@]}"} "$@"
}

say()   { echo "  $*"; }
drift() { echo "  ✗ $*"; DRIFT=1; }
ok()    { echo "  ✓ $*"; }

act() {
  # 변경 동작 하나. --check/--dry-run 이면 출력만 한다.
  local desc="$1"; shift
  case "$MODE" in
    check)   drift "$desc" ;;
    dry-run) echo "  → (dry-run) $desc" ;;
    apply)   echo "  → $desc"; "$@" ;;
  esac
}

write_file() {
  # 내용을 대상 노드의 파일로 쓴다(권한 지정). 내용은 stdin 으로 넘겨 인자에 남기지 않는다.
  local path="$1" mode="$2" content="$3"
  as_root mkdir -p "$(dirname "$path")"
  printf '%s' "$content" | on_stdin "$HOST" ${SUDO[@]+"${SUDO[@]}"} tee "$path" >/dev/null
  as_root chmod "$mode" "$path"
  # 썼다고 끝이 아니다 — 크기가 0 이면 내용이 전달되지 않은 것이다.
  if [[ "$(as_root stat -c %s "$path")" == 0 ]]; then
    echo "✗ $path 가 0 바이트로 쓰였다" >&2; exit 5
  fi
}

k3s_bin() {
  # 대상 노드의 k3s 바이너리 경로. PATH 로만 찾으면 안 된다 — AGL 보드의 root ssh PATH 에는
  # /usr/local/bin 이 없어서, 바이너리가 있는데도 "없다" 로 보인다(63 보드 실측 2026-10-24).
  node sh -c 'if [ -x /usr/local/bin/k3s ]; then echo /usr/local/bin/k3s; else command -v k3s || true; fi'
}

detect_state() {
  # 노드 상태: missing / disabled / running. 역할 유닛이 둘 다 enabled 면 멈춘다.
  if [[ -z "$(k3s_bin)" ]]; then
    echo missing; return
  fi
  local srv agt
  srv=$(node systemctl is-enabled k3s 2>/dev/null || true)
  agt=$(node systemctl is-enabled k3s-agent 2>/dev/null || true)
  if [[ "$srv" == enabled && "$agt" == enabled ]]; then
    echo "✗ k3s 와 k3s-agent 가 둘 다 enabled — 한 노드는 한 역할만 가진다. 하나를 disable 하라" >&2
    exit 4
  fi
  local unit=k3s; [[ "$ROLE" == agent ]] && unit=k3s-agent
  if node systemctl is-active --quiet "$unit"; then echo running; else echo disabled; fi
}

server_config() {
  # 기준 server config.yaml 본문. --tls-san 이 있으면 인증서 추가 주소를 덧붙인다.
  local want="$SERVER_CONFIG" san
  if [[ -n "$TLS_SAN" ]]; then
    want+='# API 인증서에 더할 주소 (--tls-san) — 보드 IP 를 바꾸면 옛·새 주소를 함께 둔다'$'\n''tls-san:'$'\n'
    for san in ${TLS_SAN//,/ }; do want+="  - $san"$'\n'; done
  fi
  printf '%s' "$want"
}

ensure_server_config() {
  # server 의 config.yaml 을 기준과 맞춘다. 바뀌었으면 0(변경), 같으면 1 을 돌려준다.
  # --tls-san 없이 돌리면 기존 tls-san 도 기준 밖이라 지운다 — IP 를 바꾼 보드는 계속 넘겨야 한다.
  local cur want
  cur=$(as_root cat "$CONFIG" 2>/dev/null || true)
  want=$(server_config)
  if [[ "$cur" == "$want" ]]; then
    ok "$CONFIG 기준과 같다 (traefik/servicelb 비활성${TLS_SAN:+, tls-san $TLS_SAN})"
    return 1
  fi
  [[ -z "$cur" ]] && say "$CONFIG 없음 — traefik·servicelb 가 기본으로 뜬다"
  if [[ -z "$TLS_SAN" ]] && grep -q '^tls-san:' <<<"$cur"; then
    say "현재 config 에 tls-san 이 있다 — 유지하려면 --tls-san 으로 넘겨야 한다"
  fi
  act "$CONFIG 작성 (disable: traefik, servicelb${TLS_SAN:+, tls-san $TLS_SAN})" \
    write_file "$CONFIG" 644 "$want"$'\n'
  return 0
}

ensure_agent_config() {
  # agent 의 조인 정보(server/token)를 config.yaml 로 맞춘다. 토큰은 server 에서 바로 흘려 받는다.
  # 바뀌었으면 0, 같으면 1.
  if [[ -z "$SERVER_HOST" && ( -z "$SERVER_URL" || -z "$TOKEN_FILE" ) ]]; then
    echo "✗ agent 에는 --server-host, 또는 --server-url 과 --token-file 이 필요하다" >&2; exit 2
  fi
  local url="${SERVER_URL:-https://${SERVER_HOST#*@}:6443}"
  local cur_url
  cur_url=$(as_root sh -c "sed -n 's/^server: *//p' $CONFIG 2>/dev/null" || true)
  if as_root test -s "$LEGACY_AGENT_ENV" || as_root test -e "$LEGACY_AGENT_ENV"; then
    say "참고: $LEGACY_AGENT_ENV 는 이 이미지의 유닛이 읽지 않는다 — 지워도 된다"
  fi
  if [[ "$cur_url" == "$url" ]] && as_root sh -c "grep -q '^token: *.\+' $CONFIG"; then
    ok "$CONFIG 조인 대상 일치 ($url, 토큰 있음)"
    return 1
  fi
  say "$CONFIG 조인 대상: '${cur_url:-(없음)}' → '$url'"
  act "$CONFIG 작성 (0600, 토큰은 ${TOKEN_FILE:-$SERVER_HOST} 에서 읽어 전달)" write_agent_config "$url"
  return 0
}

write_agent_config() {
  # server 의 node-token(또는 --token-file)을 읽어 agent 의 config.yaml 로 쓴다.
  # 토큰은 셸 변수에만 잠시 머문다.
  local url="$1" token
  if [[ -n "$TOKEN_FILE" ]]; then
    token=$(tr -d '[:space:]' < "$TOKEN_FILE")
  else
    token=$(on "$SERVER_HOST" sudo -n cat /var/lib/rancher/k3s/server/node-token)
  fi
  [[ -n "$token" ]] || { echo "✗ join 토큰을 읽지 못했다 (${TOKEN_FILE:-$SERVER_HOST})" >&2; exit 5; }
  write_file "$CONFIG" 600 "# k3s-node-setup.sh 가 관리한다 — 이 노드를 agent 로 조인시킨다."$'\n'"server: $url"$'\n'"token: $token"$'\n'
}

ensure_registries() {
  # --registries 가 주어졌을 때만 맞춘다(지금 차량 이미지는 public 이라 기본은 건드리지 않는다).
  [[ -n "$REGISTRIES" ]] || return 1
  local want cur
  want=$(cat "$REGISTRIES")
  cur=$(as_root cat "$REG" 2>/dev/null || true)
  if [[ "$cur" == "$want" ]]; then ok "$REG 기준과 같다"; return 1; fi
  act "$REG 작성 (0600 — 자격증명이 들어갈 수 있다)" write_file "$REG" 600 "$want"$'\n'
  return 0
}

ensure_killmode() {
  # 역할 유닛을 KillMode=process 로 맞춘다 — k3s 가 재시작·정지돼도 워크로드 컨테이너는 살아 있게.
  # Yocto 이미지의 k3s-agent.service 는 KillMode=control-group 이라 agent 재시작이 런처 컨테이너까지
  # 죽였다. server 가 닿지 않으면 agent 가 다시 뜨지 못하므로 화면이 그대로 검게 남는다
  # (63 실측 2026-10-27). k3s.service 와 get.k3s.io 유닛은 이미 process 다.
  # 유닛 파일만 바꾸므로 daemon-reload 로 충분하다 — 재시작하지 않는다.
  local unit="$1" cur dropin="/etc/systemd/system/$1.service.d/10-killmode.conf"
  cur=$(node systemctl show "$unit" -p KillMode --value 2>/dev/null || true)
  if [[ "$cur" == process ]]; then ok "$unit KillMode=process"; return; fi
  act "$unit KillMode=${cur:-?} → process (drop-in $dropin)" set_killmode "$dropin"
}

set_killmode() {
  # ensure_killmode 의 실제 동작: drop-in 을 쓰고 유닛 정의를 다시 읽힌다.
  write_file "$1" 644 "# k3s-node-setup.sh 가 관리한다 — k3s 재시작이 워크로드 컨테이너를 죽이지 않게."$'\n'"[Service]"$'\n'"KillMode=process"$'\n'
  as_root systemctl daemon-reload
}

check_version() {
  # agent 는 server 와 버전이 같아야 한다 — 스큐가 생기면 조인이 깨진다.
  # 비교는 semver 핵심(vX.Y.Z+k3sN)만 한다. Yocto 소스 빌드는 `+git<sha>` 를 덧붙여
  # (`v1.28.7+k3s1+git051b14b…`) 같은 버전이 다른 문자열로 보인다 — 괄호 안 업스트림 커밋이 같다.
  local mine theirs ver='b=/usr/local/bin/k3s; [ -x "$b" ] || b=k3s; "$b" --version 2>/dev/null | head -1'
  local norm='{v=$3; sub(/\+git.*/, "", v); print v, $4}'
  mine=$(node sh -c "$ver" | awk "$norm")
  say "k3s 버전: ${mine:-?}"
  if [[ "$ROLE" == agent && -n "$SERVER_HOST" ]]; then
    theirs=$(on "$SERVER_HOST" sh -c "$ver" | awk "$norm")
    if [[ "${mine%% *}" == "${theirs%% *}" ]]; then ok "server 와 버전 일치 ($theirs)"
    else drift "server(${theirs}) 와 버전이 다르다 — 양쪽을 함께 올려야 한다"; fi
  fi
}

verify_node() {
  # 명령이 끝났다고 믿지 않는다 — 유닛이 active 이고 server 에서 이 노드가 Ready 인지 직접 본다.
  # (이전 판은 k3s-agent 가 기동에 실패했는데도 성공처럼 끝났다 — 63 보드 2026-10-25)
  local unit="$1" name start ready kc_host="${SERVER_HOST:-$HOST}"
  start=$(date +%s)
  until node systemctl is-active --quiet "$unit"; do
    if (( $(date +%s) - start > 90 )); then
      echo "  ✗ $unit 가 90s 안에 active 가 되지 않았다 — 최근 로그:"
      node journalctl -u "$unit" -n 8 --no-pager | sed 's/^/      /'
      return 1
    fi
    sleep 3
  done
  ok "$unit active"
  if [[ "$ROLE" == agent && -z "$SERVER_HOST" ]]; then
    # 보드에서 직접(--token-file) 돌린 agent 는 server API 자격이 없어 Ready 를 볼 수 없다
    say "Ready 확인은 server 에서: kubectl get node $(node hostname)"
    return 0
  fi
  name=$(node hostname)
  start=$(date +%s)
  while :; do
    # `k3s kubectl` 이 아니라 kubectl 링크를 쓴다 — Yocto 빌드의 k3s 는 하위 명령 kubectl 이 깨져
    # 있고(unknown command "kubectl" for "kubectl") /usr/local/bin/kubectl -> k3s 링크로만 동작한다.
    # get.k3s.io 설치본(151)에도 같은 링크가 있다.
    ready=$(on "$kc_host" /usr/local/bin/kubectl get node "$name" \
      -o 'jsonpath={.status.conditions[?(@.type=="Ready")].status}' 2>/dev/null || true)
    [[ "$ready" == True ]] && break
    if (( $(date +%s) - start > 180 )); then
      echo "  ✗ 노드 $name 가 180s 안에 Ready 가 되지 않았다 (Ready='${ready:-없음}')"
      return 1
    fi
    sleep 5
  done
  ok "노드 $name Ready (${kc_host:-localhost} 에서 확인)"
}

parse_args() {
  # 명령행 인자를 전역 변수로 읽는다.
  while [[ $# -gt 0 ]]; do
    case "$1" in
      --role)        ROLE="$2"; shift 2 ;;
      --host)        HOST="$2"; shift 2 ;;
      --server-host) SERVER_HOST="$2"; shift 2 ;;
      --server-url)  SERVER_URL="$2"; shift 2 ;;
      --token-file)  TOKEN_FILE="$2"; shift 2 ;;
      --tls-san)     TLS_SAN="$2"; shift 2 ;;
      --registries)  REGISTRIES="$2"; shift 2 ;;
      --check)       MODE=check; shift ;;
      --dry-run)     MODE=dry-run; shift ;;
      -h|--help)     usage 0 ;;
      *) echo "알 수 없는 인자: $1" >&2; usage 1 ;;
    esac
  done
  [[ "$ROLE" == server || "$ROLE" == agent ]] || { echo "--role server|agent 가 필요하다" >&2; usage 1; }
  [[ -z "$REGISTRIES" || -f "$REGISTRIES" ]] || { echo "✗ $REGISTRIES 파일이 없다" >&2; exit 2; }
  [[ -z "$TOKEN_FILE" || -r "$TOKEN_FILE" ]] || { echo "✗ $TOKEN_FILE 를 읽을 수 없다" >&2; exit 2; }
  [[ -z "$TLS_SAN" || "$ROLE" == server ]] || { echo "✗ --tls-san 은 server 전용이다" >&2; exit 2; }
}

main() {
  parse_args "$@"
  local unit=k3s; [[ "$ROLE" == agent ]] && unit=k3s-agent
  [[ "$(node id -u)" == 0 ]] || SUDO=(sudo -n)
  echo "[$ROLE] ${HOST:-localhost}  (mode=$MODE)"

  local state; state=$(detect_state)
  case "$state" in
    missing)
      echo "  ✗ k3s 미설치 — 이 스크립트는 설치하지 않는다. 보드에서 MMF extension 번들로 설치한다:"
      echo "    sudo /opt/mmf/k3s/oss-vehicle-setup.sh k3s --role $ROLE ... (ota-pull-argocd-agent.md §3)"
      exit 3 ;;
    disabled) say "상태: 설치됨 · $unit 비활성 (이미지 출하 상태)" ;;
    running)  say "상태: $unit 가동 중" ;;
  esac
  check_version

  local changed=1
  if [[ "$ROLE" == server ]]; then ensure_server_config && changed=0; fi
  if [[ "$ROLE" == agent  ]]; then ensure_agent_config && changed=0; fi
  ensure_registries && changed=0
  ensure_killmode "$unit"

  # 유닛 명령의 종료 코드로 성패를 가르지 않는다 — 아래 verify_node 가 실제 상태로 판정한다.
  if [[ "$state" == disabled ]]; then
    # 설정을 먼저 썼으므로 처음 켤 때 바로 반영된다 — 재시작이 필요 없다.
    act "$unit enable --now" as_root systemctl enable --now "$unit" || true
  elif (( changed == 0 )); then
    act "$unit 재시작 (설정 변경 반영 — API 가 잠깐 끊긴다)" as_root systemctl restart "$unit" || true
  else
    ok "바꿀 것이 없다"
  fi

  if [[ "$MODE" == apply ]] && { [[ "$state" == disabled ]] || (( changed == 0 )); }; then
    verify_node "$unit" || { echo "  ✗ 적용 실패"; exit 6; }
  fi

  if [[ "$MODE" == check ]]; then
    (( DRIFT == 0 )) && { echo "  ✓ 기준과 일치"; exit 0; } || exit 3
  fi
}

main "$@"
