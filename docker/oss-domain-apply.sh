#!/bin/sh
# oss-domain-apply — 바뀐 도메인을 이 호스트의 컨테이너에 반영한다.
#
# 왜 호스트에서 도는가
# --------------------
# 도메인은 **프로세스 시작 시에만** 읽히므로 반영에는 컨테이너 재생성이 필요하다.
# 그런데 재생성해야 할 대상 안에 재생성을 실행할 주체가 들어 있다 (보드 실측 2026-09-08):
#
#   adsw_manager      → oss-mmf-ext-ros2 **안에서** 돈다 (151)
#   agl_adsw_manager  → oss-mmf-ext-agl  **안에서** 돈다 (81)
#
# 그래서 lfc_monitor 의 Stop/Start 로는 이 둘을 재생성할 수 없다 — 명령을 실행하는
# 주체가 함께 죽어 Start 를 수행할 것이 남지 않는다. 실행자가 대상 **밖**에 있어야
# 하므로 이 스크립트는 호스트에서 돈다.
#
# 순서가 중요한 이유
# ------------------
# adsw_manager 는 Autoware 를 `docker run` 할 때 서비스 목록의 `${ROS_DOMAIN_ID:-42}`
# 를 **자기 셸 env** 로 확장한다. 따라서 ext-ros2 를 먼저 새 도메인으로 재생성해야
# 그 다음의 Autoware Start 가 새 도메인을 물려받는다. 순서를 거꾸로 하면 Autoware 는
# 몇 번을 재시작해도 옛 도메인에 머문다 (실측: 2026-09-08 에 3회 재현).
#
#   ① core + ext-ros2 재생성      (151, compose)
#   ② ext-agl 재생성              (81,  compose)
#   ③ Autoware / rviz2            adsw·rviz2_panel 이 만드는 자식 — ①② 이후에 재시작
#
# 사용법
#   oss-domain-apply            # 이 호스트에 있는 플랫폼 컨테이너를 재생성
#   oss-domain-apply --dry-run  # 실행할 명령만 출력
#   oss-domain-apply --children # ③ 까지 시도 (Autoware stop+rm — Start 는 UI/adsw 몫)
#   oss-domain-apply --force    # 도메인이 그대로여도 재생성
#
# compose 파일은 돌고 있는 컨테이너의 compose 라벨(working_dir·config_files·project)에서
# 찾는다 — 처음 `docker compose up` 한 파일 그대로 재생성한다. 못 찾으면 경고하고 종료코드 2.
# 직접 지정: COMPOSE_DIR_151=<컴퓨트 보드 compose 디렉토리>, COMPOSE_DIR_81=<HMI 보드 …>
#
# 도메인이 그대로면 재생성하지 않는다
# ------------------------------------
# domain.env 에는 도메인 말고도 런처 Settings 의 워크로드 모드(OSS_WORKLOAD_MODE)가 있다.
# 모드는 adsw_manager 가 파일을 매 주기 읽어 재생성 없이 따르는데, 모드만 바꿔도 path 유닛은
# 발화한다. 그때 플랫폼 컨테이너(와 그 안의 런처)를 내렸다 올리지 않도록, 돌고 있는
# 컨테이너의 도메인 환경이 파일과 같으면 그 호스트의 재생성을 건너뛴다.
#
# 종료코드: 0 성공(또는 이 호스트에 대상 없음) / 1 도메인 파일 없음 / 2 재생성 실패
set -e

# compose 디렉토리는 돌고 있는 컨테이너의 compose 라벨에서 찾는다(compose_target).
# 아래 두 값은 라벨이 없을 때(compose 로 띄우지 않은 컨테이너)만 쓰는 대체 경로다.
# 예전에는 컴퓨트 보드 경로를 사내 보드 경로로 고정해 두어, 다른 경로에 설치한 보드에서는
# 재생성이 **조용히** 생략됐다.
DOMAIN_ENV="${DOMAIN_ENV:-/opt/mmf/config/domain.env}"
BOARD_ENV="${BOARD_ENV:-/etc/oss/compose/board.env}"
COMPOSE_DIR_81="${COMPOSE_DIR_81:-/etc/oss/compose}"
COMPOSE_DIR_151="${COMPOSE_DIR_151:-}"
DRY=0
CHILDREN=0
FORCE=0
for a in "$@"; do
    case "$a" in
        --dry-run)  DRY=1 ;;
        --children) CHILDREN=1 ;;
        --force)    FORCE=1 ;;
        -h|--help)  sed -n '2,44p' "$0"; exit 0 ;;
        *) echo "unknown option: $a" >&2; exit 1 ;;
    esac
done

run() {
    if [ "$DRY" = "1" ]; then echo "   [dry-run] $*"; else "$@"; fi
}

if [ ! -f "$DOMAIN_ENV" ]; then
    echo "oss-domain-apply: 도메인 파일이 없다: $DOMAIN_ENV" >&2
    exit 1
fi

# 도메인 파일이 **정본**이다. board.env 를 먼저 읽고 domain.env 를 나중에 읽어,
# board.env 에 남아 있는 ROS_DOMAIN_ID 같은 중복 키를 도메인 파일이 이기게 한다
# (실측: 순서를 반대로 하면 ROS 평면만 옛 값이 되어 반쪽 적용된다).
# 사용자 셸의 오염(예: ~/.bashrc 의 `export ROS_DOMAIN_ID=1`)도 이 순서로 덮인다.
set -a
# shellcheck disable=SC1090
[ -f "$BOARD_ENV" ] && . "$BOARD_ENV"
# shellcheck disable=SC1090
. "$DOMAIN_ENV"
set +a

echo "oss-domain-apply: 목표 도메인 DDS=${DDS_DOMAIN_ID:-?} ROS=${ROS_DOMAIN_ID:-?}"

label() {
    docker container inspect -f "{{index .Config.Labels \"$2\"}}" "$1" 2>/dev/null || true
}

# 재생성 대상의 compose 인자를 정한다. 결과는 전역 CDIR / CARGS 에 둔다.
#   $1 기준 컨테이너 / $2 라벨이 없을 때 쓸 디렉토리
# ① 컨테이너의 compose 라벨 — 사용자가 `docker compose up` 한 그 파일·프로젝트 그대로
# ② 대체 디렉토리 안의 알려진 compose 파일
compose_target() {
    CDIR=""; CARGS=""
    wd=$(label "$1" com.docker.compose.project.working_dir)
    cfg=$(label "$1" com.docker.compose.project.config_files)
    proj=$(label "$1" com.docker.compose.project)
    if [ -n "$wd" ] && [ -d "$wd" ] && [ -n "$cfg" ]; then
        ok=1; args=""
        # config_files 는 쉼표 구분 절대경로 — 공백 없는 경로를 전제한다(compose 기본 배치)
        for f in $(printf '%s' "$cfg" | tr ',' ' '); do
            [ -f "$f" ] || { ok=0; break; }
            args="$args -f $f"
        done
        if [ "$ok" = "1" ]; then
            CDIR="$wd"; CARGS="$args${proj:+ -p $proj}"; return 0
        fi
        echo "⚠️  $1 의 compose 파일 일부가 없다($cfg) — 대체 경로를 찾는다" >&2
    fi
    dir="$2"
    [ -n "$dir" ] && [ -d "$dir" ] || return 1
    args=""
    # 보드가 쓰는 오버라이드를 그대로 쓴다 — 손으로 띄운 것과 재생성한 것이 달라지면 안 된다
    for f in docker-compose-integration.yaml docker-compose-agl-board.override.yaml \
             docker-compose-ros2-board.override.yaml docker-compose-domain-host.override.yaml \
             docker-compose-viss-tls.override.yaml docker-compose-nogpu.override.yaml; do
        [ -f "$dir/$f" ] && args="$args -f $dir/$f"
    done
    [ -n "$args" ] || return 1
    CDIR="$dir"; CARGS="$args"
}

# $1 기준 컨테이너 / $2 대체 디렉토리 / $3… 재생성할 서비스
compose_recreate() {
    ref="$1"; fallback="$2"; shift 2
    if ! compose_target "$ref" "$fallback"; then
        echo "❌ $ref 를 띄운 compose 파일을 찾지 못했다 — 재생성하지 않았다." >&2
        echo "   compose 디렉토리를 알려 주고 다시 실행: COMPOSE_DIR_151=<디렉토리> $0 (HMI 보드는 COMPOSE_DIR_81)" >&2
        return 2
    fi
    echo "▶ 재생성: $* ($CDIR)"
    # shellcheck disable=SC2086
    ( cd "$CDIR" && run docker compose $CARGS up -d --force-recreate "$@" ) || return 2
}

WANT_ROS="${ROS_DOMAIN_ID:-42}"
WANT_DDS="${DDS_DOMAIN_ID:-$WANT_ROS}"   # compose 와 같은 기본값 규칙

# 컨테이너가 파일과 같은 도메인으로 돌고 있으면 0. 컨테이너가 없거나 값이 없으면(옛 compose)
# 다르다고 본다 — 확실하지 않을 때는 종전대로 재생성한다.
domain_current() {
    env="$(docker container inspect -f '{{range .Config.Env}}{{println .}}{{end}}' "$1" 2>/dev/null)" || return 1
    printf '%s\n' "$env" | grep -qx "ROS_DOMAIN_ID=$WANT_ROS" &&
        printf '%s\n' "$env" | grep -qx "MMF_DDS_DOMAIN_ID=$WANT_DDS"   # 모든 플랫폼 컨테이너에 있다(DDS_DOMAIN_ID 는 옛 보드 compose 에 없다)
}

# 인자의 컨테이너 중 있는 것이 모두 같은 도메인이면 0 (= 재생성 불필요)
all_current() {
    [ "$FORCE" = "1" ] && return 1
    found=0
    for c in "$@"; do
        docker container inspect "$c" >/dev/null 2>&1 || continue
        found=1
        domain_current "$c" || return 1
    done
    [ "$found" = "1" ]
}

RC=0

# ── ① 컴퓨트 보드 (core + ext-ros2) ─────────────────────────────────────────
if docker container inspect oss-mmf-core >/dev/null 2>&1 \
   || docker container inspect oss-mmf-ext-ros2 >/dev/null 2>&1; then
    if all_current oss-mmf-core oss-mmf-ext-ros2; then
        echo "▷ core/ext-ros2 는 이미 도메인 DDS=$WANT_DDS ROS=$WANT_ROS — 재생성 생략"
    else
        ref=oss-mmf-ext-ros2
        docker container inspect "$ref" >/dev/null 2>&1 || ref=oss-mmf-core
        compose_recreate "$ref" "$COMPOSE_DIR_151" mmf-core mmf-ext-ros2 || RC=2
    fi
fi

# ── ② HMI 보드 (ext-agl) ────────────────────────────────────────────────────
if docker container inspect oss-mmf-ext-agl >/dev/null 2>&1; then
    if all_current oss-mmf-ext-agl; then
        echo "▷ ext-agl 은 이미 도메인 DDS=$WANT_DDS ROS=$WANT_ROS — 재생성 생략"
    else
        compose_recreate oss-mmf-ext-agl "$COMPOSE_DIR_81" mmf-ext-agl || RC=2
    fi
fi

# ── ③ 자식 컨테이너 ─────────────────────────────────────────────────────────
# Autoware 는 adsw_manager 가, rviz2 는 rviz2_panel 이 만든다. 인자의 정본이 각각
# adsw 서비스 목록과 패널 설정이므로 **여기서 docker run 하지 않는다** — 그러면
# 정본이 둘로 갈라진다. 대신 지워 두고, 재생성은 그 소유자에게 맡긴다.
if [ "$CHILDREN" = "1" ]; then
    for c in autoware-perception autoware-decision autoware-control rviz2; do
        if docker container inspect "$c" >/dev/null 2>&1; then
            echo "▶ 제거(소유자가 재생성): $c"
            run docker stop "$c" >/dev/null 2>&1 || true
            run docker rm "$c" >/dev/null 2>&1 || true
        fi
    done
    echo "ℹ️  Autoware 는 lfc_monitor 에서 Start, rviz2 는 패널에서 Start 하면"
    echo "   방금 재생성된 플랫폼 컨테이너의 도메인(${ROS_DOMAIN_ID:-?})을 물려받는다."
fi

if [ "$RC" != "0" ]; then
    echo "oss-domain-apply: 일부 재생성이 실패했다" >&2
    exit "$RC"
fi

echo "✅ oss-domain-apply 완료 — 이 호스트의 플랫폼 컨테이너가 도메인 ${ROS_DOMAIN_ID:-?} 로 돈다"
