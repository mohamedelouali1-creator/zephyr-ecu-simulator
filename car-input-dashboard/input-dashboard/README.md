# Car Input Dashboard — ESP32-S3 ECU Simulator

A dark, automotive-styled desktop dashboard that sends three driver
inputs to an ECU simulator: **throttle**, **brake**, and **drive mode**
(CITY / SPORT).

## Setup

```bash
python -m venv venv
source venv/bin/activate      # Windows: venv\Scripts\activate
pip install -r requirements.txt
python main.py
```

## Controls

- **Mouse**: click/drag on either pedal gauge to set its value directly.
- **Keyboard**:
  - `Up` / `Down` — throttle + / −
  - `Right` / `Left` — brake + / −
  - `Space` — toggle CITY / SPORT
- Every change is sent to the ECU immediately — there is no "Apply" button.

## Architecture

```
main.py                     # builds model + connection, launches the window
models/driver_inputs.py     # DriverInputs: single source of truth, emits Qt signals
communication/ecu_connection.py
                             # ECUConnection (abstract) + DummyECUConnection (prints)
                             # UARTConnection stub ready for the real link
ui/widgets.py                # PedalGauge, ModeSelector, ConnectionIndicator
ui/dashboard.py               # DashboardWindow: wires widgets <-> model <-> ECU
```

Data always flows one way:

```
User input (mouse/keyboard)
        │
        ▼
  UI widget signal
        │
        ▼
  DriverInputs model (validates, clamps, emits inputs_changed)
        │
        ├──▶ UI status panel / gauges (kept in sync)
        └──▶ ECUConnection.send_driver_inputs(...)
```

The UI never touches a serial port or socket directly. To move from the
dummy transport to the real ESP32-S3 link, implement `UARTConnection` in
`communication/ecu_connection.py` and construct it instead of
`DummyECUConnection` in `main.py` — nothing else changes.
