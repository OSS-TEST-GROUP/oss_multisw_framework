#!/bin/sh
# ext-ros2 가 읽고 쓸 도메인 파일(domain.env)을 고른다 — ros2_entrypoint.sh 가 source 한다.
#
# 기본은 이미지 안의 파일, 바꿀 일이 있으면 마운트
# ------------------------------------------------
#   /mmf-config-host/domain.env   ← 이미지에 들어 있는 기본값(DDS/ROS 42). 이것을 쓴다.
#
# 보드에서 도메인을 바꿔 **유지**해야 하면(런처 Settings 변경을 재생성 후에도 남기고, 호스트의
# oss-domain-apply 가 반영하게 하려면) docker-compose-domain-host.override.yaml 로 호스트
# /opt/mmf/config 를 같은 경로(/mmf-config-host)에 붙인다. 그러면 이미지 파일이 가려지고 호스트
# 파일이 쓰인다 — 엔트리포인트·adsw_manager·domain_agent 는 경로가 같으니 달라질 것이 없다.
#
# 마운트 없이 이미지 파일을 쓸 때 Settings 변경은 이 컨테이너 안에만 남는다(재생성하면 기본값).
#
# 마운트는 붙였는데 호스트에 domain.env 가 없으면(docker 가 빈 디렉토리를 만든 경우) 이미지 파일이
# 가려져 파일이 없다. 그때는 예비 사본 /mmf-config/domain.env 로 기동하고 경고를 남긴다.
#
# 이미 MMF_DOMAIN_ENV_FILE 이 주어졌으면(run 스크립트·수동 실행) 그 값을 존중한다.
#
# 결과: MMF_DOMAIN_ENV_FILE, MMF_WORKLOAD_ENV_FILE(옛 모드 파일) 을 export 한다.

select_domain_file() {
    host_dir="${MMF_DOMAIN_HOST_MOUNT:-/mmf-config-host}"
    spare_dir="${MMF_DOMAIN_IMAGE_DIR:-/mmf-config}"
    mountinfo="${MMF_MOUNTINFO:-/proc/self/mountinfo}"

    if [ -n "${MMF_DOMAIN_ENV_FILE:-}" ]; then
        echo "[select-domain-file] MMF_DOMAIN_ENV_FILE 지정됨: $MMF_DOMAIN_ENV_FILE"
    elif [ -f "$host_dir/domain.env" ]; then
        MMF_DOMAIN_ENV_FILE="$host_dir/domain.env"
        # mountinfo 5번째 필드가 마운트 지점이다
        if awk -v p="$host_dir" '$5 == p { found = 1 } END { exit !found }' "$mountinfo" 2>/dev/null; then
            echo "[select-domain-file] 마운트된 호스트 도메인 파일 사용: $MMF_DOMAIN_ENV_FILE"
        else
            echo "[select-domain-file] 이미지 기본 도메인 파일 사용: $MMF_DOMAIN_ENV_FILE" \
                 "(Settings 변경은 이 컨테이너에만 남는다)"
        fi
    else
        MMF_DOMAIN_ENV_FILE="$spare_dir/domain.env"
        echo "[select-domain-file] 경고: $host_dir 에 domain.env 가 없다(빈 호스트 디렉토리 마운트?)" \
             "— 예비 사본 사용: $MMF_DOMAIN_ENV_FILE" >&2
    fi

    if [ -z "${MMF_WORKLOAD_ENV_FILE:-}" ]; then
        MMF_WORKLOAD_ENV_FILE="$(dirname "$MMF_DOMAIN_ENV_FILE")/workload.env"
    fi
    export MMF_DOMAIN_ENV_FILE MMF_WORKLOAD_ENV_FILE
}
