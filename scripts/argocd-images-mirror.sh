#!/usr/bin/env bash
# argocd-images-mirror.sh — 차량 argocd-agent 번들이 쓰는 upstream 이미지를 사내 registry 로 복제한다.
#
# 사용법:
#   scripts/argocd-images-mirror.sh            # 없는 것만 복제 (있으면 digest 만 확인)
#   scripts/argocd-images-mirror.sh --check    # 복제하지 않고 상태만. 없거나 다르면 exit 3
#   MIRROR=registry.obigo.com/oss/mirror scripts/argocd-images-mirror.sh
#
# 이미지는 빌드하지 않는다. upstream multi-arch index 를 digest 그대로 복사한다(arm64·amd64 모두).
#   quay.io/argoproj/argocd:v3.6.1  →  $MIRROR/argoproj/argocd:v3.6.1   (호스트 이름만 뗀다)
# 목록은 deploy/vehicle-k3s/argocd-agent/images.txt (render.sh 가 upstream 이름으로 쓴다).
# hub 의 principal 도 같은 argocd-agent 이미지라 이 목록에 포함된다.
#
# 필요: docker buildx, registry 에 ossuser 로 로그인(docker login registry.obigo.com -u ossuser).
# 태그는 upstream 과 같은 불변 버전 태그만 쓴다 — :latest 는 만들지 않는다.
set -euo pipefail

MIRROR="${MIRROR:-registry.obigo.com/oss/mirror}"
ROOT=$(cd "$(dirname "$0")/.." && pwd)
LIST="$ROOT/deploy/vehicle-k3s/argocd-agent/images.txt"
MODE=apply

case "${1:-}" in
  --check) MODE=check ;;
  -h|--help) sed -n '2,16p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
  "") ;;
  *) echo "알 수 없는 인자: $1" >&2; exit 1 ;;
esac
[[ -s "$LIST" ]] || { echo "✗ $LIST 가 없다 — deploy/vehicle-k3s/argocd-agent/render.sh 먼저" >&2; exit 2; }

index_digest() {
  # 이미지 참조의 index(매니페스트 목록) digest 를 출력한다. 없으면 빈 문자열.
  docker buildx imagetools inspect "$1" --format '{{json .Manifest}}' 2>/dev/null \
    | python3 -c 'import json,sys; print(json.load(sys.stdin)["digest"])' 2>/dev/null || true
}

drift=0
while read -r src; do
  [[ -z "$src" || "$src" == \#* ]] && continue
  dst="$MIRROR/${src#*/}"
  want=$(index_digest "$src")
  [[ -n "$want" ]] || { echo "  ✗ upstream 을 읽지 못했다: $src (rate limit 이면 잠시 뒤 다시)"; drift=1; continue; }
  have=$(index_digest "$dst")
  if [[ "$have" == "$want" ]]; then
    echo "  ✓ $dst ($want)"; continue
  fi
  if [[ "$MODE" == check ]]; then
    echo "  ✗ $dst $([[ -n "$have" ]] && echo "digest 다름 $have" || echo 없음)"; drift=1; continue
  fi
  # src@digest 로 복사해 읽는 사이 태그가 옮겨져도 확인한 그 이미지를 복제한다
  docker buildx imagetools create -t "$dst" "${src%@*}@$want" >/dev/null
  have=$(index_digest "$dst")
  if [[ "$have" == "$want" ]]; then
    echo "  ✓ 복제 $dst ($want)"
  else
    echo "  ✗ 복제 후 digest 가 다르다: $dst ($have ≠ $want)"; drift=1
  fi
done < "$LIST"
[[ "$drift" == 0 ]] || exit 3
