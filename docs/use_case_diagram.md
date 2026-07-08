# Use Case Diagram — ECU Simulator Peugeot 508

```mermaid
graph TB
    subgraph "ECU Simulator System"
        UC1("Control Throttle")
        UC2("Control Brake")
        UC3("Select Drive Mode")
        UC4("View Vehicle State")
        UC5("Read DTCs")
        UC6("Clear DTCs")
        UC7("Read Data by DID")
        UC8("Write Data by DID")
        UC9("Security Access")
        UC10("Session Control")
        UC11("ECU Reset")
        UC12("Tester Present")
        UC13("Read Live Data")
    end

    Actor1("Driver")
    Actor2("Diagnostic Tester")
    Actor3("Dashboard")

    Actor1 --> UC1
    Actor1 --> UC2
    Actor1 --> UC3
    Actor1 --> UC4

    Actor2 --> UC5
    Actor2 --> UC6
    Actor2 --> UC7
    Actor2 --> UC8
    Actor2 --> UC9
    Actor2 --> UC10
    Actor2 --> UC11
    Actor2 --> UC12

    Actor3 --> UC13
```

## Relations d'inclusion et d'extension

```mermaid
graph TB
    UC4("View Vehicle State") --> UC13("Read Live Data")

    UC5("Read DTCs") --> UC7("Read Data by DID")

    UC8("Write Data by DID") -.-> UC9("Security Access")

    UC10("Session Control") -.-> UC7
    UC10 -.-> UC8
    UC10 -.-> UC9
```

## Résumé des acteurs

| Acteur | Interface | Port | Protocole |
|--------|-----------|------|-----------|
| **Driver** | Control Server | TCP 5000 | Texte (SET_THROTTLE, SET_BRAKE, SET_DRIVE_MODE, GET_STATE) |
| **Diagnostic Tester** | DoIP + UDS | TCP/UDP 13400 | ISO 13400-2 + ISO 14229 |
| **Dashboard** | Control Server | TCP 5000 | Texte (GET_STATE) |

## Cas d'utilisation détaillés

### Driver

| UC | Nom | Description |
|----|-----|-------------|
| UC1 | Control Throttle | Envoie `SET_THROTTLE <0-100>` au Control Server |
| UC2 | Control Brake | Envoie `SET_BRAKE <0-100>` au Control Server |
| UC3 | Select Drive Mode | Envoie `SET_DRIVE_MODE <0-2>` au Control Server (CITY/HIGHWAY/SPORT) |
| UC4 | View Vehicle State | Envoie `GET_STATE` au Control Server, reçoit RPM/Speed/Throttle/Brake/Mode/Gear/Temp/Fuel |

### Diagnostic Tester

| UC | Nom | Description |
|----|-----|-------------|
| UC5 | Read DTCs | 0x19 sub 01/02/04/0A/50/51 |
| UC6 | Clear DTCs | 0x14 |
| UC7 | Read Data by DID | 0x22 : RPM/Temp/Speed/Mode/Session/Security/Oil/Fuel/Throttle/Brake/VIN/MAC |
| UC8 | Write Data by DID | 0x2E : Drive Mode / Session / Security |
| UC9 | Security Access | 0x27 : Request Seed → Send Key (Key = ~Seed) |
| UC10 | Session Control | 0x10 : Default / Extended / Programming |
| UC11 | ECU Reset | 0x11 : Hard Reset / Key Off-On |
| UC12 | Tester Present | 0x3E |

### Dashboard (futur)

| UC | Nom | Description |
|----|-----|-------------|
| UC13 | Read Live Data | GET_STATE périodique pour affichage temps réel (RPM, vitesse, température, niveau carburant) |
