"""Minimal TCP client for the QNX bridge server used by the host demo."""

from __future__ import annotations

import socket
from typing import Iterable, Optional


class QnxClientError(RuntimeError):
    """Raised when the QNX bridge does not return a complete verdict."""


def _recv_line(sock: socket.socket) -> str:
    data = bytearray()
    while b"\n" not in data:
        try:
            chunk = sock.recv(1)
        except (ConnectionResetError, ConnectionAbortedError) as exc:
            raise QnxClientError("QNX bridge connection was reset") from exc
        if chunk == b"":
            # Clean EOF: the peer closed without sending a complete verdict.
            raise QnxClientError("QNX bridge closed before a verdict line was received")
        if chunk is None:
            raise QnxClientError("QNX bridge connection was reset")
        data.extend(chunk)
    return data.decode("utf-8").rstrip("\r\n")


def send_command(
    host: str,
    port: int,
    command: str,
    timeout: float = 3.0,
) -> str:
    """Send one newline-delimited command and return one newline-delimited verdict."""
    with socket.create_connection((host, port), timeout=timeout) as sock:
        sock.settimeout(timeout)
        sock.sendall(command.encode("utf-8") + b"\n")
        return _recv_line(sock)


class QnxClient:
    """Stateful client for a single TCP connection to the bridge."""

    def __init__(self, host: str, port: int, timeout: float = 3.0):
        self.host = host
        self.port = port
        self.timeout = timeout
        self.sock: Optional[socket.socket] = None

    def __enter__(self) -> "QnxClient":
        self.sock = socket.create_connection((self.host, self.port), timeout=self.timeout)
        self.sock.settimeout(self.timeout)
        return self

    def __exit__(self, exc_type, exc_value, traceback) -> None:
        if self.sock is not None:
            self.sock.close()
            self.sock = None

    def command(self, line: str) -> str:
        if self.sock is None:
            raise QnxClientError("QnxClient is not connected; use it as a context manager")
        self.sock.sendall(line.encode("utf-8") + b"\n")
        return _recv_line(self.sock)


def round_trip(commands: Iterable[str], host: str, port: int, timeout: float = 3.0) -> list[str]:
    """Run several commands over one connection and return each verdict line."""
    results: list[str] = []
    with QnxClient(host, port, timeout=timeout) as client:
        for command in commands:
            results.append(client.command(command))
    return results
