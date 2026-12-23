#!/bin/sh
# install-host-dirs.sh 단위 테스트 — 도커 없이 임시 디렉토리로 돈다.
#   sh docker/entrypoint/test_install_host_dirs.sh
#
# 가짜 docker 가 `inspect` 에는 마운트 표를 돌려주고, `run -v SRC:/t ... -c SCRIPT helper /t ARGS` 는
# SCRIPT 를 로컬 sh 로 SRC 에 대해 실행한다(root 가 아니므로 chown 분기는 소유자가 root 가 아닐 때만 검증된다).
set -u

HERE="$(cd "$(dirname "$0")" && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
fails=0

check() {  # check <설명> <기대값> <실제값>
    if [ "$2" = "$3" ]; then
        echo "PASS $1"
    else
        echo "FAIL $1: expected '$2' got '$3'"
        fails=$((fails + 1))
    fi
}

mkdir -p "$TMP/bin"
cat > "$TMP/bin/docker" <<'EOF'
#!/bin/sh
echo "$*" >> "$FAKE_DOCKER_LOG"
case "$1" in
  inspect)
    case "$*" in
      *Config.Image*) echo "fake/ext-ros2:test" ;;
      *Mounts*)       cat "$FAKE_MOUNTS" ;;
    esac
    exit 0 ;;
  run)
    src=""; script=""
    while [ $# -gt 0 ]; do
      case "$1" in
        -v) src="${2%%:/t}"; shift 2 ;;
        -c) script="$2"; shift 2; break ;;
        *)  shift ;;
      esac
    done
    shift 2                       # "helper" "/t"
    exec sh -c "$script" helper "$src" "$@" ;;
esac
EOF
chmod +x "$TMP/bin/docker"

# 컨테이너 안 경로(테스트에선 호스트 경로와 같은 디렉토리 = bind mount 흉내)
setup() {
    rm -rf "$TMP/c" "$TMP/log"; mkdir -p "$TMP/c/img" "$TMP/c/spare"
    printf 'name: normal\n' > "$TMP/c/img/saved-service-list.yaml"
    printf 'name: k3s\n'    > "$TMP/c/img/saved-service-list.k3s.yaml"
    printf '# 주석\nDDS_DOMAIN_ID=42\nROS_DOMAIN_ID=42\n' > "$TMP/c/spare/domain.env"
    : > "$TMP/c/sock"; : > "$TMP/mounts"
}

mount_add() { echo "$1=${2:-$1}" >> "$TMP/mounts"; }

run_installer() {  # 추가 env 는 인자로: VAR=값 ...
    env -i PATH="$TMP/bin:/usr/bin:/bin" FAKE_DOCKER_LOG="$TMP/log" FAKE_MOUNTS="$TMP/mounts" \
        MMF_DOCKER_SOCK="$TMP/c/sock" MMF_SELF_CONTAINER=self \
        MMF_IMAGE_CONFIG_DIR="$TMP/c/img" MMF_DOMAIN_IMAGE_DIR="$TMP/c/spare" \
        MMF_DOMAIN_HOST_MOUNT="$TMP/c/host-config" OSS_WORKLOAD_DIR="$TMP/c/workload" \
        "$@" sh "$HERE/install-host-dirs.sh" > "$TMP/out" 2>&1
    echo $?
}

# docker.sock 은 소켓이어야 한다 — python 으로 만든다(없으면 테스트 전체 건너뜀)
make_sock() {
    rm -f "$TMP/c/sock"
    python3 -c "import socket,sys; s=socket.socket(socket.AF_UNIX); s.bind(sys.argv[1])" "$TMP/c/sock" 2>/dev/null
}

# 0) docker.sock 없음 → 아무것도 안 하고 0
setup; rm -f "$TMP/c/sock"
check "sock 없음 → exit 0" 0 "$(run_installer SAVED_REGISTRY_BACKUP="$TMP/c/reg")"
check "sock 없음 → docker 미호출" "" "$(cat "$TMP/log" 2>/dev/null)"

setup; make_sock || { echo "SKIP: unix socket 생성 불가"; exit 0; }

# 1) A: 빈 /config 마운트 → 일반 목록 채움
mkdir -p "$TMP/c/reg"; mount_add "$TMP/c/reg"
run_installer SAVED_REGISTRY_BACKUP="$TMP/c/reg" > /dev/null
check "A 빈 디렉토리 → 일반 목록" "name: normal" "$(cat "$TMP/c/reg/saved-service-list.yaml" 2>/dev/null)"
check "A 임시파일 안 남김" "" "$(find "$TMP/c/reg" -mindepth 1 -name '.*')"

# 2) A: KUBECONFIG 있으면 k3s 목록
setup; make_sock; mkdir -p "$TMP/c/reg"; mount_add "$TMP/c/reg"
run_installer SAVED_REGISTRY_BACKUP="$TMP/c/reg" KUBECONFIG=/config/adsw-observer.kubeconfig > /dev/null
check "A KUBECONFIG → k3s 목록" "name: k3s" "$(cat "$TMP/c/reg/saved-service-list.yaml" 2>/dev/null)"

# 3) A: 이미 목록이 있으면 docker run 하지 않고 그대로
setup; make_sock; mkdir -p "$TMP/c/reg"; mount_add "$TMP/c/reg"
printf 'name: board\n' > "$TMP/c/reg/saved-service-list.yaml"
run_installer SAVED_REGISTRY_BACKUP="$TMP/c/reg" > /dev/null
check "A 기존 목록 보존" "name: board" "$(cat "$TMP/c/reg/saved-service-list.yaml")"
check "A 기존 목록 → run 없음" 0 "$(grep -c '^run' "$TMP/log")"

# 4) A: 이미지 기본 경로(/oss/...)나 빈 값이면 건너뜀
setup; make_sock
run_installer SAVED_REGISTRY_BACKUP=/oss/bin/config > /dev/null
check "A /oss/* → run 없음" 0 "$(grep -c "^run" "$TMP/log" 2>/dev/null)"

# 5) A: /config 가 마운트돼 있지 않으면 건너뜀
setup; make_sock; mkdir -p "$TMP/c/reg"
run_installer SAVED_REGISTRY_BACKUP="$TMP/c/reg" > /dev/null
check "A 마운트 없음 → 목록 안 만듦" "no" "$([ -e "$TMP/c/reg/saved-service-list.yaml" ] && echo yes || echo no)"

# 6) B: override 마운트 + domain.env 없음 → 지금 컨테이너 도메인으로 채움
setup; make_sock; mkdir -p "$TMP/c/host-config"; mount_add "$TMP/c/host-config"
run_installer MMF_DDS_DOMAIN_ID=30 ROS_DOMAIN_ID=31 > /dev/null
check "B 현재 DDS 값" "DDS_DOMAIN_ID=30" "$(grep '^DDS_DOMAIN_ID=' "$TMP/c/host-config/domain.env" 2>/dev/null)"
check "B 현재 ROS 값" "ROS_DOMAIN_ID=31" "$(grep '^ROS_DOMAIN_ID=' "$TMP/c/host-config/domain.env" 2>/dev/null)"
check "B 주석 유지" "# 주석" "$(head -1 "$TMP/c/host-config/domain.env" 2>/dev/null)"

# 7) B: 값이 없거나 숫자가 아니면 예비 사본 값(42) 그대로
setup; make_sock; mkdir -p "$TMP/c/host-config"; mount_add "$TMP/c/host-config"
run_installer ROS_DOMAIN_ID='1;rm' > /dev/null
check "B 비정상 값 → 기본" "ROS_DOMAIN_ID=42" "$(grep '^ROS_DOMAIN_ID=' "$TMP/c/host-config/domain.env" 2>/dev/null)"

# 8) B: 이미 있으면 그대로, override 가 없으면 아무것도 안 함
setup; make_sock; mkdir -p "$TMP/c/host-config"; mount_add "$TMP/c/host-config"
printf 'ROS_DOMAIN_ID=7\n' > "$TMP/c/host-config/domain.env"
run_installer ROS_DOMAIN_ID=31 > /dev/null
check "B 기존 domain.env 보존" "ROS_DOMAIN_ID=7" "$(cat "$TMP/c/host-config/domain.env")"
setup; make_sock; mkdir -p "$TMP/c/host-config"
run_installer ROS_DOMAIN_ID=31 > /dev/null
check "B override 없음 → 안 만듦" "no" "$([ -e "$TMP/c/host-config/domain.env" ] && echo yes || echo no)"

# 9) C: 755 워크로드 디렉토리 → 1777, 이미 1777 이면 run 없음
setup; make_sock; mkdir -p "$TMP/c/workload"; chmod 755 "$TMP/c/workload"; mount_add "$TMP/c/workload"
run_installer > /dev/null
check "C 755 → 1777" 1777 "$(stat -c %a "$TMP/c/workload")"
: > "$TMP/log"
run_installer > /dev/null
check "C 이미 1777 → run 없음" 0 "$(grep -c '^run' "$TMP/log")"

# 10) 자기 컨테이너를 못 찾으면 건너뜀(실패 아님)
setup; make_sock
cat > "$TMP/bin/docker.fail" <<'EOF'
#!/bin/sh
exit 1
EOF
mv "$TMP/bin/docker" "$TMP/bin/docker.ok"; mv "$TMP/bin/docker.fail" "$TMP/bin/docker"; chmod +x "$TMP/bin/docker"
check "자기 컨테이너 없음 → exit 0" 0 "$(run_installer SAVED_REGISTRY_BACKUP="$TMP/c/reg")"
mv "$TMP/bin/docker.ok" "$TMP/bin/docker"

echo "---"
[ "$fails" -eq 0 ] && echo "ALL PASS" || echo "$fails FAILED"
exit "$fails"
