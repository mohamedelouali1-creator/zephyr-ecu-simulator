from __future__ import annotations

from PyQt6.QtCore import Qt, pyqtSignal
from PyQt6.QtGui import QFont
from PyQt6.QtWidgets import (
    QWidget,
    QVBoxLayout,
    QHBoxLayout,
    QLabel,
    QFrame,
    QGridLayout,
    QSizePolicy,
    QTextEdit,
)

from models.engine_state import EngineState, DTCEntry, DTC_CATALOG
from ui.gauges import RoundGauge, VerticalGauge
from ui.dtc_panel import DTCPanel
from ui.session_bar import SystemPanel, WriteDataPanel, VehicleInfoWidget

DARK_BG = "#121212"
PANEL_BG = "#18191C"
BORDER = "#2A2C30"
TEXT_PRIMARY = "#F1F1F1"
TEXT_SECONDARY = "#9AA0A6"

_DIAG_BUTTON_STYLE = """
QPushButton {
    background-color: #202226;
    color: """ + TEXT_PRIMARY + """;
    border: 1px solid """ + BORDER + """;
    border-radius: 6px;
    padding: 10px 18px;
    font-size: 12px;
    font-weight: 600;
}
QPushButton:hover { background-color: #26282D; border-color: #3B82F6; }
QPushButton:pressed { background-color: #1B1D21; }
QPushButton:disabled { color: """ + TEXT_SECONDARY + """; background-color: #1A1B1E; }
"""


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


class DoipLogPanel(QFrame):
    LOG_BG = "#0D0E10"
    LOG_FONT = "JetBrains Mono, Iosevka Term, monospace"

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)
        self.setObjectName("doipLogPanel")
        self.setFixedHeight(160)
        self.setStyleSheet(
            f"""
            #doipLogPanel {{
                background-color: {PANEL_BG};
                border: 1px solid {BORDER};
                border-radius: 8px;
            }}
            """
        )
        layout = QVBoxLayout(self)
        layout.setContentsMargins(10, 8, 10, 8)
        layout.setSpacing(4)

        header = QLabel("DOIP LOG")
        header.setStyleSheet(
            f"color: {TEXT_SECONDARY}; font-size: 9px; font-weight: 700; letter-spacing: 1px; background: transparent;"
        )
        layout.addWidget(header)

        self._log = QTextEdit()
        self._log.setReadOnly(True)
        self._log.setVerticalScrollBarPolicy(Qt.ScrollBarPolicy.ScrollBarAlwaysOn)
        self._log.setStyleSheet(
            f"""
            QTextEdit {{
                background-color: {self.LOG_BG};
                color: {TEXT_PRIMARY};
                border: 1px solid {BORDER};
                border-radius: 6px;
                padding: 6px 8px;
                font-family: {self.LOG_FONT};
                font-size: 11px;
            }}
            """
        )
        layout.addWidget(self._log, 1)

    def append(self, msg: str) -> None:
        scrollbar = self._log.verticalScrollBar()
        at_bottom = scrollbar.value() >= scrollbar.maximum() - 8
        self._log.append(msg)
        if at_bottom:
            scrollbar.setValue(scrollbar.maximum())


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

        self._conn_indicator = QLabel()
        self._conn_indicator.setFixedSize(8, 8)
        self._conn_indicator.setStyleSheet(
            "background-color: #EF4444; border-radius: 4px;"
        )
        layout.addWidget(self._conn_indicator)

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
            self._conn_indicator.setStyleSheet(
                "background-color: #22C55E; border-radius: 4px;"
            )
            self._conn_label.setText("Connected")
        else:
            self._conn_indicator.setStyleSheet(
                "background-color: #EF4444; border-radius: 4px;"
            )
            self._conn_label.setText("Disconnected - reconnecting...")

    def set_last_update(self, text: str) -> None:
        self._updated_label.setText(f"Updated: {text}")

    def set_cycle_count(self, count: int) -> None:
        self._cycle_label.setText(f"Cycle #{count}")


class DiagnosticTab(QWidget):
    default_clicked = pyqtSignal()
    extended_clicked = pyqtSignal()
    programming_clicked = pyqtSignal()
    unlock_clicked = pyqtSignal()
    reset_clicked = pyqtSignal()
    clear_dtc_clicked = pyqtSignal()

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)
        self.setStyleSheet(f"background-color: {DARK_BG};")

        outer_layout = QVBoxLayout(self)
        outer_layout.setContentsMargins(0, 0, 0, 0)
        outer_layout.setSpacing(0)

        content = QWidget()
        content_layout = QGridLayout(content)
        content_layout.setContentsMargins(16, 16, 16, 8)
        content_layout.setHorizontalSpacing(16)
        content_layout.setVerticalSpacing(16)
        content_layout.setColumnStretch(0, 3)
        content_layout.setColumnStretch(1, 5)
        content_layout.setColumnStretch(2, 3)

        left_col = _panel_frame()
        left_layout = QVBoxLayout(left_col)
        left_layout.setContentsMargins(16, 16, 16, 16)
        left_layout.setSpacing(16)

        self.tach = RoundGauge(
            minimum=0, maximum=7000, unit="RPM", redline=5000,
            major_step=1000, value_format="{:.0f}", color="#F1F1F1",
            redline_color="#EF4444",
        )
        self.speedo = RoundGauge(
            minimum=0, maximum=240, unit="km/h",
            major_step=40, value_format="{:.0f}", color="#F1F1F1",
        )
        left_layout.addWidget(self._titled(self.tach, "TACHOMETER"))
        left_layout.addWidget(self._titled(self.speedo, "SPEEDOMETER"))
        self.tach.set_disconnected()
        self.speedo.set_disconnected()

        center_col = QWidget()
        center_layout = QVBoxLayout(center_col)
        center_layout.setContentsMargins(0, 0, 0, 0)
        center_layout.setSpacing(16)

        secondary_panel = _panel_frame()
        secondary_layout = QHBoxLayout(secondary_panel)
        secondary_layout.setContentsMargins(16, 16, 16, 16)
        secondary_layout.setSpacing(12)

        self.temp_gauge = VerticalGauge(
            minimum=0, maximum=200, label="ENGINE TEMP", unit="\u00b0C",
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

        center_layout.addWidget(secondary_panel, 5)

        self.vehicle_info = VehicleInfoWidget()
        self.vehicle_info.setObjectName("vehicleInfo")
        self.vehicle_info.setStyleSheet(
            f"""
            #vehicleInfo {{
                background-color: {PANEL_BG};
                border: 1px solid {BORDER};
                border-radius: 10px;
                padding: 12px 14px;
            }}
            QLabel {{ background: transparent; }}
            """
        )
        center_layout.addWidget(self.vehicle_info)

        self.write_panel = WriteDataPanel()
        center_layout.addWidget(self.write_panel, 3)

        right_col = QWidget()
        right_layout = QVBoxLayout(right_col)
        right_layout.setContentsMargins(0, 0, 0, 0)
        right_layout.setSpacing(16)

        self.system_panel = SystemPanel()
        right_layout.addWidget(self.system_panel, 3)

        dtc_frame = _panel_frame()
        dtc_layout = QVBoxLayout(dtc_frame)
        dtc_layout.setContentsMargins(16, 16, 16, 16)
        initial_entries = [DTCEntry(code=code, status=0x00) for code in DTC_CATALOG]
        self.dtc_panel = DTCPanel(initial_entries)
        self.dtc_panel.set_disconnected()
        dtc_layout.addWidget(self.dtc_panel)
        right_layout.addWidget(dtc_frame, 5)

        self.system_panel.default_clicked.connect(self.default_clicked.emit)
        self.system_panel.extended_clicked.connect(self.extended_clicked.emit)
        self.system_panel.programming_clicked.connect(self.programming_clicked.emit)
        self.system_panel.unlock_clicked.connect(self.unlock_clicked.emit)
        self.system_panel.reset_clicked.connect(self.reset_clicked.emit)
        self.system_panel.clear_dtc_clicked.connect(self.clear_dtc_clicked.emit)

        content_layout.addWidget(left_col, 0, 0)
        content_layout.addWidget(center_col, 0, 1)
        content_layout.addWidget(right_col, 0, 2)

        outer_layout.addWidget(content, 1)

        self.status_bar_widget = StatusBar()
        outer_layout.addWidget(self.status_bar_widget)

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
        self.system_panel.update_state(state)
        self.vehicle_info.update_state(state)

    def update_dtcs(self, entries: list[DTCEntry]) -> None:
        self.dtc_panel.update_entries(entries)

    def set_dtcs_disconnected(self) -> None:
        self.dtc_panel.set_disconnected()

    def update_connection(self, connected: bool) -> None:
        self.status_bar_widget.set_connected(connected)
        self.system_panel.set_buttons_enabled(connected)

    def set_last_update(self, text: str) -> None:
        self.status_bar_widget.set_last_update(text)

    def set_cycle_count(self, count: int) -> None:
        self.status_bar_widget.set_cycle_count(count)

    def set_session_countdown(self, seconds_left: float) -> None:
        self.system_panel.set_countdown(seconds_left)

    def set_transition_status(self, text: str, is_error: bool = False) -> None:
        self.system_panel.set_transition_status(text, is_error)
