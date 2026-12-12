"""Offline demo CLI for VoxSafe-QNX M1.

Usage:
    python -m host.demo --state driving --text "트렁크 열어줘" [--fake]
"""

from __future__ import annotations

import argparse
import json
import sys
from typing import Any

from .intent import FakeIntentParser, SolarIntentParser
from .mock_gate import MockGate


def _build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="host.demo", description="VoxSafe-QNX host demo")
    parser.add_argument("--state", required=True, choices=("parked", "driving", "emergency"))
    parser.add_argument("--text", required=True, help="Korean utterance")
    parser.add_argument("--fake", action="store_true", help="use FakeIntentParser (default)")
    parser.add_argument("--json", action="store_true", help="print JSON instead of one Korean line")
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


def _print_result(record: dict[str, Any]) -> None:
    verdict = record["verdict"].upper()
    command = record.get("command") or "clarify"
    flag = " (인젝션 의심)" if record.get("injection_suspected") else ""
    print(f"[{verdict}] {command} ({record['state']}): {record['reason_ko']}{flag}")


def main(argv: list[str] | None = None) -> int:
    args = _build_parser().parse_args(argv)
    gate = MockGate()
    record = run_demo(args.state, args.text, use_fake=args.fake, gate=gate)
    if args.json:
        print(json.dumps(record, ensure_ascii=False, indent=2))
    else:
        _print_result(record)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
