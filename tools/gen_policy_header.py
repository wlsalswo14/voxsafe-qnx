#!/usr/bin/env python3
"""Generate the C99 policy lookup table from policy/policy.json."""

from __future__ import annotations

import argparse
import json
import math
import re
import sys
from pathlib import Path
from typing import Any, Mapping, Sequence


ROOT = Path(__file__).resolve().parents[1]
DEFAULT_POLICY = ROOT / "policy" / "policy.json"
DEFAULT_OUTPUT = ROOT / "qnx" / "policy_table.h"

_IDENTIFIER = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
_STATE_ENUM_NAMES = {
    "parked": "VS_PARKED",
    "driving": "VS_DRIVING",
    "emergency": "VS_EMERGENCY",
}


class PolicyError(ValueError):
    """Raised when policy data cannot be represented in the C header."""


def _load_policy(path: Path) -> dict[str, Any]:
    try:
        policy = json.loads(path.read_text(encoding="utf-8"))
    except OSError as exc:
        raise PolicyError(f"cannot read policy {path}: {exc}") from exc
    except json.JSONDecodeError as exc:
        raise PolicyError(f"invalid JSON in {path}: {exc}") from exc
    if not isinstance(policy, dict):
        raise PolicyError("policy root must be a JSON object")
    return policy


def _require_object(value: Any, label: str) -> Mapping[str, Any]:
    if not isinstance(value, Mapping):
        raise PolicyError(f"{label} must be an object")
    return value


def _require_string_list(value: Any, label: str) -> list[str]:
    if not isinstance(value, list) or not all(isinstance(item, str) for item in value):
        raise PolicyError(f"{label} must be a list of strings")
    return value


def _finite_number(value: Any, label: str) -> int | float:
    if (
        isinstance(value, bool)
        or not isinstance(value, (int, float))
        or not math.isfinite(float(value))
    ):
        raise PolicyError(f"{label} must be a finite number")
    return value


def _positive_int(value: Any, label: str) -> int:
    number = _finite_number(value, label)
    if float(number) <= 0 or not float(number).is_integer():
        raise PolicyError(f"{label} must be a positive integer")
    return int(number)


def _format_number(value: int | float) -> str:
    if isinstance(value, float) and value.is_integer():
        return str(int(value))
    return json.dumps(value, allow_nan=False)


def _c_string(value: str, label: str) -> str:
    if not isinstance(value, str) or not value.isascii():
        raise PolicyError(f"{label} must be ASCII")
    escaped: list[str] = []
    for char in value:
        if char == "\\":
            escaped.append("\\\\")
        elif char == '"':
            escaped.append('\\"')
        elif char == "\n":
            escaped.append("\\n")
        elif char == "\r":
            escaped.append("\\r")
        elif char == "\t":
            escaped.append("\\t")
        elif ord(char) < 0x20 or ord(char) == 0x7F:
            raise PolicyError(f"{label} contains a control character")
        else:
            escaped.append(char)
    return '"' + "".join(escaped) + '"'


def _command_enum_name(command: str) -> str:
    if not _IDENTIFIER.fullmatch(command):
        raise PolicyError(f"command name {command!r} is not a C identifier")
    return "VS_CMD_" + command.upper()


def _state_enum_name(state: str) -> str:
    if state in _STATE_ENUM_NAMES:
        return _STATE_ENUM_NAMES[state]
    if not _IDENTIFIER.fullmatch(state):
        raise PolicyError(f"state name {state!r} is not a C identifier")
    return "VS_STATE_" + state.upper()


def _temperature_limits(
    commands: Mapping[str, Any],
) -> tuple[int | float, int | float] | None:
    spec = commands.get("set_temperature")
    if spec is None:
        return None
    spec = _require_object(spec, "set_temperature")
    params = _require_object(spec.get("params", {}), "set_temperature.params")
    celsius = params.get("celsius")
    if celsius is None:
        return None
    celsius = _require_object(celsius, "set_temperature.params.celsius")
    if "min" not in celsius or "max" not in celsius:
        raise PolicyError("set_temperature.params.celsius requires min and max")
    minimum = _finite_number(celsius["min"], "set_temperature celsius min")
    maximum = _finite_number(celsius["max"], "set_temperature celsius max")
    if minimum > maximum:
        raise PolicyError("set_temperature celsius min must not exceed max")
    return minimum, maximum


def _validate_policy(policy: Mapping[str, Any]) -> tuple[list[str], list[str], dict[str, set[str]]]:
    vehicle_states = _require_string_list(
        policy.get("vehicle_states"), "vehicle_states"
    )
    if not vehicle_states:
        raise PolicyError("vehicle_states must not be empty")
    if len(set(vehicle_states)) != len(vehicle_states):
        raise PolicyError("vehicle_states contains duplicates")

    commands = _require_object(policy.get("commands"), "commands")
    if not commands:
        raise PolicyError("commands must not be empty")
    command_names = list(commands)
    for command in command_names:
        _command_enum_name(command)
    command_set = set(command_names)

    states = _require_object(policy.get("states"), "states")
    allowed_by_state: dict[str, set[str]] = {}
    for state in vehicle_states:
        if state not in states:
            raise PolicyError(f"missing policy entry for state {state!r}")
        state_spec = _require_object(states[state], f"states.{state}")
        allowed = _require_string_list(
            state_spec.get("allowed_commands"),
            f"states.{state}.allowed_commands",
        )
        unknown = [command for command in allowed if command not in command_set]
        if unknown:
            raise PolicyError(
                f"states.{state}.allowed_commands contains unknown commands: {unknown}"
            )
        allowed_by_state[state] = set(allowed)

    priority = _require_object(policy.get("voice_priority"), "voice_priority")
    _positive_int(priority.get("normal"), "voice_priority.normal")
    _positive_int(priority.get("alert"), "voice_priority.alert")

    return vehicle_states, command_names, allowed_by_state


def _enum_lines(names: Sequence[str]) -> list[str]:
    return [
        f"    {name}" + ("," if index < len(names) - 1 else "")
        for index, name in enumerate(names)
    ]


def _string_array_lines(names: Sequence[str]) -> list[str]:
    return [
        f"    {_c_string(name, 'command name')}" + ("," if index < len(names) - 1 else "")
        for index, name in enumerate(names)
    ]


def generate_header(policy: Mapping[str, Any]) -> str:
    """Return the generated C99 header text for *policy*."""
    vehicle_states, command_names, allowed_by_state = _validate_policy(policy)

    state_names = [_state_enum_name(state) for state in vehicle_states]
    if len(set(state_names)) != len(state_names):
        raise PolicyError("state names generate duplicate C enumerators")
    command_enum_names = [_command_enum_name(command) for command in command_names]
    if len(set(command_enum_names)) != len(command_enum_names):
        raise PolicyError("command names generate duplicate C enumerators")

    lines = [
        "#ifndef VOXSAFE_POLICY_TABLE_H",
        "#define VOXSAFE_POLICY_TABLE_H",
        "",
        "/* generated by tools/gen_policy_header.py - do not edit */",
    ]

    temperature = _temperature_limits(policy["commands"])
    if temperature is not None:
        lines.extend(
            [
                "",
                f"#define VS_TEMP_MIN {_format_number(temperature[0])}",
                f"#define VS_TEMP_MAX {_format_number(temperature[1])}",
            ]
        )

    priority = _require_object(policy["voice_priority"], "voice_priority")
    lines.extend(
        [
            "",
            f"#define VS_PRIO_NORMAL {_positive_int(priority['normal'], 'voice_priority.normal')}",
            f"#define VS_PRIO_ALERT {_positive_int(priority['alert'], 'voice_priority.alert')}",
        ]
    )

    lines.extend(
        [
            "",
            "enum vs_state {",
            *_enum_lines([*state_names, "VS_STATE_COUNT"]),
            "};",
            "",
            "enum vs_cmd {",
            *_enum_lines([*command_enum_names, "VS_CMD_COUNT"]),
            "};",
            "",
            "#ifndef VS_POLICY_NO_TABLES",
            "",
            "static const char *const vs_state_names[VS_STATE_COUNT] = {",
            *_string_array_lines(vehicle_states),
            "};",
            "",
            "static const char *const vs_cmd_names[VS_CMD_COUNT] = {",
            *_string_array_lines(command_names),
            "};",
            "",
            "/* 1 = allowed */",
            "static const unsigned char vs_allowed[VS_STATE_COUNT][VS_CMD_COUNT] = {",
        ]
    )

    for state in vehicle_states:
        allowed = allowed_by_state[state]
        values = ", ".join(
            "1" if command in allowed else "0" for command in command_names
        )
        lines.append(f"    {{ {values} }},")
    lines.extend(["};", "", "#endif /* VS_POLICY_NO_TABLES */", "", "#endif", ""])

    header = "\n".join(lines)
    if not header.isascii():
        raise PolicyError("generated header contains non-ASCII text")
    return header


def _write_header(output: Path, header: str) -> None:
    try:
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_text(header, encoding="ascii", newline="\n")
    except OSError as exc:
        raise PolicyError(f"cannot write {output}: {exc}") from exc


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("policy", nargs="?", type=Path, help="policy JSON path")
    parser.add_argument("output", nargs="?", type=Path, help="output header path")
    parser.add_argument("-p", "--policy", type=Path, help="policy JSON path")
    parser.add_argument("-o", "--output", type=Path, help="output header path")
    args = parser.parse_args(argv)

    policy_path = args.policy or DEFAULT_POLICY
    output_path = args.output or DEFAULT_OUTPUT

    try:
        policy = _load_policy(policy_path)
        header = generate_header(policy)
        _write_header(output_path, header)
    except PolicyError as exc:
        print(f"gen_policy_header: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
