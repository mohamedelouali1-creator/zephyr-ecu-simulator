# Prompt : Diagnostic Dashboard — Supervision temps réel ECU

## Contexte

Tu dois créer un dashboard PyQt6 pour superviser en temps réel un simulateur d'ECU moteur automobile. Ce dashboard se connecte **exclusivement** à un **middleware Python** (déjà existant, cf. `tools/doip_tester.py`) via TCP pour envoyer des commandes UDS et recevoir des réponses. Le middleware encapsule tout le protocole DoIP/UDS — ton dashboard ne fait que du texte sur socket.

Le dashboard doit ressembler visuellement à un tableau de bord de voiture moderne (fond sombre, jauges rondes, typo automotive). Il doit tourner sur le PC de développement (pas sur l'ESP32).

---

## Architecture de communication

### Connexion
- **Hôte** : `10.193.161.127`
- **Port** : à définir (Port 13401 par exemple, ou tu peux lancer le middleware en local sur `127.0.0.1:19000`)
- **Protocole** : **Texte**, lignes terminées par `\n`. Requête → Réponse synchrone.

### Format des commandes (exemple)

```
READ_DID 2001\n
→ OK\nRPM=2500\n

READ_DTC\n
→ OK\nDTC=0x000190 STATUS=0x29 DTC=0x000500 STATUS=0x00 DTC=0x000461 STATUS=0x00 DTC=0x000520 STATUS=0x00 DTC=0x021900 STATUS=0x00 DTC=0x021700 STATUS=0x00\n

READ_ALL\n
→ OK\nRPM=2500 SPEED=85.3 TEMP=92.5 FUEL=47 OIL_PRESS=2.1 GEAR=4 MODE=0 THROTTLE=35 BRAKE=0 SESSION=0x01 SECURITY=0\n

SESSION 3\n
→ OK\nSESSION=0x03 SECURITY=0\n
(le middleware fait tout seul le seed/key automatiquement)

SECURITY\n
→ OK\nSECURITY=1\n

ECU_RESET 1\n
→ OK\n

CLEAR_DTC\n
→ OK\n

TICKLE\n
→ OK\n
```

*(tu peux adapter ce protocole, l'important est que ce soit simple et textuel)*

### Boucle de rafraîchissement
- **État moteur** : `READ_ALL` toutes les **300 ms**
- **DTCs** : `READ_DTC` toutes les **1000 ms**
- **TesterPresent** : `TICKLE` toutes les **2000 ms** (maintient la session UDS active)
- **Temps restant session** : afficher un countdown de 5s → si timeout, renvoyer un `TICKLE`

---

## Layout général du dashboard

Fenêtre unique, **résolution minimum 1280×800**, fond sombre `#121212`, panneaux arrondis avec bordure `#2A2C30`.

Disposition en **grille 3 colonnes** :

```
┌─────────────────┬──────────────────────┬─────────────────┐
│   Jauges        │   Jauges centrales   │   Pannel DTC    │
│   (RPM / Speed) │  (Temp / Fuel / Oil) │   + Statut      │
│                 │                      │                 │
│   ┌─────────┐   │  ┌────┐ ┌────┐ ┌───┐ │  ┌──────────┐   │
│   │ Tach    │   │  │Temp│ │Fuel│ │Oil│ │  │ LED 1    │   │
│   │ 2500 RPM│   │  │ 92°C│ │ 47%│ │2.1│ │  │ P0190    │   │
│   └─────────┘   │  └────┘ └────┘ └───┘ │  │ 0x29     │   │
│   ┌─────────┐   │                      │  ├──────────┤   │
│   │ Speedo  │   │  Gear: 4  Mode: CITY │  │ LED 2... │   │
│   │ 85 km/h │   │                      │  │ ...      │   │
│   └─────────┘   │  Session: EXT  🔒    │  │ LED 6    │   │
│                 │                      │  └──────────┘   │
│                 │  [Default] [Extended] │                 │
│                 │  [Unlock]            │  [Reset] [Clear] │
└─────────────────┴──────────────────────┴─────────────────┘
```

---

## Composants UI détaillés

### 1. Tachymètre (colonne gauche, haut)
- Jauge ronde (arc de cercle) de **0 à 7000 RPM**
- Zone rouge à partir de **5000 RPM** (redline)
- Aiguille animée sur les changements
- Valeur numérique affichée au centre : **"2500 RPM"**
- Couleur : blanc `#F1F1F1`, zone rouge `#EF4444`
- **DID source** : `0x2001` (uint16)

### 2. Speedomètre (colonne gauche, bas)
- Jauge ronde de **0 à 240 km/h**
- Aiguille animée
- Valeur numérique : **"85 km/h"**
- Couleur : blanc
- **DID source** : `0x2003` (float)

### 3. Jauges secondaires (colonne centrale, haut)
3 petites jauges verticales côte à côte (type `PedalGauge` du car-input-dashboard) :

| Jauge | Min | Max | Unité | Couleur | DID |
|-------|-----|-----|-------|---------|-----|
| Température moteur | 40 | 130 | °C | `#F97316` (orange) → `#EF4444` (rouge si >110°C) | `0x2002` (float) |
| Niveau carburant | 0 | 100 | % | `#22C55E` (vert) → `#EAB308` (jaune si <15%) | `0x2008` (uint8) |
| Pression d'huile | 0 | 5.0 | bar | `#3B82F6` (bleu) → `#EF4444` (rouge si <0.5 bar) | `0x2007` (float) |

### 4. Informations véhicule (colonne centrale, milieu)
- **Rapport engagé** : affichage large "GEAR 4" avec une police bold
- **Mode de conduite** : "CITY" / "HIGHWAY" / "SPORT" avec pastille colorée (bleu/vert/rouge)

### 5. Session UDS & Sécurité (colonne centrale, bas)

Indicateur d'état :
- **Session** : `DEFAULT (0x01)` / `EXTENDED (0x03)` / `PROGRAMMING (0x02)` — texte coloré
- **Sécurité** : cadenas 🔒 (locked, rouge) / 🔓 (unlocked, vert)

Boutons d'action :
| Bouton | Action |
|--------|--------|
| **Default** | Envoie `SESSION 1` → passe en session Default |
| **Extended** | Envoie `SESSION 3` → le middleware fait seed/key auto, statut "Unlocking..." pendant l'opération |
| **Unlock** | Envoie `SECURITY` → force un déverrouillage si déjà en Extended |
| **Reset** | Envoie `ECU_RESET 1` → confirmation dialog |
| **Clear DTC** | Envoie `CLEAR_DTC` → confirmation dialog |

**Comportement du bouton Extended** :
1. Dashboard envoie `SESSION 3`
2. Middleware répond `OK\nSESSION=0x03 SECURITY=0`
3. Dashboard affiche "Unlocking..." et envoie immédiatement `SECURITY`
4. Middleware fait seed/key et répond `OK\nSECURITY=1`
5. Dashboard met à jour l'icône 🔓

### 6. Panneau DTC (colonne droite)
6 lignes, une pour chaque DTC. Chaque ligne est un petit panneau avec :

```
┌──────────────────────────────────────────┐
│  🔴 P0190  Fuel Pressure Sensor         │
│  Status: 0x29  [✔️][✔️][ ][✔️][ ][✔️][ ][ ] │
│          TF TFTC PND CFD TNS TFS TNTC MIL │
└──────────────────────────────────────────┘
```

- **LED** : 🟢 (status=0x00, pas de défaut) / 🟡 (status a bit 0 ou 2, défaut en cours mais pas confirmé) / 🔴 (status bit 3 set = confirmé)
- **Code DTC** : sur 3 bytes (ex: `0x000190`)
- **Nom** : lecture humaine
- **Status byte** : hexadécimal `0x29`
- **8 bits** : chaque bit affiché comme une case cochée ✔️ ou vide
- **Légende** sous chaque bit

Les 6 DTCs à monitorer :

| Code | Nom |
|------|-----|
| `0x000190` | P0190 — Fuel Pressure Sensor |
| `0x000500` | P0500 — Vehicle Speed Sensor |
| `0x000461` | P0461 — Fuel Level Sensor |
| `0x000520` | P0520 — Oil Pressure Sensor |
| `0x021900` | P0219 — Engine Overspeed |
| `0x021700` | P0217 — Engine Over Temp |

### 7. Status bar (tout en bas de la fenêtre)
- Indicateur de connexion au middleware (vert/rouge)
- Dernière mise à jour : "Updated: 14:32:05.123"
- Cycle count : "Cycle #1523"

---

## Détails techniques PyQt6

### Style global
- Même thème sombre que `car-input-dashboard` :
  - `DARK_BG = "#121212"`
  - `PANEL_BG = "#18191C"`
  - `BORDER = "#2A2C30"`
  - `TEXT_PRIMARY = "#F1F1F1"`
  - `TEXT_SECONDARY = "#9AA0A6"`
- Police : `"Segoe UI"` sur Windows, fallback `"Inter"` ou `"Roboto"`
- Toutes les jauges sont des `QWidget` custom avec `paintEvent` utilisant `QPainter`

### Structure des fichiers
```
diagnostic-dashboard/
├── main.py                  # Entry point, TCP connection, polling loop
├── communication/
│   ├── __init__.py
│   └── ecu_bridge.py        # TCP client, send/receive text commands
├── models/
│   ├── __init__.py
│   └── engine_state.py      # Dataclass with all parsed state
├── ui/
│   ├── __init__.py
│   ├── dashboard.py          # Main window, layout
│   ├── gauges.py             # RoundGauge, VerticalGauge widgets
│   ├── dtc_panel.py          # DTC list with LEDs and status bits
│   └── session_bar.py        # Session/security indicators + buttons
└── requirements.txt          # PyQt6>=6.6.0
```

### Polling loop (dans main.py)
```python
class PollingManager(QObject):
    state_updated = pyqtSignal(EngineState)
    dtc_updated = pyqtSignal(list)  # list of DTC entries

    def __init__(self, bridge):
        self._bridge = bridge
        self._state_timer = QTimer()   # 300ms
        self._dtc_timer = QTimer()     # 1000ms
        self._tickle_timer = QTimer()  # 2000ms
```

### Gauge circulaire (RoundGauge)
- `paintEvent` dessine :
  1. Arc de fond gris foncé (`#1E1F22`)
  2. Arc de valeur (coloré, épaisseur ~12px)
  3. Graduations (tous les 500 RPM / 20 km/h)
  4. Aiguille (ligne fine avec point central)
  5. Texte de valeur au centre
- Animation : `QPropertyAnimation` sur la valeur affichée (durée 200ms, easing OutCubic)
- Méthodes : `set_value(v)`, `set_unit(s)`

### Bits du status byte DTC
| Bit | Nom | Signification |
|-----|-----|-------------|
| 0 | TF | testFailed |
| 1 | TFTC | testFailedThisCycle |
| 2 | PND | pendingDTC |
| 3 | CFD | confirmedDTC |
| 4 | TNS | testNotCompletedSinceLastClear |
| 5 | TFS | testFailedSinceLastClear |
| 6 | TNTC | testNotCompletedThisCycle |
| 7 | MIL | warningIndicatorRequested |

---

## Contraintes et cas particuliers

1. **Perte de connexion** : si le TCP ne répond pas pendant 3 tentatives consécutives, passer tous les affichages en `"--"` (ou `"---"`) et la LED de connexion en rouge. Tentative de reconnexion automatique toutes les 2 secondes.

2. **Timeout session** : si aucun `TICKLE` n'est envoyé pendant 5 secondes, la session UDS revient à Default. Le dashboard doit envoyer `TICKLE` toutes les 2s et afficher un compteur "Session expires in Xs".

3. **Transition Extended** : le bouton Extended doit :
   - Envoyer `SESSION 3`
   - Attendre la réponse
   - Puis automatiquement envoyer `SECURITY`
   - Afficher "Unlocking..." entre les deux
   - Si échec, afficher "Security denied" en rouge

4. **Redimensionnement** : la fenêtre doit être redimensionnable. Les jauges et le panneau DTC doivent s'adapter proportionnellement.

5. **Arrêt propre** : à la fermeture de la fenêtre, envoyer `SESSION 1` pour repasser en Default, puis fermer la socket.

---

## Étapes de réalisation recommandées

1. **`ecu_bridge.py`** — classe `ECUBridge` avec `connect()`, `send(cmd) → str`, `disconnect()`, un timeout de 3s
2. **`engine_state.py`** — dataclass `EngineState(rpm, speed, temp, fuel, oil_press, gear, mode, session, security)`
3. **`gauges.py`** — `RoundGauge` widget réutilisable (angle start 135°, angle span 270°), puis `VerticalGauge`
4. **`dtc_panel.py`** — `DTCPanel` avec 6 `DTCLine` (chacune avec LED, code, nom, status byte)
5. **`session_bar.py`** — `SessionBar` avec indicateurs + boutons
6. **`dashboard.py`** — `DiagnosticDashboard(QMainWindow)` assemble tout
7. **`main.py`** — boucle de polling avec les 3 timers
