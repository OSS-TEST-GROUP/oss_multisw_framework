#!/usr/bin/env bash
# oss-vehicle-setup.sh — 차량 보드를 OTA(pull 형) 대상으로 맞춘다. **보드 호스트에서 root 로** 실행한다.
#
# MMF extension 컨테이너가 기동할 때 이 번들을 호스트 /opt/mmf/k3s/ 로 복사한다
# (docker/entrypoint/install-k3s-bundle.sh). 실행은 호스트에서 한다 — 컨테이너에서는 호스트
# systemd 를 다룰 수 없다(install-domain-apply.sh 헤더의 실측 참조).
#
# 사용법:
#   oss-vehicle-setup.sh k3s --role server [--tls-san IP,..] [--check | --dry-run]
#   oss-vehicle-setup.sh k3s --role agent --server-url https://IP:6443 --token-file FILE [--check | --dry-run]
#   oss-vehicle-setup.sh argocd-agent --hub HOST[:PORT] [--check]     (server 노드에서만)
#   oss-vehicle-setup.sh version
#
#   k3s           k3s 가 없으면 번들 바이너리로 설치한 뒤(유닛은 켜지 않음) k3s-node-setup.sh 로
#                 설정·enable·Ready 확인까지 한다. 있으면 설치는 건너뛴다(Yocto 이미지의 k3s 포함).
#                 나머지 인자는 k3s-node-setup.sh 에 그대로 넘긴다.
#   argocd-agent  차량 클러스터에 Argo CD(agent-managed 구성)와 argocd-agent 를 올리고 hub(principal)
#                 주소를 넣는다. 인증서는 운영 PC 에서 scripts/argocd-agent-register.sh 로 발급한다 —
#                 없으면 agent 가 접속을 재시도하며 기다린다.
#   --check       바꾸지 않고 기준과 다른 점만 보고한다. 다르면 exit 3
set -euo pipefail

BUNDLE=$(cd "$(dirname "$0")" && pwd)
K3S_BIN=/usr/local/bin/k3s
KUBECTL=(/usr/local/bin/kubectl --kubeconfig /etc/rancher/k3s/k3s.yaml)
AGENT_YAML="$BUNDLE/argocd-agent/argocd-agent-vehicle.yaml"
NS=argocd

usage() {
  # 파일 머리 주석을 사용법으로 출력한다.
  sed -n '2,23p' "$0" | sed 's/^# \{0,1\}//'
  exit "${1:-0}"
}

need_root() {
  # 호스트 파일·systemd 를 다루므로 root 여야 한다.
  [[ "$(id -u)" == 0 ]] || { echo "✗ root 로 실행해야 한다 (sudo $0 ...)" >&2; exit 2; }
}

install_k3s() {
  # k3s 바이너리가 없을 때만 번들(바이너리 + 같은 릴리스의 install.sh)로 설치한다.
  # 유닛은 만들기만 하고 켜지 않는다 — 설정을 먼저 쓴 뒤 k3s-node-setup.sh 가 enable 한다.
  local role="$1" mode="$2"
  if [[ -x "$K3S_BIN" ]] || command -v k3s >/dev/null 2>&1; then
    echo "  ✓ k3s 설치됨 ($("$K3S_BIN" --version 2>/dev/null | head -1 || k3s --version | head -1))"
    return
  fi
  if [[ ! -x "$BUNDLE/k3s/k3s" ]]; then
    echo "  ✗ k3s 미설치이고 이 번들에 바이너리가 없다 (ext-agl 번들은 Yocto 이미지의 k3s 를 쓴다)" >&2
    exit 3
  fi
  case "$mode" in
    check)   echo "  ✗ k3s 미설치 — 번들 $(cat "$BUNDLE/k3s/VERSION") 로 설치한다"; exit 3 ;;
    dry-run) echo "  → (dry-run) k3s $(cat "$BUNDLE/k3s/VERSION") 설치 ($role 유닛, 켜지 않음)"; return ;;
  esac
  echo "  → k3s $(cat "$BUNDLE/k3s/VERSION") 설치 ($role 유닛, 아직 켜지 않음)"
  install -m 0755 "$BUNDLE/k3s/k3s" "$K3S_BIN"
  INSTALL_K3S_SKIP_DOWNLOAD=true INSTALL_K3S_SKIP_ENABLE=true INSTALL_K3S_SKIP_START=true \
    sh "$BUNDLE/k3s/install.sh" "$role" >/dev/null
}

cmd_k3s() {
  # k3s 설치(필요할 때) + k3s-node-setup.sh 로 역할별 기준 적용.
  local role="" mode=apply arg
  local -a args=("$@")
  for ((i = 0; i < ${#args[@]}; i++)); do
    arg="${args[$i]}"
    case "$arg" in
      --role)    role="${args[$((i + 1))]:-}" ;;
      --check)   mode=check ;;
      --dry-run) mode=dry-run ;;
    esac
  done
  [[ "$role" == server || "$role" == agent ]] || { echo "✗ --role server|agent 가 필요하다" >&2; exit 2; }
  echo "[k3s] 번들 $(cat "$BUNDLE/VERSION" 2>/dev/null || echo '?')"
  install_k3s "$role" "$mode"
  exec bash "$BUNDLE/k3s-node-setup.sh" "$@"
}

agent_param() {
  # 차량 클러스터의 argocd-agent-params 값 하나를 읽는다(없으면 빈 문자열).
  "${KUBECTL[@]}" -n "$NS" get cm argocd-agent-params -o "jsonpath={.data.${1//./\\.}}" 2>/dev/null || true
}

agent_connected() {
  # agent 가 principal 에 붙어 있는지 — 현재 파드 로그의 마지막 연결/실패 줄로 판단한다.
  # --since 로 자르면 오래 붙어 있는 agent 가 "연결 안 됨" 으로 보인다(연결 로그는 한 번만 남는다).
  "${KUBECTL[@]}" -n "$NS" logs deploy/argocd-agent-agent 2>/dev/null \
    | grep -E 'Connected to argocd-agent|Auth failure|handshake failed' | tail -1 | grep -q 'Connected to'
}

cmd_argocd_agent() {
  # 차량 클러스터에 Argo CD(agent-managed) + argocd-agent 를 올리고 hub 주소를 맞춘다.
  local hub="" mode=apply host port drift=0
  while [[ $# -gt 0 ]]; do
    case "$1" in
      --hub)   hub="$2"; shift 2 ;;
      --check) mode=check; shift ;;
      *) echo "알 수 없는 인자: $1" >&2; usage 1 ;;
    esac
  done
  [[ -n "$hub" ]] || { echo "✗ --hub HOST[:PORT] 가 필요하다 (principal 주소)" >&2; exit 2; }
  host="${hub%:*}"; port=8443; [[ "$hub" == *:* ]] && port="${hub##*:}"
  systemctl is-active --quiet k3s || { echo "✗ k3s server 가 돌고 있지 않다 — server 노드에서 실행한다" >&2; exit 3; }
  echo "[argocd-agent] hub=$host:$port  (mode=$mode, $(sed -n 2p "$AGENT_YAML" | sed 's/^# //'))"

  if [[ "$mode" == apply ]]; then
    "${KUBECTL[@]}" get ns "$NS" >/dev/null 2>&1 || "${KUBECTL[@]}" create ns "$NS" >/dev/null
    # server-side apply: Argo CD CRD 가 커서 client-side 의 annotation 한도를 넘는다
    "${KUBECTL[@]}" apply -n "$NS" --server-side --force-conflicts -f "$AGENT_YAML" >/dev/null
    echo "  ✓ 매니페스트 적용 ($(grep -c '^kind:' "$AGENT_YAML") 리소스)"
    if [[ "$(agent_param agent.server.address)" != "$host" || "$(agent_param agent.server.port)" != "$port" ]]; then
      "${KUBECTL[@]}" -n "$NS" patch cm argocd-agent-params --type merge \
        -p "{\"data\":{\"agent.server.address\":\"$host\",\"agent.server.port\":\"$port\"}}" >/dev/null
      "${KUBECTL[@]}" -n "$NS" rollout restart deploy argocd-agent-agent >/dev/null
      echo "  → principal 주소 설정 $host:$port (agent 재시작)"
    fi
    "${KUBECTL[@]}" -n "$NS" rollout status deploy/argocd-agent-agent --timeout=180s >/dev/null \
      && echo "  ✓ argocd-agent 기동" || echo "  ✗ argocd-agent 가 180s 안에 준비되지 않았다"
  fi

  # 상태 판정 (apply 후에도 같은 기준으로 다시 본다)
  if [[ "$(agent_param agent.server.address):$(agent_param agent.server.port)" == "$host:$port" ]]; then
    echo "  ✓ principal 주소 $host:$port"
  else
    echo "  ✗ principal 주소가 다르다: '$(agent_param agent.server.address):$(agent_param agent.server.port)'"; drift=1
  fi
  if "${KUBECTL[@]}" -n "$NS" get secret argocd-agent-client-tls argocd-agent-ca >/dev/null 2>&1; then
    echo "  ✓ 인증서 있음 (argocd-agent-client-tls, argocd-agent-ca)"
  else
    echo "  ✗ 인증서 없음 — 운영 PC 에서 scripts/argocd-agent-register.sh 로 이 차량을 등록한다"; drift=1
  fi
  sleep 5
  if agent_connected; then echo "  ✓ principal 에 연결됨"
  else echo "  ✗ principal 에 연결되지 않았다 — 인증서·hub 주소·아웃바운드 $host:$port 를 확인"; drift=1; fi
  [[ "$mode" == check && "$drift" == 1 ]] && exit 3
  return 0
}

main() {
  # 하위 명령으로 나눠 실행한다.
  local sub="${1:-}"; shift || true
  case "$sub" in
    k3s)          need_root; cmd_k3s "$@" ;;
    argocd-agent) need_root; cmd_argocd_agent "$@" ;;
    version)      cat "$BUNDLE/VERSION" ;;
    -h|--help|"") usage 0 ;;
    *) echo "알 수 없는 명령: $sub" >&2; usage 1 ;;
  esac
}

main "$@"
