"""
session_bar.py

Middle column bottom section: UDS session + security status indicators,
the session countdown, and the action buttons (Default / Extended /
Unlock / Reset / Clear DTC). This widget never talks to the bridge
directly -- it only emits signals; main.py / dashboard.py wire those to
the PollingManager / ECUBridge so all socket I/O stays off the UI class.
"""

from __future__ import annotations

from PyQt6.QtCore import pyqtSignal
from PyQt6.QtWidgets import (
    QWidget,
    QVBoxLayout,
    QHBoxLayout,
    QLabel,
    QPushButton,
    QFrame,
    QMessageBox,
)

from models.engine_state import EngineState

TEXT_PRIMARY = "#F1F1F1"
TEXT_SECONDARY = "#9AA0A6"
BORDER = "#2A2C30"
PANEL_BG = "#18191C"
ACCENT = "#3B82F6"

SESSION_COLORS = {
    "DEFAULT": "#9AA0A6",
    "EXTENDED": "#22C55E",
    "PROGRAMMING": "#EAB308",
}

MODE_DOT_COLORS = {
    "CITY": "#3B82F6",
    "HIGHWAY": "#22C55E",
    "SPORT": "#EF4444",
}

_BUTTON_STYLE = f"""
QPushButton {{
    background-color: #202226;
    color: {TEXT_PRIMARY};
    border: 1px solid {BORDER};
    border-radius: 6px;
    padding: 8px 12px;
    font-size: 12px;
    font-weight: 600;
}}
QPushButton:hover {{ background-color: #26282D; border-color: {ACCENT}; }}
QPushButton:pressed {{ background-color: #1B1D21; }}
QPushButton:disabled {{ color: {TEXT_SECONDARY}; background-color: #1A1B1E; }}
"""

_DANGER_BUTTON_STYLE = _BUTTON_STYLE.replace("#26282D; border-color: #3B82F6", "#3A1F1F; border-color: #EF4444")


class VehicleInfoWidget(QFrame):
    """Gear + drive mode readout."""

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)
        layout = QHBoxLayout(self)
        layout.setContentsMargins(0, 0, 0, 0)

        self._gear_label = QLabel("GEAR --")
        self._gear_label.setStyleSheet(
            f"color: {TEXT_PRIMARY}; font-size: 22px; font-weight: 800;"
        )
        layout.addWidget(self._gear_label)
        layout.addStretch(1)

        self._mode_dot = QLabel("\u25CF")
        self._mode_dot.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 16px;")
        layout.addWidget(self._mode_dot)

        self._mode_label = QLabel("--")
        self._mode_label.setStyleSheet(
            f"color: {TEXT_PRIMARY}; font-size: 14px; font-weight: 700;"
        )
        layout.addWidget(self._mode_label)

    def update_state(self, state: EngineState) -> None:
        if not state.valid:
            self._gear_label.setText("GEAR --")
            self._mode_label.setText("--")
            self._mode_dot.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 16px;")
            return
        self._gear_label.setText(f"GEAR {state.gear}")
        self._mode_label.setText(state.mode_name)
        color = MODE_DOT_COLORS.get(state.mode_name, TEXT_SECONDARY)
        self._mode_dot.setStyleSheet(f"color: {color}; font-size: 16px;")


class SessionBar(QFrame):
    default_clicked = pyqtSignal()
    extended_clicked = pyqtSignal()
    unlock_clicked = pyqtSignal()
    reset_clicked = pyqtSignal()
    clear_dtc_clicked = pyqtSignal()

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)
        self.setObjectName("sessionBar")
        self.setStyleSheet(
            f"""
            #sessionBar {{
                background-color: {PANEL_BG};
                border: 1px solid {BORDER};
                border-radius: 10px;
            }}
            QLabel {{ background: transparent; }}
            """
        )

        outer = QVBoxLayout(self)
        outer.setContentsMargins(14, 12, 14, 12)
        outer.setSpacing(10)

        # Session status row
        session_row = QHBoxLayout()
        session_title = QLabel("SESSION")
        session_title.setStyleSheet(
            f"color: {TEXT_SECONDARY}; font-size: 10px; font-weight: 700; letter-spacing: 1px;"
        )
        session_row.addWidget(session_title)
        session_row.addStretch(1)
        self._session_value = QLabel("DEFAULT (0x01)")
        self._session_value.setStyleSheet(
            f"color: {SESSION_COLORS['DEFAULT']}; font-size: 13px; font-weight: 700;"
        )
        session_row.addWidget(self._session_value)
        outer.addLayout(session_row)

        # Security status row
        security_row = QHBoxLayout()
        security_title = QLabel("SECURITY")
        security_title.setStyleSheet(
            f"color: {TEXT_SECONDARY}; font-size: 10px; font-weight: 700; letter-spacing: 1px;"
        )
        security_row.addWidget(security_title)
        security_row.addStretch(1)
        self._security_value = QLabel("\U0001F512 Locked")
        self._security_value.setStyleSheet("color: #EF4444; font-size: 13px; font-weight: 700;")
        security_row.addWidget(self._security_value)
        outer.addLayout(security_row)

        # Countdown row
        countdown_row = QHBoxLayout()
        countdown_title = QLabel("SESSION EXPIRES")
        countdown_title.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 10px;")
        countdown_row.addWidget(countdown_title)
        countdown_row.addStretch(1)
        self._countdown_value = QLabel("--")
        self._countdown_value.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 11px;")
        countdown_row.addWidget(self._countdown_value)
        outer.addLayout(countdown_row)

        # Transition status (Unlocking... / Security denied)
        self._transition_label = QLabel("")
        self._transition_label.setStyleSheet("color: #EAB308; font-size: 11px; font-weight: 600;")
        outer.addWidget(self._transition_label)

        outer.addStretch(1)

        divider = QFrame()
        divider.setFixedHeight(1)
        divider.setStyleSheet(f"background-color: {BORDER};")
        outer.addWidget(divider)

        # Vehicle info (gear/mode) lives visually just above the buttons
        self.vehicle_info = VehicleInfoWidget()
        outer.addWidget(self.vehicle_info)

        # Session buttons row
        session_buttons = QHBoxLayout()
        session_buttons.setSpacing(8)
        self._default_btn = QPushButton("Default")
        self._extended_btn = QPushButton("Extended")
        self._unlock_btn = QPushButton("Unlock")
        for btn in (self._default_btn, self._extended_btn, self._unlock_btn):
            btn.setStyleSheet(_BUTTON_STYLE)
            session_buttons.addWidget(btn)
        outer.addLayout(session_buttons)

        # Danger buttons row
        danger_buttons = QHBoxLayout()
        danger_buttons.setSpacing(8)
        self._reset_btn = QPushButton("ECU Reset")
        self._clear_btn = QPushButton("Clear DTC")
        for btn in (self._reset_btn, self._clear_btn):
            btn.setStyleSheet(_DANGER_BUTTON_STYLE)
            danger_buttons.addWidget(btn)
        outer.addLayout(danger_buttons)

        self._default_btn.clicked.connect(self.default_clicked.emit)
        self._extended_btn.clicked.connect(self.extended_clicked.emit)
        self._unlock_btn.clicked.connect(self.unlock_clicked.emit)
        self._reset_btn.clicked.connect(self._confirm_reset)
        self._clear_btn.clicked.connect(self._confirm_clear)

    # -- confirmation dialogs -----------------------------------------
    def _confirm_reset(self) -> None:
        answer = QMessageBox.question(
            self,
            "Confirm ECU Reset",
            "This will trigger an ECU_RESET on the target. Continue?",
            QMessageBox.StandardButton.Yes | QMessageBox.StandardButton.No,
        )
        if answer == QMessageBox.StandardButton.Yes:
            self.reset_clicked.emit()

    def _confirm_clear(self) -> None:
        answer = QMessageBox.question(
            self,
            "Confirm Clear DTC",
            "This will clear all stored diagnostic trouble codes. Continue?",
            QMessageBox.StandardButton.Yes | QMessageBox.StandardButton.No,
        )
        if answer == QMessageBox.StandardButton.Yes:
            self.clear_dtc_clicked.emit()

    # -- state updates --------------------------------------------------
    def update_state(self, state: EngineState) -> None:
        self.vehicle_info.update_state(state)
        if not state.valid:
            self._session_value.setText("--")
            self._session_value.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 13px; font-weight: 700;")
            self._security_value.setText("--")
            self._security_value.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 13px; font-weight: 700;")
            return

        name = state.session_name
        color = SESSION_COLORS.get(name, TEXT_PRIMARY)
        self._session_value.setText(f"{name} (0x{state.session:02X})")
        self._session_value.setStyleSheet(f"color: {color}; font-size: 13px; font-weight: 700;")

        if state.is_unlocked:
            self._security_value.setText("\U0001F513 Unlocked")
            self._security_value.setStyleSheet("color: #22C55E; font-size: 13px; font-weight: 700;")
        else:
            self._security_value.setText("\U0001F512 Locked")
            self._security_value.setStyleSheet("color: #EF4444; font-size: 13px; font-weight: 700;")

    def set_countdown(self, seconds_left: float) -> None:
        self._countdown_value.setText(f"{max(0, seconds_left):.1f}s")

    def set_transition_status(self, text: str, is_error: bool = False) -> None:
        color = "#EF4444" if is_error else "#EAB308"
        self._transition_label.setStyleSheet(f"color: {color}; font-size: 11px; font-weight: 600;")
        self._transition_label.setText(text)

    def set_buttons_enabled(self, enabled: bool) -> None:
        for btn in (
            self._default_btn,
            self._extended_btn,
            self._unlock_btn,
            self._reset_btn,
            self._clear_btn,
        ):
            btn.setEnabled(enabled)
