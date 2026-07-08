"""
ui/dashboard.py

Main application window. Wires together:

    PedalGauge (throttle/brake) ----\
    ModeSelector -------------------- DriverInputs (model) -> ECUConnection
                                              |
                                              v
                                     Vehicle status panel

The window itself contains no business logic -- it only forwards raw UI
events into the model and reflects the model's state back into the
status labels and connection indicator.
"""

from __future__ import annotations

from PyQt6.QtCore import Qt
from PyQt6.QtGui import QFont, QKeyEvent
from PyQt6.QtWidgets import (
    QFrame,
    QGridLayout,
    QHBoxLayout,
    QLabel,
    QMainWindow,
    QPushButton,
    QVBoxLayout,
    QWidget,
)

from communication.ecu_connection import ECUConnection
from models.driver_inputs import DriveMode, DriverInputs
from ui.widgets import ConnectionIndicator, ModeSelector, PedalGauge

THROTTLE_STEP = 2
BRAKE_STEP = 2

DARK_BG = "#121212"
PANEL_BG = "#18191C"
BORDER = "#2A2C30"
TEXT_PRIMARY = "#F1F1F1"
TEXT_SECONDARY = "#9AA0A6"
BLUE_ACCENT = "#3B82F6"
RED_ACCENT = "#EF4444"


class DashboardWindow(QMainWindow):
    """Top-level window for the Engine Input Panel."""

    def __init__(self, model: DriverInputs, ecu: ECUConnection) -> None:
        super().__init__()
        self._model = model
        self._ecu = ecu

        self.setWindowTitle("Engine Input Panel — ECU Simulator")
        self.setMinimumSize(760, 720)
        self.setFocusPolicy(Qt.FocusPolicy.StrongFocus)

        self._build_ui()
        self._wire_signals()
        self._apply_theme()

        # Reflect the model's initial state and push it to the ECU once.
        self._on_inputs_changed(self._model.throttle, self._model.brake, self._model.mode)
        self._connection_indicator.set_connected(self._ecu.is_connected())

    # ------------------------------------------------------------------ #
    # UI construction
    # ------------------------------------------------------------------ #
    def _build_ui(self) -> None:
        central = QWidget()
        self.setCentralWidget(central)

        root = QVBoxLayout(central)
        root.setContentsMargins(28, 24, 28, 20)
        root.setSpacing(18)

        root.addWidget(self._build_header())
        root.addWidget(self._build_pedal_panel())
        root.addWidget(self._build_mode_panel())
        root.addWidget(self._build_fault_panel())
        root.addWidget(self._build_status_panel())
        root.addStretch(1)
        root.addWidget(self._build_footer())

    def _build_header(self) -> QWidget:
        label = QLabel("ENGINE INPUT PANEL")
        label.setAlignment(Qt.AlignmentFlag.AlignCenter)
        label.setObjectName("headerLabel")
        label.setFont(QFont("Segoe UI", 18, QFont.Weight.Bold))
        return label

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

    def _build_status_panel(self) -> QWidget:
        panel = QFrame()
        panel.setObjectName("panel")

        outer = QVBoxLayout(panel)
        outer.setContentsMargins(24, 16, 24, 16)
        outer.setSpacing(10)

        title = QLabel("VEHICLE STATUS")
        title.setObjectName("sectionTitle")
        title.setFont(QFont("Segoe UI", 10, QFont.Weight.Bold))

        grid = QGridLayout()
        grid.setHorizontalSpacing(16)
        grid.setVerticalSpacing(6)

        self._status_throttle = self._status_value_label()
        self._status_brake = self._status_value_label()
        self._status_mode = self._status_value_label()

        grid.addWidget(self._status_key_label("Throttle"), 0, 0)
        grid.addWidget(self._status_throttle, 0, 1)
        grid.addWidget(self._status_key_label("Brake"), 1, 0)
        grid.addWidget(self._status_brake, 1, 1)
        grid.addWidget(self._status_key_label("Mode"), 2, 0)
        grid.addWidget(self._status_mode, 2, 1)

        outer.addWidget(title)
        outer.addLayout(grid)
        return panel

    def _status_key_label(self, text: str) -> QLabel:
        label = QLabel(text)
        label.setObjectName("statusKey")
        label.setFont(QFont("Segoe UI", 11))
        return label

    def _status_value_label(self) -> QLabel:
        label = QLabel("--")
        label.setObjectName("statusValue")
        label.setFont(QFont("Segoe UI", 11, QFont.Weight.DemiBold))
        return label

    def _build_footer(self) -> QWidget:
        wrapper = QWidget()
        layout = QHBoxLayout(wrapper)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.setAlignment(Qt.AlignmentFlag.AlignCenter)

        self._connection_indicator = ConnectionIndicator()
        layout.addWidget(self._connection_indicator)
        return wrapper

    # ------------------------------------------------------------------ #
    # Signal wiring
    # ------------------------------------------------------------------ #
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

    def _on_inputs_changed(self, throttle: int, brake: int, mode: DriveMode) -> None:
        # Keep every visual in sync with the model, no matter which
        # control originated the change (gauge, selector or keyboard).
        if self._throttle_gauge.value != throttle:
            self._throttle_gauge.set_value(throttle)
        if self._brake_gauge.value != brake:
            self._brake_gauge.set_value(brake)
        if self._mode_selector.mode != mode:
            self._mode_selector.set_mode(mode)

        self._status_throttle.setText(f"{throttle} %")
        self._status_brake.setText(f"{brake} %")
        self._status_mode.setText(mode.value)

        # Real-time, no "Apply" button: every change goes straight out.
        self._ecu.send_driver_inputs(throttle, brake, mode)

    # ------------------------------------------------------------------ #
    # Keyboard shortcuts
    # ------------------------------------------------------------------ #
    def keyPressEvent(self, event: QKeyEvent) -> None:  # noqa: D102
        key = event.key()
        if key == Qt.Key.Key_Up:
            self._model.throttle += THROTTLE_STEP
        elif key == Qt.Key.Key_Down:
            self._model.throttle -= THROTTLE_STEP
        elif key == Qt.Key.Key_Right:
            self._model.brake += BRAKE_STEP
        elif key == Qt.Key.Key_Left:
            self._model.brake -= BRAKE_STEP
        elif key == Qt.Key.Key_Space:
            self._model.toggle_mode()
        else:
            super().keyPressEvent(event)

    # ------------------------------------------------------------------ #
    # Styling
    # ------------------------------------------------------------------ #
    def _apply_theme(self) -> None:
        self.setStyleSheet(
            f"""
            QMainWindow {{
                background-color: {DARK_BG};
            }}
            QWidget {{
                color: {TEXT_PRIMARY};
                font-family: 'Segoe UI';
            }}
            QLabel#headerLabel {{
                color: {TEXT_PRIMARY};
                letter-spacing: 2px;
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
