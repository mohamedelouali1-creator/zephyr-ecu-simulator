import dearpygui.dearpygui as dpg
import serial
import serial.tools.list_ports
import threading
import time
import math
import re
import os

# ─── State ────────────────────────────────────────────────────────────────────
_state = {
    "rpm": 0,
    "speed": 0.0,
    "temp": 0.0,
    "throttle": 0,
    "brake": 0,
    "brake_light": False,
    "gear": 1,
    "mode": 0,
}

_ser = None
_ser_lock = threading.Lock()
_mode_names = ["City", "Highway", "Sport"]
_uds_log = []
_UDS_LOG_MAX = 100

# ─── Style constants ──────────────────────────────────────────────────────────
PANEL_DARK = (30, 30, 38, 255)
ACCENT_GREEN = (0, 220, 120, 255)
ACCENT_RED = (220, 50, 50, 255)
ACCENT_ORANGE = (255, 160, 40, 255)
TEXT_COLOR = (200, 200, 210, 255)


def _find_mono_font(size):
    candidates = [
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
        "/System/Library/Fonts/Menlo.ttc",
    ]
    for p in candidates:
        if os.path.exists(p):
            return dpg.add_font(p, size)
    return None


# ─── Serial reader thread ─────────────────────────────────────────────────────
def _serial_reader():
    partial = b""
    global _ser
    while True:
        time.sleep(0.01)
        with _ser_lock:
            s = _ser
            if s is None or not s.is_open:
                continue
            try:
                n = s.in_waiting
                if n:
                    partial += s.read(n)
            except Exception:
                continue

        while b"\n" in partial:
            line, partial = partial.split(b"\n", 1)
            raw = line.decode(errors="replace").strip()
            if raw.startswith("STATE|"):
                for pair in raw[6:].split("|"):
                    if ":" not in pair:
                        continue
                    k, v = pair.split(":", 1)
                    k = k.strip().lower()
                    try:
                        if k == "rpm":
                            _state["rpm"] = int(v)
                        elif k == "spd":
                            _state["speed"] = float(v)
                        elif k == "tmp":
                            _state["temp"] = float(v)
                        elif k == "thr":
                            _state["throttle"] = int(v)
                        elif k == "brk":
                            _state["brake"] = int(v)
                        elif k == "brl":
                            _state["brake_light"] = bool(int(v))
                        elif k == "gear":
                            _state["gear"] = int(v)
                        elif k == "mode":
                            _state["mode"] = int(v)
                    except ValueError:
                        pass
            elif raw.startswith("UDS_RSP"):
                _uds_log.append(raw)
                if len(_uds_log) > _UDS_LOG_MAX:
                    _uds_log.pop(0)


def _send(cmd: str, val: int):
    with _ser_lock:
        if _ser and _ser.is_open:
            try:
                _ser.write(f"{cmd} {val}\n".encode())
            except Exception:
                pass

def _send_raw(text: str):
    with _ser_lock:
        if _ser and _ser.is_open:
            try:
                _ser.write(f"{text}\n".encode())
            except Exception:
                pass

def _on_uds_send():
    txt = dpg.get_value("uds_input").strip()
    if not txt:
        return
    dpg.set_value("uds_input", "")
    _uds_log.append(f">>> {txt}")
    if len(_uds_log) > _UDS_LOG_MAX:
        _uds_log.pop(0)
    _send_raw(txt)


# ─── UI callbacks ─────────────────────────────────────────────────────────────
def _on_throttle(sender, app_data):
    _state["throttle"] = int(app_data)
    _send("THR", int(app_data))


def _on_brake(sender, app_data):
    _state["brake"] = int(app_data)
    _send("BRK", int(app_data))


def _on_mode(sender, app_data):
    mode = round(app_data)
    if mode < 0: mode = 0
    if mode > 2: mode = 2
    _state["mode"] = mode
    dpg.set_value("mode_knob", float(mode))
    _send("MODE", mode)


def _on_connect(sender, app_data, user_data):
    port = dpg.get_value("port_combo")
    global _ser
    try:
        s = serial.Serial(port, 115200, timeout=0.1)
        with _ser_lock:
            _ser = s
    except Exception as e:
        dpg.configure_item("port_dialog", show=False)
        with dpg.window(label="Error", modal=True, width=350, height=120,
                        tag="err_win", no_close=False, on_close=lambda: dpg.delete_item("err_win")):
            dpg.add_text(f"Failed to open {port}:")
            dpg.add_text(str(e), wrap=300)
            dpg.add_button(label="Try Again", callback=lambda: (
                dpg.delete_item("err_win"), dpg.configure_item("port_dialog", show=True)))
        return
    dpg.delete_item("port_dialog")
    t = threading.Thread(target=_serial_reader, daemon=True)
    t.start()
    _state["connected"] = True


_uds_log_prev_len = 0

def _update_display():
    s = _state

    dpg.set_value("txt_rpm", f"{s['rpm']} RPM")
    dpg.set_value("txt_speed", f"{s['speed']:.1f} km/h")
    dpg.set_value("txt_temp", f"{s['temp']:.1f} °C")
    dpg.set_value("txt_gear", f"Gear  {s['gear']}")
    dpg.configure_item("txt_brake_light", show=s["brake_light"])

    dpg.set_value("slider_throttle", s["throttle"])
    dpg.set_value("slider_brake", s["brake"])

    dpg.set_value("mode_knob", float(s["mode"]))
    dpg.set_value("mode_label", _mode_names[s["mode"]])

    _draw_rpm_gauge(s["rpm"])

    global _uds_log_prev_len
    if len(_uds_log) != _uds_log_prev_len:
        _uds_log_prev_len = len(_uds_log)
        dpg.set_value("uds_log_text", "\n".join(_uds_log[-20:]))


# ─── RPM gauge ────────────────────────────────────────────────────────────────
def _draw_rpm_gauge(rpm: int):
    dpg.delete_item("gauge_canvas", children_only=True)
    cx, cy, r = 200, 200, 170

    dpg.draw_circle((cx, cy), r, color=(60, 60, 70, 255), segments=64, parent="gauge_canvas")
    dpg.draw_circle((cx, cy), r - 20, color=(60, 60, 70, 255), segments=64, parent="gauge_canvas")

    max_rpm = 6000
    frac = min(rpm / max_rpm, 1.0)
    start_deg = 225.0
    sweep_deg = -270.0 * frac

    color = ACCENT_GREEN
    if frac > 0.8:
        color = ACCENT_RED
    elif frac > 0.6:
        color = ACCENT_ORANGE

    seg_count = max(2, int(270 * frac / 3))
    for i in range(seg_count):
        a1 = math.radians(start_deg + sweep_deg * i / seg_count)
        a2 = math.radians(start_deg + sweep_deg * (i + 1) / seg_count)
        x1 = cx + (r - 10) * math.cos(a1)
        y1 = cy + (r - 10) * math.sin(a1)
        x2 = cx + (r - 10) * math.cos(a2)
        y2 = cy + (r - 10) * math.sin(a2)
        dpg.draw_line((x1, y1), (x2, y2), color=color, thickness=6, parent="gauge_canvas")

    for rpm_val in range(0, max_rpm + 1, 1000):
        f = rpm_val / max_rpm
        a = math.radians(start_deg - 270.0 * f)
        inner = r - 35
        outer = r - 10
        dpg.draw_line(
            (cx + inner * math.cos(a), cy + inner * math.sin(a)),
            (cx + outer * math.cos(a), cy + outer * math.sin(a)),
            color=(150, 150, 160, 255), thickness=3, parent="gauge_canvas",
        )

    a_needle = math.radians(start_deg - 270.0 * frac)
    nx = cx + (r - 30) * math.cos(a_needle)
    ny = cy + (r - 30) * math.sin(a_needle)
    dpg.draw_line((cx, cy), (nx, ny), color=TEXT_COLOR, thickness=4, parent="gauge_canvas")
    dpg.draw_circle((cx, cy), 8, fill=TEXT_COLOR, parent="gauge_canvas")


# ─── Build UI ─────────────────────────────────────────────────────────────────
def build_ui():
    dpg.create_viewport(title="ECU Dashboard", width=1280, height=720)

    with dpg.font_registry():
        mono = _find_mono_font(20)
        mono_big = _find_mono_font(36)

    with dpg.theme() as global_theme:
        with dpg.theme_component(dpg.mvAll):
            dpg.add_theme_color(dpg.mvThemeCol_WindowBg, PANEL_DARK)
            dpg.add_theme_style(dpg.mvStyleVar_WindowRounding, 8)
            dpg.add_theme_style(dpg.mvStyleVar_FrameRounding, 6)
        dpg.bind_theme(global_theme)

    # ── Port selection dialog ──
    ports = serial.tools.list_ports.comports()
    port_list = [p.device for p in ports] or ["/dev/ttyACM0", "/dev/ttyUSB0", "COM3"]

    with dpg.window(label="Connect to ECU", modal=True, tag="port_dialog",
                    width=400, height=200, no_close=True, pos=(200, 200)):
        dpg.add_text("Select Serial Port:")
        dpg.add_combo(items=port_list, default_value=port_list[0], tag="port_combo")
        dpg.add_spacer(height=10)
        dpg.add_button(label="Connect", callback=_on_connect)

    # ── Main dashboard window ──
    with dpg.window(label="ECU Dashboard", tag="main", width=1280, height=720,
                    no_title_bar=True, no_resize=True, no_move=True):
        with dpg.group(horizontal=True):
            with dpg.child_window(width=250, height=680):
                dpg.add_text("Throttle", color=ACCENT_GREEN)
                dpg.add_slider_int(tag="slider_throttle", default_value=0,
                                   min_value=0, max_value=100,
                                   callback=_on_throttle, height=200)
                dpg.add_spacer(height=20)
                dpg.add_text("Brake", color=ACCENT_RED)
                dpg.add_slider_int(tag="slider_brake", default_value=0,
                                   min_value=0, max_value=100,
                                   callback=_on_brake, height=200)

            with dpg.child_window(width=520, height=680):
                dpg.add_drawlist(width=520, height=420, tag="gauge_canvas")
                with dpg.group(horizontal=True):
                    if mono_big:
                        dpg.bind_font(mono_big)
                    dpg.add_text("0 RPM", tag="txt_rpm", color=ACCENT_GREEN)
                if mono:
                    dpg.bind_font(mono)
                dpg.add_text("0.0 km/h", tag="txt_speed", color=TEXT_COLOR)
                dpg.add_text("0.0 °C", tag="txt_temp", color=TEXT_COLOR)

            with dpg.child_window(width=450, height=680):
                dpg.add_text("Drive Mode", color=ACCENT_ORANGE)
                dpg.add_knob_float(tag="mode_knob", default_value=0,
                                   min_value=0, max_value=2,
                                   callback=_on_mode)
                dpg.add_text("City", tag="mode_label", color=TEXT_COLOR)
                dpg.add_spacer(height=30)
                if mono_big:
                    dpg.bind_font(mono_big)
                dpg.add_text("Gear  1", tag="txt_gear", color=TEXT_COLOR)
                dpg.add_spacer(height=10)
                if mono:
                    dpg.bind_font(mono)
                dpg.add_text("Brake Light", tag="txt_brake_light",
                             color=ACCENT_RED, show=False)
                dpg.add_spacer(height=20)
                dpg.add_separator()
                dpg.add_text("UDS Console", color=ACCENT_ORANGE)
                with dpg.group(horizontal=True):
                    dpg.add_input_text(tag="uds_input", width=280,
                                       hint="e.g. 10 03",
                                       callback=_on_uds_send)
                    dpg.add_button(label="Send", callback=_on_uds_send)
                dpg.add_input_text(tag="uds_log_text", multiline=True,
                                   width=430, height=200, readonly=True)

    dpg.set_primary_window("main", True)
    dpg.setup_dearpygui()
    dpg.show_viewport()


# ─── Main ─────────────────────────────────────────────────────────────────────
def main():
    dpg.create_context()
    build_ui()

    while dpg.is_dearpygui_running():
        _update_display()
        dpg.render_dearpygui_frame()

    dpg.destroy_context()
    global _ser
    with _ser_lock:
        if _ser and _ser.is_open:
            _ser.close()


if __name__ == "__main__":
    main()
