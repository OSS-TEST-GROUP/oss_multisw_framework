#!/bin/sh
# 컨테이너 기동 시 차량 k3s/argocd-agent 설치 번들을 **호스트** /opt/mmf/k3s/ 로 복사한다.
#
# 왜 이미지가 번들을 나르는가
# ----------------------------
# OTA 를 pull 형(argocd-agent)으로 바꾸면서 보드마다 k3s + argocd-agent 를 맞춰야 한다.
# 보드 이미지(Yocto)에 넣으면 재플래싱 때만 바뀌고 Ubuntu 보드(223)는 아예 경로가 없다 —
# oss-domain-apply 와 같은 사정이라 같은 통로(docker.sock + 자기 이미지)를 쓴다.
# 근거와 제약은 install-domain-apply.sh 헤더 참조.
#
# 무엇을 어디에
# -------------
#   /oss/host-install/k3s/  →  호스트 /opt/mmf/k3s/
#     oss-vehicle-setup.sh, k3s-node-setup.sh, argocd-agent/, VERSION
#     k3s/ (k3s 바이너리 + 같은 릴리스 install.sh — ext-ros2 만. AGL 은 Yocto 의 k3s 를 쓴다)
#
# **설치·실행은 하지 않는다.** 호스트 systemd 를 컨테이너에서 다룰 수 없고, k3s 를 켜는 것은
# 보드 역할(server/agent)·조인 토큰이 필요한 운영 동작이다. 운영자가 호스트에서
# `sudo /opt/mmf/k3s/oss-vehicle-setup.sh ...` 로 실행한다 (docs/guide/ota-pull-argocd-agent.md).
#
# 같은 VERSION 이 이미 있으면 건너뛴다. 실패는 조용히 넘긴다 — 컨테이너 본체 기동이 우선이다.
set -e

SRC_DIR="${1:-/oss/host-install/k3s}"
SELF_CONTAINER="${MMF_SELF_CONTAINER:-}"
HOST_DIR=/opt/mmf

log() { echo "[install-k3s-bundle] $*"; }

[ -f "$SRC_DIR/VERSION" ] || { log "번들 없음: $SRC_DIR — 건너뛴다"; exit 0; }
[ -S /var/run/docker.sock ] || { log "docker.sock 없음 — 건너뛴다"; exit 0; }
command -v docker >/dev/null 2>&1 || { log "docker CLI 없음 — 건너뛴다"; exit 0; }

# 자기 이미지를 찾는다 (install-domain-apply.sh 와 같은 규칙)
find_self_image() {
    for n in $SELF_CONTAINER oss-mmf-ext-agl oss-mmf-ext-ros2; do
        [ -n "$n" ] || continue
        img=$(docker inspect "$n" --format '{{.Config.Image}}' 2>/dev/null) || continue
        [ -n "$img" ] && { echo "$img"; return 0; }
    done
    return 1
}

IMG=$(find_self_image) || { log "자기 이미지를 못 찾음 — 건너뛴다"; exit 0; }
WANT=$(cat "$SRC_DIR/VERSION")

# 헬퍼 컨테이너는 자기 이미지라 번들이 그 안에 그대로 있다 — 호스트로 통째로 바꿔 넣는다.
# 새 디렉토리를 다 쓴 뒤 이름을 바꿔, 중간에 실패해도 반쯤 바뀐 번들이 남지 않게 한다.
if docker run --rm --user 0:0 -v "$HOST_DIR:/t" --entrypoint sh "$IMG" -c "
    [ \"\$(cat /t/k3s/VERSION 2>/dev/null)\" = '$WANT' ] && exit 10
    mkdir -p /t && rm -rf /t/k3s.new && cp -a '$SRC_DIR' /t/k3s.new \
    && chown -R 0:0 /t/k3s.new && rm -rf /t/k3s.old \
    && { [ ! -e /t/k3s ] || mv /t/k3s /t/k3s.old; } && mv /t/k3s.new /t/k3s && rm -rf /t/k3s.old"; then
    log "설치: $HOST_DIR/k3s ($WANT)"
else
    rc=$?
    [ "$rc" = 10 ] && log "이미 최신: $HOST_DIR/k3s ($WANT)" || log "설치 실패(무시): rc=$rc"
fi
exit 0
