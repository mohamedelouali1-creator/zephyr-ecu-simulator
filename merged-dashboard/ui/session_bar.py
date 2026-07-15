from __future__ import annotations

from PyQt6.QtCore import pyqtSignal
from PyQt6.QtWidgets import (
    QWidget,
    QVBoxLayout,
    QHBoxLayout,
    QLabel,
    QPushButton,
    QFrame,
    QLineEdit,
    QMessageBox,
    QCheckBox,
    QComboBox,
    QStackedWidget,
)

from models.engine_state import EngineState, DTC_CATALOG, DTC_STATUS_BITS, DRIVE_MODE_NAMES, SESSION_NAMES

TEXT_PRIMARY = "#F1F1F1"
TEXT_SECONDARY = "#9AA0A6"
BORDER = "#2A2C30"
PANEL_BG = "#18191C"
ACCENT = "#3B82F6"

WIFI_SSID_MAX = 32
WIFI_PSK_MAX = 64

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

_SMALL_BTN = """
QPushButton {
    background-color: #202226; color: """ + TEXT_PRIMARY + """;
    border: 1px solid """ + BORDER + """; border-radius: 6px;
    padding: 4px 10px; font-size: 11px; font-weight: 600;
}
QPushButton:hover { background-color: #26282D; border-color: """ + ACCENT + """; }
QPushButton:pressed { background-color: #1B1D21; }
QPushButton:disabled { color: """ + TEXT_SECONDARY + """; background-color: #1A1B1E; }
"""

_DANGER_BTN = _SMALL_BTN.replace("#26282D; border-color: #3B82F6", "#3A1F1F; border-color: #EF4444")

_COMBO_STYLE = f"""
QComboBox {{
    background-color: #202226; color: {TEXT_PRIMARY};
    border: 1px solid {BORDER}; border-radius: 6px;
    padding: 4px 8px; font-size: 11px; font-weight: 600;
}}
QComboBox:hover {{ border-color: {ACCENT}; }}
QComboBox::drop-down {{ border: none; }}
QComboBox QAbstractItemView {{
    background-color: #202226; color: {TEXT_PRIMARY};
    border: 1px solid {BORDER}; selection-background-color: {ACCENT};
    font-size: 11px;
}}
"""


class VehicleInfoWidget(QFrame):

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

        self._mode_label = QLabel("--")
        self._mode_label.setStyleSheet(
            f"color: {TEXT_PRIMARY}; font-size: 14px; font-weight: 700;"
        )
        layout.addWidget(self._mode_label)

    def update_state(self, state: EngineState) -> None:
        if not state.valid:
            self._gear_label.setText("GEAR --")
            self._mode_label.setText("--")
            self._mode_label.setStyleSheet(f"color: {TEXT_PRIMARY}; font-size: 14px; font-weight: 700;")
            return
        self._gear_label.setText(f"GEAR {state.gear}")
        self._mode_label.setText(state.mode_name)
        color = MODE_DOT_COLORS.get(state.mode_name, TEXT_PRIMARY)
        self._mode_label.setStyleSheet(f"color: {color}; font-size: 14px; font-weight: 700;")


class SystemPanel(QFrame):
    default_clicked = pyqtSignal()
    extended_clicked = pyqtSignal()
    programming_clicked = pyqtSignal()
    unlock_clicked = pyqtSignal()
    reset_clicked = pyqtSignal()
    clear_dtc_clicked = pyqtSignal()

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)
        self.setObjectName("systemPanel")
        self.setStyleSheet(
            f"""
            #systemPanel {{
                background-color: {PANEL_BG};
                border: 1px solid {BORDER};
                border-radius: 10px;
            }}
            QLabel {{ background: transparent; }}
            """
        )

        outer = QVBoxLayout(self)
        outer.setContentsMargins(14, 12, 14, 12)
        outer.setSpacing(8)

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

        security_row = QHBoxLayout()
        security_title = QLabel("SECURITY")
        security_title.setStyleSheet(
            f"color: {TEXT_SECONDARY}; font-size: 10px; font-weight: 700; letter-spacing: 1px;"
        )
        security_row.addWidget(security_title)
        security_row.addStretch(1)
        self._security_value = QLabel("Locked")
        self._security_value.setStyleSheet("color: #EF4444; font-size: 13px; font-weight: 700;")
        security_row.addWidget(self._security_value)
        outer.addLayout(security_row)

        vin_row = QHBoxLayout()
        vin_title = QLabel("VIN")
        vin_title.setStyleSheet(
            f"color: {TEXT_SECONDARY}; font-size: 10px; font-weight: 700; letter-spacing: 1px;"
        )
        vin_row.addWidget(vin_title)
        vin_row.addStretch(1)
        self._vin_value = QLabel("--")
        self._vin_value.setStyleSheet(f"color: {TEXT_PRIMARY}; font-size: 11px; font-weight: 600;")
        vin_row.addWidget(self._vin_value)
        outer.addLayout(vin_row)

        ver_row = QHBoxLayout()
        ver_title = QLabel("VERSION")
        ver_title.setStyleSheet(
            f"color: {TEXT_SECONDARY}; font-size: 10px; font-weight: 700; letter-spacing: 1px;"
        )
        ver_row.addWidget(ver_title)
        ver_row.addStretch(1)
        self._ver_value = QLabel("--")
        self._ver_value.setStyleSheet(
            f"color: #22C55E; font-size: 13px; font-weight: 700;"
        )
        ver_row.addWidget(self._ver_value)
        outer.addLayout(ver_row)

        countdown_row = QHBoxLayout()
        countdown_title = QLabel("SESSION EXPIRES")
        countdown_title.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 10px;")
        countdown_row.addWidget(countdown_title)
        countdown_row.addStretch(1)
        self._countdown_value = QLabel("--")
        self._countdown_value.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 11px;")
        countdown_row.addWidget(self._countdown_value)
        outer.addLayout(countdown_row)

        self._transition_label = QLabel("")
        self._transition_label.setStyleSheet("color: #EAB308; font-size: 11px; font-weight: 600;")
        outer.addWidget(self._transition_label)

        divider = QFrame()
        divider.setFixedHeight(1)
        divider.setStyleSheet(f"background-color: {BORDER};")
        outer.addWidget(divider)

        session_buttons = QHBoxLayout()
        session_buttons.setSpacing(8)
        self._default_btn = QPushButton("Default")
        self._extended_btn = QPushButton("Extended")
        self._programming_btn = QPushButton("Programming")
        self._unlock_btn = QPushButton("Unlock")
        for btn in (self._default_btn, self._extended_btn, self._programming_btn, self._unlock_btn):
            btn.setStyleSheet(_SMALL_BTN)
            session_buttons.addWidget(btn)
        outer.addLayout(session_buttons)

        danger_buttons = QHBoxLayout()
        danger_buttons.setSpacing(8)
        self._reset_btn = QPushButton("ECU Reset")
        self._clear_btn = QPushButton("Clear DTC")
        for btn in (self._reset_btn, self._clear_btn):
            btn.setStyleSheet(_DANGER_BTN)
            danger_buttons.addWidget(btn)
        outer.addLayout(danger_buttons)

        outer.addStretch(1)

        self._default_btn.clicked.connect(self.default_clicked.emit)
        self._extended_btn.clicked.connect(self.extended_clicked.emit)
        self._programming_btn.clicked.connect(self.programming_clicked.emit)
        self._unlock_btn.clicked.connect(self.unlock_clicked.emit)
        self._reset_btn.clicked.connect(self._confirm_reset)
        self._clear_btn.clicked.connect(self._confirm_clear)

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

    def update_state(self, state: EngineState) -> None:
        if not state.valid:
            self._session_value.setText("--")
            self._session_value.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 13px; font-weight: 700;")
            self._security_value.setText("--")
            self._security_value.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 13px; font-weight: 700;")
            self._vin_value.setText("--")
            self._ver_value.setText("--")
            return

        name = state.session_name
        color = SESSION_COLORS.get(name, TEXT_PRIMARY)
        self._session_value.setText(f"{name} (0x{state.session:02X})")
        self._session_value.setStyleSheet(f"color: {color}; font-size: 13px; font-weight: 700;")

        if state.is_unlocked:
            self._security_value.setText("Unlocked")
            self._security_value.setStyleSheet("color: #22C55E; font-size: 13px; font-weight: 700;")
        else:
            self._security_value.setText("Locked")
            self._security_value.setStyleSheet("color: #EF4444; font-size: 13px; font-weight: 700;")

        if state.vin:
            self._vin_value.setText(state.vin)
        if state.version:
            self._ver_value.setText(state.version)

    def set_vin(self, vin: str) -> None:
        self._vin_value.setText(vin)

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
            self._programming_btn,
            self._unlock_btn,
            self._reset_btn,
            self._clear_btn,
        ):
            btn.setEnabled(enabled)


def _section_label(text: str) -> QLabel:
    lbl = QLabel(text)
    lbl.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 10px; font-weight: 600;")
    return lbl


class _BaseBuilder(QWidget):
    """Base for a single preset builder page."""

    write_requested = pyqtSignal(str, str)

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)
        self._layout = QVBoxLayout(self)
        self._layout.setContentsMargins(0, 0, 0, 0)
        self._layout.setSpacing(6)


class _ModeBuilder(_BaseBuilder):
    DID = "2004"

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)
        self._layout.addWidget(_section_label("Drive Mode"))
        self._combo = QComboBox()
        self._combo.setStyleSheet(_COMBO_STYLE)
        for name in DRIVE_MODE_NAMES.values():
            self._combo.addItem(name)
        self._layout.addWidget(self._combo)

        self._preview = QLabel("")
        self._preview.setStyleSheet(f"color: #9AA0A6; font-size: 10px; font-family: monospace;")
        self._layout.addWidget(self._preview)

        self._send = QPushButton("Send Drive Mode")
        self._send.setStyleSheet(_SMALL_BTN)
        self._send.setMaximumHeight(26)
        self._layout.addWidget(self._send)

        self._combo.currentIndexChanged.connect(self._refresh)
        self._send.clicked.connect(self._do_send)
        self._refresh()

    def _refresh(self) -> None:
        idx = self._combo.currentIndex()
        self._preview.setText(f"0x2E 20 04 0x{idx:02X} = {self.DID}{idx:02X}")

    def _do_send(self) -> None:
        val = f"{self._combo.currentIndex():02X}"
        self.write_requested.emit(self.DID, val)


class _SessionBuilder(_BaseBuilder):
    DID = "2005"

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)
        self._layout.addWidget(_section_label("Session"))

        self._combo = QComboBox()
        self._combo.setStyleSheet(_COMBO_STYLE)
        for val, name in sorted(SESSION_NAMES.items()):
            self._combo.addItem(f"{name} (0x{val:02X})", val)
        self._layout.addWidget(self._combo)

        self._preview = QLabel("")
        self._preview.setStyleSheet(f"color: #9AA0A6; font-size: 10px; font-family: monospace;")
        self._layout.addWidget(self._preview)

        self._send = QPushButton("Send Session")
        self._send.setStyleSheet(_SMALL_BTN)
        self._send.setMaximumHeight(26)
        self._layout.addWidget(self._send)

        self._combo.currentIndexChanged.connect(self._refresh)
        self._send.clicked.connect(self._do_send)
        self._refresh()

    def _refresh(self) -> None:
        val = self._combo.currentData()
        self._preview.setText(f"0x2E 20 05 0x{val:02X} = {self.DID}{val:02X}")

    def _do_send(self) -> None:
        val = f"{self._combo.currentData():02X}"
        self.write_requested.emit(self.DID, val)


class _SecurityBuilder(_BaseBuilder):
    DID = "2006"

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)
        self._layout.addWidget(_section_label("Security Access"))

        hint = QLabel("Sends unlock request (0x01) to DID 0x2006")
        hint.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 10px;")
        self._layout.addWidget(hint)

        self._preview = QLabel("0x2E 20 06 0x01 = 200601")
        self._preview.setStyleSheet(f"color: #9AA0A6; font-size: 10px; font-family: monospace;")
        self._layout.addWidget(self._preview)

        self._send = QPushButton("Send Security Unlock")
        self._send.setStyleSheet(_SMALL_BTN)
        self._send.setMaximumHeight(26)
        self._layout.addWidget(self._send)

        self._send.clicked.connect(lambda: self.write_requested.emit(self.DID, "01"))


class _VINBuilder(_BaseBuilder):
    DID = "F190"

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)
        self._layout.addWidget(_section_label("VIN"))

        self._input = QLineEdit()
        self._input.setPlaceholderText("17-character VIN")
        self._input.setStyleSheet(
            f"""
            QLineEdit {{
                background-color: #202226; color: {TEXT_PRIMARY};
                border: 1px solid {BORDER}; border-radius: 6px;
                padding: 6px 10px; font-size: 12px; font-weight: 600;
                font-family: monospace;
            }}
            QLineEdit:focus {{ border-color: {ACCENT}; }}
            """
        )
        self._input.setMaxLength(17)
        self._layout.addWidget(self._input)

        self._preview = QLabel("")
        self._preview.setStyleSheet(f"color: #9AA0A6; font-size: 10px; font-family: monospace;")
        self._layout.addWidget(self._preview)

        self._send = QPushButton("Write VIN")
        self._send.setStyleSheet(_SMALL_BTN)
        self._send.setMaximumHeight(26)
        self._layout.addWidget(self._send)

        self._input.textChanged.connect(self._refresh)
        self._send.clicked.connect(self._do_send)
        self._refresh()

    def _refresh(self) -> None:
        txt = self._input.text().strip()
        if len(txt) == 17:
            hex_str = txt.encode("ascii").hex().upper()
            self._preview.setText(f"0x2E F1 90 ... = {self.DID}{hex_str}")
        else:
            self._preview.setText(f"Enter 17 chars (got {len(txt)})")

    def _do_send(self) -> None:
        txt = self._input.text().strip()
        if len(txt) != 17:
            return
        hex_str = txt.encode("ascii").hex()
        self.write_requested.emit(self.DID, hex_str)


class _WiFiBuilder(_BaseBuilder):

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)
        self._layout.addWidget(_section_label("WiFi Configuration"))

        # SSID
        ssid_row = QHBoxLayout()
        ssid_row.setSpacing(6)
        ssid_label = QLabel("SSID:")
        ssid_label.setStyleSheet(f"color: {TEXT_PRIMARY}; font-size: 11px; font-weight: 600;")
        ssid_row.addWidget(ssid_label)
        self._ssid_input = QLineEdit()
        self._ssid_input.setPlaceholderText("WiFi network name")
        self._ssid_input.setStyleSheet(
            f"""
            QLineEdit {{
                background-color: #202226; color: {TEXT_PRIMARY};
                border: 1px solid {BORDER}; border-radius: 6px;
                padding: 6px 10px; font-size: 12px; font-weight: 600;
                font-family: monospace;
            }}
            QLineEdit:focus {{ border-color: {ACCENT}; }}
            """
        )
        self._ssid_input.setMaxLength(WIFI_SSID_MAX)
        ssid_row.addWidget(self._ssid_input, 1)
        self._layout.addLayout(ssid_row)

        # PSK
        psk_row = QHBoxLayout()
        psk_row.setSpacing(6)
        psk_label = QLabel("PSK:")
        psk_label.setStyleSheet(f"color: {TEXT_PRIMARY}; font-size: 11px; font-weight: 600;")
        psk_row.addWidget(psk_label)
        self._psk_input = QLineEdit()
        self._psk_input.setPlaceholderText("WiFi password")
        self._psk_input.setEchoMode(QLineEdit.EchoMode.Password)
        self._psk_input.setStyleSheet(
            f"""
            QLineEdit {{
                background-color: #202226; color: {TEXT_PRIMARY};
                border: 1px solid {BORDER}; border-radius: 6px;
                padding: 6px 10px; font-size: 12px; font-weight: 600;
                font-family: monospace;
            }}
            QLineEdit:focus {{ border-color: {ACCENT}; }}
            """
        )
        self._psk_input.setMaxLength(WIFI_PSK_MAX)
        psk_row.addWidget(self._psk_input, 1)
        self._layout.addLayout(psk_row)

        # Buttons
        btn_row = QHBoxLayout()
        btn_row.setSpacing(6)

        self._write_ssid = QPushButton("Write SSID")
        self._write_ssid.setStyleSheet(_SMALL_BTN)
        self._write_ssid.setMaximumHeight(26)
        btn_row.addWidget(self._write_ssid)

        self._write_psk = QPushButton("Write PSK")
        self._write_psk.setStyleSheet(_SMALL_BTN)
        self._write_psk.setMaximumHeight(26)
        btn_row.addWidget(self._write_psk)

        self._write_both = QPushButton("Write Both")
        self._write_both.setStyleSheet(_SMALL_BTN)
        self._write_both.setMaximumHeight(26)
        btn_row.addWidget(self._write_both)

        btn_row.addStretch(1)
        self._layout.addLayout(btn_row)

        self._preview = QLabel("")
        self._preview.setStyleSheet(f"color: #9AA0A6; font-size: 10px; font-family: monospace;")
        self._layout.addWidget(self._preview)

        self._ssid_input.textChanged.connect(self._refresh)
        self._psk_input.textChanged.connect(self._refresh)
        self._write_ssid.clicked.connect(self._do_write_ssid)
        self._write_psk.clicked.connect(self._do_write_psk)
        self._write_both.clicked.connect(self._do_write_both)
        self._refresh()

    def _refresh(self) -> None:
        ssid = self._ssid_input.text().strip()
        psk = self._psk_input.text().strip()
        lines = []
        if ssid:
            hex_ssid = ssid.encode("ascii", errors="replace").hex().upper()
            lines.append(f"0x2E F1 B0 ... = F1B0{hex_ssid}")
        if psk:
            hex_psk = psk.encode("ascii", errors="replace").hex().upper()
            lines.append(f"0x2E F1 B1 ... = F1B1{hex_psk}")
        self._preview.setText("\n".join(lines) if lines else "Enter SSID and/or PSK")

    def _do_write_ssid(self) -> None:
        ssid = self._ssid_input.text().strip()
        if not ssid:
            return
        hex_str = ssid.encode("ascii", errors="replace").hex()
        self.write_requested.emit("F1B0", hex_str)

    def _do_write_psk(self) -> None:
        psk = self._psk_input.text().strip()
        if not psk:
            return
        hex_str = psk.encode("ascii", errors="replace").hex()
        self.write_requested.emit("F1B1", hex_str)

    def _do_write_both(self) -> None:
        self._do_write_ssid()
        self._do_write_psk()


class _DTCBuilder(_BaseBuilder):

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)

        dtc_sel_row = QHBoxLayout()
        dtc_sel_row.setSpacing(6)
        dtc_sel_row.addWidget(_section_label("DTC:"))
        self._combo = QComboBox()
        self._combo.setStyleSheet(_COMBO_STYLE)
        self._combo.setMinimumWidth(180)
        for code, name in DTC_CATALOG.items():
            label = name.split(" - ", 1)[0]
            self._combo.addItem(f"{label} (0x{code:06X})", code)
        dtc_sel_row.addWidget(self._combo)
        dtc_sel_row.addStretch(1)
        self._layout.addLayout(dtc_sel_row)

        self._layout.addWidget(_section_label("Status bits:"))
        bits_grid = QHBoxLayout()
        bits_grid.setSpacing(2)
        self._status_checks: list[QCheckBox] = []
        for i, name in enumerate(DTC_STATUS_BITS):
            cb = QCheckBox(name)
            cb.setStyleSheet(
                f"""
                QCheckBox {{
                    color: {TEXT_PRIMARY}; font-size: 10px; font-weight: 600;
                    spacing: 2px;
                }}
                QCheckBox::indicator {{
                    width: 12px; height: 12px;
                    border: 1px solid {BORDER}; border-radius: 3px;
                    background-color: #202226;
                }}
                QCheckBox::indicator:checked {{
                    background-color: {['#9AA0A6','#A78BFA','#EAB308','#EF4444','#3B82F6','#22C55E','#F97316','#EC4899'][i]};
                    border: 1px solid #FFFFFF44;
                }}
                """
            )
            cb.stateChanged.connect(self._refresh)
            bits_grid.addWidget(cb)
            self._status_checks.append(cb)
        self._layout.addLayout(bits_grid)

        bottom = QHBoxLayout()
        self._preview = QLabel("")
        self._preview.setStyleSheet(f"color: #9AA0A6; font-size: 10px; font-family: monospace;")
        bottom.addWidget(self._preview, 1)
        self._send = QPushButton("Send DTC Status")
        self._send.setStyleSheet(_SMALL_BTN)
        self._send.setMaximumHeight(26)
        bottom.addWidget(self._send)
        self._layout.addLayout(bottom)

        self._combo.currentIndexChanged.connect(self._refresh)
        self._send.clicked.connect(self._do_send)
        self._refresh()

    def _refresh(self) -> None:
        dtc = self._combo.currentData()
        status = 0
        for i, cb in enumerate(self._status_checks):
            if cb.isChecked():
                status |= 1 << i
        self._preview.setText(f"0x2E 20 0A {dtc:06X} 0x{status:02X} = 200A{dtc:06X}{status:02X}")

    def _do_send(self) -> None:
        dtc = self._combo.currentData()
        status = 0
        for i, cb in enumerate(self._status_checks):
            if cb.isChecked():
                status |= 1 << i
        data = f"{dtc:06X}{status:02X}"
        self.write_requested.emit("200A", data)


class _CustomBuilder(_BaseBuilder):

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)
        self._layout.addWidget(_section_label("Custom Write"))

        row = QHBoxLayout()
        row.setSpacing(6)
        self._did_input = QLineEdit()
        self._did_input.setPlaceholderText("DID hex")
        self._did_input.setStyleSheet(
            f"""
            QLineEdit {{
                background-color: #202226; color: {TEXT_PRIMARY};
                border: 1px solid {BORDER}; border-radius: 6px;
                padding: 6px 10px; font-size: 12px; font-weight: 600;
                font-family: monospace;
            }}
            QLineEdit:focus {{ border-color: {ACCENT}; }}
            """
        )
        self._did_input.setMaximumWidth(90)
        row.addWidget(self._did_input)

        self._data_input = QLineEdit()
        self._data_input.setPlaceholderText("Data (hex, e.g. 01)")
        self._data_input.setStyleSheet(
            f"""
            QLineEdit {{
                background-color: #202226; color: {TEXT_PRIMARY};
                border: 1px solid {BORDER}; border-radius: 6px;
                padding: 6px 10px; font-size: 12px; font-weight: 600;
                font-family: monospace;
            }}
            QLineEdit:focus {{ border-color: {ACCENT}; }}
            """
        )
        row.addWidget(self._data_input, 1)

        self._send = QPushButton("Write")
        self._send.setStyleSheet(_SMALL_BTN)
        self._send.setMaximumWidth(64)
        row.addWidget(self._send)
        self._layout.addLayout(row)

        self._send.clicked.connect(self._do_send)

    def _do_send(self) -> None:
        did = self._did_input.text().strip()
        data = self._data_input.text().strip()
        if not did or not data:
            return
        self.write_requested.emit(did, data)


class WriteDataPanel(QFrame):
    write_data_clicked = pyqtSignal(str, str)
    ota_clicked = pyqtSignal()

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)
        self.setObjectName("writeDataPanel")
        self.setStyleSheet(
            f"""
            #writeDataPanel {{
                background-color: {PANEL_BG};
                border: 1px solid {BORDER};
                border-radius: 10px;
            }}
            QLabel {{ background: transparent; }}
            """
        )

        outer = QVBoxLayout(self)
        outer.setContentsMargins(14, 12, 14, 12)
        outer.setSpacing(8)

        title = QLabel("WRITE BY IDENTIFIER (0x2E)")
        title.setStyleSheet(
            f"color: {TEXT_SECONDARY}; font-size: 10px; font-weight: 700; letter-spacing: 1px;"
        )
        outer.addWidget(title)

        presets_row = QHBoxLayout()
        presets_row.setSpacing(4)
        self._preset_mode = QPushButton("Drive Mode")
        self._preset_session = QPushButton("Session")
        self._preset_security = QPushButton("Security")
        self._preset_dtc = QPushButton("DTC Status")
        self._preset_vin = QPushButton("VIN")
        self._preset_wifi = QPushButton("WiFi")
        self._preset_custom = QPushButton("Custom")
        for btn in (self._preset_mode, self._preset_session, self._preset_security,
                    self._preset_dtc, self._preset_vin, self._preset_wifi, self._preset_custom):
            btn.setStyleSheet(_SMALL_BTN)
            btn.setMaximumHeight(28)
            presets_row.addWidget(btn)
        outer.addLayout(presets_row)

        self._stack = QStackedWidget()
        self._mode_page = _ModeBuilder()
        self._session_page = _SessionBuilder()
        self._security_page = _SecurityBuilder()
        self._dtc_page = _DTCBuilder()
        self._vin_page = _VINBuilder()
        self._wifi_page = _WiFiBuilder()
        self._custom_page = _CustomBuilder()

        for page in (self._mode_page, self._session_page, self._security_page,
                     self._dtc_page, self._vin_page, self._wifi_page, self._custom_page):
            page.write_requested.connect(self._forward_write)
            self._stack.addWidget(page)

        self._stack.setCurrentIndex(6)
        outer.addWidget(self._stack)

        self._write_result_label = QLabel("")
        self._write_result_label.setStyleSheet("color: #EAB308; font-size: 10px; font-weight: 600;")
        outer.addWidget(self._write_result_label)

        ota_divider = QFrame()
        ota_divider.setFixedHeight(1)
        ota_divider.setStyleSheet(f"background-color: {BORDER};")
        outer.addWidget(ota_divider)

        ota_title = QLabel("FIRMWARE OTA (0x34 / 0x36 / 0x37)")
        ota_title.setStyleSheet(
            f"color: {TEXT_SECONDARY}; font-size: 10px; font-weight: 700; letter-spacing: 1px;"
        )
        outer.addWidget(ota_title)

        ota_desc = QLabel(
            "Flash a new ECU firmware version into image-1 via DoIP/UDS. "
            "The ECU must be in Programming session with SecurityAccess unlocked."
        )
        ota_desc.setWordWrap(True)
        ota_desc.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 10px;")
        outer.addWidget(ota_desc)

        ota_row = QHBoxLayout()
        self._ota_btn = QPushButton("Start OTA")
        self._ota_btn.setStyleSheet(_SMALL_BTN)
        self._ota_btn.setMaximumHeight(28)
        ota_row.addWidget(self._ota_btn)
        ota_row.addStretch(1)

        self._ota_status = QLabel("")
        self._ota_status.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 10px;")
        ota_row.addWidget(self._ota_status)
        outer.addLayout(ota_row)

        outer.addStretch(1)

        self._ota_btn.clicked.connect(self.ota_clicked.emit)

        self._preset_mode.clicked.connect(lambda: self._stack.setCurrentIndex(0))
        self._preset_session.clicked.connect(lambda: self._stack.setCurrentIndex(1))
        self._preset_security.clicked.connect(lambda: self._stack.setCurrentIndex(2))
        self._preset_dtc.clicked.connect(lambda: self._stack.setCurrentIndex(3))
        self._preset_vin.clicked.connect(lambda: self._stack.setCurrentIndex(4))
        self._preset_wifi.clicked.connect(lambda: self._stack.setCurrentIndex(5))
        self._preset_custom.clicked.connect(lambda: self._stack.setCurrentIndex(6))

    def _forward_write(self, did: str, data: str) -> None:
        self.write_data_clicked.emit(did, data)

    def set_write_result(self, message: str, is_error: bool) -> None:
        color = "#EF4444" if is_error else "#22C55E"
        self._write_result_label.setStyleSheet(f"color: {color}; font-size: 10px; font-weight: 600;")
        self._write_result_label.setText(message)
