"""rosbridge_websocket 의 ROS spin 스레드가 예외로 죽으면 프로세스를 끝낸다.

rosbridge 2.0.8 은 클라이언트가 끊길 때 구독을 파괴하는 동안 executor 가 그 핸들을 기다리면
spin 스레드가 ``rclpy InvalidHandle: cannot use Destroyable because destruction was requested``
로 죽는다. 프로세스와 웹소켓은 살아 있어 연결은 받지만 그 뒤로 ROS 메시지를 한 건도 주고받지
못한다(151 실측 2026-10-28: 런처 재시작 직후 lfc 목록이 비고 Start/Stop 이 전달되지 않음).
죽은 채 떠 있는 것보다 바로 끝나는 편이 낫다 — ros2_entrypoint.sh 가 다시 띄운다.

ros2_entrypoint.sh 가 rosbridge launch 에만 PYTHONPATH 앞에 이 디렉토리를 붙인다. 이름이
sitecustomize 라 시스템 것(/usr/lib/python3.X/sitecustomize.py, Ubuntu apport 훅)을 가리므로
그것을 이어서 불러온다. 그 launch 아래 다른 파이썬 프로세스(ros2 launch 자체)는 건드리지 않는다.
"""
import importlib.util
import os
import sys
import sysconfig
import threading


def _load_system_sitecustomize() -> None:
    """가려진 시스템 sitecustomize 를 불러온다. 없거나 실패해도 rosbridge 기동은 막지 않는다."""
    path = os.path.join(sysconfig.get_paths()["stdlib"], "sitecustomize.py")
    if not os.path.isfile(path):
        return
    try:
        spec = importlib.util.spec_from_file_location("_system_sitecustomize", path)
        spec.loader.exec_module(importlib.util.module_from_spec(spec))
    except Exception as exc:  # 시스템 훅 실패가 rosbridge 를 막으면 안 된다
        print(f"[rosbridge_guard] system sitecustomize 로드 실패: {exc}", file=sys.stderr)


def _exit_on_thread_death(args: threading.ExceptHookArgs) -> None:
    """스레드 예외를 평소처럼 찍은 뒤 프로세스를 즉시 끝낸다(재기동은 엔트리포인트 몫)."""
    sys.__excepthook__(args.exc_type, args.exc_value, args.exc_traceback)
    print(f"[rosbridge_guard] 스레드 {args.thread.name if args.thread else '?'} 가 죽었다 — "
          "rosbridge 를 끝내고 재기동에 맡긴다", file=sys.stderr, flush=True)
    os._exit(70)


_load_system_sitecustomize()
if os.path.basename(sys.argv[0] if sys.argv else "") == "rosbridge_websocket":
    threading.excepthook = _exit_on_thread_death
