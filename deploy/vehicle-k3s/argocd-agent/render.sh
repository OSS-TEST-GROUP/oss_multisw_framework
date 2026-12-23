#!/usr/bin/env bash
# render.sh — 차량(spoke)에 올릴 argocd-agent 매니페스트를 버전 고정으로 다시 만든다 (개발 PC 에서).
#
# 사용법:
#   deploy/vehicle-k3s/argocd-agent/render.sh            # argocd-agent-vehicle.yaml 갱신
#   MIRROR=registry.obigo.com/oss/mirror deploy/vehicle-k3s/argocd-agent/render.sh
#                                                        # 이미지를 사내 미러로 (호스트 이름을 MIRROR 로 바꾼다)
#
# images.txt = 렌더 결과가 쓰는 upstream 이미지 목록. MIRROR 를 줘도 upstream 이름으로 쓴다 —
# scripts/argocd-images-mirror.sh 가 이 목록을 사내 registry 로 복제한다. 순서: 미러 → MIRROR 렌더.
#
# 왜 렌더 결과를 git 에 두는가
#   보드에는 git·kustomize 원격 해석이 없다. upstream 설치 경로는 kustomize 원격 리소스이고,
#   그 안의 Argo CD 는 `ref=stable` 이라 받을 때마다 버전이 달라질 수 있다. 그래서 여기서
#   버전을 고정해 한 파일로 펼치고, 그 파일을 MMF extension 이미지에 넣어 보드로 보낸다.
#
# 무엇을 더하는가 (upstream agent-managed + agent 위에)
#   · 모든 워크로드를 server 노드(control-plane)에만 — HMI 보드(agent 노드)에 부하를 얹지 않는다
#   · agent 를 managed 모드 + mTLS + destination 기반 매핑으로 (principal 주소는 설치 때 넣는다 —
#     렌더 결과에서 address/port 키를 빼 둔다)
set -euo pipefail

AGENT_VERSION=v0.11.0        # argocd-agent — 이 릴리스는 Argo CD 3.6 계열을 지원한다
ARGOCD_VERSION=v3.6.1        # upstream 이 ref=stable 로 두는 Argo CD 를 이 태그로 고정한다
HERE=$(cd "$(dirname "$0")" && pwd)
OUT="$HERE/argocd-agent-vehicle.yaml"
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

git -c advice.detachedHead=false clone -q --depth 1 -b "$AGENT_VERSION" https://github.com/argoproj-labs/argocd-agent.git "$WORK/src"
K="$WORK/src/install/kubernetes"
sed -i "s/ref=stable/ref=$ARGOCD_VERSION/" "$K"/argo-cd/*/kustomization.yaml

mkdir -p "$WORK/overlay"
kubectl kustomize "$K/argo-cd/agent-managed" > "$WORK/overlay/argo-cd.yaml"
kubectl kustomize "$K/agent" > "$WORK/overlay/agent.yaml"
cat > "$WORK/overlay/kustomization.yaml" <<'EOF'
apiVersion: kustomize.config.k8s.io/v1beta1
kind: Kustomization
namespace: argocd
resources:
  - argo-cd.yaml
  - agent.yaml
patches:
  - target: {kind: Deployment}
    patch: &pin |-
      - op: add
        path: /spec/template/spec/nodeSelector
        value: {node-role.kubernetes.io/control-plane: "true"}
  - target: {kind: StatefulSet}
    patch: *pin
  - target: {kind: ConfigMap, name: argocd-agent-params}
    patch: |-
      - op: add
        path: /data/agent.mode
        value: managed
      - op: add
        path: /data/agent.creds
        value: "mtls:any"
      - op: add
        path: /data/agent.destination-based-mapping
        value: "true"
      - op: add
        path: /data/agent.create-namespace
        value: "true"
      # hub(cd.obigo.com)는 기존 Argo CD 옆에 principal 을 둔 hybrid 구성 — principal 과 같은 라벨만 다룬다
      - op: replace
        path: /data/agent.label-selector
        value: argocd-agent=true
      # principal 주소는 보드마다 설치 때 넣는다(oss-vehicle-setup.sh --hub). 여기 placeholder 가
      # 남아 있으면 다시 적용할 때마다 주소가 되돌아가 agent 가 재시작된다.
      - op: remove
        path: /data/agent.server.address
      - op: remove
        path: /data/agent.server.port
EOF

kubectl kustomize "$WORK/overlay" | awk '$1 == "image:" {print $2}' | sort -u > "$HERE/images.txt"
if [[ -n "${MIRROR:-}" ]]; then
  # kustomize images.newName 으로 호스트 이름만 바꾼다 (태그는 그대로)
  echo "images:" >> "$WORK/overlay/kustomization.yaml"
  while read -r img; do
    name="${img%:*}"
    printf '  - name: %s\n    newName: %s\n' "$name" "$MIRROR/${name#*/}" >> "$WORK/overlay/kustomization.yaml"
  done < "$HERE/images.txt"
fi

{
  echo "# 생성 파일 — 손으로 고치지 말 것. deploy/vehicle-k3s/argocd-agent/render.sh 로 다시 만든다."
  echo "# argocd-agent $AGENT_VERSION (agent, managed) + Argo CD $ARGOCD_VERSION (agent-managed 구성)${MIRROR:+, 이미지 미러 $MIRROR}"
  kubectl kustomize "$WORK/overlay"
} > "$OUT"
echo "작성: $OUT ($(grep -c '^kind:' "$OUT") 리소스)"
grep -h 'image:' "$OUT" | sort | uniq -c
