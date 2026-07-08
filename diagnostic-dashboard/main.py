"""
main.py

Entry point. Owns:
  - the QApplication and DiagnosticDashboard (UI thread)
  - an EcuWorker (QObject) moved to a dedicated QThread, which owns the
    ECUBridge and all QTimers driving the 300ms / 1000ms / 2000ms polling
    loops described in the spec.

All socket I/O happens on the worker thread. The UI thread never blocks:
button clicks emit signals that Qt auto-queues onto the worker thread,
and the worker emits signals back that Qt auto-queues onto the UI thread.
"""

from __future__ import annotations

import sys
import time

from PyQt6.QtCore import QObject, QThread, QTimer, pyqtSignal, pyqtSlot, QMetaObject, Qt
from PyQt6.QtGui import QFont
from PyQt6.QtWidgets import QApplication

from communication.ecu_bridge import ECUBridge, ECUBridgeError
from models.engine_state import EngineState, DTCEntry, parse_dtc_line, ConnectionStats
from ui.dashboard import DiagnosticDashboard

# --------------------------------------------------------------------- #
# Connection settings
# --------------------------------------------------------------------- #
HOST = "10.193.161.127"
PORT = 13401
# For local development against the middleware running on the same PC,
# use: HOST, PORT = "127.0.0.1", 19000

STATE_POLL_MS = 300
DTC_POLL_MS = 1000
TICKLE_MS = 2000
RECONNECT_MS = 2000
COUNTDOWN_TICK_MS = 100
SESSION_TIMEOUT_S = 5.0
MAX_CONSECUTIVE_FAILURES = 3


class EcuWorker(QObject):
    state_ready = pyqtSignal(object)          # EngineState
    dtc_ready = pyqtSignal(object)             # list[DTCEntry]
    connection_changed = pyqtSignal(bool)
    countdown_tick = pyqtSignal(float)
    transition_status = pyqtSignal(str, bool)  # text, is_error
    cycle_tick = pyqtSignal(int, str)          # cycle count, HH:MM:SS.mmm

    def __init__(self, host: str, port: int):
        super().__init__()
        self.bridge = ECUBridge(host, port)
        self._stats = ConnectionStats()
        self._last_tickle_time = time.monotonic()

        self._state_timer: QTimer | None = None
        self._dtc_timer: QTimer | None = None
        self._tickle_timer: QTimer | None = None
        self._countdown_timer: QTimer | None = None
        self._reconnect_timer: QTimer | None = None

    # -- lifecycle --------------------------------------------------------
    def start(self) -> None:
        """Called once the worker has been moved to its QThread."""
        self._state_timer = QTimer(self)
        self._state_timer.timeout.connect(self.poll_state)
        self._state_timer.start(STATE_POLL_MS)

        self._dtc_timer = QTimer(self)
        self._dtc_timer.timeout.connect(self.poll_dtc)
        self._dtc_timer.start(DTC_POLL_MS)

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
            self.dtc_ready.emit(None)  # signal to the dashboard: show "--"
        if not self._reconnect_timer.isActive():
            self._reconnect_timer.start()

    def _mark_connected(self) -> None:
        self._stats.connected = True
        self._stats.consecutive_failures = 0
        self.connection_changed.emit(True)
        if self._reconnect_timer.isActive():
            self._reconnect_timer.stop()

    def _register_failure(self) -> None:
        self._stats.consecutive_failures += 1
        if self._stats.consecutive_failures >= MAX_CONSECUTIVE_FAILURES:
            self._mark_disconnected()

    def _try_reconnect(self) -> None:
        try:
            self.bridge.connect()
        except ECUBridgeError:
            return
        self._mark_connected()

    # -- polling slots (called by QTimer, running on this worker thread) --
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

    # -- session / security / maintenance actions (queued from UI thread) --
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

    @pyqtSlot()
    def do_close(self) -> None:
        """Called synchronously (blocking queued) before app exit."""
        if self.bridge.is_connected:
            try:
                self.bridge.session(1)
            except ECUBridgeError:
                pass
        self.bridge.disconnect()


def main() -> int:
    app = QApplication(sys.argv)

    default_font = QFont("Segoe UI", 10)
    if default_font.family() != "Segoe UI":
        default_font = QFont("Inter", 10)
    app.setFont(default_font)

    dashboard = DiagnosticDashboard()

    thread = QThread()
    worker = EcuWorker(HOST, PORT)
    worker.moveToThread(thread)
    thread.started.connect(worker.start)

    # worker -> UI
    worker.state_ready.connect(dashboard.update_engine_state)
    worker.dtc_ready.connect(
        lambda entries: dashboard.update_dtcs(entries) if entries is not None
        else dashboard.set_dtcs_disconnected()
    )
    worker.connection_changed.connect(dashboard.update_connection)
    worker.countdown_tick.connect(dashboard.set_session_countdown)
    worker.transition_status.connect(dashboard.set_transition_status)
    worker.cycle_tick.connect(
        lambda count, ts: (dashboard.set_cycle_count(count), dashboard.set_last_update(ts))
    )

    # UI -> worker (Qt auto-queues these across the thread boundary)
    dashboard.default_clicked.connect(worker.do_default)
    dashboard.extended_clicked.connect(worker.do_extended)
    dashboard.unlock_clicked.connect(worker.do_unlock)
    dashboard.reset_clicked.connect(worker.do_reset)
    dashboard.clear_dtc_clicked.connect(worker.do_clear_dtc)

    def handle_closing() -> None:
        QMetaObject.invokeMethod(worker, "do_close", Qt.ConnectionType.BlockingQueuedConnection)
        thread.quit()
        thread.wait(2000)

    dashboard.closing.connect(handle_closing)

    thread.start()
    dashboard.show()

    return app.exec()


if __name__ == "__main__":
    sys.exit(main())
