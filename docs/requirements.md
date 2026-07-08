# Spécification des Exigences (Requirements) — ECU Simulator Peugeot 508

## REQ-0 : Système de Simulation d'ECU Moteur

L'ECU Simulator reproduit le comportement d'un calculateur moteur (ECU) de Peugeot 508 sur microcontrôleur ESP32-S3 sous Zephyr RTOS, communicant par DoIP (ISO 13400-2) et UDS (ISO 14229), avec une interface de commande dédiée pour le pilotage des entrées simulateur.

---

## REQ-1 : Modèle Moteur

Simulation du comportement dynamique d'un moteur Diesel 2.0 BlueHDi.

| ID | Exigence | Sous-exigences |
|----|----------|----------------|
| REQ-1.1 | Courbe de couple réaliste | Courbe basée RPM, max 380 Nm entre 2200–2500 RPM |
| REQ-1.2 | Dynamique du régime | Inertie 0.18 kg·m², accélération angulaire via couple net |
| REQ-1.3 | Boîte de vitesses | 6 rapports (3.54→0.62), pont 3.15, rayon roue 0.33 m, upshift à 3200 RPM, downshift à 1300 RPM |
| REQ-1.4 | Résistances à l'avancement | Roulement (Crr=0.012), aéro (Cd=0.28, S=2.3 m²), frottements internes, frein moteur |
| REQ-1.5 | Régulation de ralenti | PID cible 750 RPM, actif si throttle < 5% et speed < 3 km/h |
| REQ-1.6 | Modèle thermique | Chauffe par puissance moteur, refroidissement naturel + thermostat (90°C) + ventilateur PWM |
| REQ-1.7 | Consommation carburant | Basée sur puissance moteur + ralenti |
| REQ-1.8 | Pression d'huile | Fonction du régime et de la température |
| REQ-1.9 | Panne simulée | Boutons GPIO : RPM forcé à 7200, température forcée à 220°C |

---

## REQ-2 : Limitation de Vitesse

| ID | Exigence | Sous-exigences |
|----|----------|----------------|
| REQ-2.1 | Limiteur physique | La vitesse est plafonnée à 220 km/h quelle que soit la puissance disponible |
| REQ-2.2 | Dynamique libre | La vitesse est calculée par la dynamique moteur + transmission (pas de mapping direct throttle→speed) |

---

## REQ-3 : Brake Override System

| ID | Exigence | Sous-exigences |
|----|----------|----------------|
| REQ-3.1 | Réduction progressive | Le throttle effectif est réduit linéairement de 100%→0% quand le frein passe de 0%→40% |
| REQ-3.2 | Annulation totale | Frein ≥ 40% → throttle effectif = 0% |
| REQ-3.3 | Seuil de vitesse | Brake Override actif uniquement si speed > 5 km/h (pas de gêne en manœuvre parking) |

---

## REQ-4 : State Vector

Stockage thread-safe de l'état complet du véhicule.

| ID | Exigence | Sous-exigences |
|----|----------|----------------|
| REQ-4.1 | Mutex | Tous les accès sont protégés par mutex |
| REQ-4.2 | Champs dynamiques | RPM, Speed, Temp, Gear, Oil pressure, Fuel level, Throttle, Brake, BrakeLight |
| REQ-4.3 | Champs de contrôle | Drive Mode (CITY/HIGHWAY/SPORT), UDS Session, Security status |
| REQ-4.4 | Identification | VIN (17 car.), MAC (6 oct.) |

---

## REQ-5 : Communication

| ID | Exigence | Sous-exigences |
|----|----------|----------------|
| REQ-5.1 | WiFi station | Connexion au SSID "Slaoui" avant démarrage des services |
| REQ-5.2 | **DoIP (port 13400)** | Conforme ISO 13400-2 |
| REQ-5.2.1 | UDP discovery | Répond aux Vehicle Identification Requests (0x0001) avec Vehicle Announcement |
| REQ-5.2.2 | TCP diagnostic | Routing Activation (0x0005/0x0006) obligatoire avant tout message diagnostic |
| REQ-5.2.3 | UDS transport | Diagnostic Message (0x8001) encapsulé SA+TA+UDS, forward vers uds_core |
| REQ-5.2.4 | Un client TCP à la fois | Conforme ISO 13400-2 §7.1 |
| REQ-5.3 | **Control Server (port 5000)** | Interface texte pour piloter les entrées du simulateur |
| REQ-5.3.1 | SET_THROTTLE | Écrit la valeur 0–100% dans le state vector |
| REQ-5.3.2 | SET_BRAKE | Écrit la valeur 0–100% dans le state vector |
| REQ-5.3.3 | SET_DRIVE_MODE | Écrit le mode 0=CITY, 1=HIGHWAY, 2=SPORT |
| REQ-5.3.4 | GET_STATE | Retourne RPM, Speed, Throttle, Brake, Mode, Gear, Temp, Fuel |

---

## REQ-6 : Services UDS (ISO 14229)

| ID | Exigence | Sous-exigences |
|----|----------|----------------|
| REQ-6.1 | DiagnosticSessionControl (0x10) | Default(1), Programming(2), Extended(3) |
| REQ-6.2 | ECUReset (0x11) | Réinitialisation réelle via CONFIG_REBOOT |
| REQ-6.3 | ClearDiagnosticInfo (0x14) | Efface toutes les DTCs et freeze frames |
| REQ-6.4 | ReadDTCInformation (0x19) | Sub 01/02/04/0A/50/51 |
| REQ-6.5 | ReadDataByIdentifier (0x22) | DID 0x2001–0x200A, 0xF190, 0xF1A0 |
| REQ-6.6 | SecurityAccess (0x27) | Seed 4 octets, Key = ~seed |
| REQ-6.7 | WriteDataByIdentifier (0x2E) | Drive Mode, Session, Security |
| REQ-6.8 | TesterPresent (0x3E) | Sans timeout S3 |

---

## REQ-7 : Diagnostic (DTC)

| ID | Exigence | Sous-exigences |
|----|----------|----------------|
| REQ-7.1 | Création DTC | Nouvelle entrée si test failed et debounce ≥ 5 |
| REQ-7.2 | Confirmation 2-trip | Confirmé si pending au cycle précédent + debounce atteint |
| REQ-7.3 | Freeze frame | 10 snapshots max, stocke RPM/Temp/Speed/Oil/Fuel/Throttle/Brake |
| REQ-7.4 | Aging | After 10 cycles propres, effacement du statut confirmé |
| REQ-7.5 | Persistance NVS | DTCs et freeze frames restaurés au démarrage |
| REQ-7.6 | DTCs surveillés | RPM > 6000 → 0x021900, Temp > 145°C → 0x021700 |

---

## REQ-8 : Plateforme

| ID | Exigence |
|----|----------|
| REQ-8.1 | Microcontrôleur : ESP32-S3 (DevKitC) |
| REQ-8.2 | RTOS : Zephyr RTOS |
| REQ-8.3 | Langage : C (pas de C++, pas d'allocation dynamique, pas de libs externes) |
| REQ-8.4 | Thread engine : 10 Hz, stack 2048, prio 5 |
| REQ-8.5 | Thread DoIP UDP : stack 2048, prio 6 |
| REQ-8.6 | Thread DoIP TCP : stack 4096, prio 5 |
| REQ-8.7 | Thread Control Server : stack 2048, prio 6 |
