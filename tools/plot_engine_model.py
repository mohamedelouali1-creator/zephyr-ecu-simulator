#!/usr/bin/env python3
"""Parse engine_model.log and plot key ECU signals over time."""

import re
import sys
import matplotlib.pyplot as plt

LOG_PATH = sys.argv[1] if len(sys.argv) > 1 else "engine_model.log"

# Regex pour extraire les données d'une ligne ECU State
re_state = re.compile(
    r"RPM:\s*(\d+)\s*\|\s*Temp:\s*([\d.]+)C\s*\|\s*Speed:\s*([\d.]+)\s*km/h\s*\|\s*Gear:\s*(\d+)"
)
re_oil = re.compile(r"Oil:\s*([\d.]+)bar")
re_fuel = re.compile(r"Fuel:\s*(\d+)%")

time_s = []
rpm, temp, speed, gear, oil, fuel = [], [], [], [], [], []

with open(LOG_PATH) as f:
    t = 0.0
    for line in f:
        m = re_state.search(line)
        if m:
            rpm.append(int(m.group(1)))
            temp.append(float(m.group(2)))
            speed.append(float(m.group(3)))
            gear.append(int(m.group(4)))
            time_s.append(t)
            t += 0.5  # échantillonnage 500 ms
        m = re_oil.search(line)
        if m:
            oil.append(float(m.group(1)))
        m = re_fuel.search(line)
        if m:
            fuel.append(int(m.group(1)))

if not rpm:
    print("Aucune donnée trouvée dans", LOG_PATH)
    sys.exit(1)

fig, axes = plt.subplots(6, 1, figsize=(14, 10), sharex=True)

axes[0].plot(time_s, rpm, color="tab:red", lw=1)
axes[0].set_ylabel("RPM")
axes[0].grid(ls=":")

axes[1].plot(time_s, speed, color="tab:blue", lw=1)
axes[1].set_ylabel("Speed (km/h)")
axes[1].grid(ls=":")

axes[2].step(time_s, gear, color="tab:green", lw=1.5, where="post")
axes[2].set_ylabel("Gear")
axes[2].set_yticks(range(1, 7))
axes[2].grid(ls=":")

axes[3].plot(time_s, temp, color="tab:orange", lw=1)
axes[3].axhline(90, color="gray", ls="--", lw=0.8, label="Thermostat open (90°C)")
axes[3].axhline(92, color="tab:purple", ls="--", lw=0.8, label="Fan target (92°C)")
axes[3].set_ylabel("Coolant Temp (°C)")
axes[3].legend(fontsize=8)
axes[3].grid(ls=":")

axes[4].plot(time_s, oil, color="tab:brown", lw=1)
axes[4].set_ylabel("Oil Pressure (bar)")
axes[4].grid(ls=":")

axes[5].step(time_s, fuel, color="tab:olive", lw=1.5, where="post")
axes[5].set_ylabel("Fuel Level (%)")
axes[5].set_xlabel("Time (s)")
axes[5].grid(ls=":")

fig.suptitle("ECU Simulator - Engine Model State Evolution", fontsize=14)
plt.tight_layout()
plt.savefig("engine_model_plot.png", dpi=150)
plt.show()
