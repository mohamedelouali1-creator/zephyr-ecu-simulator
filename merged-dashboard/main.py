#!/usr/bin/env python3
"""
main.py — ECU Simulator Dashboard (merged)

Usage:
    python main.py                          # default IP: 10.193.161.127
    python main.py --ip 192.168.1.42        # custom IP
"""

from __future__ import annotations

import argparse
import os
import sys
import time

from PyQt6.QtCore import QObject, QThread, QTimer, pyqtSignal, pyqtSlot, QMetaObject, Qt
from PyQt6.QtGui import QFont
from PyQt6.QtWidgets import (
    QApplication,
    QMainWindow,
    QTabWidget,
    QVBoxLayout,
    QWidget,
    QLabel,
    QHBoxLayout,
)

from communication.ecu_bridge import (
    ECUBridge, ECUBridgeError, doip_discover,
    DID_CPU_LOAD,
)
from communication.ecu_connection import TCPConnection
from models.driver_inputs import DriverInputs
from models.engine_state import EngineState, DTCEntry, parse_dtc_line, ConnectionStats
from ui.input_tab import InputTab
from ui.diagnostic_tab import DiagnosticTab
from ui.advanced_diagnostic_tab import AdvancedDiagnosticTab

# --------------------------------------------------------------------- #
# Defaults
# --------------------------------------------------------------------- #
CTRL_PORT = 5000        # Control server (throttle/brake/mode/faults)
DIAG_PORT = 13400       # DoIP (UDS over ISO 13400)

STATE_POLL_MS = 300
DTC_POLL_MS = 1000
TICKLE_MS = 2000
RECONNECT_MS = 2000
COUNTDOWN_TICK_MS = 100
SESSION_TIMEOUT_S = 5.0
MAX_CONSECUTIVE_FAILURES = 3


# --------------------------------------------------------------------- #
# Worker for diagnostic polling (same as original diagnostic-dashboard)
# --------------------------------------------------------------------- #
class EcuWorker(QObject):
    state_ready = pyqtSignal(object)
    dtc_ready = pyqtSignal(object)
    cpu_load_ready = pyqtSignal(float)
    connection_changed = pyqtSignal(bool)
    countdown_tick = pyqtSignal(float)
    transition_status = pyqtSignal(str, bool)
    cycle_tick = pyqtSignal(int, str)
    vin_mac_ready = pyqtSignal(str, str)
    write_data_result = pyqtSignal(str, bool)
    reconnect_exhausted = pyqtSignal(str)

    def __init__(self, host: str, port: int):
        super().__init__()
        self.bridge = ECUBridge(host, port)
        self._stats = ConnectionStats()
        self._last_tickle_time = time.monotonic()
        self._reconnect_retry_count = 0

        self._state_timer: QTimer | None = None
        self._dtc_timer: QTimer | None = None
        self._cpu_timer: QTimer | None = None
        self._tickle_timer: QTimer | None = None
        self._countdown_timer: QTimer | None = None
        self._reconnect_timer: QTimer | None = None

    def start(self) -> None:
        self._state_timer = QTimer(self)
        self._state_timer.timeout.connect(self.poll_state)
        self._state_timer.start(STATE_POLL_MS)

        self._dtc_timer = QTimer(self)
        self._dtc_timer.timeout.connect(self.poll_dtc)
        self._dtc_timer.start(DTC_POLL_MS)

        self._cpu_timer = QTimer(self)
        self._cpu_timer.timeout.connect(self.poll_cpu)
        self._cpu_timer.start(1000)

        self._tickle_timer = QTimer(self)
        self._tickle_timer.timeout.connect(self.send_tickle)
        self._tickle_timer.start(TICKLE_MS)

        self._countdown_timer = QTimer(self)
        self._countdown_timer.timeout.connect(self._update_countdown)
        self._countdown_timer.start(COUNTDOWN_TICK_MS)

        self._reconnect_timer = QTimer(self)
        self._reconnect_timer.timeout.connect(self._try_reconnect)
        self._reconnect_timer.setInterval(RECONNECT_MS)

        self._try_reconnect()

    def _mark_disconnected(self) -> None:
        if self._stats.connected:
            self._stats.connected = False
            self.connection_changed.emit(False)
            self.state_ready.emit(EngineState.disconnected())
            self.dtc_ready.emit(None)
        if not self._reconnect_timer.isActive():
            self._reconnect_timer.start()

    def _read_static_info(self) -> None:
        if not self.bridge.is_connected:
            return
        try:
            vin_rsp = self.bridge.read_did("F190")
            mac_rsp = self.bridge.read_did("F1A0")
            if vin_rsp.ok and mac_rsp.ok:
                vin_str = bytes.fromhex(vin_rsp.data).decode("ascii", errors="replace")
                mac_str = ":".join(mac_rsp.data[i:i+2] for i in range(0, 12, 2)).upper()
                self.vin_mac_ready.emit(vin_str, mac_str)
        except Exception:
            pass

    def _mark_connected(self) -> None:
        self._stats.connected = True
        self._stats.consecutive_failures = 0
        self.connection_changed.emit(True)
        if self._reconnect_timer.isActive():
            self._reconnect_timer.stop()
        self._read_static_info()

    def _register_failure(self) -> None:
        self._stats.consecutive_failures += 1
        if self._stats.consecutive_failures >= MAX_CONSECUTIVE_FAILURES:
            self._mark_disconnected()

    def _try_reconnect(self) -> None:
        try:
            self.bridge.connect()
        except ECUBridgeError:
            self._reconnect_retry_count += 1
            if self._reconnect_retry_count >= 3:
                self._reconnect_timer.stop()
                msg = f"ECU diagnostic: reconnection failed after {self._reconnect_retry_count} attempts"
                self.reconnect_exhausted.emit(msg)
            return
        self._reconnect_retry_count = 0
        self._mark_connected()

    def poll_state(self) -> None:
        if not self.bridge.is_connected:
            return
        try:
            response = self.bridge.read_all()
        except ECUBridgeError:
            self._register_failure()
            return

        if not response.ok:
            self._register_failure()
            return

        self._stats.consecutive_failures = 0
        if not self._stats.connected:
            self._mark_connected()

        state = EngineState.from_fields(response.fields())
        self.state_ready.emit(state)

        self._stats.cycle_count += 1
        now = time.strftime("%H:%M:%S") + f".{int(time.time() * 1000) % 1000:03d}"
        self._stats.last_update = now
        self.cycle_tick.emit(self._stats.cycle_count, now)

    def poll_dtc(self) -> None:
        if not self.bridge.is_connected:
            return
        try:
            response = self.bridge.read_dtc()
        except ECUBridgeError:
            self._register_failure()
            return
        if not response.ok:
            self._register_failure()
            return
        entries: list[DTCEntry] = parse_dtc_line(response.data)
        self.dtc_ready.emit(entries)

    def poll_cpu(self) -> None:
        if not self.bridge.is_connected:
            return
        try:
            response = self.bridge.read_cpu_usage(DID_CPU_LOAD)
        except ECUBridgeError:
            return
        if not response.ok:
            return
        try:
            cpu_val = float(response.data.split("=")[1])
            self.cpu_load_ready.emit(cpu_val)
        except (IndexError, ValueError):
                pass

    def send_tickle(self) -> None:
        self._last_tickle_time = time.monotonic()
        if not self.bridge.is_connected:
            return
        try:
            self.bridge.tickle()
        except ECUBridgeError:
            self._register_failure()

    def _update_countdown(self) -> None:
        elapsed = time.monotonic() - self._last_tickle_time
        seconds_left = max(0.0, SESSION_TIMEOUT_S - elapsed)
        self.countdown_tick.emit(seconds_left)

    def do_default(self) -> None:
        if not self.bridge.is_connected:
            return
        try:
            self.bridge.session(1)
            self._last_tickle_time = time.monotonic()
            self.transition_status.emit("", False)
        except ECUBridgeError as exc:
            self.transition_status.emit(f"Session request failed: {exc}", True)

    def do_extended(self) -> None:
        if not self.bridge.is_connected:
            return
        self.transition_status.emit("Unlocking...", False)
        try:
            session_resp = self.bridge.session(3)
            self._last_tickle_time = time.monotonic()
        except ECUBridgeError as exc:
            self.transition_status.emit(f"Session request failed: {exc}", True)
            return
        if not session_resp.ok:
            self.transition_status.emit("Session request failed", True)
            return

        try:
            security_resp = self.bridge.security()
        except ECUBridgeError as exc:
            self.transition_status.emit(f"Security denied: {exc}", True)
            return
        if security_resp.ok and security_resp.fields().get("SECURITY") == "1":
            self.transition_status.emit("Unlocked", False)
        else:
            self.transition_status.emit("Security denied", True)

    def do_programming(self) -> None:
        if not self.bridge.is_connected:
            return
        self.transition_status.emit("Entering Programming...", False)
        try:
            session_resp = self.bridge.session(2)
            self._last_tickle_time = time.monotonic()
        except ECUBridgeError as exc:
            self.transition_status.emit(f"Session request failed: {exc}", True)
            return
        if not session_resp.ok:
            self.transition_status.emit("Session request failed", True)
            return

        try:
            security_resp = self.bridge.security()
        except ECUBridgeError as exc:
            self.transition_status.emit(f"Security denied: {exc}", True)
            return
        if security_resp.ok and security_resp.fields().get("SECURITY") == "1":
            self.transition_status.emit("Unlocked (Programming session)", False)
        else:
            self.transition_status.emit("Security denied", True)

    def do_unlock(self) -> None:
        if not self.bridge.is_connected:
            return
        self.transition_status.emit("Unlocking...", False)
        try:
            resp = self.bridge.security()
        except ECUBridgeError as exc:
            self.transition_status.emit(f"Security denied: {exc}", True)
            return
        if resp.ok and resp.fields().get("SECURITY") == "1":
            self.transition_status.emit("Unlocked", False)
        else:
            self.transition_status.emit("Security denied", True)

    def do_reset(self) -> None:
        if not self.bridge.is_connected:
            return
        try:
            self.bridge.ecu_reset(1)
            self.transition_status.emit("ECU reset requested", False)
        except ECUBridgeError as exc:
            self.transition_status.emit(f"Reset failed: {exc}", True)

    def do_clear_dtc(self) -> None:
        if not self.bridge.is_connected:
            return
        try:
            self.bridge.clear_dtc()
            self.transition_status.emit("DTCs cleared", False)
        except ECUBridgeError as exc:
            self.transition_status.emit(f"Clear DTC failed: {exc}", True)

    def do_write_data(self, did_hex: str, data_hex: str) -> None:
        if not self.bridge.is_connected:
            self.write_data_result.emit("Not connected", True)
            return
        try:
            rsp = self.bridge.write_data(did_hex, data_hex)
        except Exception as exc:
            self.write_data_result.emit(str(exc), True)
            return
        if rsp.ok:
            self.write_data_result.emit(f"Wrote {data_hex} to 0x{did_hex}", False)
        else:
            self.write_data_result.emit(rsp.error, True)

    def do_ota(self) -> None:
        if not self.bridge.is_connected:
            self.transition_status.emit("OTA: not connected", True)
            return

        fw_path = os.path.join(
            os.path.dirname(os.path.abspath(__file__)),
            "../tools/ota/ota_v02.signed.bin",
        )
        fw_path = os.path.normpath(fw_path)
        if not os.path.isfile(fw_path):
            self.transition_status.emit(f"OTA: firmware not found", True)
            return

        self.transition_status.emit("OTA: reading firmware...", False)
        with open(fw_path, 'rb') as f:
            fw_data = f.read()
        fw_size = len(fw_data)
        print(f"[OTA] Firmware: {fw_size} bytes")

        def uds(payload: list[int]) -> bytes | None:
            try:
                return self.bridge.send_raw_uds(bytes(payload))
            except ECUBridgeError as exc:
                print(f"[OTA] send failed: {exc}")
                return None

        # 1. Programming session
        rsp = uds([0x10, 0x02])
        if not rsp or rsp[0] != 0x50:
            self.transition_status.emit("OTA: Programming session failed", True)
            return
        self.transition_status.emit("OTA: Programming OK", False)
        self._last_tickle_time = time.monotonic()

        # 2. SecurityAccess
        rsp = uds([0x27, 0x01])
        if not rsp or rsp[0] == 0x7F or len(rsp) < 6:
            self.transition_status.emit("OTA: SecurityAccess failed", True)
            return
        seed = int.from_bytes(rsp[2:6], 'big')
        key = (~seed) & 0xFFFFFFFF
        rsp = uds([0x27, 0x02,
                   (key >> 24) & 0xFF, (key >> 16) & 0xFF,
                   (key >> 8) & 0xFF, key & 0xFF])
        if not rsp or rsp[0] != 0x67:
            self.transition_status.emit("OTA: SecurityAccess denied", True)
            return
        self.transition_status.emit("OTA: Unlocked", False)

        # 3. RequestDownload
        rsp = uds([0x34, 0x00, 0x04,
                   (fw_size >> 24) & 0xFF, (fw_size >> 16) & 0xFF,
                   (fw_size >> 8) & 0xFF, fw_size & 0xFF])
        if not rsp or rsp[0] != 0x74:
            self.transition_status.emit("OTA: RequestDownload failed", True)
            return
        max_block = int.from_bytes(rsp[1:5], 'big') if len(rsp) >= 5 else 512
        self.transition_status.emit("OTA: RequestDownload accepted", False)

        # 4. TransferData loop
        seq = 1
        chunk_size = min(512, max_block)
        offset = 0
        print(f"[OTA] Sending {fw_size} bytes in chunks of {chunk_size}")

        while offset < fw_size:
            chunk = fw_data[offset:offset + chunk_size]
            rsp = uds([0x36, seq & 0xFF] + list(chunk))
            if not rsp or rsp[0] != 0x76:
                self.transition_status.emit(f"OTA: TransferData failed at seq={seq}", True)
                return

            seq = (seq + 1) & 0xFF
            if seq == 0:
                seq = 1
            offset += len(chunk)

            pct = min(100, offset * 100 // fw_size)
            if pct % 25 == 0 or offset >= fw_size:
                print(f"[OTA] {pct}% ({offset}/{fw_size})")
                self.transition_status.emit(f"OTA: {pct}%", False)

        print(f"[OTA] Transfer complete ({offset} bytes)")
        self.transition_status.emit("OTA: 100%, sending TransferExit...", False)

        # 5. TransferExit
        rsp = uds([0x37])
        if not rsp or rsp[0] != 0x77:
            self.transition_status.emit("OTA: TransferExit failed", True)
            return

        self.transition_status.emit("OTA: Complete — ECU rebooting", False)
        print("[OTA] TransferExit OK, ECU rebooting")

    @pyqtSlot()
    def do_close(self) -> None:
        if self.bridge.is_connected:
            try:
                self.bridge.session(1)
            except ECUBridgeError:
                pass
        self.bridge.disconnect()


# --------------------------------------------------------------------- #
# Main window with tabs
# --------------------------------------------------------------------- #
class MainWindow(QMainWindow):

    def __init__(self, ip: str):
        super().__init__()
        self.setWindowTitle("ECU Simulator Dashboard")
        self.setMinimumSize(1280, 800)
        self.setStyleSheet("QMainWindow { background-color: #121212; }")

        # --- Model ---
        self._input_model = DriverInputs()

        # --- Control server connection (port 5000) ---
        self._tcp = TCPConnection(host=ip, port=CTRL_PORT)
        self._ctrl_retry_count = 0
        self._tcp.connect()

        # --- Tab widget ---
        tabs = QTabWidget()
        tabs.setDocumentMode(True)
        tabs.setStyleSheet("""
            QTabWidget::pane {
                border: none;
                background-color: #121212;
            }
            QTabBar::tab {
                background-color: #18191C;
                color: #9AA0A6;
                border: 1px solid #2A2C30;
                border-bottom: none;
                border-top-left-radius: 8px;
                border-top-right-radius: 8px;
                padding: 10px 24px;
                font-size: 13px;
                font-weight: 600;
                margin-right: 2px;
            }
            QTabBar::tab:selected {
                background-color: #121212;
                color: #F1F1F1;
                border-bottom: 2px solid #3B82F6;
            }
            QTabBar::tab:hover:!selected {
                background-color: #222529;
                color: #F1F1F1;
            }
        """)

        # Tab 1: Input commands
        self.input_tab = InputTab(self._input_model, self._tcp)
        tabs.addTab(self.input_tab, "Input Commands")

        # Tab 2: Diagnostic visualization + fault injection
        self.diagnostic_tab = DiagnosticTab(
            inject_fault_cb=self._inject_fault,
        )
        tabs.addTab(self.diagnostic_tab, "Diagnostic")

        # Tab 3: Advanced Diagnostic (DTCs)
        self.advanced_diag_tab = AdvancedDiagnosticTab()
        tabs.addTab(self.advanced_diag_tab, "Advanced Diagnostic")

        # IP label in status bar
        ip_label = QLabel(f"ESP32: {ip}:{CTRL_PORT} | DoIP: {ip}:{DIAG_PORT}")
        ip_label.setStyleSheet("color: #9AA0A6; font-size: 11px; padding: 4px;")
        self.statusBar().addPermanentWidget(ip_label)
        self.statusBar().setStyleSheet("background-color: #18191C; border-top: 1px solid #2A2C30;")

        self.setCentralWidget(tabs)

        # --- Reconnect timer for control port (5000) ---
        self._ctrl_reconnect = QTimer(self)
        self._ctrl_reconnect.setInterval(RECONNECT_MS)
        self._ctrl_reconnect.timeout.connect(self._tcp_reconnect)
        self._ctrl_reconnect.start()

        # --- Diagnostic worker on background thread ---
        self._diag_thread = QThread()
        self._diag_worker = EcuWorker(ip, DIAG_PORT)
        self._diag_worker.moveToThread(self._diag_thread)
        self._diag_thread.started.connect(self._diag_worker.start)

        # Worker -> UI
        self._diag_worker.state_ready.connect(self.diagnostic_tab.update_engine_state)
        self._diag_worker.dtc_ready.connect(
            lambda entries: self.advanced_diag_tab.update_dtcs(entries)
            if entries is not None
            else self.advanced_diag_tab.set_dtcs_disconnected()
        )
        self._diag_worker.cpu_load_ready.connect(
            lambda v: self.advanced_diag_tab.update_cpu("CPU_LOAD", v))
        self._diag_worker.connection_changed.connect(self.diagnostic_tab.update_connection)
        self._diag_worker.connection_changed.connect(self.advanced_diag_tab.set_buttons_enabled)
        self._diag_worker.countdown_tick.connect(self.diagnostic_tab.set_session_countdown)
        self._diag_worker.transition_status.connect(self.diagnostic_tab.set_transition_status)
        self._diag_worker.cycle_tick.connect(
            lambda count, ts: (
                self.diagnostic_tab.set_cycle_count(count),
                self.diagnostic_tab.set_last_update(ts),
            )
        )
        self._diag_worker.vin_mac_ready.connect(
            lambda vin, mac: self.diagnostic_tab.system_panel.set_vin(vin)
        )
        self._diag_worker.write_data_result.connect(self.diagnostic_tab.write_panel.set_write_result)
        self._diag_worker.reconnect_exhausted.connect(
            lambda msg: self.diagnostic_tab.set_transition_status(msg, True)
        )

        # UI -> Worker
        self.diagnostic_tab.default_clicked.connect(self._diag_worker.do_default)
        self.diagnostic_tab.extended_clicked.connect(self._diag_worker.do_extended)
        self.diagnostic_tab.programming_clicked.connect(self._diag_worker.do_programming)
        self.diagnostic_tab.unlock_clicked.connect(self._diag_worker.do_unlock)
        self.diagnostic_tab.reset_clicked.connect(self._diag_worker.do_reset)
        self.advanced_diag_tab.clear_dtc_clicked.connect(self._diag_worker.do_clear_dtc)
        self.diagnostic_tab.write_panel.write_data_clicked.connect(self._diag_worker.do_write_data)
        self.diagnostic_tab.write_panel.ota_clicked.connect(self._diag_worker.do_ota)

        self._diag_thread.start()

    def _tcp_reconnect(self) -> None:
        self._tcp.connect()
        connected = self._tcp.is_connected()
        self.input_tab.set_connection_status(connected)
        if connected:
            self._ctrl_retry_count = 0
        else:
            self._ctrl_retry_count += 1
            if self._ctrl_retry_count >= 3:
                self._ctrl_reconnect.stop()
                self.statusBar().showMessage(
                    "Control connection failed after 3 attempts — restart dashboard to retry"
                )

    def _inject_fault(self, signal: str, fault_type: str, duration: int,
                      param1: float = 0.0, param2: float = 0.0) -> None:
        if not self._diag_worker.bridge.is_connected:
            return
        try:
            if signal == "STOP":
                for sig in ["RPM", "TEMP", "VSS", "FUEL_LEVEL", "OIL_PRESS"]:
                    self._diag_worker.bridge.stop_fault(sig)
            else:
                self._diag_worker.bridge.inject_fault(
                    signal, fault_type, duration,
                    param1=param1, param2=param2)
        except Exception as exc:
            print(f"[FAULT] inject failed: {exc}")

    def closeEvent(self, event) -> None:
        self._ctrl_reconnect.stop()
        QMetaObject.invokeMethod(
            self._diag_worker, "do_close",
            Qt.ConnectionType.BlockingQueuedConnection,
        )
        self._diag_thread.quit()
        self._diag_thread.wait(2000)
        self._tcp.disconnect()
        super().closeEvent(event)


# --------------------------------------------------------------------- #
# Entry point
# --------------------------------------------------------------------- #
def main() -> int:
    parser = argparse.ArgumentParser(description="ECU Simulator Dashboard")
    parser.add_argument(
        "--ip",
        default=None,
        help="ESP32 ECU IP address (auto-discovered via DoIP UDP if omitted)",
    )
    args = parser.parse_args()

    ip = args.ip
    if ip is None:
        print("🔍 Discovering ECU via DoIP UDP broadcast on port 13400 ...")
        ip = doip_discover(timeout=2.0)
        if ip is None:
            print("⚠️  No ECU responded to discovery, using default 10.193.161.127")
            ip = "10.193.161.127"
        else:
            print(f"✅ Discovered ECU at {ip}")

    app = QApplication(sys.argv)

    default_font = QFont("Segoe UI", 10)
    if default_font.family() != "Segoe UI":
        default_font = QFont("Inter", 10)
    app.setFont(default_font)

    window = MainWindow(ip)
    window.showMaximized()

    return app.exec()


if __name__ == "__main__":
    sys.exit(main())
