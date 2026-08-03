from __future__ import annotations

from dataclasses import dataclass, field
from typing import Optional


@dataclass
class FreezeFrame:
    dtc_code: int = 0
    status: int = 0
    rpm: int = 0
    coolant_temp: float = 0.0
    vehicle_speed: float = 0.0
    oil_pressure: float = 0.0
    fuel_level: int = 0
    throttle: int = 0
    brake: int = 0
    battery_soc: float = 0.0
    battery_voltage: float = 0.0
    battery_current: float = 0.0
    battery_temp: float = 0.0
    timestamp_s: int = 0       # ECU uptime at capture moment
    ecu_current_uptime: int = 0  # ECU uptime at response moment
    pc_receive_time: float = 0.0  # time.time() when response was received

DTC_STATUS_BITS = [
    "TF",
    "TFTC",
    "PND",
    "CFD",
    "TNS",
    "TFS",
    "TNTC",
    "MIL",
]

DTC_CATALOG = {
    0x000500: "P0500 - Vehicle Speed Sensor Malfunction",
    0x000461: "P0461 - Fuel Level Sensor Circuit Range/Performance",
    0x000520: "P0520 - Engine Oil Pressure Sensor/Switch Circuit",
    0x021900: "P0219 - Engine Overspeed Condition",
    0x021700: "P0217 - Engine Coolant Over Temperature Condition",
    0x000621: "P0621 - Battery Current Sensor Fault",
    0x000622: "P0622 - Battery Voltage Sensor Fault",
    0x000623: "P0623 - Battery State of Charge Sensor Fault",
    0x000624: "P0624 - Battery Temperature Sensor Fault",
}

DTC_DESCRIPTIONS = {
    0x000190: "Fuel rail pressure reading is out of expected range or sensor circuit fault detected.",
    0x000500: "Vehicle speed signal is missing, erratic, or outside the expected operating range.",
    0x000461: "Fuel level reading is stuck, erratic, or out of the sensor's performance range.",
    0x000520: "Engine oil pressure is below the safe operating threshold or sensor circuit fault.",
    0x021900: "Engine RPM has exceeded the maximum safe operating limit (over-rev detected).",
    0x021700: "Engine coolant temperature has exceeded the maximum safe threshold.",
    0x000621: "Battery current sensor reads zero while engine is running — open circuit or sensor fault.",
    0x000622: "Battery voltage sensor reads zero — impossible under normal conditions.",
    0x000623: "Battery state-of-charge is critically low (< 5%).",
    0x000624: "Battery temperature sensor reads near zero — sensor fault in warm environment.",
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

    vin: str = ""
    version: str = ""

    valid: bool = False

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
            vin=raw.get("VIN", "").strip(),
            version=raw.get("VERSION", "").strip(),
            valid=True,
        )

    @staticmethod
    def disconnected() -> "EngineState":
        return EngineState(valid=False)


@dataclass
class DTCEntry:
    code: int
    status: int
    freeze_frame: Optional[FreezeFrame] = None

    @property
    def name(self) -> str:
        return DTC_CATALOG.get(self.code, f"0x{self.code:06X} - Unknown")

    @property
    def description(self) -> str:
        return DTC_DESCRIPTIONS.get(self.code, "No description available.")

    @property
    def code_label(self) -> str:
        name = DTC_CATALOG.get(self.code)
        if name:
            return name.split(" - ")[0]
        return f"0x{self.code:06X}"

    @property
    def bits(self) -> list[bool]:
        return [bool(self.status & (1 << i)) for i in range(8)]

    @property
    def is_confirmed(self) -> bool:
        return bool(self.status & (1 << 3))

    @property
    def is_pending(self) -> bool:
        return bool(self.status & (1 << 0)) or bool(self.status & (1 << 2))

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


def parse_freeze_frame(raw_data: str) -> Optional[FreezeFrame]:
    tokens = raw_data.split()
    fields = {}
    for token in tokens:
        if "=" not in token:
            continue
        k, _, v = token.partition("=")
        fields[k] = v
    if not fields:
        return None
    try:
        return FreezeFrame(
            dtc_code=int(fields.get("DTC", "0"), 16),
            status=int(fields.get("STATUS", "0"), 16),
            rpm=int(fields.get("RPM", "0")),
            coolant_temp=float(fields.get("TEMP", "0")),
            vehicle_speed=float(fields.get("SPEED", "0")),
            oil_pressure=float(fields.get("OIL", "0")),
            fuel_level=int(fields.get("FUEL", "0")),
            throttle=int(fields.get("THROTTLE", "0")),
            brake=int(fields.get("BRAKE", "0")),
            battery_soc=float(fields.get("SOC", "0")),
            battery_voltage=float(fields.get("VOLT", "0")),
            battery_current=float(fields.get("CURR", "0")),
            battery_temp=float(fields.get("BTEMP", "0")),
            timestamp_s=int(fields.get("TS", "0")),
            ecu_current_uptime=int(fields.get("ECU_UPTIME", "0")),
        )
    except (ValueError, TypeError):
        return None


@dataclass
class ConnectionStats:
    connected: bool = False
    last_update: str = "--:--:--.---"
    cycle_count: int = 0
    consecutive_failures: int = 0
