#!/bin/sh
# ext-ros2 가 기동할 때 **호스트** 설정 디렉토리를 쓸 수 있는 상태로 맞춘다 — 사람이 하던 sudo 준비를 대신한다.
#
# 왜 필요한가
# -----------
# compose 는 `호스트경로:컨테이너경로` 로 붙인다. 호스트 경로가 없으면 docker 가 **root 소유 755 빈 디렉토리**를
# 만든다. ext-ros2 는 ossuser(uid 1000)로 돌기 때문에 그 디렉토리는 읽을 것도, 쓸 수도 없다:
#
#   A. SAVED_REGISTRY_BACKUP(/opt/mmf/adsw → /config)
#        목록이 없으니 adsw_manager 의 서비스 목록이 비고(Autoware 파티션 관리·표시 안 됨),
#        복구 정책을 바꿔도 목록을 다시 저장하지 못한다.
#   B. 도메인 override(/opt/mmf/config → /mmf-config-host)
#        domain.env 가 없어 예비 사본으로 뜨고, Settings 변경이 호스트에 남지 않는다.
#   C. /var/lib/oss-workload
#        .mode/.hold/.synced 를 못 써서 워크로드 모드 전달·Stop 표식이 조용히 실패한다.
#        지금까지는 k3s Pod 의 guard.sh(root)가 한 번 돌아야 1777 이 됐다 — docker 모드만 쓰는 보드는 755 로 남는다.
#
# 어떻게
# ------
# install-domain-apply.sh 와 같은 통로다: docker.sock 으로 **자기 이미지**를 root 로 짧게 띄워 그 호스트 디렉토리만
# 붙이고 고친다. 호스트 경로는 자기 컨테이너의 마운트 정보(docker inspect)에서 읽는다 — compose 값을 다시 추측하지 않는다.
# 헬퍼 스크립트는 고정 문자열이고, 경로는 위치 인자로만 넘긴다(셸 주입 여지 없음). 파일 본문은 stdin 으로 넘긴다.
#
# 원칙
# ----
#   · **있는 것은 건드리지 않는다.** 목록·domain.env 는 없을 때만 만든다. 디렉토리 소유자는 root 일 때만 1000 으로 바꾼다.
#   · A 의 기본 목록: k3s 보드(KUBECONFIG 지정)는 saved-service-list.k3s.yaml, 그 밖은 saved-service-list.yaml.
#   · B 의 값: 이미지 기본값(42)이 아니라 **지금 이 컨테이너의 도메인**을 적는다. oss-domain-apply 는 파일과
#     컨테이너 도메인이 다르면 재생성하므로, 새로 만든 파일이 재생성을 일으키지 않게 하려는 것이다.
#   · 실패는 조용히 넘긴다 — 편의 기능이고, 컨테이너 본체(adsw_manager)는 어떻게든 떠야 한다. docker.sock 이 없는
#     배포(개발 PC 등)는 그냥 건너뛴다.
#
# 손으로 남는 것: ~/oss 에서 고쳐 쓰던 목록 옮기기(컨테이너는 홈을 못 본다), k3s 보드의 adsw-observer.kubeconfig,
# VISS 인증서(개인키), override 파일 선택.

REG_DIR="${SAVED_REGISTRY_BACKUP:-}"
DOMAIN_MOUNT="${MMF_DOMAIN_HOST_MOUNT:-/mmf-config-host}"
DOMAIN_SPARE_DIR="${MMF_DOMAIN_IMAGE_DIR:-/mmf-config}"
WORKLOAD_DIR="${OSS_WORKLOAD_DIR:-/var/lib/oss-workload}"
IMAGE_CONFIG_DIR="${MMF_IMAGE_CONFIG_DIR:-/oss/bin/config}"
SELF_CONTAINER="${MMF_SELF_CONTAINER:-}"

log() { echo "[install-host-dirs] $*"; }

# MMF_DOCKER_SOCK 은 테스트용(존재 확인만). docker CLI 는 기본 소켓/DOCKER_HOST 를 쓴다.
[ -S "${MMF_DOCKER_SOCK:-/var/run/docker.sock}" ] || { log "docker.sock 없음 — 건너뛴다"; exit 0; }
command -v docker >/dev/null 2>&1 || { log "docker CLI 없음 — 건너뛴다"; exit 0; }

# 자기 컨테이너 이름을 찾는다 (install-domain-apply.sh / domain_agent 와 같은 규칙).
find_self() {
    for n in $SELF_CONTAINER oss-mmf-ext-ros2; do
        [ -n "$n" ] || continue
        docker inspect "$n" >/dev/null 2>&1 && { echo "$n"; return 0; }
    done
    return 1
}

SELF=$(find_self) || { log "자기 컨테이너를 못 찾음 — 건너뛴다"; exit 0; }
IMG=$(docker inspect "$SELF" --format '{{.Config.Image}}' 2>/dev/null)
[ -n "$IMG" ] || { log "자기 이미지를 못 찾음 — 건너뛴다"; exit 0; }
MOUNTS=$(docker inspect "$SELF" --format '{{range .Mounts}}{{.Destination}}={{.Source}}{{println}}{{end}}' 2>/dev/null)

# 컨테이너 경로 $1 에 붙은 호스트 경로. 붙어 있지 않으면 실패. (목적지 경로에 "=" 가 있으면 틀리지만 쓰지 않는 경로다)
host_src() {
    src=$(printf '%s\n' "$MOUNTS" | awk -v d="$1" 'index($0, d "=") == 1 { print substr($0, length(d) + 2); exit }')
    [ -n "$src" ] && [ "$src" != "/dev/null" ] && echo "$src"
}

# 호스트 디렉토리 $1 을 /t 로 붙이고 고정 스크립트 $2 를 root 로 돌린다. 나머지 인자는 스크립트의 $2.. 로 간다.
helper() {
    dir="$1"; script="$2"; shift 2
    docker run --rm -i --user 0:0 --network none -v "$dir:/t" --entrypoint sh "$IMG" -c "$script" helper /t "$@"
}

# 아래 세 스크립트는 헬퍼 컨테이너 안에서 펼쳐져야 하므로 일부러 작은따옴표다.
# shellcheck disable=SC2016
# 디렉토리가 root 소유면 1000 으로. 파일 $2 가 없을 때만 stdin 을 0644·1000 소유로 원자적으로 쓴다.
SEED_USER_FILE='d="$1"; f="$2"
[ "$(stat -c %u "$d")" = 0 ] && chown 1000:1000 "$d" && printf "디렉토리 소유자 root→1000, "
if [ -e "$d/$f" ]; then cat > /dev/null; exit 0; fi
{ cat > "$d/.$f.tmp" && chown 1000:1000 "$d/.$f.tmp" && chmod 0644 "$d/.$f.tmp" && mv "$d/.$f.tmp" "$d/$f"; } || { rm -f "$d/.$f.tmp"; exit 1; }
echo "seeded $f"'

# shellcheck disable=SC2016
# 파일 $2 가 없을 때만 stdin 을 0644·root 소유로 원자적으로 쓴다(호스트 /opt/mmf/config 는 root 755 그대로).
SEED_ROOT_FILE='d="$1"; f="$2"
if [ -e "$d/$f" ]; then cat > /dev/null; exit 0; fi
{ cat > "$d/.$f.tmp" && chmod 0644 "$d/.$f.tmp" && mv "$d/.$f.tmp" "$d/$f"; } || { rm -f "$d/.$f.tmp"; exit 1; }
echo "seeded $f"'

# shellcheck disable=SC2016
STICKY_DIR='chmod 1777 "$1" && echo "chmod 1777"'

# A. 서비스 목록 디렉토리
seed_service_list() {
    case "$REG_DIR" in ""|/oss|/oss/*) return 0 ;; esac          # 이미지 기본 목록을 쓰는 배포
    src=$(host_src "$REG_DIR") || return 0
    if [ -f "$REG_DIR/saved-service-list.yaml" ] && [ -w "$REG_DIR" ]; then
        return 0
    fi
    list="$IMAGE_CONFIG_DIR/saved-service-list.yaml"
    if [ -n "${KUBECONFIG:-}" ] && [ -f "$IMAGE_CONFIG_DIR/saved-service-list.k3s.yaml" ]; then
        list="$IMAGE_CONFIG_DIR/saved-service-list.k3s.yaml"
    fi
    [ -f "$list" ] || { log "A: 이미지 기본 목록 없음($list) — 건너뛴다"; return 0; }
    if out=$(helper "$src" "$SEED_USER_FILE" saved-service-list.yaml < "$list" 2>&1); then
        log "A: $src ${out:-(변경 없음)} ← $(basename "$list")"
    else
        log "A: $src 준비 실패(무시): $out"
    fi
    [ -w "$REG_DIR" ] || log "A: 경고 — $src 에 uid 1000 이 쓸 수 없다(소유자 확인). 목록 저장이 실패한다"
}

# domain.env 예비 사본에서 두 도메인 줄만 지금 컨테이너 값으로 바꿔 stdout 으로.
domain_env_now() {
    dds="${MMF_DDS_DOMAIN_ID:-${DDS_DOMAIN_ID:-}}"; ros="${ROS_DOMAIN_ID:-}"
    case "$dds" in ''|*[!0-9]*) dds="" ;; esac
    case "$ros" in ''|*[!0-9]*) ros="" ;; esac
    awk -v dds="$dds" -v ros="$ros" '
        /^DDS_DOMAIN_ID=/ && dds != "" { print "DDS_DOMAIN_ID=" dds; next }
        /^ROS_DOMAIN_ID=/ && ros != "" { print "ROS_DOMAIN_ID=" ros; next }
        { print }' "$DOMAIN_SPARE_DIR/domain.env"
}

# B. 도메인 override 의 호스트 domain.env
seed_domain_file() {
    [ -f "$DOMAIN_MOUNT/domain.env" ] && return 0
    src=$(host_src "$DOMAIN_MOUNT") || return 0               # override 를 안 붙인 보드
    [ -f "$DOMAIN_SPARE_DIR/domain.env" ] || { log "B: 예비 사본 없음 — 건너뛴다"; return 0; }
    if out=$(domain_env_now | helper "$src" "$SEED_ROOT_FILE" domain.env 2>&1); then
        log "B: $src ${out:-(변경 없음)} (DDS=${MMF_DDS_DOMAIN_ID:-${DDS_DOMAIN_ID:-기본}} ROS=${ROS_DOMAIN_ID:-기본})"
    else
        log "B: $src 준비 실패(무시): $out"
    fi
}

# C. 워크로드 잠금 디렉토리 — /tmp 와 같은 sticky 1777 (guard.sh 와 같은 값)
fix_workload_dir() {
    src=$(host_src "$WORKLOAD_DIR") || return 0
    [ "$(stat -c %a "$WORKLOAD_DIR" 2>/dev/null)" = 1777 ] && return 0
    if out=$(helper "$src" "$STICKY_DIR" < /dev/null 2>&1); then
        log "C: $src $out"
    else
        log "C: $src 권한 변경 실패(무시): $out"
    fi
}

seed_service_list
seed_domain_file
fix_workload_dir
exit 0
