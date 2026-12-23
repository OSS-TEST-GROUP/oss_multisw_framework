#!/usr/bin/env bash
# render.sh — 기존 Argo CD(cd.obigo.com) 옆에 붙일 argocd-agent principal 매니페스트를 만든다 (개발 PC 에서).
#
# 사용법:
#   deploy/argocd-hub/render.sh            # argocd-agent-principal-hybrid.yaml 갱신
#   HUB_NODE_IP=172.16.10.215 deploy/argocd-hub/render.sh
#
# hybrid 구성 (argocd-agent docs/user-guide/managed-agent/hybrid-architecture.md)
#   hub 의 Argo CD(server·repo-server·redis·application-controller)는 그대로 두고 principal 만 더한다.
#   · principal 은 라벨 argocd-agent=true 인 Application/AppProject/Repository 만 다룬다
#   · agent 클러스터 시크릿(argocd-agentctl agent create)에 skip-reconcile 이 붙어 hub controller 는
#     차량 앱을 건드리지 않는다 — Argo CD v3.4 이상 필요
#   · destination.name 으로 차량을 고른다(destination-based mapping)
#
# 무엇을 더하는가 (upstream principal 위에)
#   · listen 0.0.0.0 (기본 127.0.0.1 이면 Service 로 못 닿는다)
#   · gRPC Service 를 ClusterIP 8443 + externalIPs=HUB_NODE_IP — 노드 주소 8443 으로 바로 받는다(nginx stream
#     불필요). upstream 의 443 포트를 그대로 두면 노드 443(UI)을 가로챈다 — 2026-12-03 실제로 UI 가 2 분 끊겼다
#   · 8443 허용 netpol, redis 접근 netpol, argocd-server 권한 — 모두 별도 리소스라 Argo CD 업그레이드에도 남는다
#
# 적용과 PKI 는 docs/guide/ota-pull-argocd-agent.md §hub 참조.
set -euo pipefail

AGENT_VERSION=v0.11.0
HUB_NODE_IP="${HUB_NODE_IP:-172.16.10.215}"   # cd.obigo.com 노드 내부 주소 (공인 IP 는 NAT 로 들어온다)
HERE=$(cd "$(dirname "$0")" && pwd)
OUT="$HERE/argocd-agent-principal-hybrid.yaml"
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

git -c advice.detachedHead=false clone -q --depth 1 -b "$AGENT_VERSION" https://github.com/argoproj-labs/argocd-agent.git "$WORK/src"
mkdir -p "$WORK/overlay"
kubectl kustomize "$WORK/src/install/kubernetes/principal" > "$WORK/overlay/principal.yaml"
cp "$HERE/principal-grpc-netpol.yaml" "$HERE/redis-allow-principal-netpol.yaml" \
   "$HERE/argocd-server-agent-rbac.yaml" "$WORK/overlay/"
cat > "$WORK/overlay/kustomization.yaml" <<EOF
apiVersion: kustomize.config.k8s.io/v1beta1
kind: Kustomization
namespace: argocd
resources:
  - principal.yaml
  - principal-grpc-netpol.yaml
  - redis-allow-principal-netpol.yaml
  - argocd-server-agent-rbac.yaml
patches:
  - target: {kind: ConfigMap, name: argocd-agent-params}
    patch: |-
      - op: replace
        path: /data/principal.listen.host
        value: "0.0.0.0"
      - op: replace
        path: /data/principal.allowed-namespaces
        value: argocd
      - op: replace
        path: /data/principal.destination-based-mapping
        value: "true"
      - op: replace
        path: /data/principal.label-selector
        value: argocd-agent=true
  # upstream 은 LoadBalancer 443→8443 이다. 그대로 externalIPs 를 달면 노드의 443(nginx, Argo CD UI)을
  # kube-proxy 가 가로챈다 — 반드시 8443 으로 바꾸고 ClusterIP 로 둔다.
  - target: {kind: Service, name: argocd-agent-principal}
    patch: |-
      - op: replace
        path: /spec/type
        value: ClusterIP
      - op: replace
        path: /spec/ports/0/port
        value: 8443
      - op: add
        path: /spec/externalIPs
        value: ["$HUB_NODE_IP"]
EOF

{
  echo "# 생성 파일 — 손으로 고치지 말 것. deploy/argocd-hub/render.sh 로 다시 만든다."
  echo "# argocd-agent $AGENT_VERSION principal (hybrid: 기존 Argo CD 옆에), externalIP $HUB_NODE_IP:8443"
  kubectl kustomize "$WORK/overlay"
} > "$OUT"
echo "작성: $OUT ($(grep -c '^kind:' "$OUT") 리소스)"
grep -h 'image:' "$OUT" | sort | uniq -c
