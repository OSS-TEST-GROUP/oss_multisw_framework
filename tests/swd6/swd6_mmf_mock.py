#!/usr/bin/env python3
"""Standalone CLI helper for manual SWD.6 black-box MMF & OnlineSiLS reproduction.

Self-contained stdlib-only helper providing:
  - argocd      : Built-in Mock ArgoCD REST server (default 127.0.0.1:8080)
  - fault-proxy : Built-in HTTP Fault Proxy server (default 127.0.0.1:8081)
  - mmf-prep    : Generate Pass 2a/2b/4 config & isolated workload manifests
  - sils-prep   : Generate black-box OnlineSiLS fixtures (inputs/) from repo assets
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import signal
import sys
import threading
import time
import zipfile
from datetime import datetime, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse

VALID_PROXY_MODES = ("ok", "reject_401", "err_500", "delay_5s")


class ArgoMockState:
    def __init__(self, log_path: Path, is_fault_proxy: bool = False):
        self.lock = threading.Lock()
        self.log_path = log_path
        self.is_fault_proxy = is_fault_proxy
        self.mode = "ok"  # ok | reject_401 | err_500 | delay_5s
        self.token = "mock_token_swd6"
        self.sync_calls: dict[str, int] = {}
        self.poll_counts: dict[str, int] = {}
        self.requests: list[dict] = []
        self.apps = {
            "sample-app": self._make_app("sample-app", "Synced", "Healthy", "Succeeded", "successfully synced"),
            "test-app": self._make_app("test-app", "OutOfSync", "Progressing", "Running", "sync in progress"),
            "hmi-launcher": self._make_app("hmi-launcher", "Synced", "Healthy", "Succeeded", "successfully synced"),
        }
        self._fp = log_path.open("w", encoding="utf-8")

    @staticmethod
    def _make_app(name: str, sync_st: str, health_st: str, op_phase: str, op_msg: str) -> dict:
        return {
            "metadata": {"name": name, "namespace": "argocd", "uid": f"uid-{name}"},
            "spec": {
                "source": {"repoURL": f"https://example.local/{name}", "path": "manifests", "targetRevision": "HEAD"},
                "destination": {"server": "https://kubernetes.default.svc", "namespace": "default"},
                "project": "default",
                "syncPolicy": None,
            },
            "status": {
                "sync": {"status": sync_st},
                "health": {"status": health_st},
                "operationState": {"phase": op_phase, "message": op_msg},
            },
        }

    def set_mode(self, mode: str) -> None:
        with self.lock:
            self.mode = mode
            self._log_line(f"[CONTROL] mode -> {mode}")

    def reset_stats(self) -> None:
        with self.lock:
            self.sync_calls.clear()
            self.poll_counts.clear()
            self.requests.clear()

    def _log_line(self, msg: str) -> None:
        ts = datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M:%S.%f")[:-3]
        self._fp.write(f"{ts} {msg}\n")
        self._fp.flush()

    def close(self) -> None:
        try:
            self._fp.close()
        except OSError:
            pass


def _make_handler(state: ArgoMockState):
    class Handler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, format: str, *args) -> None:  # noqa: A002
            return

        def _send_json(self, code: int, payload: dict, status_text: str = "OK") -> None:
            raw = json.dumps(payload).encode("utf-8")
            try:
                self.send_response(code, status_text)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(raw)))
                self.end_headers()
                self.wfile.write(raw)
            except (BrokenPipeError, ConnectionResetError):
                pass

        def _read_body(self) -> bytes:
            n = int(self.headers.get("Content-Length", "0") or "0")
            return self.rfile.read(n) if n > 0 else b""

        def _record(self, method: str, path: str, code: int, note: str) -> None:
            with state.lock:
                state.requests.append({"method": method, "path": path, "status": code, "mode": state.mode})
                state._log_line(f'"{method} {path} HTTP/1.1" {code} {note} [mode={state.mode}]')

        def _handle(self, method: str) -> None:
            _ = self._read_body()
            path = self.path.split("?", 1)[0]
            with state.lock:
                cur_mode = state.mode

            if state.is_fault_proxy:
                if cur_mode == "delay_5s" and path != "/health":
                    time.sleep(5.0)
                    self._record(method, path, 504, "Gateway Timeout (5s fault)")
                    self._send_json(504, {"error": "Gateway Timeout"}, "Gateway Timeout")
                    return
                if cur_mode == "reject_401" and path != "/health":
                    self._record(method, path, 401, "Unauthorized")
                    self._send_json(401, {"error": "Unauthorized"}, "Unauthorized")
                    return
                if cur_mode == "err_500" and path not in ("/health", "/api/v1/session"):
                    self._record(method, path, 500, "Internal Server Error")
                    self._send_json(500, {"error": "Internal Server Error"}, "Internal Server Error")
                    return

            if method == "POST" and path == "/api/v1/session":
                self._record(method, path, 200, "OK")
                now = int(time.time())
                self._send_json(200, {"token": state.token, "username": "admin", "iat": now, "exp": now + 86400})
                return

            if method == "GET" and path == "/health":
                self._send_json(200, {"status": "healthy", "applications": len(state.apps)})
                return

            if method == "GET" and path == "/api/v1/applications":
                with state.lock:
                    items = list(state.apps.values())
                self._record(method, path, 200, "OK")
                self._send_json(200, {"metadata": {"resourceVersion": "1"}, "items": items})
                return

            m_sync = re.fullmatch(r"/api/v1/applications/([^/]+)/sync", path)
            if method == "POST" and m_sync:
                app = m_sync.group(1)
                with state.lock:
                    state.sync_calls[app] = state.sync_calls.get(app, 0) + 1
                    state.poll_counts[app] = 0
                    if app not in state.apps:
                        state.apps[app] = state._make_app(app, "OutOfSync", "Progressing", "Running", "sync started")
                    else:
                        st = state.apps[app]["status"]
                        st["operationState"]["phase"] = "Running"
                        st["operationState"]["message"] = "sync operation initiated"
                        st["sync"]["status"] = "OutOfSync"
                self._record(method, path, 200, "OK")
                self._send_json(
                    200,
                    {"status": "success", "message": "Sync operation started", "application": app, "timestamp": time.time()},
                )
                return

            m_app = re.fullmatch(r"/api/v1/applications/([^/]+)", path)
            if m_app:
                app = m_app.group(1)
                if method == "GET":
                    with state.lock:
                        if app not in state.apps:
                            self._record(method, path, 404, "Not Found")
                            self._send_json(404, {"error": "Application not found"}, "Not Found")
                            return
                        p = state.poll_counts.get(app, 0) + 1
                        state.poll_counts[app] = p
                        if app != "test-app" and p >= 3:
                            st = state.apps[app]["status"]
                            st["operationState"]["phase"] = "Succeeded"
                            st["operationState"]["message"] = "successfully synced"
                            st["sync"]["status"] = "Synced"
                            st["health"]["status"] = "Healthy"
                        snap = json.loads(json.dumps(state.apps[app]))
                    self._record(method, path, 200, "OK")
                    self._send_json(200, snap)
                    return
                if method == "PATCH":
                    with state.lock:
                        snap = json.loads(json.dumps(state.apps.get(app, state._make_app(app, "Synced", "Healthy", "Succeeded", "ok"))))
                    self._record(method, path, 200, "OK")
                    self._send_json(200, snap)
                    return

            self._record(method, path, 404, "Not Found")
            self._send_json(404, {"error": "Not Found"}, "Not Found")

        def do_GET(self) -> None:
            self._handle("GET")

        def do_POST(self) -> None:
            self._handle("POST")

        def do_PATCH(self) -> None:
            self._handle("PATCH")

    return Handler


def _build_manual_argo_handler(state: ArgoMockState):
    """Extend base Argo handler with local manual inspection/control endpoints."""
    base_cls = _make_handler(state)

    class ManualArgoHandler(base_cls):  # type: ignore[valid-type, misc]
        def _send_control_json(self, code: int, payload: dict, status_text: str = "OK") -> None:
            self._send_json(code, payload, status_text=status_text)

        def _maybe_handle_control(self, method: str) -> bool:
            parsed = urlparse(self.path)
            path = parsed.path
            if path == "/__swd6_stats":
                _ = self._read_body()
                if method != "GET":
                    self._send_control_json(405, {"error": "Method Not Allowed"}, "Method Not Allowed")
                    return True
                with state.lock:
                    payload = {
                        "mode": state.mode,
                        "sync_calls": dict(state.sync_calls),
                        "request_count": len(state.requests),
                        "apps": list(state.apps.keys()),
                    }
                self._send_control_json(200, payload)
                return True

            if path == "/__swd6_reset":
                _ = self._read_body()
                if method not in ("GET", "POST"):
                    self._send_control_json(405, {"error": "Method Not Allowed"}, "Method Not Allowed")
                    return True
                state.reset_stats()
                self._send_control_json(200, {"reset": True})
                return True

            if path == "/__swd6_mode":
                _ = self._read_body()
                if method not in ("GET", "POST"):
                    self._send_control_json(405, {"error": "Method Not Allowed"}, "Method Not Allowed")
                    return True
                vals = parse_qs(parsed.query).get("set", [])
                new_mode = vals[0] if vals else ""
                if new_mode not in VALID_PROXY_MODES:
                    self._send_control_json(
                        400,
                        {"error": f"Invalid mode '{new_mode}'; expected one of {VALID_PROXY_MODES}"},
                        "Bad Request",
                    )
                    return True
                state.set_mode(new_mode)
                self._send_control_json(200, {"mode": new_mode})
                return True

            return False

        def do_GET(self) -> None:
            if not self._maybe_handle_control("GET"):
                super().do_GET()

        def do_POST(self) -> None:
            if not self._maybe_handle_control("POST"):
                super().do_POST()

    return ManualArgoHandler


def _serve_until_signal(srv: ThreadingHTTPServer, on_ready_msg: str, on_close=None) -> int:
    stop_evt = threading.Event()

    def _on_sig(_signum, _frame) -> None:
        stop_evt.set()

    signal.signal(signal.SIGINT, _on_sig)
    signal.signal(signal.SIGTERM, _on_sig)

    th = threading.Thread(target=srv.serve_forever, daemon=True)
    th.start()
    print(on_ready_msg, flush=True)
    try:
        while not stop_evt.wait(0.25):
            pass
    finally:
        srv.shutdown()
        srv.server_close()
        if on_close is not None:
            on_close()
    return 0


def _cmd_argo(host: str, port: int, log_path: Path, is_fault_proxy: bool, init_mode: str = "ok") -> int:
    log_path.parent.mkdir(parents=True, exist_ok=True)
    state = ArgoMockState(log_path, is_fault_proxy=is_fault_proxy)
    state.set_mode(init_mode)
    ThreadingHTTPServer.allow_reuse_address = True
    srv = ThreadingHTTPServer((host, port), _build_manual_argo_handler(state))
    srv.daemon_threads = True
    label = "HTTP Fault Proxy" if is_fault_proxy else "Mock ArgoCD"
    msg = (
        f"[SWD6-MOCK] {label} listening on http://{host}:{port} "
        f"(mode={init_mode}, log={log_path}, control=/__swd6_stats|/__swd6_reset|/__swd6_mode)"
    )
    return _serve_until_signal(srv, msg, on_close=state.close)


def _cmd_mmf_prep(out_dir: Path, core_img: str, ext_ros2_img: str) -> int:
    out_dir.mkdir(parents=True, exist_ok=True)

    otam_viss_on = out_dir / "otam_config_viss_on.json"
    otam_viss_on.write_text(json.dumps({
        "server": {
            "url": "http://127.0.0.1:8081", "username": "admin", "password": "password",
            "token": "", "tls_verify": False, "connect_timeout_sec": 3, "request_timeout_sec": 5,
        },
        "vehicle_info_enabled": True, "lifecycle_enabled": True,
        "battery_threshold_percent": 20.0, "lifecycle_timeout_sec": 5, "viss_timeout_sec": 3,
    }, indent=2) + "\n", encoding="utf-8")

    otam_fault = out_dir / "otam_config_fault.json"
    otam_fault.write_text(json.dumps({
        "server": {
            "url": "http://127.0.0.1:8081", "username": "admin", "password": "password",
            "token": "", "tls_verify": False, "connect_timeout_sec": 2, "request_timeout_sec": 3,
        },
        "vehicle_info_enabled": False, "lifecycle_enabled": True,
        "battery_threshold_percent": 20.0, "lifecycle_timeout_sec": 5, "viss_timeout_sec": 3,
    }, indent=2) + "\n", encoding="utf-8")

    saved_yaml = out_dir / "saved-service-list-dockersock.yaml"
    saved_yaml.write_text("\n".join([
        "version: 0.1",
        "specs:",
        "  - containers:",
        "      - name: swd6_mmf_core",
        f'        image: "{core_img}"',
        '        container-type: "docker"',
        "        observe_only: true",
        "      - name: swd6_mmf_ext_ros2",
        f'        image: "{ext_ros2_img}"',
        '        container-type: "docker"',
        "        observe_only: true",
        "      - name: swd6_workload_ros2",
        f'        image: "{core_img}"',
        '        container-type: "docker"',
        "        observe_only: false",
        "        extra_args:",
        '          - "--network"',
        '          - "host"',
        '          - "--entrypoint"',
        '          - "/bin/sleep"',
        "        command_args:",
        '          - "300"',
        "        services:",
        '          - package: ""',
        '            name: "swd6_workload_ros2"',
        '            launchfile: ""',
        '            type: "NORMAL"',
        '            recovery: "MANUAL"',
        '            enabled: "true"',
        '            max: "0"',
        '            exec_type: "container"',
        "",
    ]), encoding="utf-8")

    agl_yaml = out_dir / "agl-service-list-dockersock.yaml"
    agl_yaml.write_text("\n".join([
        "services:",
        "  - name: swd6_workload_agl",
        "    service_type: NORMAL",
        "    recovery_policy: MANUAL",
        "    is_enabled: true",
        "    mw_type: AGL",
        "    init_state: RUNNING",
        f"    image: {core_img}",
        "    observe_only: false",
        "    extra_args:",
        '      - "--network"',
        '      - "host"',
        '      - "--entrypoint"',
        '      - "/bin/sleep"',
        "    command_args:",
        '      - "300"',
        "",
    ]), encoding="utf-8")

    noop_sh = out_dir / "noop_installer.sh"
    noop_sh.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
    os.chmod(noop_sh, 0o644)

    domain_cfg = out_dir / "domain_cfg"
    domain_cfg.mkdir(parents=True, exist_ok=True)
    domain_env = domain_cfg / "domain.env"
    domain_env.write_text("DDS_DOMAIN_ID=77\nROS_DOMAIN_ID=77\nOSS_WORKLOAD_MODE=docker\n", encoding="utf-8")

    uds_dir = out_dir / "viss_uds"
    uds_dir.mkdir(parents=True, exist_ok=True)
    os.chmod(uds_dir, 0o777)

    created = [otam_viss_on, otam_fault, saved_yaml, agl_yaml, noop_sh, domain_env, uds_dir]
    print(f"[SWD6-MOCK] Prepared manual MMF configs in {out_dir}:")
    for p in created:
        print(f"  - {p}")
    return 0


def _cmd_sils_prep(repo_root: Path, out_dir: Path) -> int:
    repo_root = repo_root.resolve()
    required_sources = [
        repo_root / "config/sils/contracts/mmf-endpoints.yaml",
        repo_root / "config/sils/contracts/fleet-example.yaml",
        repo_root / "config/sils/qos/qos-profiles.yaml",
        repo_root / "config/sils/topologies/viss_probe_smoke.yaml",
        repo_root / "tools/sils/topology_compiler/testdata/topology_replica_violation.yaml",
        repo_root / "idl/dds/vehicle_info_mgr/VissRequest.idl",
    ]
    missing = [str(p) for p in required_sources if not p.is_file()]
    if missing:
        print("ERR: Missing required repo asset(s):\n  " + "\n  ".join(missing), file=sys.stderr)
        return 2

    out_dir.mkdir(parents=True, exist_ok=True)

    md_valid = """<?xml version="1.0" encoding="UTF-8"?>
<fmiModelDescription fmiVersion="3.0" modelName="Swd6VehiclePlant" instantiationToken="{swd6-test}">
  <CoSimulation modelIdentifier="Swd6VehiclePlant"/>
  <UnitDefinitions>
    <Unit name="m/s"/>
    <Unit name="m/s2"/>
  </UnitDefinitions>
  <ModelVariables>
    <Float64 name="accel_cmd" valueReference="7" causality="input" unit="m/s2"/>
    <Float64 name="ego_vx" valueReference="8" causality="output" unit="m/s"/>
  </ModelVariables>
</fmiModelDescription>
"""
    valid_fmu = out_dir / "swd6_valid.fmu"
    with zipfile.ZipFile(valid_fmu, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        zf.writestr("modelDescription.xml", md_valid)
        zf.writestr("binaries/x86_64-linux/Swd6VehiclePlant.so", b"\x7fELF_SWD6_PLACEHOLDER")
    valid_sha = hashlib.sha256(valid_fmu.read_bytes()).hexdigest()

    tampered_fmu = out_dir / "swd6_tampered.fmu"
    raw = bytearray(valid_fmu.read_bytes())
    raw[-1] ^= 0xFF
    tampered_fmu.write_bytes(bytes(raw))

    allowlist_yaml = out_dir / "fmu_allowlist.yaml"
    allowlist_yaml.write_text(
        f"""fmus:
  - id: swd6-vehicle-plant
    sha256: "{valid_sha}"
    fmi_version: "3.0"
    model_identifier: "Swd6VehiclePlant"
    supplier: "SWD.6 Black-Box Test Harness"
    platforms: [x86_64-linux]
  - id: other-entry
    sha256: "{"0"*64}"
    fmi_version: "3.0"
    model_identifier: "Other"
""",
        encoding="utf-8",
    )

    md_invalid_type = out_dir / "modelDescription_bad_type.xml"
    md_invalid_type.write_text(
        """<?xml version="1.0" encoding="UTF-8"?>
<fmiModelDescription fmiVersion="3.0" modelName="BadPlant">
  <CoSimulation modelIdentifier="BadPlant"/>
  <ModelVariables>
    <Int32 name="gear_cmd" valueReference="1" causality="input"/>
    <Float64 name="ego_vx" valueReference="2" causality="output" unit="m/s"/>
  </ModelVariables>
</fmiModelDescription>
""",
        encoding="utf-8",
    )

    bad_catalog = out_dir / "bad_catalog.yaml"
    bad_catalog.write_text(
        """contracts:
  - id: dup-topic
    semantic_version: "badver"
    transport: dds
    domain_env: UNKNOWN_DOMAIN_ENV
    idl: idl/does/not/exist.idl
    topic: /VIN/Dup
    qos_profile: nonexistent-qos
    ownership: single
    roles: { sut: subscribe, vecu: publish }
""",
        encoding="utf-8",
    )

    bb_repo = out_dir / "sils_bb_repo"
    if bb_repo.exists():
        shutil.rmtree(bb_repo)
    (bb_repo / "config" / "sils" / "contracts").mkdir(parents=True)
    (bb_repo / "config" / "sils" / "qos").mkdir(parents=True)
    (bb_repo / "config" / "sils" / "topologies").mkdir(parents=True)
    (bb_repo / "service" / "sils" / "vecu" / "descriptors").mkdir(parents=True)
    (bb_repo / "idl" / "dds" / "vehicle_info_mgr").mkdir(parents=True)
    shutil.copy2(repo_root / "config/sils/contracts/mmf-endpoints.yaml", bb_repo / "config/sils/contracts/mmf-endpoints.yaml")
    shutil.copy2(repo_root / "config/sils/contracts/fleet-example.yaml", bb_repo / "config/sils/contracts/fleet-example.yaml")
    shutil.copy2(repo_root / "config/sils/qos/qos-profiles.yaml", bb_repo / "config/sils/qos/qos-profiles.yaml")
    shutil.copy2(repo_root / "config/sils/topologies/viss_probe_smoke.yaml", bb_repo / "config/sils/topologies/viss_probe_smoke.yaml")
    shutil.copy2(
        repo_root / "tools/sils/topology_compiler/testdata/topology_replica_violation.yaml",
        bb_repo / "config/sils/topologies/topology_replica_violation.yaml",
    )
    shutil.copy2(repo_root / "idl/dds/vehicle_info_mgr/VissRequest.idl", bb_repo / "idl/dds/vehicle_info_mgr/VissRequest.idl")
    (bb_repo / "service/sils/vecu/descriptors/viss_probe.yaml").write_text(
        """ecu: viss_probe
instance_id: viss-probe-1
buses:
  - name: dds
    endpoints:
      - contract_id: viss-request
        direction: publish
clock:
  mode: lockstep
  rate_hz: 100
""",
        encoding="utf-8",
    )

    (out_dir / "vi_safety_requirements.yaml").write_text(
        """requirements:
  - id: SR-VI-001
    name: actuation-accel-bounds
    signal: control_published.accel
    assert: {in_range: [-8.0, 4.0]}
  - id: SR-VI-002
    name: actuation-steer-limit
    signal: control_published.steer
    assert: {max_abs: 0.6}
""",
        encoding="utf-8",
    )

    print(f"[SILS-PREP] Prepared black-box inputs under {out_dir}")
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="SWD.6 manual MMF & OnlineSiLS mock server and fixture helper")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_argo = sub.add_parser("argocd", help="Run built-in Mock ArgoCD REST server (default :8080)")
    p_argo.add_argument("--host", default="127.0.0.1")
    p_argo.add_argument("--port", type=int, default=8080)
    p_argo.add_argument("--log", type=Path, default=Path("/tmp/swd6_mock_argocd.log"))

    p_fault = sub.add_parser("fault-proxy", help="Run built-in HTTP Fault Proxy server (default :8081)")
    p_fault.add_argument("--host", default="127.0.0.1")
    p_fault.add_argument("--port", type=int, default=8081)
    p_fault.add_argument("--mode", choices=VALID_PROXY_MODES, default="ok")
    p_fault.add_argument("--log", type=Path, default=Path("/tmp/swd6_fault_proxy.log"))

    p_prep = sub.add_parser("mmf-prep", help="Generate Pass 2a/2b/4 config & workload YAMLs for manual MMF runs")
    p_prep.add_argument("--out-dir", type=Path, default=Path("/tmp/swd6_mmf_manual"))
    p_prep.add_argument("--core-img", default="oss-mmf-core:local")
    p_prep.add_argument("--ext-ros2-img", default="oss-mmf-ext-ros2:local")

    p_sils = sub.add_parser("sils-prep", help="Generate black-box OnlineSiLS input fixtures (inputs/)")
    p_sils.add_argument("--repo-root", type=Path, default=Path("."))
    p_sils.add_argument("--out-dir", type=Path, required=True)

    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    if args.cmd == "argocd":
        return _cmd_argo(args.host, args.port, args.log, is_fault_proxy=False)
    if args.cmd == "fault-proxy":
        return _cmd_argo(args.host, args.port, args.log, is_fault_proxy=True, init_mode=args.mode)
    if args.cmd == "mmf-prep":
        return _cmd_mmf_prep(args.out_dir, args.core_img, args.ext_ros2_img)
    if args.cmd == "sils-prep":
        return _cmd_sils_prep(args.repo_root, args.out_dir)
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
