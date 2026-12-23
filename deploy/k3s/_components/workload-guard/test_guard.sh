#!/bin/bash
# test_guard.sh — guard.sh 의 모드 판정 테스트. docker·k3s 없이 임시 디렉토리에서 돈다.
# 사용법: deploy/k3s/_components/workload-guard/test_guard.sh
set -u
GUARD="$(cd "$(dirname "$0")" && pwd)/guard.sh"
FAIL=0

start() {
  # guard.sh 로 sleep 을 감싸 띄운다. $1 = 처음 모드(비면 파일을 만들지 않는다)
  D="$(mktemp -d)"
  [ -n "$1" ] && echo "$1" > "$D/app.mode"
  OSS_WORKLOAD=app OSS_WORKLOAD_DIR="$D" OSS_WORKLOAD_POLL_SEC=0.1 bash "$GUARD" sleep 300 > "$D/log" 2>&1 &
  PID=$!
}
running() { pgrep -P "$PID" -f '^sleep 300$' >/dev/null; }
expect() {
  # $1 = 기대(run|wait)  $2 = 설명. 상태가 될 때까지 최대 5 초, 된 뒤 0.5 초 유지되는지 본다
  local got=""
  for _ in $(seq 50); do
    if running; then got=run; else got=wait; fi
    [ "$got" = "$1" ] && break
    sleep 0.1
  done
  sleep 0.5
  if running; then got=run; else got=wait; fi
  if [ "$got" = "$1" ] && kill -0 "$PID" 2>/dev/null; then echo "ok   $2"
  else echo "FAIL $2 (기대 $1, 실제 $got)"; sed 's/^/     /' "$D/log"; FAIL=1; fi
}
finish() { kill -TERM "$PID" 2>/dev/null; wait "$PID" 2>/dev/null; rm -r "$D"; }

start "";      sleep 0.5; expect wait "파일 없음 → 기다린다"
echo k3s > "$D/app.mode";    expect run  "파일 없음 → k3s 가 적히면 실행"
: > "$D/app.mode";           expect run  "실행 중 파일이 비어도 계속 실행"
rm "$D/app.mode";            expect run  "실행 중 파일이 없어져도 계속 실행"
echo docker > "$D/app.mode"; expect wait "실행 중 docker 로 바뀌면 내린다"
echo k3s > "$D/app.mode";    expect run  "다시 k3s → 실행"
touch "$D/app.hold";         expect wait "hold → 내린다"
rm "$D/app.hold";            expect run  "hold 해제 → 실행"
finish
start docker;  sleep 0.5; expect wait "docker → 기다린다"; finish
start k3s;     expect run  "k3s → 실행"; finish
start bogus;   sleep 0.5; expect wait "알 수 없는 값 → 기다린다"; finish
exit "$FAIL"
