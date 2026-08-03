#!/usr/bin/env python3
"""
Generateur de rapport HTML de telemetrie vehicule.
Lit un CSV de logs (RPM, vitesse, temperatures, batterie, etc.)
et produit un dashboard HTML autonome (jauges + graphiques Plotly).

Usage:
    python generate_report.py chemin/vers/telemetry.csv rapport.html
"""

import sys
import os
import pandas as pd
import plotly.graph_objects as go
from plotly.subplots import make_subplots
import plotly.io as pio

# ----------------------------------------------------------------------
# 1. CONFIGURATION
# ----------------------------------------------------------------------

GAUGES_CONFIG = [
    dict(col="RPM", title="Regime moteur", unit="tr/min", vmin=0, vmax=3000,
         steps=[(0, 2400, "#1f9d55"), (2400, 2800, "#e0a800"), (2800, 3000, "#d64545")]),
    dict(col="vehicle_speed_kmh", title="Vitesse", unit="km/h", vmin=0, vmax=60,
         steps=[(0, 40, "#1f9d55"), (40, 55, "#e0a800"), (55, 60, "#d64545")]),
    dict(col="coolant_temp_C", title="Temp. liquide refroid.", unit="C", vmin=0, vmax=120,
         steps=[(0, 95, "#1f9d55"), (95, 110, "#e0a800"), (110, 120, "#d64545")]),
    dict(col="oil_pressure_bar", title="Pression huile", unit="bar", vmin=0, vmax=6,
         steps=[(0, 0.5, "#d64545"), (0.5, 5, "#1f9d55"), (5, 6, "#e0a800")]),
    dict(col="battery_soc_pct", title="Etat de charge batterie", unit="%", vmin=0, vmax=100,
         steps=[(0, 20, "#d64545"), (20, 40, "#e0a800"), (40, 100, "#1f9d55")]),
    dict(col="fuel_level_pct", title="Niveau carburant", unit="%", vmin=0, vmax=100,
         steps=[(0, 15, "#d64545"), (15, 30, "#e0a800"), (30, 100, "#1f9d55")]),
]

TIME_SERIES_CONFIG = [
    (["RPM"], "Regime moteur (RPM)", "tr/min"),
    (["vehicle_speed_kmh"], "Vitesse vehicule", "km/h"),
    (["throttle_pedal_pct", "brake_pedal_pct"], "Pedales accelerateur / frein", "%"),
    (["coolant_temp_C", "battery_temp_C"], "Temperatures", "C"),
    (["battery_voltage_V"], "Tension batterie", "V"),
    (["battery_current_A"], "Courant batterie", "A"),
]

TEMPLATE_COLORS = dict(
    bg="#0f1420", panel="#161c2c", panel2="#1c2333", grid="#2a3146",
    text="#e6e9f0", subtext="#9aa4bf", accent="#4f8cff",
)

pio.templates.default = "plotly_dark"


def load_data(csv_path: str) -> pd.DataFrame:
    df = pd.read_csv(csv_path)
    df.columns = [c.strip() for c in df.columns]
    return df


def build_gauge(df: pd.DataFrame, cfg: dict) -> str:
    if cfg["col"] not in df.columns:
        return ""
    last_val = df[cfg["col"]].iloc[-1]
    fig = go.Figure(go.Indicator(
        mode="gauge+number",
        value=last_val,
        number={"suffix": f" {cfg['unit']}", "font": {"size": 30, "color": TEMPLATE_COLORS["text"]}},
        title={"text": cfg["title"], "font": {"size": 15, "color": TEMPLATE_COLORS["subtext"]}},
        gauge={
            "axis": {"range": [cfg["vmin"], cfg["vmax"]], "tickcolor": TEMPLATE_COLORS["subtext"]},
            "bar": {"color": TEMPLATE_COLORS["accent"], "thickness": 0.28},
            "bgcolor": TEMPLATE_COLORS["panel2"],
            "borderwidth": 0,
            "steps": [{"range": [lo, hi], "color": color} for lo, hi, color in cfg["steps"]],
        },
    ))
    fig.update_layout(
        paper_bgcolor="rgba(0,0,0,0)",
        margin=dict(l=25, r=25, t=50, b=10),
        height=230,
        font={"color": TEMPLATE_COLORS["text"], "family": "Inter, Segoe UI, sans-serif"},
    )
    return pio.to_html(
        fig, include_plotlyjs=False, full_html=False,
        config={"displayModeBar": False, "responsive": True},
        default_width="100%", default_height="100%",
    )


PALETTE = ["#4f8cff", "#ff6b6b", "#48d597", "#f5a623", "#c77dff", "#38bdf8"]


def _hex_to_rgba(hex_color: str, alpha: float) -> str:
    hex_color = hex_color.lstrip("#")
    r, g, b = (int(hex_color[i:i + 2], 16) for i in (0, 2, 4))
    return f"rgba({r},{g},{b},{alpha})"


def build_time_series(df: pd.DataFrame, cols: list, title: str, yaxis: str) -> str:
    cols = [c for c in cols if c in df.columns]
    if not cols:
        return ""
    fig = go.Figure()
    for i, col in enumerate(cols):
        fig.add_trace(go.Scatter(
            x=df["t_s"], y=df[col], mode="lines", name=col,
            line=dict(color=PALETTE[i % len(PALETTE)], width=2),
            fill="tozeroy" if len(cols) == 1 else None,
            fillcolor=_hex_to_rgba(PALETTE[i % len(PALETTE)], 0.15) if len(cols) == 1 else None,
        ))
    fig.update_layout(
        title=dict(text=title, font=dict(size=15, color=TEMPLATE_COLORS["text"])),
        xaxis_title="Temps (s)",
        yaxis_title=yaxis,
        paper_bgcolor="rgba(0,0,0,0)",
        plot_bgcolor="rgba(0,0,0,0)",
        margin=dict(l=50, r=20, t=45, b=40),
        height=320,
        font={"color": TEMPLATE_COLORS["subtext"], "family": "Inter, Segoe UI, sans-serif"},
        legend=dict(orientation="h", y=1.15, x=0, bgcolor="rgba(0,0,0,0)"),
        xaxis=dict(gridcolor=TEMPLATE_COLORS["grid"], zeroline=False),
        yaxis=dict(gridcolor=TEMPLATE_COLORS["grid"], zeroline=False),
        hovermode="x unified",
    )
    return pio.to_html(
        fig, include_plotlyjs=False, full_html=False,
        config={"displayModeBar": False, "responsive": True},
        default_width="100%", default_height="100%",
    )


def build_summary_cards(df: pd.DataFrame) -> str:
    duration = df["t_s"].iloc[-1] - df["t_s"].iloc[0]
    max_speed = df["vehicle_speed_kmh"].max() if "vehicle_speed_kmh" in df else None
    max_rpm = df["RPM"].max() if "RPM" in df else None
    avg_coolant = df["coolant_temp_C"].mean() if "coolant_temp_C" in df else None
    n_points = len(df)
    cards = [
        ("Duree de l'enregistrement", f"{duration:.1f} s"),
        ("Nombre de points", f"{n_points}"),
        ("Vitesse max", f"{max_speed:.1f} km/h" if max_speed is not None else "—"),
        ("RPM max", f"{max_rpm:.0f} tr/min" if max_rpm is not None else "—"),
        ("Temp. moyenne liquide", f"{avg_coolant:.1f} C" if avg_coolant is not None else "—"),
    ]
    html = ""
    for label, value in cards:
        html += f"""
        <div class="kpi-card">
            <div class="kpi-value">{value}</div>
            <div class="kpi-label">{label}</div>
        </div>"""
    return html


HTML_TEMPLATE = """<!DOCTYPE html>
<html lang="fr">
<head>
<meta charset="UTF-8">
<title>Rapport de telemetrie vehicule</title>
<script src="https://cdnjs.cloudflare.com/ajax/libs/plotly.js/2.32.0/plotly.min.js"></script>
<style>
    :root {{
        --bg: {bg}; --panel: {panel}; --panel2: {panel2};
        --grid: {grid}; --text: {text}; --subtext: {subtext}; --accent: {accent};
    }}
    * {{ box-sizing: border-box; }}
    body {{
        margin: 0; padding: 32px 40px 60px;
        background: var(--bg); color: var(--text);
        font-family: 'Inter', 'Segoe UI', sans-serif;
    }}
    header {{ margin-bottom: 28px; }}
    header h1 {{ margin: 0 0 4px; font-size: 26px; font-weight: 700; }}
    header p {{ margin: 0; color: var(--subtext); font-size: 14px; }}
    .section-title {{
        font-size: 15px; text-transform: uppercase; letter-spacing: 0.08em;
        color: var(--subtext); margin: 36px 0 14px; font-weight: 600;
    }}
    .kpi-row {{ display: flex; gap: 16px; flex-wrap: wrap; }}
    .kpi-card {{
        background: var(--panel); border: 1px solid var(--grid);
        border-radius: 12px; padding: 16px 20px; flex: 1; min-width: 150px;
    }}
    .kpi-value {{ font-size: 22px; font-weight: 700; color: var(--accent); }}
    .kpi-label {{ font-size: 12.5px; color: var(--subtext); margin-top: 4px; }}
    .grid-gauges {{
        display: grid; grid-template-columns: repeat(auto-fit, minmax(230px, 1fr));
        gap: 16px;
    }}
    .grid-charts {{
        display: grid; grid-template-columns: repeat(auto-fit, minmax(420px, 1fr));
        gap: 16px;
    }}
    .panel {{
        background: var(--panel); border: 1px solid var(--grid);
        border-radius: 12px; padding: 10px 14px 4px;
        overflow: hidden;
    }}
    .panel-gauge {{ height: 244px; }}
    .panel-chart {{ height: 340px; }}
    .panel-gauge > div, .panel-chart > div {{ width: 100% !important; height: 100% !important; }}
    .panel-gauge .js-plotly-plot, .panel-chart .js-plotly-plot,
    .panel-gauge .plot-container, .panel-chart .plot-container,
    .panel-gauge .svg-container, .panel-chart .svg-container {{
        width: 100% !important; height: 100% !important;
    }}
    footer {{
        margin-top: 40px; color: var(--subtext); font-size: 12px;
        border-top: 1px solid var(--grid); padding-top: 14px;
    }}
</style>
</head>
<body>
<header>
    <h1>Rapport de telemetrie vehicule</h1>
    <p>Source : {source_name} — Genere le {generated_at}</p>
</header>
<div class="section-title">Resume</div>
<div class="kpi-row">{kpi_cards}</div>
<div class="section-title">Etat instantane (dernier point)</div>
<div class="grid-gauges">{gauges_html}</div>
<div class="section-title">Series temporelles</div>
<div class="grid-charts">{charts_html}</div>
<footer></footer>
<script>
window.addEventListener("load", function () {{
    document.querySelectorAll(".js-plotly-plot").forEach(function (gd) {{
        Plotly.Plots.resize(gd);
    }});
    window.addEventListener("resize", function () {{
        document.querySelectorAll(".js-plotly-plot").forEach(function (gd) {{
            Plotly.Plots.resize(gd);
        }});
    }});
}});
</script>
</body>
</html>
"""


def generate_report(csv_path: str, output_path: str):
    df = load_data(csv_path)
    gauges_html = ""
    for cfg in GAUGES_CONFIG:
        g = build_gauge(df, cfg)
        if g:
            gauges_html += f'<div class="panel panel-gauge">{g}</div>'
    charts_html = ""
    for cols, title, yaxis in TIME_SERIES_CONFIG:
        c = build_time_series(df, cols, title, yaxis)
        if c:
            charts_html += f'<div class="panel panel-chart">{c}</div>'
    kpi_cards = build_summary_cards(df)
    from datetime import datetime
    html = HTML_TEMPLATE.format(
        **TEMPLATE_COLORS,
        source_name=csv_path.split("/")[-1],
        generated_at=datetime.now().strftime("%Y-%m-%d %H:%M"),
        kpi_cards=kpi_cards,
        gauges_html=gauges_html,
        charts_html=charts_html,
    )
    os.makedirs(os.path.dirname(output_path), exist_ok=True)
    with open(output_path, "w", encoding="utf-8") as f:
        f.write(html)
    print(f"Rapport HTML genere : {output_path}")


if __name__ == "__main__":
    csv_arg = sys.argv[1] if len(sys.argv) > 1 else "telemetry.csv"
    out_arg = sys.argv[2] if len(sys.argv) > 2 else "rapport.html"
    generate_report(csv_arg, out_arg)
