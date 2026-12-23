#!/bin/bash
# Container entrypoint for runtime-mmf-sils-vecu (Single vehicle_interface vECU).
#
# Runs /oss/bin/vehicle_interface as PID 1 via `exec` so `docker stop` delivers
# SIGTERM directly for clean FastDDS participant/publisher/subscriber teardown.
#
# Key environment variables consumed by vehicle_interface:
#   - SILS_BACKEND         : inprocess | morai | carla | canonical (default: inprocess)
#   - SILS_DOMAIN_ID       : DDS domain ID (fallback: DDS_DOMAIN_ID -> ROS_DOMAIN_ID -> 0)
#   - SILS_CLOCK_MODE      : wall | lockstep
#   - SILS_PERIOD_MS       : loop period in ms (default: 500; e.g. 20 for 50Hz)

set -u

export LD_LIBRARY_PATH="${LD_LIBRARY_PATH:-/oss/lib}"

TARGET_BIN="${VECU_BIN:-/oss/bin/vehicle_interface}"

if [ ! -x "${TARGET_BIN}" ]; then
    echo "[sils_vecu_entrypoint] FATAL: executable vECU binary not found: ${TARGET_BIN}" >&2
    exit 1
fi

echo "[sils_vecu_entrypoint] Starting ${TARGET_BIN} (SILS_BACKEND=${SILS_BACKEND:-inprocess})..."
exec "${TARGET_BIN}" "$@"
