"""
dashboard.py

Top-level QMainWindow. Pure presentation: it owns the widgets and exposes
update_*() methods plus the SessionBar's action signals (re-exposed here
for convenience). All socket I/O and timers live in main.py's polling
worker -- this class never imports ecu_bridge.
"""

from __future__ import annotations

from PyQt6.QtCore import Qt, pyqtSignal
from PyQt6.QtGui import QFont
from PyQt6.QtWidgets import (
    QMainWindow,
    QWidget,
    QVBoxLayout,
    QHBoxLayout,
    QLabel,
    QFrame,
    QGridLayout,
    QSizePolicy,
)

from models.engine_state import EngineState, DTCEntry, DTC_CATALOG
from ui.gauges import RoundGauge, VerticalGauge
from ui.dtc_panel import DTCPanel
from ui.session_bar import SessionBar

DARK_BG = "#121212"
PANEL_BG = "#18191C"
BORDER = "#2A2C30"
TEXT_PRIMARY = "#F1F1F1"
TEXT_SECONDARY = "#9AA0A6"


def _panel_frame() -> QFrame:
    frame = QFrame()
    frame.setObjectName("panel")
    frame.setStyleSheet(
        f"""
        #panel {{
            background-color: {PANEL_BG};
            border: 1px solid {BORDER};
            border-radius: 10px;
        }}
        """
    )
    return frame


class StatusBar(QFrame):
    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)
        self.setObjectName("statusBar")
        self.setFixedHeight(32)
        self.setStyleSheet(
            f"""
            #statusBar {{
                background-color: {PANEL_BG};
                border-top: 1px solid {BORDER};
            }}
            QLabel {{ background: transparent; color: {TEXT_SECONDARY}; font-size: 11px; }}
            """
        )
        layout = QHBoxLayout(self)
        layout.setContentsMargins(14, 4, 14, 4)

        self._conn_dot = QLabel("\u25CF")
        self._conn_dot.setStyleSheet("color: #EF4444; font-size: 13px;")
        layout.addWidget(self._conn_dot)

        self._conn_label = QLabel("Disconnected")
        layout.addWidget(self._conn_label)

        layout.addStretch(1)

        self._updated_label = QLabel("Updated: --:--:--.---")
        layout.addWidget(self._updated_label)

        layout.addStretch(1)

        self._cycle_label = QLabel("Cycle #0")
        layout.addWidget(self._cycle_label)

    def set_connected(self, connected: bool) -> None:
        if connected:
            self._conn_dot.setStyleSheet("color: #22C55E; font-size: 13px;")
            self._conn_label.setText("Connected")
        else:
            self._conn_dot.setStyleSheet("color: #EF4444; font-size: 13px;")
            self._conn_label.setText("Disconnected - reconnecting...")

    def set_last_update(self, text: str) -> None:
        self._updated_label.setText(f"Updated: {text}")

    def set_cycle_count(self, count: int) -> None:
        self._cycle_label.setText(f"Cycle #{count}")


class DiagnosticDashboard(QMainWindow):
    # Re-exposed session/security action signals
    default_clicked = pyqtSignal()
    extended_clicked = pyqtSignal()
    unlock_clicked = pyqtSignal()
    reset_clicked = pyqtSignal()
    clear_dtc_clicked = pyqtSignal()
    closing = pyqtSignal()

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)
        self.setWindowTitle("ECU Diagnostic Dashboard")
        self.setMinimumSize(1280, 800)
        self.setStyleSheet(f"QMainWindow {{ background-color: {DARK_BG}; }}")

        central = QWidget()
        central.setStyleSheet(f"background-color: {DARK_BG};")
        outer_layout = QVBoxLayout(central)
        outer_layout.setContentsMargins(0, 0, 0, 0)
        outer_layout.setSpacing(0)

        content = QWidget()
        content_layout = QGridLayout(content)
        content_layout.setContentsMargins(16, 16, 16, 8)
        content_layout.setHorizontalSpacing(16)
        content_layout.setVerticalSpacing(16)
        content_layout.setColumnStretch(0, 3)
        content_layout.setColumnStretch(1, 4)
        content_layout.setColumnStretch(2, 3)

        # -- Column 1: RPM + Speed round gauges --------------------------
        left_col = _panel_frame()
        left_layout = QVBoxLayout(left_col)
        left_layout.setContentsMargins(16, 16, 16, 16)
        left_layout.setSpacing(16)

        self.tach = RoundGauge(
            minimum=0,
            maximum=7000,
            unit="RPM",
            redline=5000,
            major_step=1000,
            value_format="{:.0f}",
            color="#F1F1F1",
            redline_color="#EF4444",
        )
        self.speedo = RoundGauge(
            minimum=0,
            maximum=240,
            unit="km/h",
            major_step=40,
            value_format="{:.0f}",
            color="#F1F1F1",
        )
        left_layout.addWidget(self._titled(self.tach, "TACHOMETER"))
        left_layout.addWidget(self._titled(self.speedo, "SPEEDOMETER"))
        self.tach.set_disconnected()
        self.speedo.set_disconnected()

        # -- Column 2: secondary gauges + vehicle info + session --------
        center_col = QWidget()
        center_layout = QVBoxLayout(center_col)
        center_layout.setContentsMargins(0, 0, 0, 0)
        center_layout.setSpacing(16)

        secondary_panel = _panel_frame()
        secondary_layout = QHBoxLayout(secondary_panel)
        secondary_layout.setContentsMargins(16, 16, 16, 16)
        secondary_layout.setSpacing(12)

        self.temp_gauge = VerticalGauge(
            minimum=40, maximum=130, label="ENGINE TEMP", unit="\u00b0C",
            color="#F97316", alert_color="#EF4444", alert_threshold=110,
            alert_direction="above", value_format="{:.0f}",
        )
        self.fuel_gauge = VerticalGauge(
            minimum=0, maximum=100, label="FUEL LEVEL", unit="%",
            color="#22C55E", alert_color="#EAB308", alert_threshold=15,
            alert_direction="below", value_format="{:.0f}",
        )
        self.oil_gauge = VerticalGauge(
            minimum=0, maximum=5.0, label="OIL PRESSURE", unit="bar",
            color="#3B82F6", alert_color="#EF4444", alert_threshold=0.5,
            alert_direction="below", value_format="{:.1f}",
        )
        for gauge in (self.temp_gauge, self.fuel_gauge, self.oil_gauge):
            secondary_layout.addWidget(gauge)

        for gauge in (self.temp_gauge, self.fuel_gauge, self.oil_gauge):
            gauge.set_disconnected()

        center_layout.addWidget(secondary_panel, 3)

        self.session_bar = SessionBar()
        center_layout.addWidget(self.session_bar, 4)

        self.session_bar.default_clicked.connect(self.default_clicked.emit)
        self.session_bar.extended_clicked.connect(self.extended_clicked.emit)
        self.session_bar.unlock_clicked.connect(self.unlock_clicked.emit)
        self.session_bar.reset_clicked.connect(self.reset_clicked.emit)
        self.session_bar.clear_dtc_clicked.connect(self.clear_dtc_clicked.emit)

        # -- Column 3: DTC panel -----------------------------------------
        right_col = _panel_frame()
        right_layout = QVBoxLayout(right_col)
        right_layout.setContentsMargins(16, 16, 16, 16)

        initial_entries = [DTCEntry(code=code, status=0x00) for code in DTC_CATALOG]
        self.dtc_panel = DTCPanel(initial_entries)
        self.dtc_panel.set_disconnected()
        right_layout.addWidget(self.dtc_panel)

        content_layout.addWidget(left_col, 0, 0)
        content_layout.addWidget(center_col, 0, 1)
        content_layout.addWidget(right_col, 0, 2)

        outer_layout.addWidget(content, 1)

        self.status_bar_widget = StatusBar()
        outer_layout.addWidget(self.status_bar_widget)

        self.setCentralWidget(central)

    @staticmethod
    def _titled(widget: QWidget, title: str) -> QWidget:
        container = QWidget()
        layout = QVBoxLayout(container)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.setSpacing(6)

        label = QLabel(title)
        label.setAlignment(Qt.AlignmentFlag.AlignCenter)
        label.setStyleSheet(
            f"color: {TEXT_SECONDARY}; font-size: 10px; font-weight: 700; letter-spacing: 1px;"
        )
        layout.addWidget(label)

        widget.setSizePolicy(QSizePolicy.Policy.Expanding, QSizePolicy.Policy.Expanding)
        layout.addWidget(widget, 1)
        return container

    # -- public update API used by the polling worker's signal handlers --
    def update_engine_state(self, state: EngineState) -> None:
        if not state.valid:
            self.tach.set_disconnected()
            self.speedo.set_disconnected()
            self.temp_gauge.set_disconnected()
            self.fuel_gauge.set_disconnected()
            self.oil_gauge.set_disconnected()
        else:
            self.tach.set_value(state.rpm)
            self.speedo.set_value(state.speed)
            self.temp_gauge.set_value(state.temp)
            self.fuel_gauge.set_value(state.fuel)
            self.oil_gauge.set_value(state.oil_press)
        self.session_bar.update_state(state)

    def update_dtcs(self, entries: list[DTCEntry]) -> None:
        self.dtc_panel.update_entries(entries)

    def set_dtcs_disconnected(self) -> None:
        self.dtc_panel.set_disconnected()

    def update_connection(self, connected: bool) -> None:
        self.status_bar_widget.set_connected(connected)
        self.session_bar.set_buttons_enabled(connected)

    def set_last_update(self, text: str) -> None:
        self.status_bar_widget.set_last_update(text)

    def set_cycle_count(self, count: int) -> None:
        self.status_bar_widget.set_cycle_count(count)

    def set_session_countdown(self, seconds_left: float) -> None:
        self.session_bar.set_countdown(seconds_left)

    def set_transition_status(self, text: str, is_error: bool = False) -> None:
        self.session_bar.set_transition_status(text, is_error)

    def closeEvent(self, event) -> None:  # noqa: N802 (Qt override)
        self.closing.emit()
        super().closeEvent(event)
