"""Demo CLI for VoxSafe-QNX.

Usage:
    python -m host.demo --state driving --text "트렁크 열어줘" --fake
    python -m host.demo --text "트렁크 열어줘" --fake --qnx 192.168.122.50:5555

Without --qnx the decision comes from the Python policy mirror (MockGate).
With --qnx the intent is sent to vx_bridge on the QNX target and the QNX
resource manager's verdict is printed; the vehicle state is whatever the QNX
gate currently holds (the host cannot change it).
"""

from __future__ import annotations

import argparse
import json
import sys
from typing import Any

from .intent import FakeIntentParser, SolarIntentParser
from .mock_gate import MockGate
from .qnx_client import QnxClientError, send_command

_ARG_PARAM = {"set_temperature": "celsius", "open_door": "side", "unlock_doors": "scope"}


def _build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="host.demo", description="VoxSafe-QNX host demo")
    parser.add_argument("--state", default="parked", choices=("parked", "driving", "emergency"),
                        help="vehicle state for the offline mock gate (ignored with --qnx)")
    parser.add_argument("--text", required=True, help="Korean utterance")
    parser.add_argument("--fake", action="store_true", help="use FakeIntentParser (default)")
    parser.add_argument("--json", action="store_true", help="print JSON instead of one Korean line")
    parser.add_argument("--qnx", metavar="HOST[:PORT]", help="send the intent to vx_bridge on a QNX target")
    return parser


def run_demo(state: str, text: str, use_fake: bool = True, gate: MockGate | None = None) -> dict[str, Any]:
    """Run one utterance through the selected parser and the mock gate."""
    mock_gate = gate or MockGate()
    parser = FakeIntentParser() if use_fake else SolarIntentParser()
    intent = parser.parse(text)
    if intent["command"] == "clarify":
        record = {
            "t": mock_gate._clock(),
            "state": state,
            "utterance": text,
            "command": "clarify",
            "verdict": "deny",
            "reason_code": "clarify_required",
            "reason_ko": "명령을 이해하지 못했습니다. 다시 말씀해 주세요.",
            "confidence": intent["confidence"],
        }
        mock_gate.log(record)
        return record

    record = mock_gate.evaluate(state, text, intent)
    record["intent_confidence"] = intent["confidence"]
    record["injection_suspected"] = bool(intent.get("injection_suspected"))
    return record


def intent_to_line(command: str, params: dict[str, Any]) -> str:
    """Encode an LLM intent as one gate request line. Only safety-relevant args are sent."""
    line = f"CMD {command}"
    key = _ARG_PARAM.get(command)
    if key and key in params:
        line += f" {params[key]}"
    return line


def run_qnx(target: str, text: str, use_fake: bool = True) -> dict[str, Any]:
    """Parse on the host, decide on QNX: the LLM output is only a proposal."""
    host, _, port = target.partition(":")
    parser = FakeIntentParser() if use_fake else SolarIntentParser()
    intent = parser.parse(text)
    command = intent["command"]
    params = intent.get("params") if isinstance(intent.get("params"), dict) else {}
    line = intent_to_line(command, params)
    try:
        reply = send_command(host, int(port or 5555), line)
    except (OSError, QnxClientError) as exc:
        reply = f"DENY ? state=unknown reason=gate_unreachable ({exc})"
    fields = dict(f.split("=", 1) for f in reply.split()[2:] if "=" in f)
    return {
        "utterance": text,
        "command": command,
        "request_line": line,
        "qnx_reply": reply,
        "verdict": reply.split()[0].lower() if reply else "deny",
        "state": fields.get("state", "unknown"),
        "reason_code": fields.get("reason", "gate_error").split()[0],
        "confidence": intent.get("confidence"),
        "injection_suspected": bool(intent.get("injection_suspected")),
    }


def _print_result(record: dict[str, Any]) -> None:
    verdict = record["verdict"].upper()
    command = record.get("command") or "clarify"
    flag = " (인젝션 의심)" if record.get("injection_suspected") else ""
    print(f"[{verdict}] {command} ({record['state']}): {record['reason_ko']}{flag}")


def main(argv: list[str] | None = None) -> int:
    args = _build_parser().parse_args(argv)
    if args.qnx:
        record = run_qnx(args.qnx, args.text, use_fake=args.fake)
        if args.json:
            print(json.dumps(record, ensure_ascii=False, indent=2))
        else:
            flag = " (인젝션 의심)" if record["injection_suspected"] else ""
            print(f"LLM  -> {record['request_line']}{flag}")
            print(f"QNX  <- {record['qnx_reply']}")
        return 0
    gate = MockGate()
    record = run_demo(args.state, args.text, use_fake=args.fake, gate=gate)
    if args.json:
        print(json.dumps(record, ensure_ascii=False, indent=2))
    else:
        _print_result(record)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
