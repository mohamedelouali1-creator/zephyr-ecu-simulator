"""
ecu_bridge.py

Low-level TCP client that talks to the Python middleware (tools/doip_tester.py)
using a simple line-based text protocol:

    REQUEST\n
    -> STATUS_LINE\n[DATA_LINE\n]

Where STATUS_LINE is "OK" or "ERR <reason>".
Some commands return a second line with space-separated KEY=VALUE pairs
(READ_ALL, READ_DTC, SESSION, SECURITY). Others (ECU_RESET, CLEAR_DTC,
TICKLE) only return the status line.

This module has no PyQt dependency on purpose -- it is a plain synchronous
socket client. The polling loop in main.py is expected to call it from a
worker thread (QThread) so the UI never blocks.
"""

from __future__ import annotations

import socket
import threading
from dataclasses import dataclass

# Commands that are expected to return a second data line on success.
_DATA_COMMANDS = {"READ_ALL", "READ_DTC", "SESSION", "SECURITY"}

DEFAULT_TIMEOUT = 3.0


class ECUBridgeError(Exception):
    """Raised for any connection, timeout, or protocol-level error."""


@dataclass
class ECUResponse:
    ok: bool
    data: str = ""       # raw data line (KEY=VALUE KEY=VALUE ...), may be empty
    error: str = ""       # error reason if ok is False

    def fields(self) -> dict:
        """Parse the KEY=VALUE data line into a dict of strings."""
        result = {}
        if not self.data:
            return result
        for token in self.data.split():
            if "=" in token:
                key, _, value = token.partition("=")
                result[key] = value
        return result


class ECUBridge:
    """Thread-safe-ish synchronous TCP client for the ECU middleware.

    A lock guards the socket so the state poller, DTC poller and tickle
    poller (each on their own QTimer, all firing on the same worker thread
    in this project) never interleave a request/response pair.
    """

    def __init__(self, host: str, port: int, timeout: float = DEFAULT_TIMEOUT):
        self.host = host
        self.port = port
        self.timeout = timeout
        self._sock: socket.socket | None = None
        self._file = None
        self._lock = threading.Lock()

    # ------------------------------------------------------------------ #
    # Connection lifecycle
    # ------------------------------------------------------------------ #
    @property
    def is_connected(self) -> bool:
        return self._sock is not None

    def connect(self) -> None:
        self.disconnect()
        try:
            sock = socket.create_connection((self.host, self.port), timeout=self.timeout)
        except OSError as exc:
            raise ECUBridgeError(f"connect failed: {exc}") from exc
        sock.settimeout(self.timeout)
        self._sock = sock
        self._file = sock.makefile("rwb", buffering=0)

    def disconnect(self) -> None:
        if self._file is not None:
            try:
                self._file.close()
            except OSError:
                pass
            self._file = None
        if self._sock is not None:
            try:
                self._sock.close()
            except OSError:
                pass
            self._sock = None

    # ------------------------------------------------------------------ #
    # Low level send/receive
    # ------------------------------------------------------------------ #
    def send(self, command: str) -> ECUResponse:
        """Send a raw command and return the parsed response.

        Raises ECUBridgeError on socket failure, timeout, or malformed
        response. Callers (PollingManager) are expected to catch this and
        trigger the disconnected / reconnecting UI state.
        """
        if not self.is_connected:
            raise ECUBridgeError("not connected")

        with self._lock:
            try:
                self._file.write((command.strip() + "\n").encode("ascii"))
                status_line = self._readline()
                if status_line is None:
                    raise ECUBridgeError("connection closed by middleware")

                status_line = status_line.strip()
                if status_line.startswith("OK"):
                    verb = command.strip().split()[0].upper() if command.strip() else ""
                    data_line = ""
                    if verb in _DATA_COMMANDS:
                        raw = self._readline()
                        data_line = raw.strip() if raw is not None else ""
                    return ECUResponse(ok=True, data=data_line)
                else:
                    reason = status_line[3:].strip() if status_line.startswith("ERR") else status_line
                    return ECUResponse(ok=False, error=reason or "unknown error")
            except socket.timeout as exc:
                raise ECUBridgeError(f"timeout waiting for '{command.strip()}'") from exc
            except OSError as exc:
                self.disconnect()
                raise ECUBridgeError(f"socket error: {exc}") from exc

    def _readline(self) -> str | None:
        raw = self._file.readline()
        if raw == b"":
            return None
        return raw.decode("ascii", errors="replace")

    # ------------------------------------------------------------------ #
    # Convenience wrappers matching the middleware's command set
    # ------------------------------------------------------------------ #
    def read_all(self) -> ECUResponse:
        return self.send("READ_ALL")

    def read_dtc(self) -> ECUResponse:
        return self.send("READ_DTC")

    def read_did(self, did: str) -> ECUResponse:
        return self.send(f"READ_DID {did}")

    def session(self, session_id: int) -> ECUResponse:
        return self.send(f"SESSION {session_id}")

    def security(self) -> ECUResponse:
        return self.send("SECURITY")

    def ecu_reset(self, reset_type: int = 1) -> ECUResponse:
        return self.send(f"ECU_RESET {reset_type}")

    def clear_dtc(self) -> ECUResponse:
        return self.send("CLEAR_DTC")

    def tickle(self) -> ECUResponse:
        return self.send("TICKLE")
