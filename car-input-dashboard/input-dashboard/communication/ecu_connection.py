"""
communication/ecu_connection.py

Communication layer. The UI is only ever allowed to talk to an
ECUConnection instance -- it must never touch a serial port, socket or
CAN bus directly. This keeps the transport swappable: today it's a
TCPConnection to the control_server, tomorrow it can be a UARTConnection
or CANConnection without a single change in the UI code.
"""

from __future__ import annotations

import socket
from abc import ABC, abstractmethod

from models.driver_inputs import DriveMode


# Mapping dashboard DriveMode -> control_server SET_DRIVE_MODE value
_DRIVE_MODE_MAP = {
    DriveMode.CITY:  0,
    DriveMode.SPORT: 2,
}


class ECUConnection(ABC):
    """Abstract transport for sending driver inputs to the ECU."""

    @abstractmethod
    def send_driver_inputs(self, throttle: int, brake: int, mode: DriveMode) -> None:
        """Send the current driver inputs to the ECU."""
        raise NotImplementedError

    @abstractmethod
    def send_fault_command(self, fault: str, active: bool) -> None:
        """Enable/disable a fault injection by name (e.g. 'VSS', 'FUEL_PRESS')."""
        raise NotImplementedError

    @abstractmethod
    def is_connected(self) -> bool:
        """Return True if the transport currently has a live link to the ECU."""
        raise NotImplementedError

    def connect(self) -> None:  # noqa: B027 - optional to override
        """Open the connection. Default no-op, override in real transports."""

    def disconnect(self) -> None:  # noqa: B027 - optional to override
        """Close the connection. Default no-op, override in real transports."""


class TCPConnection(ECUConnection):
    """
    Sends driver inputs to the ECU control_server over TCP.

    Connects to the control_server (port 5000) and sends SET_THROTTLE,
    SET_BRAKE and SET_DRIVE_MODE commands on every input change.
    """

    def __init__(self, host: str = "10.193.161.127", port: int = 5000) -> None:
        self._host = host
        self._port = port
        self._sock: socket.socket | None = None

    def connect(self) -> None:
        if self._sock is not None:
            return
        print(f"[TCP] Connecting to {self._host}:{self._port} ...")
        try:
            self._sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            self._sock.settimeout(5.0)
            self._sock.connect((self._host, self._port))
            banner = self._sock.recv(128)
            print(f"[TCP] Connected, banner: {banner.decode(errors='replace').strip()}")
        except OSError as e:
            print(f"[TCP] Connection failed: {e}")
            self._sock = None

    def disconnect(self) -> None:
        if self._sock is not None:
            try:
                self._sock.close()
                print("[TCP] Disconnected")
            except OSError as e:
                print(f"[TCP] Disconnect error: {e}")
            self._sock = None

    def is_connected(self) -> bool:
        return self._sock is not None

    def send_driver_inputs(self, throttle: int, brake: int, mode: DriveMode) -> None:
        if self._sock is None:
            print("[TCP] Cannot send: not connected")
            return
        mode_val = _DRIVE_MODE_MAP.get(mode, 0)
        try:
            cmds = [
                f"SET_THROTTLE {throttle}\n",
                f"SET_BRAKE {brake}\n",
                f"SET_DRIVE_MODE {mode_val}\n",
            ]
            for cmd in cmds:
                print(f"[TCP] Send: {cmd.strip()}")
                self._sock.sendall(cmd.encode())
                resp = self._sock.recv(128)
                print(f"[TCP] Response: {resp.decode(errors='replace').strip()}")
        except OSError as e:
            print(f"[TCP] Send error: {e}")
            self.disconnect()

    def send_fault_command(self, fault: str, active: bool) -> None:
        if self._sock is None:
            print("[TCP] Cannot send fault: not connected")
            return
        cmd = f"INJECT_{fault} {1 if active else 0}\n"
        try:
            print(f"[TCP] Send: {cmd.strip()}")
            self._sock.sendall(cmd.encode())
            resp = self._sock.recv(128)
            print(f"[TCP] Response: {resp.decode(errors='replace').strip()}")
        except OSError as e:
            print(f"[TCP] Send error: {e}")
            self.disconnect()


class DummyECUConnection(ECUConnection):
    """
    Placeholder transport used during UI development.

    Simply prints every update to stdout and reports itself as always
    connected, so the rest of the app can be built and demoed before the
    real UART/CAN link exists.
    """

    def __init__(self) -> None:
        self._connected = True

    def send_driver_inputs(self, throttle: int, brake: int, mode: DriveMode) -> None:
        print(f"Throttle: {throttle}")
        print(f"Brake: {brake}")
        print(f"Mode: {mode.value}")

    def send_fault_command(self, fault: str, active: bool) -> None:
        print(f"Fault {fault}: {'ON' if active else 'OFF'}")

    def is_connected(self) -> bool:
        return self._connected

    def connect(self) -> None:
        self._connected = True

    def disconnect(self) -> None:
        self._connected = False


# ---------------------------------------------------------------------- #
# Future transport stub. Fill this in when the ESP32-S3 firmware side is
# ready; nothing else in the app needs to change -- just construct a
# UARTConnection instead of a DummyECUConnection in main.py.
# ---------------------------------------------------------------------- #
class UARTConnection(ECUConnection):
    """
    Real UART transport (not yet implemented).

    Suggested protocol: a compact, newline-terminated frame such as
    "T:<0-100>,B:<0-100>,M:<CITY|SPORT>\\n" sent on every change, with the
    ESP32-S3 echoing an ACK byte that flips is_connected().
    """

    def __init__(self, port: str, baudrate: int = 115200) -> None:
        self._port = port
        self._baudrate = baudrate
        self._connected = False
        # self._serial = serial.Serial(port, baudrate, timeout=0)

    def connect(self) -> None:
        raise NotImplementedError("UART transport not implemented yet.")

    def disconnect(self) -> None:
        self._connected = False

    def send_driver_inputs(self, throttle: int, brake: int, mode: DriveMode) -> None:
        raise NotImplementedError("UART transport not implemented yet.")

    def send_fault_command(self, fault: str, active: bool) -> None:
        raise NotImplementedError("UART transport not implemented yet.")

    def is_connected(self) -> bool:
        return self._connected
