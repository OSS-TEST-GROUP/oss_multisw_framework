#!/bin/bash
# autoware-perception 실행 스크립트 — k3s Pod 와 docker 대체가 **같은 이 파일**을 실행한다.
# Pod: guard.sh 가 규약(잠금)을 지킨 뒤 exec 한다. 그때 이 파일을 /var/lib/oss-workload/<이름>.start.sh
# 로 남기고, 보드의 adsw_manager 가 k3s 를 못 쓸 때 그 사본을 docker 로 실행한다(마지막 OTA 버전).
# 맵 선택·기동 거부 규칙은 deployment.yaml 의 args 주석 참조.
MAP="${AUTOWARE_MAP_SET_OVERRIDE:-$AUTOWARE_MAP_SET}"
SRC=default; [ -n "${AUTOWARE_MAP_SET_OVERRIDE:-}" ] && SRC=override
if [ ! -f "/autoware_map/$MAP/lanelet2_map.osm" ]; then
  echo "[autoware-map] FATAL: /autoware_map/$MAP/lanelet2_map.osm 없음 ($SRC='$MAP', default='$AUTOWARE_MAP_SET')" >&2
  exit 1
fi
echo "[autoware-map] map_set=$MAP source=$SRC"
exec ros2 launch obigo_launch sample_adsw_perception_run.launch.xml \
  map_path:=/autoware_map/$MAP \
  data_path:=/autoware_map/autoware_data \
  vehicle_model:=sample_vehicle \
  sensor_model:=sample_sensor_kit \
  rviz:=false
