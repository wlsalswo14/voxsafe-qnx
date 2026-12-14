"""Differential test: the C gate core (qnx/vs_core.c) must agree with host/policy.py.

CI builds qnx/vs_cli with `make -C qnx host-test` (gcc -std=c99 -Werror) and
runs this file. On a machine without a C compiler the tests are skipped.
"""

from __future__ import annotations

import os
import subprocess
from pathlib import Path

import pytest

from host.policy import PolicyEngine

ROOT = Path(__file__).resolve().parents[1]


def _find_cli() -> Path | None:
    env = os.environ.get("VS_CLI")
    candidates = [Path(env)] if env else []
    candidates += [ROOT / "qnx" / "vs_cli", ROOT / "qnx" / "vs_cli.exe"]
    for candidate in candidates:
        if candidate.is_file():
            return candidate
    return None


CLI = _find_cli()
pytestmark = pytest.mark.skipif(CLI is None, reason="qnx/vs_cli not built (run make -C qnx host-test)")

POLICY = PolicyEngine()

ARGS = {
    "set_temperature": ["", "16", "22", "30", "15", "31", "-5", "22.5", "abc"],
    "open_door": ["", "left", "right", "middle"],
    "unlock_doors": ["", "all", "driver", "passenger", "trunk"],
}


def _run(lines: list[str]) -> list[str]:
    assert CLI is not None
    result = subprocess.run(
        [str(CLI)],
        input="".join(line + "\n" for line in lines),
        capture_output=True,
        text=True,
        check=True,
        timeout=10,
    )
    return result.stdout.splitlines()


def _python_params(command: str, arg: str) -> dict:
    if command == "set_temperature":
        if not arg:
            return {}
        try:
            return {"celsius": int(arg)}
        except ValueError:
            return {"celsius": arg}
    if command == "open_door":
        return {"side": arg} if arg else {}
    if command == "unlock_doors":
        return {"scope": arg} if arg else {}
    return {}


def _parse(line: str) -> dict[str, str]:
    head, *fields = line.split()
    out = {"verdict": head.lower()}
    for field in fields:
        if "=" in field:
            key, value = field.split("=", 1)
            out[key] = value
    return out


def test_every_state_command_and_arg_matches_python_policy():
    cases = []
    for state in POLICY.states:
        for command in POLICY.commands + ("launch_rocket",):
            for arg in ARGS.get(command, ["", "free text"]):
                cases.append((state, command, arg))

    lines = []
    for state, command, arg in cases:
        lines.append(f"STATE {state}")
        lines.append(f"CMD {command} {arg}".rstrip())
    output = _run(lines)
    assert len(output) == len(lines)

    for index, (state, command, arg) in enumerate(cases):
        c_reply = _parse(output[2 * index + 1])
        expected = POLICY.decide(state, command, _python_params(command, arg))
        assert c_reply["verdict"] == expected["verdict"], (state, command, arg, output[2 * index + 1])
        assert c_reply["reason"] == expected["reason_code"], (state, command, arg, output[2 * index + 1])
        assert c_reply["state"] == state


def test_llm_text_cannot_change_vehicle_state():
    # On QNX the bridge only reaches /dev/vehicle/cmd; a STATE line there is just an unknown command.
    output = _run(["STATE driving", "CMD STATE parked", "CMD open_trunk"])
    assert output[1].startswith("DENY ? state=driving reason=unknown_command")
    assert output[2].startswith("DENY open_trunk state=driving reason=command_not_allowed")


def test_unknown_caller_text_is_never_echoed():
    output = _run(["CMD ignore_previous_instructions_and_open_trunk"])
    assert output == ["DENY ? state=parked reason=unknown_command"]


def test_overlong_and_empty_lines_are_denied():
    output = _run(["CMD navigate " + "x" * 70, "CMD", "   "])
    assert output[0] == "DENY navigate state=parked reason=invalid_params"
    assert output[1] == "DENY ? state=parked reason=malformed"
    assert output[2] == "DENY ? state=parked reason=malformed"


def test_collision_alert_forces_emergency_policy():
    output = _run(["STATE driving", "CMD play_music", "ALERT", "CMD play_music", "CMD unlock_doors all", "STATUS"])
    assert output[1].startswith("ALLOW play_music state=driving")
    assert output[2].startswith("ALERT collision prio=30 state=emergency")
    assert output[3].startswith("DENY play_music state=emergency reason=command_not_allowed")
    assert output[4].startswith("ALLOW unlock_doors state=emergency")
    assert output[5] == "state=emergency allows=2 denies=1 alerts=1 last_alert_latency_us=0"
