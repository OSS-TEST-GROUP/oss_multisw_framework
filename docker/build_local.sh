#!/bin/bash
# Local x86_64 runtime image builder.
#
# Builds the runtime-mmf-{core,ext-ros2} stages of docker/Dockerfile.rel
# from the host's output/x86_64/${BUILD_TYPE} tree (produced earlier by
# ./build.sh) and tags the result :local for use with the
# docker/compose/docker-compose-integration.yaml profile.
#
# Sibling of build_multiarch.sh, which targets multi-arch + push to the
# company registry. This one is single-arch (linux/amd64), --load (no
# push), and pinned to the kernel-arch stage suffix the SUT uses
# (`x86_64`, not Docker's `amd64`).
#
# Usage (from anywhere):
#   ./docker/build_local.sh
#   BUILD_TYPE=Release ./docker/build_local.sh
#   ./docker/build_local.sh --core-only
#   ./docker/build_local.sh --ext-ros2-only
#   ./docker/build_local.sh --ext-agl-only
#   ./docker/build_local.sh --sils-vecu-only
#   ./docker/build_local.sh --all

set -e

cd "$(dirname "$0")/.."   # → SUT root

BUILD_TYPE="${BUILD_TYPE:-Debug}"
PLATFORM="linux/amd64"
# Dockerfile.rel uses ${TARGETARCH} as a stage suffix
# (`runtime-mmf-core-${TARGETARCH}`) but its stages are named with kernel
# arch (`x86_64`/`aarch64`), not Docker's auto-fill (`amd64`/`arm64`).
# Override explicitly so the local stage resolves.
TARGETARCH="x86_64"

BUILD_CORE=1
BUILD_EXT_ROS2=1
BUILD_EXT_AGL=0
BUILD_SILS_VECU=0
ONLY_SELECTED=0

usage() {
  cat >&2 <<'USAGE'
Usage: docker/build_local.sh [options]

Build the SUT's runtime docker images for local x86_64 verification.
Tags (overridable via MMF_*_IMAGE env):
  oss-mmf-core:local, oss-mmf-ext-ros2:local, oss-mmf-ext-agl:local, oss-mmf-sils-vecu:local

Options:
  --core-only         Build oss-mmf-core:local (combinable with other --*-only flags)
  --ext-ros2-only     Build oss-mmf-ext-ros2:local
  --ext-agl-only      Build oss-mmf-ext-agl:local
  --sils-vecu-only    Build oss-mmf-sils-vecu:local (단일 vehicle_interface vECU 이미지)
  --all               Build all 4 targets (core, ext-ros2, ext-agl, sils-vecu)
  -h, --help          Show this message

Environment:
  BUILD_TYPE        Debug | Release (default: Debug)
  MMF_CORE_IMAGE / MMF_EXT_ROS2_IMAGE / MMF_EXT_AGL_IMAGE / MMF_SILS_VECU_IMAGE

Pre-requisite:
  ./build.sh must have populated output/x86_64/${BUILD_TYPE}/{core,extension/ros2,extension/agl}/{bin,lib}
  sils-vecu 이미지는 ./build.sh --build-sils 로 vehicle_interface 바이너리가
  output/x86_64/${BUILD_TYPE}/core/bin/vehicle_interface 에 빌드되어 있어야 한다.
USAGE
}

select_only_reset() {
  if [ "$ONLY_SELECTED" -eq 0 ]; then
    BUILD_CORE=0
    BUILD_EXT_ROS2=0
    BUILD_EXT_AGL=0
    BUILD_SILS_VECU=0
    ONLY_SELECTED=1
  fi
}

while [ $# -gt 0 ]; do
  case "$1" in
    --core-only)      select_only_reset; BUILD_CORE=1; shift;;
    --ext-ros2-only)  select_only_reset; BUILD_EXT_ROS2=1; shift;;
    --ext-agl-only)   select_only_reset; BUILD_EXT_AGL=1; shift;;
    --sils-vecu-only) select_only_reset; BUILD_SILS_VECU=1; shift;;
    --all)            ONLY_SELECTED=1; BUILD_CORE=1; BUILD_EXT_ROS2=1; BUILD_EXT_AGL=1; BUILD_SILS_VECU=1; shift;;
    -h|--help)        usage; exit 0;;
    *) echo "ERR: unknown option: $1" >&2; usage; exit 2;;
  esac
done

case "$BUILD_TYPE" in
  Debug|Release) ;;
  *) echo "ERR: BUILD_TYPE must be Debug or Release (got '$BUILD_TYPE')" >&2; exit 2;;
esac

if [ "$BUILD_CORE" -eq 1 ] && [ ! -d "output/x86_64/${BUILD_TYPE}/core/bin" ]; then
  echo "ERR: output/x86_64/${BUILD_TYPE}/core/bin missing — run ./build.sh first" >&2
  exit 1
fi

if [ "$BUILD_EXT_ROS2" -eq 1 ] && [ ! -d "output/x86_64/${BUILD_TYPE}/extension/ros2/bin" ]; then
  echo "ERR: output/x86_64/${BUILD_TYPE}/extension/ros2/bin missing — run ./build.sh --set-extension-platform=ROS2 first" >&2
  exit 1
fi

if [ "$BUILD_EXT_AGL" -eq 1 ] && [ ! -d "output/x86_64/${BUILD_TYPE}/extension/agl/bin" ]; then
  echo "ERR: output/x86_64/${BUILD_TYPE}/extension/agl/bin missing — run ./build.sh --set-extension-platform=AGL first" >&2
  exit 1
fi

if [ "$BUILD_SILS_VECU" -eq 1 ] && [ ! -x "output/x86_64/${BUILD_TYPE}/core/bin/vehicle_interface" ]; then
  echo "ERR: output/x86_64/${BUILD_TYPE}/core/bin/vehicle_interface missing — run ./build.sh --build-sils first" >&2
  exit 1
fi

build_target() {
  local tgt="$1"
  local tag=""
  case "$tgt" in
    core)      tag="${MMF_CORE_IMAGE:-oss-mmf-core:local}" ;;
    ext-ros2)  tag="${MMF_EXT_ROS2_IMAGE:-oss-mmf-ext-ros2:local}" ;;
    ext-agl)   tag="${MMF_EXT_AGL_IMAGE:-oss-mmf-ext-agl:local}" ;;
    sils-vecu) tag="${MMF_SILS_VECU_IMAGE:-oss-mmf-sils-vecu:local}" ;;
    *)         tag="oss-mmf-${tgt}:local" ;;
  esac
  echo ""
  echo "── building runtime-mmf-${tgt} → ${tag} (BUILD_TYPE=${BUILD_TYPE}) ──"
  docker buildx build \
    --platform="${PLATFORM}" \
    --build-arg "BUILD_TYPE=${BUILD_TYPE}" \
    --build-arg "TARGETARCH=${TARGETARCH}" \
    -f docker/Dockerfile.rel \
    --target "runtime-mmf-${tgt}" \
    --load \
    -t "${tag}" \
    .
}

[ "$BUILD_CORE" -eq 1 ]      && build_target core
[ "$BUILD_EXT_ROS2" -eq 1 ]  && build_target ext-ros2
[ "$BUILD_EXT_AGL" -eq 1 ]   && build_target ext-agl
[ "$BUILD_SILS_VECU" -eq 1 ] && build_target sils-vecu

echo ""
echo "✓ Done. Local images:"
docker image ls --format "{{.Repository}}:{{.Tag}}\t{{.Size}}\t{{.CreatedSince}}" \
  | grep "^oss-mmf-.*:local" \
  | sed 's/^/  /' \
  || echo "  (none)"

echo ""
echo "Next:"
echo "  docker compose -f docker/compose/docker-compose-integration.yaml up -d"
