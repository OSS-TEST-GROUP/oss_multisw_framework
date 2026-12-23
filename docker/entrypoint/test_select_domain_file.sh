#!/bin/sh
# select-domain-file.sh 단위 테스트 — 도커 없이 임시 디렉토리로 돈다.
#   sh docker/entrypoint/test_select_domain_file.sh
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

run_case() {  # 서브셸에서 env 를 비우고 선택 결과를 "domain|workload|로그" 로 출력
    (
        unset MMF_DOMAIN_ENV_FILE MMF_WORKLOAD_ENV_FILE
        [ -n "${PRESET_DOMAIN:-}" ] && MMF_DOMAIN_ENV_FILE="$PRESET_DOMAIN"
        MMF_DOMAIN_HOST_MOUNT="$TMP/host" MMF_DOMAIN_IMAGE_DIR="$TMP/spare" MMF_MOUNTINFO="$TMP/mountinfo"
        . "$HERE/select-domain-file.sh"
        select_domain_file > "$TMP/log" 2>&1
        log="$(cat "$TMP/log")"
        case "$log" in
            *마운트된*) kind=mount ;; *이미지*) kind=image ;; *경고*) kind=spare ;; *) kind=preset ;;
        esac
        echo "$MMF_DOMAIN_ENV_FILE|$MMF_WORKLOAD_ENV_FILE|$kind"
    )
}

mkdir -p "$TMP/spare" "$TMP/host"
: > "$TMP/spare/domain.env"
echo "100 1 0:1 / / rw - overlay overlay rw" > "$TMP/mountinfo"

# 1) 마운트 없음, 이미지가 넣어 둔 파일 → 그 파일(이미지 기본값)
: > "$TMP/host/domain.env"
check "image file, no mount -> image" "$TMP/host/domain.env|$TMP/host/workload.env|image" "$(run_case)"

# 2) 호스트 디렉토리를 마운트(같은 경로) → 호스트 파일
echo "200 100 8:1 /opt/mmf/config $TMP/host rw - ext4 /dev/sda1 rw" >> "$TMP/mountinfo"
check "host mount -> mount" "$TMP/host/domain.env|$TMP/host/workload.env|mount" "$(run_case)"

# 3) 빈 호스트 디렉토리를 마운트(파일이 가려짐) → 예비 사본
rm "$TMP/host/domain.env"
check "empty host mount -> spare" "$TMP/spare/domain.env|$TMP/spare/workload.env|spare" "$(run_case)"

# 4) 명시한 MMF_DOMAIN_ENV_FILE 은 그대로 둔다
check "explicit env kept" "/x/my.env|/x/workload.env|preset" "$(PRESET_DOMAIN=/x/my.env run_case)"

[ "$fails" -eq 0 ] && echo "ALL PASS" || { echo "$fails FAILED"; exit 1; }
