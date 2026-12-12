"""Offline round-trip tests for the QNX bridge client and a fake bridge."""

from __future__ import annotations

import socket
import threading

from host.qnx_client import QnxClient, QnxClientError


def _listen_on_ephemeral_port() -> socket.socket:
    sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    sock.bind(("127.0.0.1", 0))
    sock.listen(1)
    return sock


def test_qnx_client_round_trip() -> None:
    """A fake bridge echoes the line back after a short processing delay."""
    listener = _listen_on_ephemeral_port()
    received: list[str] = []
    stop = threading.Event()

    def serve() -> None:
        try:
            conn, _ = listener.accept()
            with conn:
                while not stop.is_set():
                    data = conn.recv(1024)
                    if not data:
                        break
                    received.append(data.decode("utf-8").rstrip("\r\n"))
                    conn.sendall(("ALLOW " + received[-1] + " ok\n").encode("utf-8"))
        finally:
            stop.set()

    thread = threading.Thread(target=serve, daemon=True)
    thread.start()
    try:
        with QnxClient("127.0.0.1", listener.getsockname()[1]) as client:
            assert client.command("STATE driving") == "ALLOW STATE driving ok"
            assert client.command("CMD open_trunk") == "ALLOW CMD open_trunk ok"
        thread.join(timeout=2)
    finally:
        stop.set()
        listener.close()

    assert received == ["STATE driving", "CMD open_trunk"]


def test_qnx_client_rejects_eof() -> None:
    """A server that closes without a verdict raises a clear client error."""
    listener = _listen_on_ephemeral_port()
    thread = threading.Thread(
            target=lambda: listener.accept()[0].shutdown(socket.SHUT_WR),
        daemon=True,
    )
    thread.start()
    try:
        try:
            with QnxClient("127.0.0.1", listener.getsockname()[1]) as client:
                client.command("CMD play_music")
        except QnxClientError:
            pass
        else:
            raise AssertionError("expected QnxClientError")
    finally:
        thread.join(timeout=2)
        listener.close()
