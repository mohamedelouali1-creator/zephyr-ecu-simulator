from __future__ import annotations

import collections

from PyQt6.QtCore import Qt, pyqtSignal
from PyQt6.QtGui import QFont
from PyQt6.QtWidgets import (
    QWidget,
    QVBoxLayout,
    QHBoxLayout,
    QLabel,
    QFrame,
    QPushButton,
    QScrollArea,
)

import pyqtgraph as pg

from models.engine_state import DTCEntry, DTC_CATALOG
from ui.dtc_panel import DTCPanel

DARK_BG = "#121212"
PANEL_BG = "#18191C"
BORDER = "#2A2C30"
TEXT_PRIMARY = "#F1F1F1"
TEXT_SECONDARY = "#9AA0A6"

_MAX_HISTORY = 60

_THREAD_COLORS = {
    "CPU_LOAD": "#3B82F6",
}

_DTC_ACTION_STYLE = """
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


class AdvancedDiagnosticTab(QWidget):
    clear_dtc_clicked = pyqtSignal()

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)
        self.setStyleSheet(f"background-color: {DARK_BG};")

        outer_layout = QVBoxLayout(self)
        outer_layout.setContentsMargins(16, 16, 16, 16)
        outer_layout.setSpacing(16)

        header = QLabel("ADVANCED DIAGNOSTIC")
        header.setStyleSheet(
            f"color: {TEXT_SECONDARY}; font-size: 12px; font-weight: 700; letter-spacing: 1px;"
        )
        outer_layout.addWidget(header)

        # --- Two-column layout ---
        columns = QHBoxLayout()
        columns.setSpacing(16)

        # LEFT COLUMN: DTCs + Actions
        left_col = QVBoxLayout()
        left_col.setSpacing(12)

        dtc_frame = _panel_frame()
        dtc_layout = QVBoxLayout(dtc_frame)
        dtc_layout.setContentsMargins(16, 16, 16, 16)
        initial_entries = [DTCEntry(code=code, status=0x00) for code in DTC_CATALOG]
        self.dtc_panel = DTCPanel(initial_entries)
        self.dtc_panel.set_disconnected()
        dtc_layout.addWidget(self.dtc_panel)
        left_col.addWidget(dtc_frame, 1)

        actions_frame = _panel_frame()
        actions_layout = QHBoxLayout(actions_frame)
        actions_layout.setContentsMargins(16, 12, 16, 12)
        actions_layout.setSpacing(12)

        self._clear_btn = QPushButton("Clear All DTCs")
        self._clear_btn.setMinimumHeight(40)
        self._clear_btn.setFont(QFont("Segoe UI", 11, QFont.Weight.Bold))
        self._clear_btn.setStyleSheet(_DTC_ACTION_STYLE)
        self._clear_btn.clicked.connect(self.clear_dtc_clicked.emit)
        actions_layout.addWidget(self._clear_btn)
        actions_layout.addStretch(1)
        left_col.addWidget(actions_frame)

        columns.addLayout(left_col, 1)

        # RIGHT COLUMN: CPU Usage Plot
        right_col = QVBoxLayout()
        right_col.setSpacing(12)

        cpu_frame = _panel_frame()
        cpu_layout = QVBoxLayout(cpu_frame)
        cpu_layout.setContentsMargins(16, 12, 16, 12)

        cpu_title = QLabel("ECU Total CPU Load")
        cpu_title.setStyleSheet(
            f"color: {TEXT_SECONDARY}; font-size: 11px; font-weight: 700; letter-spacing: 1px;"
        )
        cpu_layout.addWidget(cpu_title)

        pg.setConfigOptions(antialias=True)
        self._cpu_plot = pg.PlotWidget()
        self._cpu_plot.setBackground(PANEL_BG)
        self._cpu_plot.setMinimumHeight(300)
        self._cpu_plot.setLabel("left", "CPU %", color=TEXT_SECONDARY)
        self._cpu_plot.setLabel("bottom", "Samples", color=TEXT_SECONDARY)
        self._cpu_plot.showGrid(x=True, y=True, alpha=0.15)
        self._cpu_plot.setYRange(0, 100)
        self._cpu_plot.getAxis("left").setPen(pg.mkPen(color=TEXT_SECONDARY, width=1))
        self._cpu_plot.getAxis("bottom").setPen(pg.mkPen(color=TEXT_SECONDARY, width=1))
        self._cpu_plot.getAxis("left").setStyle(tickFont=QFont("Segoe UI", 9))
        self._cpu_plot.getAxis("bottom").setStyle(tickFont=QFont("Segoe UI", 9))

        self._cpu_history: dict[str, collections.deque[float]] = {
            name: collections.deque(maxlen=_MAX_HISTORY) for name in _THREAD_COLORS
        }
        self._cpu_x: dict[str, int] = {name: 0 for name in _THREAD_COLORS}
        self._cpu_curves: dict[str, pg.PlotDataItem] = {}

        legend = self._cpu_plot.addLegend(
            labelTextSize="10pt",
            labelTextColor=TEXT_PRIMARY,
            pen=pg.mkPen(color=BORDER, width=1),
            brush=pg.mkBrush("#2A2C30"),
            offset=(70, 10),
        )
        legend.setColumnCount(1)

        for name, color in _THREAD_COLORS.items():
            curve = self._cpu_plot.plot(
                name=name,
                pen=pg.mkPen(color=color, width=2),
            )
            self._cpu_curves[name] = curve

        cpu_layout.addWidget(self._cpu_plot)
        right_col.addWidget(cpu_frame, 1)

        columns.addLayout(right_col, 1)

        outer_layout.addLayout(columns, 1)

    def update_cpu(self, thread: str, cpu_pct: float) -> None:
        if thread not in self._cpu_history:
            return
        self._cpu_history[thread].append(cpu_pct)
        self._cpu_x[thread] += 1
        x = list(range(self._cpu_x[thread] - len(self._cpu_history[thread]),
                       self._cpu_x[thread]))
        self._cpu_curves[thread].setData(x, list(self._cpu_history[thread]))

    def update_dtcs(self, entries: list[DTCEntry]) -> None:
        self.dtc_panel.update_entries(entries)

    def set_dtcs_disconnected(self) -> None:
        self.dtc_panel.set_disconnected()

    def set_buttons_enabled(self, enabled: bool) -> None:
        self._clear_btn.setEnabled(enabled)
