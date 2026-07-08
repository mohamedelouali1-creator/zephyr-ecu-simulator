from __future__ import annotations

from PyQt6.QtCore import Qt, QTimer
from PyQt6.QtGui import QFont, QKeyEvent
from PyQt6.QtWidgets import (
    QFrame,
    QGridLayout,
    QHBoxLayout,
    QLabel,
    QPushButton,
    QVBoxLayout,
    QWidget,
)

from communication.ecu_connection import ECUConnection
from models.driver_inputs import DriveMode, DriverInputs
from ui.widgets import ConnectionIndicator, ModeSelector, PedalGauge

THROTTLE_STEP = 2
BRAKE_STEP = 2

CRUISE_TICK_MS = 50

# segments: (duration_ms, throttle_end, brake_end)
CRUISE_PROFILE = [
    (30000, 40, 0),   # Accel: 0→40% throttle over 30s
    (20000, 40, 0),   # Hold: 40% throttle for 20s
    (20000, 0, 30),   # Brake: throttle 40→0%, brake 0→30% over 20s
    (5000,  0, 0),    # Pause: 5s
]

DARK_BG = "#121212"
PANEL_BG = "#18191C"
BORDER = "#2A2C30"
TEXT_PRIMARY = "#F1F1F1"
TEXT_SECONDARY = "#9AA0A6"


class InputTab(QWidget):

    def __init__(self, model: DriverInputs, ecu: ECUConnection) -> None:
        super().__init__()
        self._model = model
        self._ecu = ecu

        self.setFocusPolicy(Qt.FocusPolicy.StrongFocus)

        # --- Cruise state ---
        self._cruise_active = False
        self._cruise_segment = 0
        self._cruise_elapsed = 0.0
        self._cruise_throttle = 0
        self._cruise_brake = 0
        self._cruise_timer = QTimer(self)
        self._cruise_timer.setInterval(CRUISE_TICK_MS)
        self._cruise_timer.timeout.connect(self._cruise_tick)

        self._build_ui()
        self._wire_signals()
        self._apply_theme()

        self._on_inputs_changed(self._model.throttle, self._model.brake, self._model.mode)
        self._connection_indicator.set_connected(self._ecu.is_connected())

    def _build_ui(self) -> None:
        root = QVBoxLayout(self)
        root.setContentsMargins(28, 24, 28, 20)
        root.setSpacing(18)

        root.addWidget(self._build_engine_panel())

        mid = QHBoxLayout()
        mid.setSpacing(18)
        mid.addWidget(self._build_pedal_panel(), 1)
        mid.addWidget(self._build_mode_panel(), 1)
        root.addLayout(mid)

        root.addWidget(self._build_cruise_panel())
        root.addWidget(self._build_fault_panel())
        root.addStretch(1)
        root.addWidget(self._build_footer())

    def _build_engine_panel(self) -> QWidget:
        panel = QFrame()
        panel.setObjectName("panel")

        outer = QHBoxLayout(panel)
        outer.setContentsMargins(24, 14, 24, 14)

        self._engine_btn = QPushButton()
        self._engine_btn.setCheckable(True)
        self._engine_btn.setMinimumHeight(48)
        self._engine_btn.setMinimumWidth(200)
        self._engine_btn.setFont(QFont("Segoe UI", 13, QFont.Weight.Bold))
        self._engine_btn.setCursor(Qt.CursorShape.PointingHandCursor)
        self._engine_btn.setChecked(True)
        self._update_engine_btn_style()
        outer.addWidget(self._engine_btn)

        self._engine_btn.toggled.connect(self._on_engine_toggled)

        return panel

    def _update_engine_btn_style(self) -> None:
        running = self._engine_btn.isChecked()
        if running:
            self._engine_btn.setText("\u25B6 ENGINE RUNNING")
            self._engine_btn.setStyleSheet("""
                QPushButton {
                    background-color: #0F2A14;
                    color: #22C55E;
                    border: 2px solid #22C55E;
                    border-radius: 10px;
                    padding: 8px 24px;
                }
                QPushButton:hover {
                    background-color: #143A1A;
                    border-color: #4ADE80;
                }
                QPushButton:pressed {
                    background-color: #0A1F0E;
                }
            """)
        else:
            self._engine_btn.setText("\u25A0 ENGINE STOPPED")
            self._engine_btn.setStyleSheet("""
                QPushButton {
                    background-color: #2A0F0F;
                    color: #EF4444;
                    border: 2px solid #EF4444;
                    border-radius: 10px;
                    padding: 8px 24px;
                }
                QPushButton:hover {
                    background-color: #3A1414;
                    border-color: #F87171;
                }
                QPushButton:pressed {
                    background-color: #1F0A0A;
                }
            """)

    def _on_engine_toggled(self, active: bool) -> None:
        if not active and self._cruise_active:
            self._cruise_toggle.setChecked(False)
        self._update_engine_btn_style()
        self._ecu.send_engine_command(active)

    def _build_pedal_panel(self) -> QWidget:
        panel = QFrame()
        panel.setObjectName("panel")

        layout = QHBoxLayout(panel)
        layout.setContentsMargins(24, 24, 24, 24)
        layout.setSpacing(48)
        layout.setAlignment(Qt.AlignmentFlag.AlignCenter)

        self._throttle_gauge = PedalGauge("Throttle", "#60A5FA", "#1D4ED8")
        self._brake_gauge = PedalGauge("Brake", "#F87171", "#B91C1C")

        layout.addWidget(self._throttle_gauge)
        layout.addWidget(self._brake_gauge)
        return panel

    def _build_mode_panel(self) -> QWidget:
        panel = QFrame()
        panel.setObjectName("panel")

        layout = QVBoxLayout(panel)
        layout.setContentsMargins(24, 18, 24, 18)
        layout.setSpacing(12)

        title = QLabel("DRIVE MODE")
        title.setObjectName("sectionTitle")
        title.setAlignment(Qt.AlignmentFlag.AlignCenter)
        title.setFont(QFont("Segoe UI", 10, QFont.Weight.Bold))

        self._mode_selector = ModeSelector()

        layout.addWidget(title)
        layout.addWidget(self._mode_selector)
        return panel

    def _build_cruise_panel(self) -> QWidget:
        panel = QFrame()
        panel.setObjectName("panel")

        outer = QVBoxLayout(panel)
        outer.setContentsMargins(24, 14, 24, 14)
        outer.setSpacing(10)

        title = QLabel("AUTOMATIC CRUISE")
        title.setObjectName("sectionTitle")
        title.setFont(QFont("Segoe UI", 10, QFont.Weight.Bold))
        outer.addWidget(title)

        controls = QHBoxLayout()
        controls.setSpacing(12)

        self._cruise_toggle = QPushButton("Start Cruise")
        self._cruise_toggle.setCheckable(True)
        self._cruise_toggle.setMinimumHeight(44)
        self._cruise_toggle.setMinimumWidth(160)
        self._cruise_toggle.setFont(QFont("Segoe UI", 12, QFont.Weight.Bold))
        self._cruise_toggle.setCursor(Qt.CursorShape.PointingHandCursor)
        controls.addWidget(self._cruise_toggle, 1)

        self._cruise_status = QLabel("Idle")
        self._cruise_status.setObjectName("cruiseStatus")
        self._cruise_status.setFont(QFont("Segoe UI", 11, QFont.Weight.DemiBold))
        self._cruise_status.setAlignment(Qt.AlignmentFlag.AlignCenter)
        self._cruise_status.setMinimumHeight(44)
        self._cruise_status.setStyleSheet(
            f"""
            QLabel#cruiseStatus {{
                color: {TEXT_SECONDARY};
                background-color: #1E1F22;
                border: 1px solid {BORDER};
                border-radius: 8px;
                padding: 8px 16px;
            }}
            """
        )
        controls.addWidget(self._cruise_status, 2)

        outer.addLayout(controls)

        self._cruise_toggle.toggled.connect(self._on_cruise_toggled)

        return panel

    def _build_fault_panel(self) -> QWidget:
        panel = QFrame()
        panel.setObjectName("panel")

        outer = QVBoxLayout(panel)
        outer.setContentsMargins(24, 16, 24, 16)
        outer.setSpacing(10)

        title = QLabel("FAULT INJECTION")
        title.setObjectName("sectionTitle")
        title.setFont(QFont("Segoe UI", 10, QFont.Weight.Bold))

        grid = QGridLayout()
        grid.setHorizontalSpacing(10)
        grid.setVerticalSpacing(8)

        faults = [
            ("RPM", "RPM"),
            ("TEMP", "Temp"),
            ("FUEL_PRESS", "Fuel Press"),
            ("VSS", "VSS"),
            ("FUEL_LEVEL", "Fuel Level"),
            ("OIL_PRESS", "Oil Press"),
        ]
        self._fault_buttons = {}
        for i, (key, label) in enumerate(faults):
            btn = QPushButton(label)
            btn.setCheckable(True)
            btn.setChecked(False)
            btn.setCursor(Qt.CursorShape.PointingHandCursor)
            btn.setMinimumHeight(36)
            btn.setFont(QFont("Segoe UI", 10, QFont.Weight.DemiBold))
            btn.clicked.connect(lambda checked, k=key: self._on_fault_toggled(k, checked))
            self._fault_buttons[key] = btn
            grid.addWidget(btn, i // 2, i % 2)

        outer.addWidget(title)
        outer.addLayout(grid)

        self._apply_fault_style()

        return panel

    def _on_fault_toggled(self, fault: str, active: bool) -> None:
        self._apply_fault_style()
        self._ecu.send_fault_command(fault, active)

    def _apply_fault_style(self) -> None:
        for key, btn in self._fault_buttons.items():
            if btn.isChecked():
                btn.setStyleSheet("""
                    QPushButton {
                        background-color: #EF4444;
                        color: #FFFFFF;
                        border: none;
                        border-radius: 8px;
                    }
                """)
            else:
                btn.setStyleSheet("""
                    QPushButton {
                        background-color: #1E1F22;
                        color: #9AA0A6;
                        border: 1px solid #2A2C30;
                        border-radius: 8px;
                    }
                    QPushButton:hover {
                        border: 1px solid #3B3D42;
                        color: #F1F1F1;
                    }
                """)

    def _build_footer(self) -> QWidget:
        wrapper = QWidget()
        layout = QHBoxLayout(wrapper)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.setAlignment(Qt.AlignmentFlag.AlignCenter)

        self._connection_indicator = ConnectionIndicator()
        layout.addWidget(self._connection_indicator)
        return wrapper

    def _wire_signals(self) -> None:
        self._throttle_gauge.valueChanged.connect(self._on_throttle_gauge_changed)
        self._brake_gauge.valueChanged.connect(self._on_brake_gauge_changed)
        self._mode_selector.modeChanged.connect(self._on_mode_selector_changed)

        self._model.inputs_changed.connect(self._on_inputs_changed)

    def _on_throttle_gauge_changed(self, value: int) -> None:
        self._model.throttle = value

    def _on_brake_gauge_changed(self, value: int) -> None:
        self._model.brake = value

    def _on_mode_selector_changed(self, mode: DriveMode) -> None:
        self._model.mode = mode
        self._ecu.send_drive_mode(mode)

    def _on_inputs_changed(self, throttle: int, brake: int, mode: DriveMode) -> None:
        if self._throttle_gauge.value != throttle:
            self._throttle_gauge.set_value(throttle)
        if self._brake_gauge.value != brake:
            self._brake_gauge.set_value(brake)
        if self._mode_selector.mode != mode:
            self._mode_selector.set_mode(mode)

        self._ecu.send_driver_inputs(throttle, brake)

    def _set_pedals_enabled(self, enabled: bool) -> None:
        self._throttle_gauge.setEnabled(enabled)
        self._brake_gauge.setEnabled(enabled)

    def _on_cruise_toggled(self, active: bool) -> None:
        if active:
            self._cruise_active = True
            self._cruise_segment = 0
            self._cruise_elapsed = 0.0
            self._cruise_throttle = 0
            self._cruise_brake = 0
            self._set_pedals_enabled(False)
            self._cruise_toggle.setText("Stop Cruise")
            self._cruise_status.setText("Accelerating...")
            self._cruise_status.setStyleSheet(
                f"""
                QLabel#cruiseStatus {{
                    color: #22C55E;
                    background-color: #0F2A14;
                    border: 1px solid #22C55E;
                    border-radius: 8px;
                    padding: 8px 16px;
                }}
                """
            )
            self._cruise_timer.start()
        else:
            self._cruise_active = False
            self._cruise_timer.stop()
            self._set_pedals_enabled(True)
            self._cruise_toggle.setText("Start Cruise")
            self._cruise_status.setText("Idle")
            self._cruise_status.setStyleSheet(
                f"""
                QLabel#cruiseStatus {{
                    color: {TEXT_SECONDARY};
                    background-color: #1E1F22;
                    border: 1px solid {BORDER};
                    border-radius: 8px;
                    padding: 8px 16px;
                }}
                """
            )

    _CRUISE_LABELS = [
        ("Accelerating...", "#22C55E", "#0F2A14", "#22C55E"),
        ("Holding...",      "#3B82F6", "#0A1A2E", "#3B82F6"),
        ("Braking...",      "#F97316", "#2E1A0A", "#F97316"),
        ("Pausing...",      "#9AA0A6", "#1E1F22", "#2A2C30"),
    ]

    def _cruise_tick(self) -> None:
        if not self._cruise_active:
            return
        dt_s = CRUISE_TICK_MS / 1000.0
        self._cruise_elapsed += dt_s * 1000.0

        seg_duration, t_end, b_end = CRUISE_PROFILE[self._cruise_segment]
        t_start = self._cruise_throttle
        b_start = self._cruise_brake

        if self._cruise_elapsed >= seg_duration:
            self._cruise_throttle = t_end
            self._cruise_brake = b_end
            self._cruise_segment = (self._cruise_segment + 1) % len(CRUISE_PROFILE)
            self._cruise_elapsed = 0.0

            txt, fg, bg, bd = self._CRUISE_LABELS[self._cruise_segment]
            self._cruise_status.setText(txt)
            self._cruise_status.setStyleSheet(
                f"""
                QLabel#cruiseStatus {{
                    color: {fg};
                    background-color: {bg};
                    border: 1px solid {bd};
                    border-radius: 8px;
                    padding: 8px 16px;
                }}
                """
            )
        else:
            t = self._cruise_elapsed / seg_duration
            self._cruise_throttle = round(t_start + (t_end - t_start) * t)
            self._cruise_brake = round(b_start + (b_end - b_start) * t)

        self._model.throttle = self._cruise_throttle
        self._model.brake = self._cruise_brake

    def set_connection_status(self, connected: bool) -> None:
        self._connection_indicator.set_connected(connected)

    def keyPressEvent(self, event: QKeyEvent) -> None:
        key = event.key()
        if key == Qt.Key.Key_Space:
            self._model.toggle_mode()
        elif self._cruise_active:
            return
        elif key == Qt.Key.Key_Up:
            self._model.throttle += THROTTLE_STEP
        elif key == Qt.Key.Key_Down:
            self._model.throttle -= THROTTLE_STEP
        elif key == Qt.Key.Key_Right:
            self._model.brake += BRAKE_STEP
        elif key == Qt.Key.Key_Left:
            self._model.brake -= BRAKE_STEP
        else:
            super().keyPressEvent(event)

    def _apply_theme(self) -> None:
        self.setStyleSheet(
            f"""
            QWidget {{
                background-color: {DARK_BG};
                color: {TEXT_PRIMARY};
                font-family: 'Segoe UI';
            }}
            QFrame#panel {{
                background-color: {PANEL_BG};
                border: 1px solid {BORDER};
                border-radius: 16px;
            }}
            QLabel#sectionTitle {{
                color: {TEXT_SECONDARY};
                letter-spacing: 1px;
            }}
            QLabel#statusKey {{
                color: {TEXT_SECONDARY};
            }}
            QLabel#statusValue {{
                color: {TEXT_PRIMARY};
            }}
            """
        )
