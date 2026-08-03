from __future__ import annotations

import time as time_module
from dataclasses import dataclass, field
from typing import Optional

import yaml
from PyQt6.QtCore import QObject, QTimer, pyqtSignal

from communication.ecu_connection import ECUConnection
from models.driver_inputs import DriveMode, DriverInputs


@dataclass
class ScenarioEvent:
    time: float
    action: str
    params: dict = field(default_factory=dict)


@dataclass
class Scenario:
    name: str = "Scenario"
    description: str = ""
    events: list[ScenarioEvent] = field(default_factory=list)

    def to_yaml(self) -> str:
        data = {"name": self.name, "description": self.description, "events": []}
        for ev in self.events:
            entry = {"time": ev.time, "action": ev.action}
            entry.update(ev.params)
            data["events"].append(entry)
        return yaml.dump(data, sort_keys=False, default_flow_style=False,
                         allow_unicode=True)

    @staticmethod
    def from_yaml(path: str) -> Scenario:
        with open(path, "r", encoding="utf-8") as f:
            data = yaml.safe_load(f)
        events = []
        for ev in data.get("events", []):
            ev = dict(ev)
            t = ev.pop("time")
            a = ev.pop("action")
            events.append(ScenarioEvent(time=t, action=a, params=ev))
        return Scenario(
            name=data.get("name", "Scenario"),
            description=data.get("description", ""),
            events=events,
        )


DRIVE_MODE_MAP = {
    "CITY": DriveMode.CITY,
    "SPORT": DriveMode.SPORT,
}

SIGNAL_MAP = {
    "RPM": "RPM",
    "TEMP": "TEMP",
    "VSS": "VSS",
    "OIL_PRESS": "OIL_PRESS",
    "FUEL_LEVEL": "FUEL_LEVEL",
    "BATT_I": "BATT_I",
    "BATT_V": "BATT_V",
    "BATT_SOC": "BATT_SOC",
    "BATT_T": "BATT_T",
}


class ScenarioRunner(QObject):

    status = pyqtSignal(str)
    finished = pyqtSignal()
    extended_requested = pyqtSignal()
    inject_fault_requested = pyqtSignal(str, str, int, float, float)
    stop_fault_requested = pyqtSignal(str)

    def __init__(self, tcp: ECUConnection, driver_inputs: DriverInputs,
                 parent: QObject | None = None):
        super().__init__(parent)
        self._tcp = tcp
        self._inputs = driver_inputs
        self._scenario: Optional[Scenario] = None
        self._timer = QTimer(self)
        self._timer.timeout.connect(self._tick)
        self._start_time = 0.0
        self._idx = 0
        self._running = False

    @property
    def is_running(self) -> bool:
        return self._running

    def load(self, path: str) -> bool:
        try:
            self._scenario = Scenario.from_yaml(path)
            return True
        except Exception as e:
            self.status.emit(f"Erreur chargement scenario : {e}")
            return False

    def start(self) -> None:
        if not self._scenario or not self._scenario.events:
            self.status.emit("Aucun evenement dans le scenario")
            return
        self._idx = 0
        self._start_time = time_module.monotonic()

        ev = self._scenario.events[0]
        if ev.action != "extended_session":
            self.status.emit("Le premier evenement doit etre extended_session")
            return

        self._running = True
        self.status.emit("Demarrage scenario...")
        self.extended_requested.emit()
        current = time_module.monotonic() - self._start_time
        self._idx = self._advance_past(ev, current)
        self._timer.start(100)

    def stop(self) -> None:
        self._running = False
        self._timer.stop()
        self.status.emit("Scenario arrete")
        self.finished.emit()

    def _advance_past(self, ev: ScenarioEvent, current: float) -> int:
        i = self._scenario.events.index(ev)
        while i < len(self._scenario.events) and self._scenario.events[i].time <= current:
            i += 1
        return i

    def _tick(self) -> None:
        if not self._running or not self._scenario:
            return
        current = time_module.monotonic() - self._start_time
        while self._idx < len(self._scenario.events):
            ev = self._scenario.events[self._idx]
            if ev.time > current:
                break
            self._execute(ev)
            self._idx += 1
        if self._idx >= len(self._scenario.events):
            self.status.emit("Scenario termine")
            self._running = False
            self._timer.stop()
            self.finished.emit()

    def _execute(self, ev: ScenarioEvent) -> None:
        p = ev.params
        self.status.emit(f"t={ev.time:.0f}s : {ev.action}")
        if ev.action == "extended_session":
            self.extended_requested.emit()
        elif ev.action == "engine_start":
            self._tcp.send_engine_command(True)
        elif ev.action == "engine_stop":
            self._tcp.send_engine_command(False)
        elif ev.action == "set_input":
            self._inputs.throttle = int(p.get("throttle", 0))
            self._inputs.brake = int(p.get("brake", 0))
            mode_str = p.get("mode", "CITY")
            self._inputs.mode = DRIVE_MODE_MAP.get(mode_str, DriveMode.CITY)
        elif ev.action == "inject_fault":
            signal = SIGNAL_MAP.get(p.get("signal", ""))
            if signal is None:
                self.status.emit(f"Signal inconnu : {p.get('signal')}")
                return
            ftype = p.get("type", "offset")
            duration = int(p.get("duration", 30))
            param1 = float(p.get("param1", 0.0))
            param2 = float(p.get("param2", 0.0))
            self.inject_fault_requested.emit(signal, ftype, duration, param1, param2)
        elif ev.action == "stop_fault":
            signal = p.get("signal", "all")
            if signal == "all":
                for s in SIGNAL_MAP.values():
                    self.stop_fault_requested.emit(s)
            else:
                sig = SIGNAL_MAP.get(signal)
                if sig:
                    self.stop_fault_requested.emit(sig)
        else:
            self.status.emit(f"Action inconnue : {ev.action}")
