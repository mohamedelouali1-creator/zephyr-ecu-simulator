from __future__ import annotations

import os

from PyQt6.QtCore import Qt, pyqtSignal
from PyQt6.QtWidgets import (
    QWidget,
    QVBoxLayout,
    QHBoxLayout,
    QLabel,
    QPushButton,
    QProgressBar,
    QFrame,
    QFileDialog,
    QTableWidget,
    QTableWidgetItem,
    QComboBox,
    QDoubleSpinBox,
    QPlainTextEdit,
    QHeaderView,
    QAbstractItemView,
)

from models.engine_state import DTCEntry, DTC_CATALOG, FreezeFrame
from models.scenario import Scenario, ScenarioEvent
from ui.dtc_panel import DTCPanel, FreezeFrameDialog

DARK_BG = "#121212"
PANEL_BG = "#18191C"
BORDER = "#2A2C30"
TEXT_PRIMARY = "#F1F1F1"
TEXT_SECONDARY = "#9AA0A6"
ACCENT = "#3B82F6"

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

_DANGER_BTN = _SMALL_BTN.replace(
    "#26282D; border-color: #3B82F6",
    "#3A1F1F; border-color: #EF4444"
)

_ACTIONS = [
    "extended_session", "engine_start", "engine_stop",
    "set_input", "inject_fault", "stop_fault",
]

_SIGNALS = ["RPM", "TEMP", "VSS", "OIL_PRESS", "FUEL_LEVEL",
            "BATT_I", "BATT_V", "BATT_SOC", "BATT_T"]

_FAULT_TYPES = ["offset", "stuck", "zero", "noise", "oscillate"]

_CELL_STYLE = f"background: {PANEL_BG}; border: 1px solid {BORDER}; border-radius: 3px; color: {TEXT_PRIMARY};"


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

    record_toggled = pyqtSignal(bool)
    generate_report_requested = pyqtSignal(str)
    scenario_load_requested = pyqtSignal(str)
    scenario_stop_requested = pyqtSignal()
    freeze_frame_requested = pyqtSignal(int)

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)
        self.setStyleSheet(f"background-color: {DARK_BG};")
        self._recording = False

        outer_layout = QVBoxLayout(self)
        outer_layout.setContentsMargins(16, 16, 16, 16)
        outer_layout.setSpacing(16)

        columns = QHBoxLayout()
        columns.setSpacing(16)

        # LEFT COLUMN: DTCs only
        left_col = QVBoxLayout()
        left_col.setSpacing(12)

        dtc_frame = _panel_frame()
        dtc_layout = QVBoxLayout(dtc_frame)
        dtc_layout.setContentsMargins(16, 16, 16, 16)
        initial_entries = [DTCEntry(code=code, status=0x00) for code in DTC_CATALOG]
        self.dtc_panel = DTCPanel(initial_entries)
        self.dtc_panel.ff_requested.connect(self._on_ff_requested)
        self.dtc_panel.set_disconnected()
        dtc_layout.addWidget(self.dtc_panel)
        left_col.addWidget(dtc_frame, 1)

        columns.addLayout(left_col, 1)

        # RIGHT COLUMN: Outils avancés (top) + WriteDataById (bottom)
        right_col = QVBoxLayout()
        right_col.setSpacing(12)

        # Tools section
        tools_frame = _panel_frame()
        tools_layout = QVBoxLayout(tools_frame)
        tools_layout.setContentsMargins(16, 12, 16, 12)
        tools_layout.setSpacing(8)

        tools_title = QLabel("OUTILS AVANCES")
        tools_title.setStyleSheet(
            f"color: {TEXT_SECONDARY}; font-size: 11px; font-weight: 700; letter-spacing: 1px;"
        )
        tools_layout.addWidget(tools_title)

        tools_grid = QHBoxLayout()
        tools_grid.setSpacing(10)

        record_col = QVBoxLayout()
        record_col.setSpacing(6)
        self.record_btn = QPushButton("Start Recording")
        self.record_btn.setStyleSheet(_SMALL_BTN)
        self.record_btn.clicked.connect(self._toggle_recording)
        record_col.addWidget(self.record_btn)
        self.record_status = QLabel("Idle")
        self.record_status.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 10px;")
        record_col.addWidget(self.record_status)
        tools_grid.addLayout(record_col)

        report_col = QVBoxLayout()
        report_col.setSpacing(6)
        self.report_btn = QPushButton("Generate Report")
        self.report_btn.setStyleSheet(_SMALL_BTN)
        self.report_btn.clicked.connect(self._pick_csv)
        report_col.addWidget(self.report_btn)
        self.report_progress = QProgressBar()
        self.report_progress.setFixedHeight(12)
        self.report_progress.setFixedWidth(120)
        self.report_progress.setTextVisible(False)
        self.report_progress.setStyleSheet(
            f"QProgressBar {{ background-color: #202226; border: 1px solid {BORDER}; "
            f"border-radius: 4px; }} "
            f"QProgressBar::chunk {{ background-color: {ACCENT}; border-radius: 3px; }}"
        )
        self.report_progress.hide()
        report_col.addWidget(self.report_progress)
        tools_grid.addLayout(report_col)

        tools_grid.addStretch()
        tools_layout.addLayout(tools_grid)

        # --- Scenario embedded editor ---
        scenario_sep = QLabel("SCENARIO")
        scenario_sep.setStyleSheet(
            f"color: {TEXT_SECONDARY}; font-size: 10px; font-weight: 700; "
            f"letter-spacing: 1px; margin-top: 2px;"
        )
        tools_layout.addWidget(scenario_sep)

        step_row = QHBoxLayout()
        step_row.setSpacing(8)
        step_row.addWidget(QLabel("Pas (s):"))
        self._step_spin = QDoubleSpinBox()
        self._step_spin.setRange(0.1, 9999)
        self._step_spin.setDecimals(1)
        self._step_spin.setValue(5.0)
        self._step_spin.setSingleStep(1)
        self._step_spin.setStyleSheet(_CELL_STYLE)
        self._step_spin.setFixedWidth(70)
        step_row.addWidget(self._step_spin)
        step_row.addStretch()
        tools_layout.addLayout(step_row)

        self._table = QTableWidget(0, 10)
        self._table.setHorizontalHeaderLabels(
            ["#", "Action", "Signal", "Fault Type", "Duree (s)",
             "Throttle", "Brake", "Mode", "Param1", "Param2"]
        )
        self._table.setAlternatingRowColors(True)
        self._table.setStyleSheet(
            f"background: {PANEL_BG}; alternate-background-color: #1F2126; "
            f"gridline-color: {BORDER}; color: {TEXT_PRIMARY}; font-size: 10px;"
        )
        self._table.horizontalHeader().setSectionResizeMode(QHeaderView.ResizeMode.Stretch)
        self._table.verticalHeader().setVisible(False)
        self._table.verticalHeader().setDefaultSectionSize(24)
        self._table.setSelectionBehavior(QAbstractItemView.SelectionBehavior.SelectRows)
        self._table.setMaximumHeight(160)
        tools_layout.addWidget(self._table)

        btn_row = QHBoxLayout()
        btn_row.setSpacing(6)
        add_btn = QPushButton("+ Evenement")
        add_btn.setStyleSheet(_SMALL_BTN)
        add_btn.clicked.connect(self._add_event_row)
        btn_row.addWidget(add_btn)
        remove_btn = QPushButton("- Supprimer")
        remove_btn.setStyleSheet(_SMALL_BTN)
        remove_btn.clicked.connect(self._remove_event_row)
        btn_row.addWidget(remove_btn)
        save_btn = QPushButton("Enregistrer")
        save_btn.setStyleSheet(_SMALL_BTN)
        save_btn.clicked.connect(self._save_scenario)
        btn_row.addWidget(save_btn)
        btn_row.addStretch()
        tools_layout.addLayout(btn_row)

        run_row = QHBoxLayout()
        run_row.setSpacing(8)
        self.scenario_run_btn = QPushButton("Charger & Lancer")
        self.scenario_run_btn.setStyleSheet(_SMALL_BTN)
        self.scenario_run_btn.clicked.connect(self._load_scenario)
        run_row.addWidget(self.scenario_run_btn)
        self.scenario_stop_btn = QPushButton("Stop")
        self.scenario_stop_btn.setStyleSheet(_DANGER_BTN)
        self.scenario_stop_btn.hide()
        self.scenario_stop_btn.clicked.connect(self.scenario_stop_requested.emit)
        run_row.addWidget(self.scenario_stop_btn)
        run_row.addStretch()
        tools_layout.addLayout(run_row)

        self.scenario_status = QLabel("")
        self.scenario_status.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 10px;")
        tools_layout.addWidget(self.scenario_status)

        self.scenario_log = QPlainTextEdit()
        self.scenario_log.setReadOnly(True)
        self.scenario_log.setMaximumBlockCount(200)
        self.scenario_log.setFixedHeight(60)
        self.scenario_log.setStyleSheet(
            f"background: #0D0F14; color: {TEXT_SECONDARY}; "
            f"border: 1px solid {BORDER}; border-radius: 4px; "
            f"font: 9px 'Courier New', monospace; padding: 2px;"
        )
        self.scenario_log.hide()
        tools_layout.addWidget(self.scenario_log)

        right_col.addWidget(tools_frame, 1)

        # WriteDataById (bottom)
        from ui.session_bar import WriteDataPanel
        self.write_panel = WriteDataPanel()
        right_col.addWidget(self.write_panel)

        columns.addLayout(right_col, 1)

        outer_layout.addLayout(columns, 1)

    def _add_event_row(self) -> None:
        row = self._table.rowCount()
        self._table.insertRow(row)

        item = QTableWidgetItem(str(row + 1))
        item.setFlags(item.flags() & ~Qt.ItemFlag.ItemIsEditable)  # noqa
        self._table.setItem(row, 0, item)

        action_combo = QComboBox()
        action_combo.setStyleSheet(_CELL_STYLE)
        action_combo.addItems(_ACTIONS)
        self._table.setCellWidget(row, 1, action_combo)

        signal_combo = QComboBox()
        signal_combo.setStyleSheet(_CELL_STYLE)
        signal_combo.addItems(_SIGNALS)
        self._table.setCellWidget(row, 2, signal_combo)

        type_combo = QComboBox()
        type_combo.setStyleSheet(_CELL_STYLE)
        type_combo.addItems(_FAULT_TYPES)
        self._table.setCellWidget(row, 3, type_combo)

        for col in (4, 8, 9):
            spin = QDoubleSpinBox()
            spin.setStyleSheet(_CELL_STYLE)
            spin.setRange(-999999, 999999)
            spin.setDecimals(1)
            spin.setValue(0.0)
            self._table.setCellWidget(row, col, spin)

        for col in (5, 6):
            spin = QDoubleSpinBox()
            spin.setStyleSheet(_CELL_STYLE)
            spin.setRange(0, 100)
            spin.setDecimals(0)
            spin.setValue(0)
            self._table.setCellWidget(row, col, spin)

        mode_combo = QComboBox()
        mode_combo.setStyleSheet(_CELL_STYLE)
        mode_combo.addItems(["CITY", "SPORT"])
        self._table.setCellWidget(row, 7, mode_combo)

    def _remove_event_row(self) -> None:
        rows = sorted({item.row() for item in self._table.selectedItems()}, reverse=True)
        for r in rows:
            self._table.removeRow(r)
        self._renumber()

    def _renumber(self) -> None:
        for i in range(self._table.rowCount()):
            item = self._table.item(i, 0)
            if item:
                item.setText(str(i + 1))

    def _build_scenario(self) -> Scenario | None:
        step = self._step_spin.value()
        events = []
        for row in range(self._table.rowCount()):
            w = self._table.cellWidget(row, 1)
            if w is None:
                continue
            action = w.currentText()
            params = {}
            if action == "set_input":
                for c, k in ((5, "throttle"), (6, "brake")):
                    s = self._table.cellWidget(row, c)
                    if s:
                        params[k] = int(s.value())
                m = self._table.cellWidget(row, 7)
                if m:
                    params["mode"] = m.currentText()
            elif action == "inject_fault":
                for c, k in ((2, "signal"),):
                    s = self._table.cellWidget(row, c)
                    if s:
                        params[k] = s.currentText()
                for c, k in ((3, "type"),):
                    s = self._table.cellWidget(row, c)
                    if s:
                        params[k] = s.currentText()
                for c, k in ((4, "duration"), (8, "param1"), (9, "param2")):
                    s = self._table.cellWidget(row, c)
                    if s:
                        params[k] = s.value()
            elif action == "stop_fault":
                s = self._table.cellWidget(row, 2)
                if s:
                    params["signal"] = s.currentText()
            events.append(ScenarioEvent(time=row * step, action=action, params=params))
        if not events:
            return None
        return Scenario(name="Scenario", events=events)

    def _save_scenario(self) -> None:
        scenario = self._build_scenario()
        if scenario is None:
            return
        path, _ = QFileDialog.getSaveFileName(
            self, "Enregistrer le scenario",
            os.path.join("export", "scenarios"),
            "YAML Files (*.yaml *.yml)",
        )
        if not path:
            return
        if not path.endswith((".yaml", ".yml")):
            path += ".yaml"
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8") as f:
            f.write(scenario.to_yaml())
        self.scenario_status.setText(f"Sauvegarde : {os.path.basename(path)}")

    def _toggle_recording(self) -> None:
        self._recording = not self._recording
        if self._recording:
            self.record_btn.setText("Stop Recording")
            self.record_btn.setStyleSheet(_DANGER_BTN)
            self.record_status.setText("Recording...")
            self.record_status.setStyleSheet(f"color: #EF4444; font-size: 11px; font-weight: 600;")
        else:
            self.record_btn.setText("Start Recording")
            self.record_btn.setStyleSheet(_SMALL_BTN)
            self.record_status.setText("Idle")
            self.record_status.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 11px;")
        self.record_toggled.emit(self._recording)

    def _pick_csv(self) -> None:
        path, _ = QFileDialog.getOpenFileName(
            self, "Select CSV log file", "export/csv_recordings", "CSV Files (*.csv)"
        )
        if path:
            self.generate_report_requested.emit(path)

    def set_recording(self, active: bool) -> None:
        self._recording = active
        if active:
            self.record_btn.setText("Stop Recording")
            self.record_btn.setStyleSheet(_DANGER_BTN)
            self.record_status.setText("Recording...")
            self.record_status.setStyleSheet(f"color: #EF4444; font-size: 11px; font-weight: 600;")
        else:
            self.record_btn.setText("Start Recording")
            self.record_btn.setStyleSheet(_SMALL_BTN)
            self.record_status.setText("Idle")
            self.record_status.setStyleSheet(f"color: {TEXT_SECONDARY}; font-size: 11px;")

    def is_recording(self) -> bool:
        return self._recording

    def set_report_progress(self, visible: bool, value: int = 0) -> None:
        self.report_progress.setVisible(visible)
        if visible:
            self.report_progress.setValue(value)

    def update_dtcs(self, entries: list[DTCEntry]) -> None:
        self.dtc_panel.update_entries(entries)

    def set_dtcs_disconnected(self) -> None:
        self.dtc_panel.set_disconnected()

    def set_buttons_enabled(self, enabled: bool) -> None:
        self.record_btn.setEnabled(enabled)
        self.report_btn.setEnabled(enabled)
        self.scenario_run_btn.setEnabled(enabled)

    def _load_scenario(self) -> None:
        path, _ = QFileDialog.getOpenFileName(
            self, "Charger un scenario", "export/scenarios",
            "YAML Files (*.yaml *.yml);;All Files (*)",
        )
        if path:
            self.scenario_load_requested.emit(path)
            self.scenario_run_btn.hide()
            self.scenario_stop_btn.show()

    def _on_ff_requested(self, dtc_code: int) -> None:
        self.freeze_frame_requested.emit(dtc_code)

    def show_freeze_frame(self, ff: FreezeFrame) -> None:  # noqa
        dialog = FreezeFrameDialog(ff, self)
        dialog.exec()

    def set_scenario_status(self, text: str) -> None:
        self.scenario_status.setText(text)
        self.scenario_log.show()
        from datetime import datetime
        ts = datetime.now().strftime("%H:%M:%S")
        self.scenario_log.appendPlainText(f"[{ts}] {text}")

    def reset_scenario_buttons(self) -> None:
        self.scenario_stop_btn.hide()
        self.scenario_run_btn.show()
        self.scenario_status.setText("")
        self.scenario_log.hide()
        self.scenario_log.clear()
