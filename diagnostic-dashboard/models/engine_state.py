"""
engine_state.py

Plain data holders for everything the dashboard displays, plus the parsing
helpers that turn a raw ECUResponse (KEY=VALUE fields) into these objects.
"""

from __future__ import annotations

from dataclasses import dataclass, field

# --------------------------------------------------------------------- #
# DTC status byte bit names, in bit-order 0..7 (SAE J2012 / ISO 14229)
# --------------------------------------------------------------------- #
DTC_STATUS_BITS = [
    "TF",    # bit 0 - testFailed
    "TFTC",  # bit 1 - testFailedThisCycle
    "PND",   # bit 2 - pendingDTC
    "CFD",   # bit 3 - confirmedDTC
    "TNS",   # bit 4 - testNotCompletedSinceLastClear
    "TFS",   # bit 5 - testFailedSinceLastClear
    "TNTC",  # bit 6 - testNotCompletedThisCycle
    "MIL",   # bit 7 - warningIndicatorRequested
]

# Known DTC codes -> human readable name, in the fixed display order.
DTC_CATALOG = {
    0x000190: "P0190 - Fuel Rail Pressure Sensor Circuit",
    0x000500: "P0500 - Vehicle Speed Sensor Malfunction",
    0x000461: "P0461 - Fuel Level Sensor Circuit Range/Performance",
    0x000520: "P0520 - Engine Oil Pressure Sensor/Switch Circuit",
    0x021900: "P0219 - Engine Overspeed Condition",
    0x021700: "P0217 - Engine Coolant Over Temperature Condition",
}

# Short functional descriptions for each DTC
DTC_DESCRIPTIONS = {
    0x000190: "Fuel rail pressure reading is out of expected range or sensor circuit fault detected.",
    0x000500: "Vehicle speed signal is missing, erratic, or outside the expected operating range.",
    0x000461: "Fuel level reading is stuck, erratic, or out of the sensor's performance range.",
    0x000520: "Engine oil pressure is below the safe operating threshold or sensor circuit fault.",
    0x021900: "Engine RPM has exceeded the maximum safe operating limit (over-rev detected).",
    0x021700: "Engine coolant temperature has exceeded the maximum safe threshold.",
}

SESSION_NAMES = {
    0x01: "DEFAULT",
    0x02: "PROGRAMMING",
    0x03: "EXTENDED",
}

DRIVE_MODE_NAMES = {
    0: "CITY",
    1: "HIGHWAY",
    2: "SPORT",
}


def _to_float(raw: dict, key: str, default: float = 0.0) -> float:
    try:
        return float(raw[key])
    except (KeyError, ValueError):
        return default


def _to_int(raw: dict, key: str, default: int = 0, base: int = 10) -> int:
    try:
        value = raw[key]
        if value.lower().startswith("0x"):
            return int(value, 16)
        return int(value, base)
    except (KeyError, ValueError):
        return default


@dataclass
class EngineState:
    rpm: float = 0.0
    speed: float = 0.0
    temp: float = 0.0
    fuel: float = 0.0
    oil_press: float = 0.0
    gear: int = 0
    mode: int = 0
    throttle: float = 0.0
    brake: float = 0.0
    session: int = 0x01
    security: int = 0

    valid: bool = False  # False when connection is lost -> UI shows "--"

    @property
    def mode_name(self) -> str:
        return DRIVE_MODE_NAMES.get(self.mode, "UNKNOWN")

    @property
    def session_name(self) -> str:
        return SESSION_NAMES.get(self.session, f"0x{self.session:02X}")

    @property
    def is_unlocked(self) -> bool:
        return self.security == 1

    @staticmethod
    def from_fields(raw: dict) -> "EngineState":
        return EngineState(
            rpm=_to_float(raw, "RPM"),
            speed=_to_float(raw, "SPEED"),
            temp=_to_float(raw, "TEMP"),
            fuel=_to_float(raw, "FUEL"),
            oil_press=_to_float(raw, "OIL_PRESS"),
            gear=_to_int(raw, "GEAR"),
            mode=_to_int(raw, "MODE"),
            throttle=_to_float(raw, "THROTTLE"),
            brake=_to_float(raw, "BRAKE"),
            session=_to_int(raw, "SESSION"),
            security=_to_int(raw, "SECURITY"),
            valid=True,
        )

    @staticmethod
    def disconnected() -> "EngineState":
        return EngineState(valid=False)


@dataclass
class DTCEntry:
    code: int
    status: int

    @property
    def name(self) -> str:
        return DTC_CATALOG.get(self.code, f"0x{self.code:06X} - Unknown")

    @property
    def description(self) -> str:
        return DTC_DESCRIPTIONS.get(self.code, "No description available.")

    @property
    def code_label(self) -> str:
        # Show as Pxxxx short label if it maps to a known name, else raw hex.
        name = DTC_CATALOG.get(self.code)
        if name:
            return name.split(" - ")[0]
        return f"0x{self.code:06X}"

    @property
    def bits(self) -> list[bool]:
        return [bool(self.status & (1 << i)) for i in range(8)]

    @property
    def is_confirmed(self) -> bool:
        return bool(self.status & (1 << 3))  # CFD

    @property
    def is_pending(self) -> bool:
        return bool(self.status & (1 << 0)) or bool(self.status & (1 << 2))  # TF or PND

    @property
    def led_color(self) -> str:
        if self.status == 0x00:
            return "green"
        if self.is_confirmed:
            return "red"
        if self.is_pending:
            return "yellow"
        return "green"


def parse_dtc_line(raw_data: str) -> list[DTCEntry]:
    """Parse a 'DTC=0x000190 STATUS=0x29 DTC=0x000500 STATUS=0x00 ...' line
    into an ordered list of DTCEntry, in the fixed catalog order.
    """
    tokens = raw_data.split()
    pairs: list[DTCEntry] = []
    pending_code = None
    for token in tokens:
        if "=" not in token:
            continue
        key, _, value = token.partition("=")
        if key == "DTC":
            pending_code = int(value, 16)
        elif key == "STATUS" and pending_code is not None:
            pairs.append(DTCEntry(code=pending_code, status=int(value, 16)))
            pending_code = None

    by_code = {entry.code: entry for entry in pairs}
    ordered: list[DTCEntry] = []
    for code in DTC_CATALOG:
        if code in by_code:
            ordered.append(by_code[code])
        else:
            ordered.append(DTCEntry(code=code, status=0x00))
    return ordered


@dataclass
class ConnectionStats:
    connected: bool = False
    last_update: str = "--:--:--.---"
    cycle_count: int = 0
    consecutive_failures: int = 0
