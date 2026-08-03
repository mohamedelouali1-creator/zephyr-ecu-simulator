from __future__ import annotations

from PyQt6.QtWidgets import QWidget, QVBoxLayout, QHBoxLayout, QLabel, QFrame
from PyQt6.QtGui import QFont

from ui.gauges import VerticalGauge

DARK_BG = "#121212"
PANEL_BG = "#18191C"
BORDER = "#2A2C30"
TEXT_PRIMARY = "#F1F1F1"
TEXT_SECONDARY = "#9AA0A6"

# Yellow→Orange palette — each gauge gets a unique shade
_BATT_SOC_COLOR  = "#FACC15"  # yellow-400
_BATT_VOLT_COLOR = "#EAB308"  # yellow-500
_BATT_CURR_COLOR = "#F59E0B"  # amber-500
_BATT_TEMP_COLOR = "#F97316"  # orange-500
_BATT_ALERT      = "#EF4444"  # red-500 (alert)
_BATT_LOW        = "#EF4444"  # red for low SOC / low voltage


def _panel_frame() -> QFrame:
    f = QFrame()
    f.setStyleSheet(
        f"QFrame {{ background-color: {PANEL_BG}; border: 1px solid {BORDER}; "
        f"border-radius: 10px; }}"
    )
    return f


class BatteryPanel(QWidget):
    """4 vertical bar gauges for battery: SOC, Voltage, Current, Temperature."""

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)

        root = QVBoxLayout(self)
        root.setContentsMargins(0, 0, 0, 0)
        root.setSpacing(4)

        frame = _panel_frame()
        frame_layout = QVBoxLayout(frame)
        frame_layout.setContentsMargins(8, 4, 8, 4)
        frame_layout.setSpacing(2)

        gauges_row = QHBoxLayout()
        gauges_row.setSpacing(10)

        # SOC gauge: 0-100%, alert below 15%
        self._soc = VerticalGauge(
            minimum=0.0, maximum=100.0,
            label="SOC", unit="%",
            color=_BATT_SOC_COLOR, alert_color=_BATT_LOW,
            alert_threshold=15.0, alert_direction="below",
            value_format="{:.0f}",
        )
        self._soc.setMinimumHeight(180)
        gauges_row.addWidget(self._soc)

        # Voltage gauge: 10-15V, alert below 11.5V
        self._voltage = VerticalGauge(
            minimum=10.0, maximum=15.0,
            label="VOLT", unit="V",
            color=_BATT_VOLT_COLOR, alert_color=_BATT_LOW,
            alert_threshold=11.5, alert_direction="below",
            value_format="{:.2f}",
        )
        self._voltage.setMinimumHeight(180)
        gauges_row.addWidget(self._voltage)

        # Current gauge: -50 to +50A, alert above 45A (overcharge)
        self._current = VerticalGauge(
            minimum=-50.0, maximum=50.0,
            label="CURR", unit="A",
            color=_BATT_CURR_COLOR, alert_color=_BATT_ALERT,
            alert_threshold=45.0, alert_direction="above",
            value_format="{:.1f}",
        )
        self._current.setMinimumHeight(180)
        gauges_row.addWidget(self._current)

        # Temperature gauge: 0-60C, alert above 50C
        self._temp = VerticalGauge(
            minimum=0.0, maximum=60.0,
            label="TEMP", unit="C",
            color=_BATT_TEMP_COLOR, alert_color=_BATT_ALERT,
            alert_threshold=50.0, alert_direction="above",
            value_format="{:.0f}",
        )
        self._temp.setMinimumHeight(180)
        gauges_row.addWidget(self._temp)

        frame_layout.addLayout(gauges_row)
        root.addWidget(frame)

    def update_soc(self, v: float) -> None:
        self._soc.set_value(v)

    def update_voltage(self, v: float) -> None:
        self._voltage.set_value(v)

    def update_current(self, v: float) -> None:
        self._current.set_value(v)

    def update_temp(self, v: float) -> None:
        self._temp.set_value(v)

    def set_disconnected(self) -> None:
        self._soc.set_disconnected()
        self._voltage.set_disconnected()
        self._current.set_disconnected()
        self._temp.set_disconnected()
