"""
models/driver_inputs.py

Holds the single source of truth for the three values the dashboard is
allowed to send to the ECU: throttle position, brake position and drive
mode. The UI layer never mutates raw variables directly -- it always goes
through this model so that every change is validated, clamped and
broadcast via Qt signals to whoever needs to react (status panel,
communication layer, etc).
"""

from __future__ import annotations

from enum import Enum

from PyQt6.QtCore import QObject, pyqtSignal


class DriveMode(str, Enum):
    """Supported driving modes."""

    CITY = "CITY"
    SPORT = "SPORT"


class DriverInputs(QObject):
    """
    Central state object for driver inputs.

    Signals
    -------
    throttle_changed(int)
        Emitted whenever the throttle value changes, carries 0-100.
    brake_changed(int)
        Emitted whenever the brake value changes, carries 0-100.
    mode_changed(DriveMode)
        Emitted whenever the drive mode changes.
    inputs_changed(int, int, DriveMode)
        Emitted after ANY of the above changes, carries the full,
        up-to-date state. This is the signal the communication layer
        should listen to, since the ECU always wants the complete
        picture rather than a single field.
    """

    throttle_changed = pyqtSignal(int)
    brake_changed = pyqtSignal(int)
    mode_changed = pyqtSignal(DriveMode)
    inputs_changed = pyqtSignal(int, int, DriveMode)

    def __init__(self, parent: QObject | None = None) -> None:
        super().__init__(parent)
        self._throttle: int = 0
        self._brake: int = 0
        self._mode: DriveMode = DriveMode.CITY

    # ------------------------------------------------------------------ #
    # Properties
    # ------------------------------------------------------------------ #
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

    # ------------------------------------------------------------------ #
    # Convenience helpers
    # ------------------------------------------------------------------ #
    def toggle_mode(self) -> None:
        """Flip between CITY and SPORT."""
        self.mode = DriveMode.SPORT if self._mode == DriveMode.CITY else DriveMode.CITY

    def _emit_full_state(self) -> None:
        self.inputs_changed.emit(self._throttle, self._brake, self._mode)


def _clamp(value: int, low: int = 0, high: int = 100) -> int:
    return max(low, min(high, value))
