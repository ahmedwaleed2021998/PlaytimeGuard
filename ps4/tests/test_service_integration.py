#!/usr/bin/env python3
"""Integration tests for the Playtime Guard HTTP API and daemon lifecycle."""

import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request


def free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def request(port: int, method: str, path: str, body: dict | None = None) -> tuple[int, dict]:
    data = None if body is None else json.dumps(body).encode("utf-8")
    headers = {"Content-Type": "application/json"} if data is not None else {}
    req = urllib.request.Request(f"http://127.0.0.1:{port}{path}", data=data, headers=headers, method=method)
    try:
        with urllib.request.urlopen(req, timeout=3) as resp:
            return resp.status, json.loads(resp.read().decode("utf-8"))
    except urllib.error.HTTPError as err:
        return err.code, json.loads(err.read().decode("utf-8"))


def main() -> int:
    binary = sys.argv[1] if len(sys.argv) > 1 else "build/playtime-guard-host"
    sandbox = tempfile.mkdtemp(prefix="pguard_it_")
    state_dir = os.path.join(sandbox, "state")
    sys_root = os.path.join(sandbox, "sysroot")
    gh_dir = os.path.join(sys_root, "data", "GoldHEN")
    os.makedirs(state_dir, exist_ok=True)
    os.makedirs(gh_dir, exist_ok=True)
    ini_path = os.path.join(gh_dir, "payloads.ini")
    with open(ini_path, "w", encoding="utf-8") as f:
        f.write("[AutoRun]\n/user/data/payloads/other.elf = 1\n")
    with open(os.path.join(state_dir, "playtime_guard_starter.elf"), "wb") as f:
        f.write(b"ELF_STARTER")

    port = free_port()
    proc = subprocess.Popen(
        [binary, "--state", state_dir, "--system-root", sys_root, "--port", str(port)],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    try:
        for _ in range(40):
            try:
                code, status = request(port, "GET", "/api/status")
                if code == 200:
                    break
            except Exception:
                time.sleep(0.05)
        else:
            raise AssertionError("Service did not become ready on loopback port")

        assert status["state"] == "idle"
        assert status["defaultMinutes"] == 60
        assert status["defaultScope"] == "session"
        assert status["powerAction"] == "turn_off"
        assert status["shutdownAvailable"] is True
        assert status["restAvailable"] is True
        assert status["autorunAvailable"] is True
        assert status["autorunEnabled"] is False

        # Enable daily defaults + rest_mode + startWithSystem and verify GoldHEN payloads.ini
        code, st_def = request(
            port,
            "POST",
            "/api/defaults",
            {
                "defaultMinutes": 45,
                "defaultMode": "in_game",
                "defaultScope": "daily",
                "powerAction": "rest_mode",
                "startWithSystem": True,
            },
        )
        assert code == 200
        assert st_def["powerAction"] == "rest_mode"
        assert st_def["defaultScope"] == "daily"
        assert st_def["startWithSystem"] is True
        assert st_def["autorunEnabled"] is True
        with open(ini_path, encoding="utf-8") as f:
            ini_text = f.read()
        assert "/user/data/payloads/other.elf = 1" in ini_text
        assert "/user/data/payloads/playtime_guard.elf = 1" in ini_text
        assert os.path.isfile(os.path.join(sys_root, "data", "payloads", "playtime_guard.elf"))

        # Enable parental PIN lock and verify protected endpoints return 403 without PIN
        code, st_pin = request(port, "POST", "/api/parental/enable", {"newPin": "4821"})
        assert code == 200
        assert st_pin["parentalEnabled"] is True

        code, _ = request(port, "POST", "/api/parental/verify", {"pin": "0000"})
        assert code == 403
        code, _ = request(port, "POST", "/api/parental/verify", {"pin": "4821"})
        assert code == 200

        code, _ = request(port, "POST", "/api/start", {"minutes": 10, "mode": "in_game", "scope": "daily"})
        assert code == 403

        # Send test notification (unblocked so testing alerts works anytime)
        code, _ = request(port, "POST", "/api/test-notify", {})
        assert code == 200

        # Create mock active game
        with open(os.path.join(state_dir, "mock_game.txt"), "w", encoding="utf-8") as f:
            f.write("CUSA00419 4097 active\n")

        # Start 10-minute daily in-game timer WITH parental PIN
        code, st = request(
            port,
            "POST",
            "/api/start",
            {"minutes": 10, "mode": "in_game", "scope": "daily", "pin": "4821"},
        )
        assert code == 200
        assert st["state"] == "running"
        assert st["scope"] == "daily"
        assert st["gameRunning"] is True
        assert st["gameTitleId"] == "CUSA00419"
        assert st["gameActive"] is True

        time.sleep(1.3)
        code, st2 = request(port, "GET", "/api/status")
        assert code == 200
        assert st2["remainingSeconds"] < 600
        assert st2["usedTodaySeconds"] >= 1

        # Suspend game -> service pauses timer in "armed"
        with open(os.path.join(state_dir, "mock_game.txt"), "w", encoding="utf-8") as f:
            f.write("CUSA00419 4097 suspended\n")
        time.sleep(0.6)
        code, st3 = request(port, "GET", "/api/status")
        assert code == 200
        assert st3["state"] == "armed"
        assert st3["gameActive"] is False

        # Extend +5 min with PIN
        code, st4 = request(port, "POST", "/api/extend", {"minutes": 5, "pin": "4821"})
        assert code == 200
        assert st4["remainingSeconds"] > 600

        # Pause & cancel with PIN
        code, st5 = request(port, "POST", "/api/pause", {"pin": "4821"})
        assert code == 200
        assert st5["state"] == "paused"

        code, st6 = request(port, "POST", "/api/cancel", {"pin": "4821"})
        assert code == 200
        assert st6["state"] == "idle"

        # Disable parental control and verify unblocked again
        code, st7 = request(port, "POST", "/api/parental/disable", {"pin": "4821"})
        assert code == 200
        assert st7["parentalEnabled"] is False

        # Verify notifications log recorded test + start + extend + pause + cancel
        with open(os.path.join(state_dir, "notifications.log"), encoding="utf-8") as f:
            notes = f.read()
        assert "Test alert" in notes
        assert "Playtime Guard:" in notes
        assert "Added 5 minutes" in notes
        assert "Timer paused" in notes
        assert "cancelled" in notes

        # Stop service cleanly
        code, _ = request(port, "POST", "/api/stop", {})
        assert code == 200
        assert proc.wait(timeout=5) == 0
        print("test_service_integration: ALL PASSED")
        return 0
    finally:
        if proc.poll() is None:
            proc.terminate()
            proc.wait(timeout=3)
        shutil.rmtree(sandbox, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
