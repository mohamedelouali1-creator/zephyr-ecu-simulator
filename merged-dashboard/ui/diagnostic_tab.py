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
    QPushButton,
    QDoubleSpinBox,
)

from models.engine_state import EngineState
from ui.gauges import RoundGauge, VerticalGauge
from ui.session_bar import SystemPanel, VehicleInfoWidget
from ui.battery_panel import BatteryPanel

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

    def __init__(self, inject_fault_cb=None, parent: QWidget | None = None):
        super().__init__(parent)
        self._inject_fault_cb = inject_fault_cb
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
            redline_color="#EF4444", value_scale=0.86,
        )
        self.speedo = RoundGauge(
            minimum=0, maximum=240, unit="km/h",
            major_step=40, value_format="{:.0f}", color="#F1F1F1",
            value_scale=0.86,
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

        center_layout.addWidget(secondary_panel, 1)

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

        self.battery_panel = BatteryPanel()
        center_layout.addWidget(self.battery_panel, 1)

        right_col = QWidget()
        right_layout = QVBoxLayout(right_col)
        right_layout.setContentsMargins(0, 0, 0, 0)
        right_layout.setSpacing(16)

        self.system_panel = SystemPanel()
        right_layout.addWidget(self.system_panel, 3)

        fault_frame = _panel_frame()
        fault_layout = QVBoxLayout(fault_frame)
        fault_layout.setContentsMargins(16, 16, 16, 16)
        fault_layout.setSpacing(8)

        fault_title = QLabel("FAULT INJECTION")
        fault_title.setStyleSheet(
            f"color: {TEXT_SECONDARY}; font-size: 11px; font-weight: 700; letter-spacing: 1px;"
        )
        fault_layout.addWidget(fault_title)

        sig_label = QLabel("Signal")
        sig_label.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 10px; font-weight: 600;")
        fault_layout.addWidget(sig_label)

        sig_grid = QGridLayout()
        sig_grid.setHorizontalSpacing(6)
        sig_grid.setVerticalSpacing(4)
        faults = [
            ("RPM", "RPM"), ("TEMP", "Temp"), ("VSS", "VSS"),
            ("FUEL_LEVEL", "Fuel"), ("OIL_PRESS", "Oil"),
            ("BATT_I", "Batt I"), ("BATT_V", "Batt V"),
            ("BATT_SOC", "Batt SOC"), ("BATT_T", "Batt T"),
        ]
        self._fault_sig_buttons = {}
        self._selected_signal = None
        for i, (key, label) in enumerate(faults):
            btn = QPushButton(label)
            btn.setCheckable(True)
            btn.setMinimumHeight(30)
            btn.setFont(QFont("Segoe UI", 9, QFont.Weight.DemiBold))
            btn.setCursor(Qt.CursorShape.PointingHandCursor)
            btn.clicked.connect(lambda checked, k=key: self._select_signal(k))
            self._fault_sig_buttons[key] = btn
            sig_grid.addWidget(btn, i // 3, i % 3)
        fault_layout.addLayout(sig_grid)

        type_label = QLabel("Type")
        type_label.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 10px; font-weight: 600;")
        fault_layout.addWidget(type_label)

        type_grid = QGridLayout()
        type_grid.setHorizontalSpacing(6)
        type_grid.setVerticalSpacing(4)
        types = [
            ("zero", "Zero"), ("stuck", "Stuck"), ("offset", "Offset"),
            ("noise", "Noise"), ("oscillate", "Oscillate"),
        ]
        self._fault_type_buttons = {}
        self._selected_type = "zero"
        for i, (key, label) in enumerate(types):
            btn = QPushButton(label)
            btn.setCheckable(True)
            btn.setMinimumHeight(30)
            btn.setFont(QFont("Segoe UI", 9, QFont.Weight.DemiBold))
            btn.setCursor(Qt.CursorShape.PointingHandCursor)
            btn.clicked.connect(lambda checked, k=key: self._select_type(k))
            self._fault_type_buttons[key] = btn
            type_grid.addWidget(btn, i // 3, i % 3)
        fault_layout.addLayout(type_grid)

        dur_label = QLabel("Duration")
        dur_label.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 10px; font-weight: 600;")
        fault_layout.addWidget(dur_label)

        dur_grid = QGridLayout()
        dur_grid.setHorizontalSpacing(6)
        dur_grid.setVerticalSpacing(4)
        durations = [("5", "5s"), ("10", "10s"), ("30", "30s"), ("60", "60s")]
        self._fault_dur_buttons = {}
        self._selected_duration = 30
        for i, (key, label) in enumerate(durations):
            btn = QPushButton(label)
            btn.setCheckable(True)
            btn.setMinimumHeight(30)
            btn.setFont(QFont("Segoe UI", 9, QFont.Weight.DemiBold))
            btn.setCursor(Qt.CursorShape.PointingHandCursor)
            btn.clicked.connect(lambda checked, k=key: self._select_duration(k))
            self._fault_dur_buttons[key] = btn
            dur_grid.addWidget(btn, i // 4, i % 4)
        fault_layout.addLayout(dur_grid)

        param_frame = QWidget()
        param_layout = QGridLayout(param_frame)
        param_layout.setContentsMargins(0, 0, 0, 0)
        param_layout.setHorizontalSpacing(6)
        param_layout.setVerticalSpacing(4)

        param1_label = QLabel("Param1")
        param1_label.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 10px; font-weight: 600;")
        param_layout.addWidget(param1_label, 0, 0)

        self._param1_spin = QDoubleSpinBox()
        self._param1_spin.setRange(-9999.0, 9999.0)
        self._param1_spin.setDecimals(1)
        self._param1_spin.setSingleStep(1.0)
        self._param1_spin.setValue(0.0)
        self._param1_spin.setMinimumHeight(30)
        self._param1_spin.setStyleSheet(
            f"QDoubleSpinBox {{ background-color: #1E1F22; color: {TEXT_PRIMARY}; "
            f"border: 1px solid {BORDER}; border-radius: 4px; padding: 4px 8px; font-size: 11px; }}"
        )
        param_layout.addWidget(self._param1_spin, 0, 1)

        self._param1_hint = QLabel("")
        self._param1_hint.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 9px; font-style: italic;")
        param_layout.addWidget(self._param1_hint, 0, 2)

        param2_label = QLabel("Param2")
        param2_label.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 10px; font-weight: 600;")
        param_layout.addWidget(param2_label, 1, 0)

        self._param2_spin = QDoubleSpinBox()
        self._param2_spin.setRange(-9999.0, 9999.0)
        self._param2_spin.setDecimals(1)
        self._param2_spin.setSingleStep(1.0)
        self._param2_spin.setValue(0.0)
        self._param2_spin.setMinimumHeight(30)
        self._param2_spin.setStyleSheet(
            f"QDoubleSpinBox {{ background-color: #1E1F22; color: {TEXT_PRIMARY}; "
            f"border: 1px solid {BORDER}; border-radius: 4px; padding: 4px 8px; font-size: 11px; }}"
        )
        param_layout.addWidget(self._param2_spin, 1, 1)

        self._param2_hint = QLabel("")
        self._param2_hint.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 9px; font-style: italic;")
        param_layout.addWidget(self._param2_hint, 1, 2)

        fault_layout.addWidget(param_frame)

        self._fault_start_btn = QPushButton("START INJECTION")
        self._fault_start_btn.setMinimumHeight(38)
        self._fault_start_btn.setFont(QFont("Segoe UI", 10, QFont.Weight.Bold))
        self._fault_start_btn.setCursor(Qt.CursorShape.PointingHandCursor)
        self._fault_start_btn.setEnabled(False)
        self._fault_start_btn.clicked.connect(self._on_fault_start)
        fault_layout.addWidget(self._fault_start_btn)

        self._fault_stop_btn = QPushButton("STOP ALL")
        self._fault_stop_btn.setMinimumHeight(34)
        self._fault_stop_btn.setFont(QFont("Segoe UI", 9, QFont.Weight.DemiBold))
        self._fault_stop_btn.setCursor(Qt.CursorShape.PointingHandCursor)
        self._fault_stop_btn.clicked.connect(self._on_fault_stop)
        fault_layout.addWidget(self._fault_stop_btn)

        self._fault_status = QLabel("No injection active")
        self._fault_status.setStyleSheet(
            f"color: {TEXT_SECONDARY}; font-size: 9px; font-style: italic;"
        )
        fault_layout.addWidget(self._fault_status)

        self._apply_signal_style()
        self._apply_type_style()
        self._apply_duration_style()
        self._apply_start_style()
        self._update_param_visibility()
        right_layout.addWidget(fault_frame, 5)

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

    def _select_signal(self, key: str) -> None:
        self._selected_signal = key
        self._apply_signal_style()
        self._update_start_enabled()

    def _select_type(self, key: str) -> None:
        self._selected_type = key
        self._apply_type_style()
        self._update_param_visibility()

    def _select_duration(self, key: str) -> None:
        self._selected_duration = int(key)
        self._apply_duration_style()

    def _update_start_enabled(self) -> None:
        self._fault_start_btn.setEnabled(self._selected_signal is not None)

    def _on_fault_start(self) -> None:
        if not self._selected_signal or not self._inject_fault_cb:
            return
        p1 = self._param1_spin.value()
        p2 = self._param2_spin.value()
        self._inject_fault_cb(
            self._selected_signal,
            self._selected_type,
            self._selected_duration,
            p1, p2,
        )
        self._fault_status.setText(
            f"Active: {self._selected_signal} / {self._selected_type} / {self._selected_duration}s"
        )
        self._fault_status.setStyleSheet(
            f"color: #22C55E; font-size: 9px; font-style: italic;"
        )

    def _on_fault_stop(self) -> None:
        if self._inject_fault_cb:
            self._inject_fault_cb("STOP", "zero", 0)
        self._fault_status.setText("No injection active")
        self._fault_status.setStyleSheet(
            f"color: {TEXT_SECONDARY}; font-size: 9px; font-style: italic;"
        )

    def _apply_signal_style(self) -> None:
        for key, btn in self._fault_sig_buttons.items():
            if key == self._selected_signal:
                btn.setStyleSheet("""
                    QPushButton {
                        background-color: #3B82F6;
                        color: #FFFFFF;
                        border: none;
                        border-radius: 6px;
                    }
                """)
            else:
                btn.setStyleSheet("""
                    QPushButton {
                        background-color: #1E1F22;
                        color: #9AA0A6;
                        border: 1px solid #2A2C30;
                        border-radius: 6px;
                    }
                    QPushButton:hover {
                        border: 1px solid #3B3D42;
                        color: #F1F1F1;
                    }
                """)

    def _apply_type_style(self) -> None:
        for key, btn in self._fault_type_buttons.items():
            if key == self._selected_type:
                btn.setStyleSheet("""
                    QPushButton {
                        background-color: #F97316;
                        color: #FFFFFF;
                        border: none;
                        border-radius: 6px;
                    }
                """)
            else:
                btn.setStyleSheet("""
                    QPushButton {
                        background-color: #1E1F22;
                        color: #9AA0A6;
                        border: 1px solid #2A2C30;
                        border-radius: 6px;
                    }
                    QPushButton:hover {
                        border: 1px solid #3B3D42;
                        color: #F1F1F1;
                    }
                """)

    def _apply_duration_style(self) -> None:
        for key, btn in self._fault_dur_buttons.items():
            if int(key) == self._selected_duration:
                btn.setStyleSheet("""
                    QPushButton {
                        background-color: #A855F7;
                        color: #FFFFFF;
                        border: none;
                        border-radius: 6px;
                    }
                """)
            else:
                btn.setStyleSheet("""
                    QPushButton {
                        background-color: #1E1F22;
                        color: #9AA0A6;
                        border: 1px solid #2A2C30;
                        border-radius: 6px;
                    }
                    QPushButton:hover {
                        border: 1px solid #3B3D42;
                        color: #F1F1F1;
                    }
                """)

    def _apply_start_style(self) -> None:
        if self._fault_start_btn.isEnabled():
            self._fault_start_btn.setStyleSheet("""
                QPushButton {
                    background-color: #0F2A14;
                    color: #22C55E;
                    border: 2px solid #22C55E;
                    border-radius: 8px;
                }
                QPushButton:hover {
                    background-color: #143A1A;
                }
            """)
        else:
            self._fault_start_btn.setStyleSheet("""
                QPushButton {
                    background-color: #1A1B1E;
                    color: #4B4F56;
                    border: 1px solid #2A2C30;
                    border-radius: 8px;
                }
            """)

    def _update_param_visibility(self) -> None:
        self._param1_spin.setVisible(True)
        self._param1_hint.setVisible(True)
        if self._selected_type == "offset":
            self._param1_hint.setText("offset value")
            self._param2_spin.setVisible(False)
            self._param2_hint.setVisible(False)
        elif self._selected_type == "noise":
            self._param1_hint.setText("amplitude")
            self._param2_spin.setVisible(False)
            self._param2_hint.setVisible(False)
        elif self._selected_type == "oscillate":
            self._param1_hint.setText("max")
            self._param2_spin.setVisible(True)
            self._param2_hint.setText("min")
            self._param2_hint.setVisible(True)
        else:
            self._param1_hint.setText("value")
            self._param2_spin.setVisible(False)
            self._param2_hint.setVisible(False)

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
