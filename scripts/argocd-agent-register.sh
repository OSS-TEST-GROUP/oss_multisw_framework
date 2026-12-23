#!/usr/bin/env bash
# argocd-agent-register.sh — 차량을 hub(principal)에 agent 로 등록하고 mTLS 인증서를 차량에 넣는다.
# OTA pull 형(argocd-agent) 의 운영 PC 쪽 절차다. (push 형 등록 스크립트는 2026-12-03 삭제)
#
# 사용법:
#   scripts/argocd-agent-register.sh --vehicle NAME --server-host USER@IP --hub-context CTX
#       [--hub-namespace argocd] [--resource-proxy argocd-agent-resource-proxy:9090]
#       [--cert-days 730] [--check]
#
#   --vehicle       agent 이름 = Application 의 destination.name (예: vehicle-01)
#   --server-host   차량 클러스터의 k3s server 보드 (ssh, sudo -n 가능해야 한다)
#   --hub-context   hub 클러스터의 kubeconfig context (principal 이 있는 곳). KUBECONFIG 를 따른다
#   --cert-days     클라이언트 인증서 유효 일수 (기본 730 — agentctl 기본 180 은 짧다). 다시 돌리면 연장된다
#   --check         바꾸지 않고 등록·인증서(만료일)·연결 상태만 본다. 다르면 exit 3
#
#   예) scripts/argocd-agent-register.sh --vehicle vehicle-01 --server-host beyhpc@172.16.10.223 \
#           --hub-context cd-obigo
#
# 하는 일:
#   1. [hub]  agent 등록 (argocd-agentctl agent create — 없을 때만). hub 에 cluster-<NAME> 시크릿이 생긴다
#   2. [차량] 클라이언트 인증서(CN=NAME) + CA 를 argocd 네임스페이스에 넣는다 (pki issue agent --upsert)
#   3. [차량] agent 재시작 → principal 연결 확인
#   차량에 Argo CD/agent 설치는 보드에서 `oss-vehicle-setup.sh argocd-agent --hub ...` 로 먼저 한다.
#
# 차량 kubeconfig(관리자)는 임시 파일(0600)로만 쓰고 끝나면 지운다. 화면에 출력하지 않는다.
# 필요: argocd-agentctl (ARGOCD_AGENTCTL 로 경로 지정 가능 — 버전은 principal 과 같게), kubectl, ssh
set -euo pipefail

VEHICLE="" SERVER_HOST="" HUB_CTX="" HUB_NS=argocd RPROXY="argocd-agent-resource-proxy:9090" MODE=apply
CERT_DAYS=730
AGENTCTL="${ARGOCD_AGENTCTL:-argocd-agentctl}"

usage() {
  # 파일 머리 주석을 사용법으로 출력한다.
  sed -n '2,27p' "$0" | sed 's/^# \{0,1\}//'
  exit "${1:-0}"
}

parse_args() {
  # 명령행 인자를 전역 변수로 읽는다.
  while [[ $# -gt 0 ]]; do
    case "$1" in
      --vehicle)        VEHICLE="$2"; shift 2 ;;
      --server-host)    SERVER_HOST="$2"; shift 2 ;;
      --hub-context)    HUB_CTX="$2"; shift 2 ;;
      --hub-namespace)  HUB_NS="$2"; shift 2 ;;
      --resource-proxy) RPROXY="$2"; shift 2 ;;
      --cert-days)      CERT_DAYS="$2"; shift 2 ;;
      --check)          MODE=check; shift ;;
      -h|--help)        usage 0 ;;
      *) echo "알 수 없는 인자: $1" >&2; usage 1 ;;
    esac
  done
  [[ -n "$VEHICLE" && -n "$SERVER_HOST" && -n "$HUB_CTX" ]] || usage 1
  command -v "$AGENTCTL" >/dev/null || { echo "✗ argocd-agentctl 이 없다 (ARGOCD_AGENTCTL)" >&2; exit 2; }
}

fetch_vehicle_kubeconfig() {
  # 차량 server 의 관리자 kubeconfig 를 임시 파일로 받아 context 이름을 차량 이름으로 바꾼다.
  local ip="${SERVER_HOST#*@}"
  ssh -n -o BatchMode=yes -o ConnectTimeout=10 "$SERVER_HOST" sudo -n cat /etc/rancher/k3s/k3s.yaml \
    | sed "s#https://127.0.0.1:6443#https://$ip:6443#; s/: default\$/: $VEHICLE/" > "$VKC"
  [[ -s "$VKC" ]] || { echo "✗ $SERVER_HOST 에서 kubeconfig 를 읽지 못했다" >&2; exit 5; }
}

main() {
  parse_args "$@"
  umask 077
  VKC=$(mktemp); trap 'rm -f "$VKC"' EXIT
  fetch_vehicle_kubeconfig
  export KUBECONFIG="${KUBECONFIG:-$HOME/.kube/config}:$VKC"
  local hub=(--principal-context "$HUB_CTX" --principal-namespace "$HUB_NS") drift=0
  echo "[register] $VEHICLE ($SERVER_HOST) → hub $HUB_CTX/$HUB_NS  (mode=$MODE)"

  kubectl --context "$VEHICLE" -n argocd get deploy argocd-agent-agent >/dev/null 2>&1 \
    || { echo "  ✗ 차량에 argocd-agent 가 없다 — 보드에서 oss-vehicle-setup.sh argocd-agent 먼저"; exit 3; }

  if kubectl --context "$HUB_CTX" -n "$HUB_NS" get secret "cluster-$VEHICLE" >/dev/null 2>&1; then
    echo "  ✓ hub 에 agent 등록됨 (cluster-$VEHICLE)"
  elif [[ "$MODE" == check ]]; then
    echo "  ✗ hub 에 agent 미등록"; drift=1
  else
    "$AGENTCTL" agent create "$VEHICLE" "${hub[@]}" --resource-proxy-server "$RPROXY" | tail -1
  fi

  if kubectl --context "$VEHICLE" -n argocd get secret argocd-agent-client-tls argocd-agent-ca >/dev/null 2>&1; then
    echo "  ✓ 차량에 인증서 있음 ($(kubectl --context "$VEHICLE" -n argocd get secret argocd-agent-client-tls \
      -o jsonpath='{.data.tls\.crt}' | base64 -d | openssl x509 -noout -enddate | sed 's/notAfter=/만료 /'))"
  elif [[ "$MODE" == check ]]; then
    echo "  ✗ 차량에 인증서 없음"; drift=1
  fi
  if [[ "$MODE" == apply ]]; then
    # --upsert: 재등록(인증서 교체)도 같은 명령으로 한다. CA 시크릿도 함께 쓴다.
    "$AGENTCTL" pki issue agent "$VEHICLE" "${hub[@]}" --agent-context "$VEHICLE" \
      --agent-namespace argocd --days "$CERT_DAYS" --upsert | tail -1
    kubectl --context "$VEHICLE" -n argocd rollout restart deploy argocd-agent-agent >/dev/null
    kubectl --context "$VEHICLE" -n argocd rollout status deploy argocd-agent-agent --timeout=180s >/dev/null
    sleep 10
  fi

  # 현재 파드 로그 전체의 마지막 연결/실패 줄 — 연결 로그는 한 번만 남아 --since 로 자르면 놓친다
  if kubectl --context "$VEHICLE" -n argocd logs deploy/argocd-agent-agent 2>/dev/null \
       | grep -E 'Connected to argocd-agent|Auth failure|handshake failed' | tail -1 | grep -q 'Connected to'; then
    echo "  ✓ principal 에 연결됨"
  else
    echo "  ✗ principal 에 연결되지 않았다 — kubectl -n argocd logs deploy/argocd-agent-agent 확인"; drift=1
  fi
  [[ "$drift" == 0 ]] || exit 3
}

main "$@"
