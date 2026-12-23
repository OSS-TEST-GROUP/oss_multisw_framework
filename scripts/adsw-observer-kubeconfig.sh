#!/usr/bin/env bash
# adsw-observer-kubeconfig.sh — ext-ros2 의 adsw_manager 가 쓸 읽기 전용 kubeconfig 를 만든다.
#
# 사용법:
#   scripts/adsw-observer-kubeconfig.sh --host USER@SERVER --out PATH
#   예) scripts/adsw-observer-kubeconfig.sh --host beyhpc@172.16.10.151 \
#         --out /home/beyhpc/oss/adsw-observer.kubeconfig
#
#   1. deploy/k3s/_provision/adsw-observer.yaml 을 server 의 admin 권한으로 적용한다
#      (adsw 네임스페이스 읽기 전용 ServiceAccount + Role + 토큰 Secret)
#   2. 그 토큰과 클러스터 CA 로 kubeconfig 를 만들어 server 노드의 PATH 에 0600 으로 쓴다
#      (API 주소는 https://127.0.0.1:6443 — ext-ros2 가 host network 라 그대로 닿는다)
#   3. 권한이 의도대로인지 확인한다: Deployment 조회는 되고, Pod 삭제·exec 는 막혀야 한다
#
# 토큰은 화면에 찍지 않고, 운영자 PC 에도 남기지 않는다 — server 노드 안에서만 흐른다.
# ext-ros2 에는 이 파일을 마운트하고 KUBECONFIG 로 가리킨다 (deploy/k3s/README.md §6-3).
set -euo pipefail

HOST="" OUT=""
MANIFEST="$(dirname "$0")/../deploy/k3s/_provision/adsw-observer.yaml"

usage() {
  # 파일 머리 주석을 사용법으로 출력한다.
  sed -n '2,17p' "$0" | sed 's/^# \{0,1\}//'
  exit "${1:-0}"
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --host) HOST="$2"; shift 2 ;;
    --out)  OUT="$2"; shift 2 ;;
    -h|--help) usage 0 ;;
    *) echo "알 수 없는 인자: $1" >&2; usage 1 ;;
  esac
done
[[ -n "$HOST" && -n "$OUT" ]] || usage 1
[[ -f "$MANIFEST" ]] || { echo "✗ $MANIFEST 가 없다" >&2; exit 2; }

echo "[1/3] RBAC 적용 (adsw-observer, adsw 네임스페이스 읽기 전용)"
ssh -o BatchMode=yes "$HOST" '/usr/local/bin/kubectl apply -f -' < "$MANIFEST" | sed 's/^/      /'

echo "[2/3] kubeconfig 작성 → $HOST:$OUT (0600)"
# 원격에서 토큰이 채워지길 기다린 뒤 kubeconfig 를 만든다. 토큰·CA 는 원격 셸 변수에만 머문다.
ssh -o BatchMode=yes "$HOST" bash -s -- "$OUT" <<'REMOTE'
set -euo pipefail
out="$1"; k="/usr/local/bin/kubectl -n adsw"
for _ in $(seq 1 20); do
  token=$($k get secret adsw-observer-token -o jsonpath='{.data.token}' 2>/dev/null | base64 -d || true)
  [ -n "$token" ] && break
  sleep 1
done
[ -n "$token" ] || { echo "✗ adsw-observer-token 이 채워지지 않았다" >&2; exit 3; }
ca=$($k get secret adsw-observer-token -o jsonpath='{.data.ca\.crt}')
umask 077
cat > "$out" <<EOF
# scripts/adsw-observer-kubeconfig.sh 가 만들었다 — adsw 네임스페이스 읽기 전용(adsw-observer).
apiVersion: v1
kind: Config
clusters:
  - name: vehicle
    cluster:
      server: https://127.0.0.1:6443
      certificate-authority-data: $ca
users:
  - name: adsw-observer
    user:
      token: $token
contexts:
  - name: adsw-observer
    context: {cluster: vehicle, user: adsw-observer, namespace: adsw}
current-context: adsw-observer
EOF
chmod 600 "$out"
echo "      $(stat -c '%A %U %s bytes' "$out")"
REMOTE

echo "[3/3] 권한 확인"
ssh -o BatchMode=yes "$HOST" bash -s -- "$OUT" <<'REMOTE'
set -uo pipefail
kc="/usr/local/bin/kubectl --kubeconfig $1"
check() {  # 기대값과 실제 can-i 결과를 비교한다
  local want="$1"; shift
  local got; got=$($kc auth can-i "$@" -n adsw 2>/dev/null || true)
  if [ "$got" = "$want" ]; then echo "      ✓ can-i $* → $got"; else echo "      ✗ can-i $* → $got (기대 $want)"; exit 4; fi
}
check yes get deployments
check yes list pods
check no  delete pods
check no  create pods/exec
check no  patch deployments
echo "      Deployment 조회: $($kc get deploy -n adsw --no-headers 2>/dev/null | wc -l)개"
REMOTE
echo "완료. ext-ros2 에 -v $OUT:<경로>:ro 와 -e KUBECONFIG=<경로> 로 넘긴다."
