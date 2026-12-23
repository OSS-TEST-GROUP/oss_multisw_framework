#!/usr/bin/env bash
# autoware-map.sh — k3s 위 autoware 파티션(perception/decision/control)의 맵을 런타임에 바꾼다.
#
# 맵 선택 규칙 (deploy/k3s/autoware-*/deployment.yaml):
#   ConfigMap adsw/autoware-map 의 map_set 이 있으면 그 값, 없으면 매니페스트의 git 디폴트.
#   이 ConfigMap 은 **git 에 두지 않는다** — ArgoCD 가 관리하지 않아야 OTA sync 가 운영자의
#   선택을 지우지 않는다. (`kubectl set env` 로 바꾸면 다음 sync 가 되돌린다 — 실측 2026-10-22)
#
# 사용법:
#   scripts/autoware-map.sh [--host USER@IP] list            # 쓸 수 있는 맵 세트
#   scripts/autoware-map.sh [--host USER@IP] get             # 현재 적용 중인 맵
#   scripts/autoware-map.sh [--host USER@IP] set <맵세트>    # 전환 + vector_map 발행까지 확인
#   scripts/autoware-map.sh [--host USER@IP] reset           # 오버라이드 제거 → git 디폴트
#
#   --host 없이 실행하면 지금 머신에서 kubectl 을 부른다(k3s server 노드에서 실행할 때).
#   예) scripts/autoware-map.sh --host beyhpc@172.16.10.151 set sample-map-planning
#
# 환경변수:
#   KUBECTL   kubectl 명령 (기본 /usr/local/bin/kubectl — k3s 가 만드는 링크. Yocto 빌드는 `k3s kubectl` 이 깨져 있다)
#   NS        네임스페이스 (기본 adsw)
#   TIMEOUT   재기동·발행 대기 초 (기본 240)
#
# Pod 를 재생성할 때 `rollout restart` 대신 Pod 를 지운다. rollout restart 는 Pod 템플릿에
# restartedAt 애노테이션을 넣어 ArgoCD 가 OutOfSync 로 보게 만든다. Pod 만 지우면 Deployment 가
# **같은 템플릿**으로 다시 만들고, 새 Pod 가 ConfigMap 값을 env 로 읽는다.
set -euo pipefail

NS="${NS:-adsw}"
TIMEOUT="${TIMEOUT:-240}"
read -ra KC <<< "${KUBECTL:-/usr/local/bin/kubectl}"
PARTITIONS=(perception decision control)
CM=autoware-map
HOST=""

usage() {
  # 파일 머리 주석을 사용법으로 출력한다.
  sed -n '2,21p' "$0" | sed 's/^# \{0,1\}//'
  exit "${1:-0}"
}

on_node() {
  # 명령을 클러스터 노드에서 실행한다 — --host 가 있으면 ssh 너머, 없으면 로컬.
  # 인자를 printf %q 로 인용해 넘기므로 공백·따옴표가 있는 인자도 깨지지 않는다.
  if [[ -n "$HOST" ]]; then
    ssh -o BatchMode=yes -o ConnectTimeout=10 "$HOST" "$(printf '%q ' "$@")"
  else
    "$@"
  fi
}

kc() {
  # 네임스페이스를 고정한 kubectl.
  on_node "${KC[@]}" -n "$NS" "$@"
}

map_root() {
  # 맵 세트들의 부모 디렉토리(노드 경로)를 매니페스트의 hostPath 에서 읽는다 — 보드마다 다르다.
  kc get deploy autoware-perception \
    -o jsonpath='{.spec.template.spec.volumes[?(@.name=="autoware-map")].hostPath.path}'
}

git_default() {
  # 매니페스트(= git)에 박힌 디폴트 맵.
  kc get deploy autoware-perception \
    -o jsonpath='{.spec.template.spec.containers[0].env[?(@.name=="AUTOWARE_MAP_SET")].value}'
}

override_value() {
  # 런타임 오버라이드 값. ConfigMap 이 없으면 빈 문자열.
  kc get configmap "$CM" -o jsonpath='{.data.map_set}' 2>/dev/null || true
}

require_map() {
  # 맵 세트가 노드에 실제로 있는지 확인한다. lanelet2 가 없으면 파티션이 기동을 거부하므로
  # 여기서 먼저 막는다(잘못 넣으면 세 파티션이 CrashLoopBackOff 로 간다).
  local root="$1" map="$2"
  if ! on_node test -f "$root/$map/lanelet2_map.osm"; then
    echo "✗ $root/$map/lanelet2_map.osm 이 없다 — 'list' 로 쓸 수 있는 맵을 확인하라" >&2
    exit 2
  fi
}

restart_partitions() {
  # 세 파티션 Pod 를 지우고 새 Pod 가 Ready 가 될 때까지 기다린다.
  local p
  for p in "${PARTITIONS[@]}"; do
    kc delete pod -l "app.kubernetes.io/name=autoware-$p" --wait=true >/dev/null
  done
  for p in "${PARTITIONS[@]}"; do
    kc wait --for=condition=Ready pod -l "app.kubernetes.io/name=autoware-$p" \
      --timeout="${TIMEOUT}s" >/dev/null
    echo "  ✓ autoware-$p Ready"
  done
}

running_map() {
  # 파티션이 **실제로** 띄운 맵 — 기동 로그의 [autoware-map] 줄에서 읽는다.
  # 결과를 변수로 받는다: `grep -m1 ... || echo` 로 쓰면 grep 이 일찍 끝날 때 앞단이 SIGPIPE 로
  # 실패해 pipefail 이 파이프 전체를 실패로 보고, 찾은 줄과 폴백 문구가 둘 다 찍힌다.
  local line
  line=$(kc logs "deploy/autoware-$1" --limit-bytes=200000 2>/dev/null \
    | grep -m1 '\[autoware-map\]' || true)
  echo "${line:-(로그에 [autoware-map] 줄 없음)}"
}

verify_vector_map() {
  # Pod 가 Running 인 것만으로는 부족하다 — 맵 로더가 조용히 죽어도 Running 이다.
  # /map/vector_map 에 publisher 가 생겨야 맵이 실제로 올라온 것이다.
  local start n
  start=$(date +%s)
  while :; do
    n=$(kc exec deploy/autoware-perception -- bash -c \
      'source /opt/ros/humble/setup.bash; source /opt/autoware/setup.bash; timeout 10 ros2 topic info /map/vector_map 2>/dev/null | sed -n "s/Publisher count: //p"' \
      2>/dev/null || true)
    if [[ "${n:-0}" =~ ^[0-9]+$ ]] && (( n >= 1 )); then
      echo "  ✓ /map/vector_map publisher=$n ($(( $(date +%s) - start ))s)"
      return 0
    fi
    if (( $(date +%s) - start > TIMEOUT )); then
      echo "  ✗ ${TIMEOUT}s 안에 /map/vector_map publisher 가 생기지 않았다" >&2
      return 1
    fi
    sleep 5
  done
}

cmd_list() {
  # 노드의 맵 세트를 구성 파일 유무와 함께 보여준다.
  local root
  root=$(map_root)
  echo "맵 루트: $root"
  on_node bash -c '
    for d in "$1"/*/; do
      d=${d%/}; [ -f "$d/lanelet2_map.osm" ] || continue
      pc=-; [ -f "$d/pointcloud_map.pcd" ] && pc=pointcloud
      pj=-; [ -f "$d/map_projector_info.yaml" ] && pj=projector
      printf "  %-24s lanelet2 %-10s %-9s\n" "$(basename "$d")" "$pc" "$pj"
    done' _ "$root"
}

cmd_get() {
  # git 디폴트·오버라이드·실제 기동 맵을 나란히 보여준다.
  local def ovr p
  def=$(git_default)
  ovr=$(override_value)
  echo "git 디폴트 : $def"
  echo "오버라이드 : ${ovr:-(없음)}"
  echo "적용 대상  : ${ovr:-$def}"
  for p in "${PARTITIONS[@]}"; do
    printf "  %-11s %s\n" "$p" "$(running_map "$p")"
  done
}

cmd_set() {
  # 오버라이드를 쓰고 세 파티션을 재생성한 뒤 vector_map 발행까지 확인한다.
  local map="$1" root
  root=$(map_root)
  require_map "$root" "$map"
  kc create configmap "$CM" --from-literal=map_set="$map" --dry-run=client -o yaml \
    | kc apply -f - >/dev/null
  # git 에 없는 리소스라는 표식 — 누가 만들었는지 kubectl get 으로 보이게 한다.
  kc label configmap "$CM" app.kubernetes.io/managed-by=autoware-map.sh --overwrite >/dev/null
  echo "오버라이드 → $map. 세 파티션 재생성:"
  restart_partitions
  verify_vector_map
  cmd_get
}

cmd_reset() {
  # 오버라이드를 지워 git 디폴트로 돌아간다.
  kc delete configmap "$CM" --ignore-not-found >/dev/null
  echo "오버라이드 제거 → git 디폴트($(git_default)). 세 파티션 재생성:"
  restart_partitions
  verify_vector_map
  cmd_get
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --host) HOST="${2:?--host 에는 USER@IP 가 필요하다}"; shift 2 ;;
    -h|--help) usage 0 ;;
    *) break ;;
  esac
done

case "${1:-}" in
  list)  cmd_list ;;
  get)   cmd_get ;;
  set)   cmd_set "${2:?set 에는 맵 세트 이름이 필요하다 — 'list' 참고}" ;;
  reset) cmd_reset ;;
  *)     usage 1 ;;
esac
