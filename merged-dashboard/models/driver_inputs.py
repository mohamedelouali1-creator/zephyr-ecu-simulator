from __future__ import annotations

from enum import Enum

from PyQt6.QtCore import QObject, pyqtSignal


class DriveMode(str, Enum):
    CITY = "CITY"
    SPORT = "SPORT"


class DriverInputs(QObject):

    throttle_changed = pyqtSignal(int)
    brake_changed = pyqtSignal(int)
    mode_changed = pyqtSignal(DriveMode)
    inputs_changed = pyqtSignal(int, int, DriveMode)

    def __init__(self, parent: QObject | None = None) -> None:
        super().__init__(parent)
        self._throttle: int = 0
        self._brake: int = 0
        self._mode: DriveMode = DriveMode.CITY

    @property
    def throttle(self) -> int:
        return self._throttle

    @throttle.setter
    def throttle(self, value: int) -> None:
        clamped = _clamp(value)
        if clamped == self._throttle:
            return
        self._throttle = clamped
        self.throttle_changed.emit(self._throttle)
        self._emit_full_state()

    @property
    def brake(self) -> int:
        return self._brake

    @brake.setter
    def brake(self, value: int) -> None:
        clamped = _clamp(value)
        if clamped == self._brake:
            return
        self._brake = clamped
        self.brake_changed.emit(self._brake)
        self._emit_full_state()

    @property
    def mode(self) -> DriveMode:
        return self._mode

    @mode.setter
    def mode(self, value: DriveMode) -> None:
        if value == self._mode:
            return
        self._mode = value
        self.mode_changed.emit(self._mode)
        self._emit_full_state()

    def toggle_mode(self) -> None:
        self.mode = DriveMode.SPORT if self._mode == DriveMode.CITY else DriveMode.CITY

    def _emit_full_state(self) -> None:
        self.inputs_changed.emit(self._throttle, self._brake, self._mode)


def _clamp(value: int, low: int = 0, high: int = 100) -> int:
    return max(low, min(high, value))
