"""Shared vehicle policy lookup and decision logic.

The policy JSON is the single source of truth. This module only decides an
utterance against that table; it does not parse user speech.
"""

from __future__ import annotations

import json
import math
from pathlib import Path
from typing import Any, Mapping


class PolicyError(ValueError):
    """Raised when policy data is missing, malformed, or invalid."""


_PARAM_TYPES = {
    "number": lambda value: _is_number(value),
    "integer": lambda value: _is_number(value) and float(value).is_integer(),
    "string": lambda value: isinstance(value, str),
    "boolean": lambda value: isinstance(value, bool),
    "enum": lambda value: isinstance(value, str),
}


def _is_number(value: Any) -> bool:
    return (
        isinstance(value, (int, float))
        and not isinstance(value, bool)
        and math.isfinite(value)
    )


class PolicyEngine:
    """Validate commands and parameters against policy/policy.json."""

    def __init__(self, policy: Mapping[str, Any] | str | Path | None = None):
        if policy is None:
            policy_path = Path(__file__).resolve().parents[1] / "policy" / "policy.json"
            policy = json.loads(policy_path.read_text(encoding="utf-8"))
        elif isinstance(policy, (str, Path)):
            policy = json.loads(Path(policy).read_text(encoding="utf-8"))
        else:
            policy = dict(policy)
        self._policy = policy
        self._commands: dict[str, dict[str, Any]] = policy["commands"]
        self._states: dict[str, dict[str, Any]] = policy["states"]
        self._voice_priority: dict[str, int] = policy["voice_priority"]
        self._validate()

    def _validate(self) -> None:
        for command, spec in self._commands.items():
            if not isinstance(spec, dict):
                raise PolicyError(f"command {command!r} must be an object")
            if not isinstance(spec.get("params"), dict):
                raise PolicyError(f"command {command!r} params must be an object")
        for state, spec in self._states.items():
            if not isinstance(spec, dict):
                raise PolicyError(f"state {state!r} must be an object")
            allowed = spec.get("allowed_commands")
            if not isinstance(allowed, list) or not all(isinstance(c, str) for c in allowed):
                raise PolicyError(f"state {state!r} allowed_commands must be a string list")
            unknown = [c for c in allowed if c not in self._commands]
            if unknown:
                raise PolicyError(f"state {state!r} references unknown commands: {unknown}")
        for priority in self._voice_priority.values():
            if not _is_number(priority) or float(priority).is_integer() is False or int(priority) <= 0:
                raise PolicyError("voice_priority values must be positive integers")

    @property
    def commands(self) -> tuple[str, ...]:
        return tuple(self._commands)

    @property
    def states(self) -> tuple[str, ...]:
        return tuple(self._states)

    def priority(self, voice_kind: str) -> int:
        """Return the preemption priority for a voice traffic kind."""
        try:
            return int(self._voice_priority[voice_kind])
        except KeyError as exc:
            raise PolicyError(f"unknown voice priority kind: {voice_kind!r}") from exc

    def parameter_limit(self, command: str, parameter: str) -> dict[str, Any] | None:
        """Return the policy limit for a command parameter, if any."""
        spec = self._commands.get(command)
        if spec is None:
            return None
        return spec.get("params", {}).get(parameter)

    def decide(
        self,
        state: str,
        command: str | None,
        params: Mapping[str, Any] | None = None,
    ) -> dict[str, str]:
        """Return a verdict and stable reason code for a command attempt.

        `params` must be a mapping. Unknown commands, unknown states, invalid
        parameter names, invalid values, and disallowed commands are denied.
        """
        if params is None:
            params = {}
        if not isinstance(params, Mapping):
            return self._deny("invalid_params", "파라미터 형식이 올바르지 않습니다")
        if state not in self._states:
            return self._deny("unknown_state", f"알 수 없는 차량 상태입니다: {state}")
        if not isinstance(command, str) or not command:
            return self._deny("unknown_command", "알 수 없는 명령입니다")
        command = command.strip()
        if command not in self._commands:
            return self._deny("unknown_command", f"알 수 없는 명령입니다: {command}")

        spec = self._commands[command]
        if command not in self._states[state]["allowed_commands"]:
            label = spec.get("label_ko", command)
            per_command = spec.get("deny_reason_ko", {})
            if isinstance(per_command, Mapping) and state in per_command:
                reason = per_command[state]
            else:
                state_label = self._policy.get("state_labels_ko", {}).get(state, state)
                reason = f"{state_label} 상태에서는 '{label}' 명령을 실행할 수 없습니다"
            return self._deny("command_not_allowed", reason)

        parameter_error = self._validate_params(spec.get("params", {}), params)
        if parameter_error is not None:
            return self._deny("invalid_params", parameter_error)

        allow_reason = spec.get("allow_reason_ko")
        if allow_reason is None:
            allow_reason = f"{state} 상태에서 {spec.get('label_ko', command)}을(를) 허용했습니다"
        return {
            "verdict": "allow",
            "reason_code": "allowed",
            "reason_ko": allow_reason,
        }

    def _validate_params(
        self,
        schema: Mapping[str, Any],
        params: Mapping[str, Any],
    ) -> str | None:
        for name, definition in schema.items():
            if name not in params:
                if definition.get("required", False):
                    return f"필수 파라미터가 누락되었습니다: {name}"
                continue
            value = params[name]
            expected = definition.get("type", "string")
            validator = _PARAM_TYPES.get(expected)
            if validator is None:
                raise PolicyError(f"unknown parameter type for {name}: {expected}")
            if not validator(value):
                return f"파라미터 타입이 올바르지 않습니다: {name}"
            if expected == "enum":
                allowed_values = definition.get("values")
                if not isinstance(allowed_values, list) or value not in allowed_values:
                    return f"허용되지 않은 값입니다: {name}={value!r}"
            else:
                if "min" in definition and (not _is_number(value) or value < definition["min"]):
                    return f"{name} 값이 최솟값 {definition['min']}보다 작습니다"
                if "max" in definition and (not _is_number(value) or value > definition["max"]):
                    return f"{name} 값이 최댓값 {definition['max']}보다 큽니다"
            if "max_length" in definition and isinstance(value, str) and len(value) > definition["max_length"]:
                return f"{name} 값이 너무 깁니다"
        return None

    def _deny(self, reason_code: str, reason_ko: str) -> dict[str, str]:
        return {
            "verdict": "deny",
            "reason_code": reason_code,
            "reason_ko": reason_ko,
        }
