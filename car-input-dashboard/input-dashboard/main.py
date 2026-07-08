"""
main.py

Entry point for the Car Input Dashboard.

Wiring here is intentionally trivial: build a DriverInputs model, build
an ECUConnection (dummy for now, UARTConnection later), hand both to the
DashboardWindow, and run the Qt event loop. No other file needs to
change when the transport is swapped out.
"""

from __future__ import annotations

import sys

from PyQt6.QtWidgets import QApplication

from communication.ecu_connection import TCPConnection
from models.driver_inputs import DriverInputs
from ui.dashboard import DashboardWindow


def main() -> int:
    app = QApplication(sys.argv)
    app.setApplicationName("Engine Input Panel")

    model = DriverInputs()
    ecu = TCPConnection()
    ecu.connect()

    window = DashboardWindow(model, ecu)
    window.show()

    return app.exec()


if __name__ == "__main__":
    sys.exit(main())
