"""
dtc_panel.py

Right-hand column: a scrollable-if-needed panel of 6 DTCLine rows, each
showing a status LED, the DTC short code + name, the raw status byte in
hex, and the 8 individual status bits with their letter legend.
"""

from __future__ import annotations

from PyQt6.QtCore import Qt
from PyQt6.QtWidgets import (
    QWidget,
    QVBoxLayout,
    QHBoxLayout,
    QLabel,
    QFrame,
    QGridLayout,
)

from models.engine_state import DTCEntry, DTC_STATUS_BITS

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


class _LedDot(QLabel):
    def __init__(self, parent=None):
        super().__init__(parent)
        self.setFixedSize(14, 14)
        self.set_color("gray")

    def set_color(self, color_key: str) -> None:
        hex_color = LED_COLORS.get(color_key, LED_COLORS["gray"])
        self.setStyleSheet(
            f"background-color: {hex_color}; border-radius: 7px; border: 1px solid #00000055;"
        )


class DTCLine(QFrame):
    """A single DTC row panel."""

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

        # MIL warning indicator — visible only when bit 7 is set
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

        # Bit grid: 8 columns, checkbox glyph row + legend row
        bit_grid = QGridLayout()
        bit_grid.setHorizontalSpacing(6)
        bit_grid.setVerticalSpacing(2)
        self._bit_labels: list[QLabel] = []
        for i, legend in enumerate(DTC_STATUS_BITS):
            glyph = QLabel("\u2610")  # ballot box, replaced with check when set
            glyph.setAlignment(Qt.AlignmentFlag.AlignCenter)
            glyph.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 12px;")
            bit_grid.addWidget(glyph, 0, i)
            self._bit_labels.append(glyph)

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

        # MIL indicator: show only when bit 7 (warningIndicatorRequested) is set
        bits = entry.bits
        mil_requested = bits[7]   # bit 7
        confirmed = bits[3]       # bit 3 — confirmedDTC
        pending = bits[2]         # bit 2 — pendingDTC

        if mil_requested:
            if confirmed:
                mil_color = "#EF4444"  # red
                mil_bg = "#2D1114"
                mil_border = "#7F1D1D"
            elif pending:
                mil_color = "#F97316"  # orange
                mil_bg = "#2D1F0E"
                mil_border = "#7C4A1A"
            else:
                mil_color = "#EAB308"  # yellow fallback
                mil_bg = "#2D2A0E"
                mil_border = "#7C6F1A"
            self._mil_badge.setText("\u26A0 MIL")
            self._mil_badge.setStyleSheet(
                f"color: {mil_color}; background-color: {mil_bg}; "
                f"border: 1px solid {mil_border}; border-radius: 4px; "
                f"font-size: 10px; font-weight: 700; padding: 1px 6px;"
            )
            self._mil_badge.show()
        else:
            self._mil_badge.hide()

        for i, bit_set in enumerate(bits):
            self._bit_labels[i].setText("\u2714" if bit_set else "\u2610")
            color = TEXT_PRIMARY if bit_set else TEXT_SECONDARY
            weight = "700" if bit_set else "400"
            self._bit_labels[i].setStyleSheet(
                f"color: {color}; font-size: 12px; font-weight: {weight};"
            )

    def set_disconnected(self) -> None:
        self._code_label.setText("--")
        self._name_label.setText("--")
        self._desc_label.setText("")
        self._mil_badge.hide()
        self._status_label.setText("Status: --")
        self._led.set_color("gray")
        for label in self._bit_labels:
            label.setText("\u2610")
            label.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 12px;")


class DTCPanel(QFrame):
    """Container for the 6 DTC lines."""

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
            self._lines.append(line)
            layout.addWidget(line)

        layout.addStretch(1)

    def update_entries(self, entries: list[DTCEntry]) -> None:
        for line, entry in zip(self._lines, entries):
            line.set_entry(entry)

    def set_disconnected(self) -> None:
        for line in self._lines:
            line.set_disconnected()
