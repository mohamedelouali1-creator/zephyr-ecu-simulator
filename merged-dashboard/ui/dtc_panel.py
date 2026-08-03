from __future__ import annotations

from datetime import datetime

from PyQt6.QtCore import Qt, pyqtSignal
from PyQt6.QtWidgets import (
    QWidget,
    QVBoxLayout,
    QHBoxLayout,
    QLabel,
    QPushButton,
    QFrame,
    QGridLayout,
    QDialog,
)

from models.engine_state import DTCEntry, DTC_STATUS_BITS, FreezeFrame

PANEL_BG = "#18191C"
BORDER = "#2A2C30"
TEXT_PRIMARY = "#F1F1F1"
TEXT_SECONDARY = "#9AA0A6"

LED_COLORS = {
    "green": "#22C55E",
    "yellow": "#EAB308",
    "red": "#EF4444",
    "gray": "#4B4F56",
}

BIT_LED_COLORS = [
    "#D95030",   # bit 0 TF  -> rouge
    "#A78BFA",   # bit 1 TFTC -> violet
    "#EAB308",   # bit 2 PND -> orange  (user specified)
    "#EF4444",   # bit 3 CFD -> red     (user specified)
    "#3B82F6",   # bit 4 TNS -> blue
    "#22C55E",   # bit 5 TFS -> green
    "#F97316",   # bit 6 TNTC -> warm orange
    "#EC4899",   # bit 7 MIL -> pink
]

BIT_OFF_COLOR = "#4B4F56"
BIT_SIZE = 10


class _LedDot(QLabel):
    def __init__(self, size: int = 14, parent=None):
        super().__init__(parent)
        self._size = size
        self.setFixedSize(size, size)
        self.set_color("gray")

    def set_color(self, color_key: str) -> None:
        hex_color = LED_COLORS.get(color_key, LED_COLORS["gray"])
        r = self._size // 2
        self.setStyleSheet(
            f"background-color: {hex_color}; border-radius: {r}px; border: 1px solid #00000055;"
        )

    def set_hex_color(self, hex_color: str) -> None:
        r = self._size // 2
        self.setStyleSheet(
            f"background-color: {hex_color}; border-radius: {r}px; border: 1px solid #00000055;"
        )


class DTCLine(QFrame):

    ff_clicked = pyqtSignal(int)

    def __init__(self, entry: DTCEntry, parent: QWidget | None = None):
        super().__init__(parent)
        self.setObjectName("dtcLine")
        self.setStyleSheet(
            f"""
            #dtcLine {{
                background-color: {PANEL_BG};
                border: 1px solid {BORDER};
                border-radius: 8px;
            }}
            QLabel {{ background: transparent; border: none; }}
            """
        )

        outer = QVBoxLayout(self)
        outer.setContentsMargins(10, 8, 10, 8)
        outer.setSpacing(4)

        header = QHBoxLayout()
        header.setSpacing(8)
        self._led = _LedDot()
        header.addWidget(self._led)

        self._code_label = QLabel()
        self._code_label.setStyleSheet(
            f"color: {TEXT_PRIMARY}; font-weight: 700; font-size: 13px;"
        )
        header.addWidget(self._code_label)

        self._ff_btn = QPushButton("FF")
        self._ff_btn.setFixedSize(28, 18)
        self._ff_btn.setStyleSheet(
            f"background-color: #202226; color: {TEXT_PRIMARY}; "
            f"border: 1px solid {BORDER}; border-radius: 4px; "
            f"font-size: 8px; font-weight: 700; padding: 0;"
        )
        self._ff_btn.hide()
        self._ff_btn.clicked.connect(lambda: self.ff_clicked.emit(entry.code))
        header.addWidget(self._ff_btn)

        self._mil_badge = QLabel()
        self._mil_badge.setAlignment(Qt.AlignmentFlag.AlignCenter)
        self._mil_badge.setFixedHeight(18)
        self._mil_badge.hide()
        header.addWidget(self._mil_badge)

        header.addStretch(1)

        self._status_label = QLabel()
        self._status_label.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 12px;")
        header.addWidget(self._status_label)
        outer.addLayout(header)

        self._name_label = QLabel()
        self._name_label.setStyleSheet(
            f"color: {TEXT_PRIMARY}; font-size: 11px; font-weight: 600;"
        )
        outer.addWidget(self._name_label)

        self._desc_label = QLabel()
        self._desc_label.setWordWrap(True)
        self._desc_label.setStyleSheet(
            f"color: {TEXT_SECONDARY}; font-size: 10px; font-style: italic; padding-left: 2px;"
        )
        outer.addWidget(self._desc_label)

        bit_grid = QGridLayout()
        bit_grid.setHorizontalSpacing(5)
        bit_grid.setVerticalSpacing(2)
        self._bit_leds: list[_LedDot] = []
        for i, legend in enumerate(DTC_STATUS_BITS):
            led = _LedDot(size=BIT_SIZE)
            led.set_hex_color(BIT_OFF_COLOR)
            led.setAlignment(Qt.AlignmentFlag.AlignCenter)
            bit_grid.addWidget(led, 0, i)
            self._bit_leds.append(led)

            legend_label = QLabel(legend)
            legend_label.setAlignment(Qt.AlignmentFlag.AlignCenter)
            legend_label.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 8px;")
            bit_grid.addWidget(legend_label, 1, i)
        outer.addLayout(bit_grid)

        self.set_entry(entry)

    def set_entry(self, entry: DTCEntry) -> None:
        self._code_label.setText(entry.code_label)
        self._name_label.setText(entry.name.split(" - ", 1)[-1])
        self._desc_label.setText(entry.description)
        self._status_label.setText(f"Status: 0x{entry.status:02X}")
        self._led.set_color(entry.led_color)

        bits = entry.bits
        mil_requested = bits[7]
        confirmed = bits[3]
        pending = bits[2]

        self._ff_btn.setVisible(confirmed)

        if mil_requested:
            if confirmed:
                mil_color = "#EF4444"
                mil_bg = "#2D1114"
                mil_border = "#7F1D1D"
            elif pending:
                mil_color = "#F97316"
                mil_bg = "#2D1F0E"
                mil_border = "#7C4A1A"
            else:
                mil_color = "#EAB308"
                mil_bg = "#2D2A0E"
                mil_border = "#7C6F1A"
            self._mil_badge.setText("MIL")
            self._mil_badge.setStyleSheet(
                f"color: {mil_color}; background-color: {mil_bg}; "
                f"border: 1px solid {mil_border}; border-radius: 4px; "
                f"font-size: 10px; font-weight: 700; padding: 1px 6px;"
            )
            self._mil_badge.show()
        else:
            self._mil_badge.hide()

        for i, bit_set in enumerate(bits):
            color = BIT_LED_COLORS[i] if bit_set else BIT_OFF_COLOR
            self._bit_leds[i].set_hex_color(color)

    def set_disconnected(self) -> None:
        self._code_label.setText("--")
        self._name_label.setText("--")
        self._desc_label.setText("")
        self._mil_badge.hide()
        self._status_label.setText("Status: --")
        self._led.set_color("gray")
        for led in self._bit_leds:
            led.set_hex_color(BIT_OFF_COLOR)


class DTCPanel(QFrame):

    ff_requested = pyqtSignal(int)

    def __init__(self, initial_entries: list[DTCEntry], parent: QWidget | None = None):
        super().__init__(parent)
        self.setObjectName("dtcPanel")
        self.setStyleSheet(
            f"""
            #dtcPanel {{
                background-color: transparent;
                border: none;
            }}
            """
        )

        layout = QVBoxLayout(self)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.setSpacing(8)

        title = QLabel("DIAGNOSTIC TROUBLE CODES")
        title.setStyleSheet(
            f"color: {TEXT_SECONDARY}; font-size: 11px; font-weight: 700; letter-spacing: 1px;"
        )
        layout.addWidget(title)

        self._lines: list[DTCLine] = []
        for entry in initial_entries:
            line = DTCLine(entry)
            line.ff_clicked.connect(self.ff_requested.emit)
            self._lines.append(line)
            layout.addWidget(line)

        layout.addStretch(1)

    def update_entries(self, entries: list[DTCEntry]) -> None:
        for line, entry in zip(self._lines, entries):
            line.set_entry(entry)

    def set_disconnected(self) -> None:
        for line in self._lines:
            line.set_disconnected()


class FreezeFrameDialog(QDialog):

    def __init__(self, ff: FreezeFrame, parent=None):
        super().__init__(parent)
        self.setWindowTitle(f"Freeze Frame — 0x{ff.dtc_code:06X}")
        self.setMinimumSize(380, 300)
        self.setStyleSheet(f"background-color: #121212; color: {TEXT_PRIMARY};")

        layout = QVBoxLayout(self)
        layout.setSpacing(8)

        title = QLabel(f"FREEZE FRAME — 0x{ff.dtc_code:06X}")
        title.setStyleSheet(
            f"color: {TEXT_SECONDARY}; font-size: 11px; font-weight: 700; letter-spacing: 1px;"
        )
        layout.addWidget(title)

        if ff.timestamp_s and ff.ecu_current_uptime and ff.pc_receive_time:
            capture_dt = datetime.fromtimestamp(
                ff.pc_receive_time - (ff.ecu_current_uptime - ff.timestamp_s)
            )
            time_str = capture_dt.strftime("%H:%M:%S")
        elif ff.timestamp_s:
            time_str = f"{ff.timestamp_s}s (pas d'offset disponible)"
        else:
            time_str = "N/A"

        rows = [
            ("Etat DTC", f"0x{ff.status:02X}"),
            ("Instant capture", time_str),
            ("Regime moteur", f"{ff.rpm} tr/min"),
            ("Temperatue liquide", f"{ff.coolant_temp:.1f} C"),
            ("Vitesse vehicule", f"{ff.vehicle_speed:.1f} km/h"),
            ("Pression huile", f"{ff.oil_pressure:.2f} bar"),
            ("Niveau carburant", f"{ff.fuel_level} %"),
            ("Pedale accelerateur", f"{ff.throttle} %"),
            ("Pedale frein", f"{ff.brake} %"),
            ("Etat charge batterie", f"{ff.battery_soc:.1f} %"),
            ("Tension batterie", f"{ff.battery_voltage:.2f} V"),
            ("Courant batterie", f"{ff.battery_current:.3f} A"),
            ("Temperature batterie", f"{ff.battery_temp:.1f} C"),
        ]
        for label, value in rows:
            row = QHBoxLayout()
            lbl = QLabel(label)
            lbl.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 11px;")
            row.addWidget(lbl)
            val = QLabel(value)
            val.setStyleSheet(f"color: {TEXT_PRIMARY}; font-size: 11px; font-weight: 600;")
            val.setAlignment(Qt.AlignmentFlag.AlignRight)
            row.addWidget(val)
            layout.addLayout(row)

        layout.addStretch()
        close_btn = QPushButton("Fermer")
        close_btn.setStyleSheet(
            f"background-color: #202226; color: {TEXT_PRIMARY}; "
            f"border: 1px solid {BORDER}; border-radius: 6px; "
            f"padding: 4px 10px; font-size: 11px; font-weight: 600;"
        )
        close_btn.clicked.connect(self.accept)
        layout.addWidget(close_btn, alignment=Qt.AlignmentFlag.AlignCenter)
