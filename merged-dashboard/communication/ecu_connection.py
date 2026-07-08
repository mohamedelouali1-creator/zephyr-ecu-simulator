from __future__ import annotations

import socket
from abc import ABC, abstractmethod

from models.driver_inputs import DriveMode

_DRIVE_MODE_MAP = {
    DriveMode.CITY:  0,
    DriveMode.SPORT: 2,
}


class ECUConnection(ABC):

    @abstractmethod
    def send_driver_inputs(self, throttle: int, brake: int) -> None:
        raise NotImplementedError

    @abstractmethod
    def send_drive_mode(self, mode: DriveMode) -> None:
        raise NotImplementedError

    @abstractmethod
    def send_fault_command(self, fault: str, active: bool) -> None:
        raise NotImplementedError

    def send_engine_command(self, start: bool) -> None:
        raise NotImplementedError

    @abstractmethod
    def is_connected(self) -> bool:
        raise NotImplementedError

    def connect(self) -> None:
        pass

    def disconnect(self) -> None:
        pass


class TCPConnection(ECUConnection):

    def __init__(self, host: str = "10.193.161.127", port: int = 5000) -> None:
        self._host = host
        self._port = port
        self._sock: socket.socket | None = None

    def connect(self) -> None:
        if self._sock is not None:
            try:
                self._sock.getpeername()
                return
            except OSError:
                self._sock = None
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

    def send_driver_inputs(self, throttle: int, brake: int) -> None:
        if self._sock is None:
            print("[TCP] Cannot send: not connected")
            return
        try:
            cmds = [
                f"SET_THROTTLE {throttle}\n",
                f"SET_BRAKE {brake}\n",
            ]
            for cmd in cmds:
                print(f"[TCP] Send: {cmd.strip()}")
                self._sock.sendall(cmd.encode())
                resp = self._sock.recv(128)
                print(f"[TCP] Response: {resp.decode(errors='replace').strip()}")
        except OSError as e:
            print(f"[TCP] Send error: {e}")
            self.disconnect()

    def send_drive_mode(self, mode: DriveMode) -> None:
        if self._sock is None:
            print("[TCP] Cannot send mode: not connected")
            return
        mode_val = _DRIVE_MODE_MAP.get(mode, 0)
        try:
            cmd = f"SET_DRIVE_MODE {mode_val}\n"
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

    def send_engine_command(self, start: bool) -> None:
        if self._sock is None:
            print("[TCP] Cannot send engine command: not connected")
            return
        cmd = "ENGINE_START\n" if start else "ENGINE_STOP\n"
        try:
            print(f"[TCP] Send: {cmd.strip()}")
            self._sock.sendall(cmd.encode())
            resp = self._sock.recv(128)
            print(f"[TCP] Response: {resp.decode(errors='replace').strip()}")
        except OSError as e:
            print(f"[TCP] Send error: {e}")
            self.disconnect()


class DummyECUConnection(ECUConnection):

    def __init__(self) -> None:
        self._connected = True

    def send_driver_inputs(self, throttle: int, brake: int) -> None:
        print(f"Throttle: {throttle}")
        print(f"Brake: {brake}")

    def send_drive_mode(self, mode: DriveMode) -> None:
        print(f"Mode: {mode.value}")

    def send_fault_command(self, fault: str, active: bool) -> None:
        print(f"Fault {fault}: {'ON' if active else 'OFF'}")

    def send_engine_command(self, start: bool) -> None:
        print(f"{'Engine START' if start else 'Engine STOP'}")

    def is_connected(self) -> bool:
        return self._connected

    def connect(self) -> None:
        self._connected = True

    def disconnect(self) -> None:
        self._connected = False


class UARTConnection(ECUConnection):

    def __init__(self, port: str, baudrate: int = 115200) -> None:
        self._port = port
        self._baudrate = baudrate
        self._connected = False

    def connect(self) -> None:
        raise NotImplementedError("UART transport not implemented yet.")

    def disconnect(self) -> None:
        self._connected = False

    def send_driver_inputs(self, throttle: int, brake: int) -> None:
        raise NotImplementedError("UART transport not implemented yet.")

    def send_drive_mode(self, mode: DriveMode) -> None:
        raise NotImplementedError("UART transport not implemented yet.")

    def send_fault_command(self, fault: str, active: bool) -> None:
        raise NotImplementedError("UART transport not implemented yet.")

    def is_connected(self) -> bool:
        return self._connected
