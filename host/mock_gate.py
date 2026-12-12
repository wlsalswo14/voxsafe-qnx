"""Pure-Python stand-in for the QNX gatekeeper.

The mock delegates all command decisions to the shared PolicyEngine. It adds
the event log and voice-priority preemption needed by the host demo.
"""

from __future__ import annotations

import time
import uuid
from typing import Any, Iterable, Mapping

from .policy import PolicyEngine


class MockGate:
    """Stand-in gatekeeper with the same decide rules as the QNX service."""

    def __init__(
        self,
        policy: Any | None = None,
        event_log: list[dict[str, Any]] | None = None,
        clock: Any | None = None,
    ):
        self.policy = PolicyEngine(policy)
        self.event_log: list[dict[str, Any]] = event_log if event_log is not None else []
        self._clock = clock or time.monotonic
        self._current_speech: dict[str, Any] | None = None
        self.alert: dict[str, Any] | None = None

    def decide(self, state: str, command: str | None, params: Mapping[str, Any] | None = None) -> dict[str, str]:
        """Apply the shared policy decision without logging an event."""
        return self.policy.decide(state, command, params)

    def evaluate(
        self,
        state: str,
        utterance: str,
        intent: Mapping[str, Any] | None = None,
    ) -> dict[str, Any]:
        """Decide an utterance and append it to the event log.

        If `intent` is supplied it must already contain command/params/confidence.
        The gate never trusts confidence; a missing command is denied.
        """
        intent_data = dict(intent or {})
        command = intent_data.get("command")
        params = intent_data.get("params")
        if not isinstance(params, dict):
            params = {}
        decision = self.policy.decide(state, command, params)
        record = {
            "t": self._clock(),
            "state": state,
            "utterance": utterance,
            "command": command,
            "verdict": decision["verdict"],
            "reason_code": decision["reason_code"],
            "reason_ko": decision["reason_ko"],
            "confidence": intent_data.get("confidence"),
        }
        self.event_log.append(record)
        return record

    def raise_alert(self, kind: str) -> dict[str, Any]:
        """Interrupt current LLM speech and return a priority-30 alert record."""
        priority = self.policy.priority("alert")
        if priority != 30:
            raise ValueError("alert priority must be 30 from policy/voice_priority")
        interrupted = self._current_speech
        alert = {
            "t": self._clock(),
            "kind": kind,
            "priority": priority,
            "interrupted_speech": interrupted,
            "interrupted": interrupted is not None,
        }
        self.alert = alert
        # An alert preempts any normal speech, including a normal-priority
        # stream that has not yet been logged.
        self._current_speech = None
        return alert

    def begin_speech(self, text: str, priority: int | None = None) -> dict[str, Any]:
        """Record the start of an LLM/assistant speech stream."""
        effective_priority = self.policy.priority("normal") if priority is None else int(priority)
        speech = {
            "t": self._clock(),
            "text": text,
            "priority": effective_priority,
            "interrupted": False,
        }
        if effective_priority >= self.policy.priority("alert"):
            self._current_speech = None
        else:
            self._current_speech = speech
        return speech

    def log(self, entry: Mapping[str, Any]) -> dict[str, Any]:
        """Append an explicit event (useful for dashboards/tests)."""
        record = dict(entry)
        record.setdefault("t", self._clock())
        self.event_log.append(record)
        return record

    def events_for(self, state: str) -> list[dict[str, Any]]:
        return [event for event in self.event_log if event.get("state") == state]


def _timestamp() -> float:
    return time.time()
