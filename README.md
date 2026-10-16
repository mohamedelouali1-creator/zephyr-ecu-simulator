# Zephyr ECU Simulator

A virtual engine ECU that reproduces the behavior of a **Peugeot 508 2.0 BlueHDi** engine control unit, running **Zephyr RTOS** on an **ESP32-S3**. It speaks automotive diagnostics over the network — **DoIP (ISO 13400-2)** and **UDS (ISO 14229)** — and is driven by PyQt6 dashboards and CLI test tools.

The project covers the full diagnostic chain: a physics-based engine model, UDS services, DTC management with freeze frames and aging, flash persistence, simulated fault injection, and OTA firmware updates via MCUboot.

## Features

- **Engine model** — torque curve (380 Nm peak, 2200–2500 RPM), rotational inertia, 6-speed gearbox with automatic shift points, thermal model (thermostat + PWM fan), fuel consumption, oil pressure, idle-speed PID, 220 km/h speed limiter, and a brake-override system.
- **DoIP server (ISO 13400-2)** — UDP vehicle identification on port 13400, TCP routing activation, diagnostic message tunneling (SA/TA), single-client per the standard.
- **UDS core (ISO 14229-1)** — sessions (Default/Programming/Extended), security access, ECU reset, read/write data by identifier, DTC services, TesterPresent with S3 timeout, routine control, and download/transfer/exit for OTA.
- **Diagnostic event management** — 9 monitored P-codes, debouncing, 2-trip confirmation, ISO 14229 status bytes, aging, freeze frames, and NVS flash persistence across reboots.
- **Fault injection** — 9 signal channels × 5 fault types (stuck, zero, offset, noise, oscillate), triggered over UDS Routine Control `RID 0xFF00`.
- **Control server** — plain-text TCP interface on port 5000 (`SET_THROTTLE`, `SET_BRAKE`, `SET_DRIVE_MODE`, `GET_STATE`) to drive simulator inputs.
- **Dual-core AMP** — ECU on core 0, physics plant on core 1, linked by OpenAMP/RPMsg shared memory.
- **OTA updates** — MCUboot-signed images, uploadable from the dashboard (UDS `0x34`/`0x36`/`0x37`).
- **Status LED** — WS2812 RGB indicating DTC, UDS session, Wi-Fi, and boot state.
- **Native build** — the whole firmware runs on the development PC (`native_sim`) behind a TAP interface, no hardware required.
- **PyQt6 dashboards** — live gauges, DTC manager, session/security bar, battery panel, input controls, CSV recording.

## Architecture

```
 ┌──────────────────────┐        Wi-Fi / TAP         ┌────────────────────────────────────────┐
 │   Host (Python)      │◄──────────────────────────►│        ESP32-S3 — Zephyr RTOS         │
 │                      │   DoIP  UDP/TCP  : 13400   │                                        │
 │  merged-dashboard    │   Control TCP     : 5000   │  Core 0 (ECU)              Core 1      │
 │  diagnostic-dashboard│                            │  ┌──────────────────┐     ┌──────────┐  │
 │  car-input-dashboard │                            │  │ DoIP + UDS stack │     │  PLANT   │  │
 │  tools/doip_tester   │                            │  │ DEM / FFM / NVS  │◄───►│  physics │  │
 │  tools/uds_tester    │                            │  │ Engine ECU model │RPMsg│  model   │  │
 └──────────────────────┘                            │  │ Fault injection  │     └──────────┘  │
                                                     │  └──────────────────┘                   │
                                                     └────────────────────────────────────────┘
```

On the native build the plant runs in-process (no OpenAMP), and the ECU is reachable at `192.0.2.2` through the `zeth` TAP interface.

## Repository layout

| Path | Description |
|------|-------------|
| `src/main.c` | Firmware entry point: boots DEM, DoIP, LED, engine threads |
| `src/comm/` | DoIP server (`doip_server`), UDS service core (`uds_core`), control server (`control_server`) |
| `src/engine/` | Engine ECU model, plant interface, fault injection |
| `src/diag/` | DEM (DTC table), freeze-frame manager, NVS persistence |
| `src/state/` | Shared state vector — zbus channels + driver command queue |
| `src/led/` | WS2812 RGB status LED driver |
| `remote/` | Physics plant firmware for core 1 (AMP build) |
| `boards/` | Devicetree overlay — ESP32-S3 DevKitC (buttons, LED, IPM/shm) |
| `merged-dashboard/` | Main PyQt6 dashboard (gauges, diagnostics, DTC, OTA) |
| `diagnostic-dashboard/`, `car-input-dashboard/` | Standalone dashboard apps |
| `tools/` | DoIP/UDS testers, OTA images, report generation, plotting |
| `tests/` | Ztest suites for `native_sim` (UDS core, ECU state/engine) |
| `docs/` | Requirements spec, use cases, BDD, internship report (LaTeX) |

## Diagnostic interface

### Data identifiers

| DID | Content | DID | Content |
|-----|---------|-----|---------|
| `0x2001` | Engine RPM | `0x200B` | Battery SOC |
| `0x2002` | Coolant temperature | `0x200C` | Battery voltage |
| `0x2003` | Vehicle speed | `0x200D` | Battery current |
| `0x2004` | Drive mode (R/W) | `0x200E` | Battery temperature |
| `0x2005` | UDS session (R/W) | `0xF190` | VIN (17 chars) |
| `0x2006` | Security status (R/W) | `0xF1A0` | MAC address |
| `0x2007` | Oil pressure | `0xF1B0` / `0xF1B1` | Wi-Fi SSID / PSK |
| `0x2008` | Fuel level | `0xF1C0` | ECU version |
| `0x2009` | Gear | | |
| `0x200A` | DTC status | | |

### Monitored DTCs

| DTC | Condition |
|-----|-----------|
| `P0219` (`0x021900`) | Engine RPM out of range (> 6000) |
| `P0217` (`0x021700`) | Coolant temperature high (> 145 °C) |
| `P0500` (`0x000500`) | Vehicle speed sensor fault |
| `P0461` (`0x000461`) | Fuel level sensor fault |
| `P0520` (`0x000520`) | Oil pressure sensor fault |
| `P0621`–`P0624` | Battery current / voltage / SOC / temperature sensor faults |

### Fault injection routines

`RoutineControl (0x31)` with `RID 0xFF00` (inject), `0xFF01` (clear), `0xFF02` (status).
Fault types: `0x00` stuck · `0x01` zero · `0x02` offset · `0x03` noise · `0x04` oscillate.

## Getting started

### Prerequisites

- A [Zephyr workspace](https://docs.zephyrproject.org/latest/getting_started/) (`west`) — this repository is meant to live inside `$ZEPHYR_BASE` workspace root
- Python 3.10+ with `PyQt6` for the dashboards
- Optional: ESP32-S3 DevKitC for hardware execution

### Build and flash (ESP32-S3, dual-core AMP)

```bash
west build -b esp32s3_devkitc/procpu --sysbuild
west flash
```

Sysbuild compiles both images (ECU on core 0, plant on core 1); the core-1 image is embedded in the main signed image. On boot the ECU joins Wi-Fi via DHCP and listens on ports 13400 (DoIP) and 5000 (control).

### Build and run on PC (no hardware)

```bash
west build -b native_sim/native/64 -d build_native --no-sysbuild -- -DCONF_FILE=prj_native.conf
./run_native.sh          # creates the TAP interface "zeth" (sudo), runs the simulator
```

- Simulator: `192.0.2.2` — host/dashboard: `192.0.2.1`
- DoIP: UDP/TCP `13400`, control: TCP `5000`

### Dashboards

```bash
cd merged-dashboard
pip install -r requirements.txt
python main.py --ip 192.0.2.2        # or the ECU's DHCP address on hardware
```

### CLI testers

```bash
python3 tools/doip_tester.py <ECU_IP>          # DoIP routing activation + UDS over TCP
python3 tools/uds/tester/uds_tester.py <ECU_IP> --verbose   # full UDS walk-through
```

### Tests

Ztest suites run on the deterministic `native_sim` target:

```bash
west twister -T tests/uds -T tests/ecu_core
```

## Standards

- **ISO 13400-2** — Diagnostic over IP (discovery, routing activation, diagnostic messages)
- **ISO 14229-1** — UDS service layer and DTC status byte semantics
- **ISO 3779** — 17-character VIN
- **MCUboot / IMG_MANAGER** — signed image verification for OTA

## Documentation

Full specifications live in [`docs/`](docs/): requirements (`requirements.md`), use-case diagram, BDD, and the complete internship report under `docs/rapport_de_stage/`.
