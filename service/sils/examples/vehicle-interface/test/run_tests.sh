#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OSS_DIR="$(cd "${SCRIPT_DIR}/../../../../.." && pwd)"
BUILD_TYPE="${BUILD_TYPE:-Release}"
if [ ! -d "${OSS_DIR}/output/x86_64/${BUILD_TYPE}/core/lib" ] && [ -d "${OSS_DIR}/output/x86_64/Debug/core/lib" ]; then
    BUILD_TYPE="Debug"
fi
GEN_IDL_DIR="${OSS_DIR}/output/x86_64/${BUILD_TYPE}/core/generated/idl"
LIB_DIR="${OSS_DIR}/output/x86_64/${BUILD_TYPE}/core/lib"
export LD_LIBRARY_PATH="${OSS_DIR}/output/x86_64/lib:${LIB_DIR}:/usr/local/lib:${LD_LIBRARY_PATH:-}"

CXX="${CXX:-g++}"
CXXFLAGS="-std=c++20 -O2 -Wall -Wextra"

INCLUDES=(
    "-I${SCRIPT_DIR}/../src"
    "-I${OSS_DIR}/service/sils/vecu/src"
    "-I${GEN_IDL_DIR}"
    "-I${GEN_IDL_DIR}/ros2"
    "-I${GEN_IDL_DIR}/sils"
)

LIBS=(
    "-L${LIB_DIR}"
    "-L${OSS_DIR}/output/x86_64/lib"
    "-lsils_ros2_idl"
    "-lsils_tick_idl"
    "-lsils_vehicle_idl"
    "-lfastdds"
    "-lfastcdr"
    "-Wl,--allow-multiple-definition"
)

TMP_BIN_DIR="$(mktemp -d)"
trap 'rm -rf "${TMP_BIN_DIR}"' EXIT

echo "=== [1/3] Building & Running test_vehicle_interface_core ==="
${CXX} ${CXXFLAGS} "${INCLUDES[@]}" \
    "${SCRIPT_DIR}/test_vehicle_interface_core.cpp" \
    "${LIBS[@]}" \
    -o "${TMP_BIN_DIR}/test_vehicle_interface_core"
"${TMP_BIN_DIR}/test_vehicle_interface_core"

echo ""
echo "=== [2/3] Building & Running test_plant_backends_mapping ==="
${CXX} ${CXXFLAGS} "${INCLUDES[@]}" \
    "${SCRIPT_DIR}/test_plant_backends_mapping.cpp" \
    "${LIBS[@]}" \
    -o "${TMP_BIN_DIR}/test_plant_backends_mapping"
"${TMP_BIN_DIR}/test_plant_backends_mapping"

echo ""
echo "=== [3/3] Building & Running test_fastdds_integration ==="
${CXX} ${CXXFLAGS} "${INCLUDES[@]}" \
    "${SCRIPT_DIR}/test_fastdds_integration.cpp" \
    "${LIBS[@]}" \
    -o "${TMP_BIN_DIR}/test_fastdds_integration"
"${TMP_BIN_DIR}/test_fastdds_integration"

echo ""
echo "=========================================="
echo "ALL TESTS (UNIT + INTEGRATION) PASSED!"
echo "=========================================="
