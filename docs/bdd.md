# Block Definition Diagram (BDD) — ECU Simulator Peugeot 508

```mermaid
block-beta
  columns 1
  block "ECU Simulator System" as System
    columns 3

    block "Engine Model" as Engine
      columns 1
      block "Torque Curve" as Torque
        l3("max: 380 Nm")
        l3("peak: 2200-2500 RPM")
      end
      block "RPM Dynamics" as RPM
        l3("inertia: 0.18 kg·m²")
        l3("tick: 100 ms")
      end
      block "Gearbox" as Gearbox
        l3("6 speeds + final 3.15")
        l3("wheel R: 0.33 m")
        l4("upshift: 3200 RPM")
        l4("downshift: 1300 RPM")
      end
      block "Resistances" as Resist
        l3("rolling: Crr=0.012")
        l3("drag: Cd=0.28, S=2.3 m²")
        l3("engine brake: 0.010 Nm/RPM")
      end
      block "Thermal Model" as Thermal
        l3("heat: power × 0.020")
        l3("cooling: base + fan")
        l4("thermostat: 90°C")
        l4("fan target: 92°C")
      end
      block "Fuel & Oil" as FuelOil
        l3("fuel: power × 1.5e-4")
        l3("oil: 0.3 + RPM × 4.5")
      end
    end

    block "Communication" as Comm
      columns 1
      block "DoIP Server" as DoIP
        l3("port: 13400 UDP/TCP")
        l3("protocol: ISO 13400-2")
        l4("UDP: Vehicle Announcement")
        l4("TCP: Routing + UDS")
      end
      block "Control Server" as Ctrl
        l3("port: 5000 TCP")
        l3("protocol: text commands")
        l4("SET_THROTTLE / SET_BRAKE")
        l4("SET_DRIVE_MODE / GET_STATE")
      end
      block "UDS Core" as UDS
        l3("protocol: ISO 14229")
        l4("services: 0x10/11/14/19/22/27/2E/3E")
        l4("DIDs: 0x2001-0x200A, 0xF190, 0xF1A0")
      end
    end

    block "State Management" as State
      columns 1
      block "State Vector" as Vec
        l3("mutex-protected struct")
        l4("rpm, speed, temp, gear")
        l4("throttle, brake, brake_light")
        l4("oil, fuel, drive_mode")
        l4("session, security")
        l4("VIN[17], MAC[6]")
      end
      block "DEM" as DEM
        l3("DTC table: 20 entries")
        l3("debounce: 5, aging: 10")
        l4("2-trip confirmation")
        l4("ffm: 10 snapshots")
      end
      block "NVM" as NVM
        l3("flash: NVS partition")
        l4("persists DTCs + freeze frames")
      end
    end

      block "Application" as App
      columns 1
      block "Main" as Main
        l3("WiFi init & connect")
        l3("start engine thread")
        l3("start DoIP + Control servers")
        l4("display loop: 3s")
      end
    end
  end

  Engine --> System
  Comm --> System
  State --> System
  App --> System

  block "Dashboard (futur)" as Dash
    l2("GUI: RPM gauge, speed, temp, fuel")
    l2("Input: throttle slider, brake slider, mode selector")
    l2("protocol: TCP 5000 (control_server)")
    l4("GET_STATE every 500 ms")
    l4("SET_THROTTLE / SET_BRAKE / SET_DRIVE_MODE")
  end

  Torque --> Engine
  RPM --> Engine
  Gearbox --> Engine
  Resist --> Engine
  Thermal --> Engine
  FuelOil --> Engine

  DoIP --> Comm
  Ctrl --> Comm
  UDS --> Comm

  Vec --> State
  DEM --> State
  NVM --> State

  Main --> App
```

## Hiérarchie des blocs

```
ECU Simulator System
├── Engine Model
│   ├── Torque Curve
│   ├── RPM Dynamics
│   ├── Gearbox
│   ├── Resistances
│   ├── Thermal Model
│   └── Fuel & Oil
├── Communication
│   ├── DoIP Server (port 13400)
│   ├── Control Server (port 5000)
│   └── UDS Core
├── State Management
│   ├── State Vector
│   ├── DEM (DTC + Freeze Frame)
│   └── NVM (NVS persistence)
├── Application
│   └── Main (WiFi, init, display)
│
└── External Blocks (hors système)
    ├── Dashboard (futur) — GUI TCP 5000
    ├── Driver — TCP 5000
    └── Diagnostic Tester — DoIP 13400
```

## Relations entre blocs

| Source | Cible | Relation |
|--------|-------|----------|
| Control Server | State Vector | écrit throttle/brake/mode |
| UDS Core | State Vector | lit/écrit session/security/DIDs |
| Engine Model | State Vector | lit throttle/brake/mode, écrit rpm/speed/temp/... |
| DoIP Server | UDS Core | forward diagnostic messages |
| DEM | State Vector | lit rpm/temp pour détection défauts |
| DEM | NVM | persiste/restaure DTCs |
| State Vector | DEM | alimente les données pour freeze frames |
| Dashboard (futur) | Control Server | lit état (GET_STATE), écrit commandes (SET_THROTTLE/BRAKE/MODE) |
| Driver | Control Server | écrit commandes (SET_THROTTLE/BRAKE/MODE) |
| Diagnostic Tester | DoIP Server | envoie requêtes UDS |
| Diagnostic Tester | UDS Core | lit écrit via DoIP |
