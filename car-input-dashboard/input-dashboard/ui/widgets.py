"""
ui/widgets.py

Custom-painted widgets that give the dashboard its automotive look:

- PedalGauge: a vertical pedal-style gauge (throttle or brake). Supports
  mouse drag to set the value and animates smoothly toward any value set
  programmatically (e.g. from a keyboard shortcut).
- ModeSelector: two large illuminated buttons for CITY / SPORT with a
  smoothly animated highlight.
- ConnectionIndicator: a small pulsing dot + label showing link status.

All widgets are purely visual / input components -- they know nothing
about the ECU or the data model. They only emit plain Qt signals with
plain values; the dashboard wires those into the model.
"""

from __future__ import annotations

from PyQt6.QtCore import (
    QEasingCurve,
    QPropertyAnimation,
    QRectF,
    Qt,
    pyqtProperty,
    pyqtSignal,
)
from PyQt6.QtGui import QColor, QFont, QLinearGradient, QMouseEvent, QPainter, QPainterPath
from PyQt6.QtWidgets import QHBoxLayout, QLabel, QPushButton, QVBoxLayout, QWidget

from models.driver_inputs import DriveMode


# ========================================================================
# Pedal gauge (throttle / brake)
# ========================================================================
class PedalGauge(QWidget):
    """
    Vertical pedal-style gauge. Bottom = 0%, top = 100%.

    The visible fill level is a separate animated property (`displayValue`)
    from the logical `value`, so that programmatic changes (keyboard,
    reset) animate smoothly, while dragging still feels immediate.
    """

    valueChanged = pyqtSignal(int)

    def __init__(
        self,
        label: str,
        color_top: str,
        color_bottom: str,
        parent: QWidget | None = None,
    ) -> None:
        super().__init__(parent)
        self._label = label
        self._color_top = QColor(color_top)
        self._color_bottom = QColor(color_bottom)
        self._value: int = 0
        self._display_value: float = 0.0
        self._dragging = False

        self.setMinimumSize(140, 320)
        self.setCursor(Qt.CursorShape.PointingHandCursor)

        self._animation = QPropertyAnimation(self, b"displayValue", self)
        self._animation.setDuration(180)
        self._animation.setEasingCurve(QEasingCurve.Type.OutCubic)

    # ------------------------------------------------------------------ #
    # Animated property plumbing
    # ------------------------------------------------------------------ #
    def _get_display_value(self) -> float:
        return self._display_value

    def _set_display_value(self, v: float) -> None:
        self._display_value = v
        self.update()

    displayValue = pyqtProperty(float, _get_display_value, _set_display_value)

    # ------------------------------------------------------------------ #
    # Public API
    # ------------------------------------------------------------------ #
    @property
    def value(self) -> int:
        return self._value

    def set_value(self, value: int, *, animate: bool = True) -> None:
        """Set the pedal value (0-100), optionally animated, and notify listeners."""
        clamped = max(0, min(100, int(value)))
        if clamped == self._value:
            return
        self._value = clamped

        if animate:
            self._animation.stop()
            self._animation.setStartValue(self._display_value)
            self._animation.setEndValue(float(clamped))
            self._animation.start()
        else:
            self._set_display_value(float(clamped))

        self.valueChanged.emit(self._value)

    def nudge(self, delta: int) -> None:
        """Increment/decrement the value, e.g. from a keyboard shortcut."""
        self.set_value(self._value + delta)

    # ------------------------------------------------------------------ #
    # Mouse interaction: click/drag anywhere on the gauge to set value
    # ------------------------------------------------------------------ #
    def mousePressEvent(self, event: QMouseEvent) -> None:
        self._dragging = True
        self._update_value_from_mouse(event.position().y())

    def mouseMoveEvent(self, event: QMouseEvent) -> None:
        if self._dragging:
            self._update_value_from_mouse(event.position().y())

    def mouseReleaseEvent(self, event: QMouseEvent) -> None:
        self._dragging = False

    def _update_value_from_mouse(self, y: float) -> None:
        track_rect = self._track_rect()
        if track_rect.height() <= 0:
            return
        ratio = 1.0 - (y - track_rect.top()) / track_rect.height()
        ratio = max(0.0, min(1.0, ratio))
        # Dragging should feel immediate, not eased.
        self.set_value(round(ratio * 100), animate=False)

    # ------------------------------------------------------------------ #
    # Painting
    # ------------------------------------------------------------------ #
    def _track_rect(self) -> QRectF:
        margin_top = 46.0
        margin_bottom = 46.0
        track_width = 64.0
        x = (self.width() - track_width) / 2
        return QRectF(x, margin_top, track_width, self.height() - margin_top - margin_bottom)

    def paintEvent(self, event) -> None:  # noqa: D102
        painter = QPainter(self)
        painter.setRenderHint(QPainter.RenderHint.Antialiasing)

        track = self._track_rect()
        radius = track.width() / 2

        # --- pedal label -------------------------------------------------
        painter.setFont(QFont("Segoe UI", 11, QFont.Weight.DemiBold))
        painter.setPen(QColor("#9AA0A6"))
        painter.drawText(
            QRectF(0, 4, self.width(), 24),
            Qt.AlignmentFlag.AlignHCenter,
            self._label.upper(),
        )

        # --- track background ---------------------------------------------
        track_path = QPainterPath()
        track_path.addRoundedRect(track, radius, radius)
        painter.fillPath(track_path, QColor("#1E1F22"))

        # --- fill ------------------------------------------------------
        ratio = self._display_value / 100.0
        fill_height = track.height() * ratio
        fill_rect = QRectF(track.x(), track.bottom() - fill_height, track.width(), fill_height)

        painter.save()
        painter.setClipPath(track_path)
        gradient = QLinearGradient(0, fill_rect.top(), 0, fill_rect.bottom())
        gradient.setColorAt(0.0, self._color_top)
        gradient.setColorAt(1.0, self._color_bottom)
        painter.fillRect(fill_rect, gradient)
        painter.restore()

        # --- track border -------------------------------------------------
        painter.setPen(QColor("#2A2C30"))
        painter.setBrush(Qt.BrushStyle.NoBrush)
        painter.drawPath(track_path)

        # --- percentage readout --------------------------------------------
        painter.setFont(QFont("Segoe UI", 22, QFont.Weight.Bold))
        painter.setPen(QColor("#F1F1F1"))
        painter.drawText(
            QRectF(0, track.bottom() + 6, self.width(), 34),
            Qt.AlignmentFlag.AlignHCenter,
            f"{self._value}%",
        )


# ========================================================================
# Drive mode selector
# ========================================================================
class ModeSelector(QWidget):
    """Two large illuminated buttons for CITY / SPORT."""

    modeChanged = pyqtSignal(DriveMode)

    _ACCENT = {
        DriveMode.CITY: "#3B82F6",
        DriveMode.SPORT: "#EF4444",
    }

    def __init__(self, parent: QWidget | None = None) -> None:
        super().__init__(parent)
        self._mode = DriveMode.CITY

        layout = QHBoxLayout(self)
        layout.setSpacing(16)

        self._city_btn = self._build_button("CITY")
        self._sport_btn = self._build_button("SPORT")

        layout.addWidget(self._city_btn)
        layout.addWidget(self._sport_btn)

        self._city_btn.clicked.connect(lambda: self.set_mode(DriveMode.CITY))
        self._sport_btn.clicked.connect(lambda: self.set_mode(DriveMode.SPORT))

        self._refresh_styles(animate=False)

    def _build_button(self, text: str) -> QPushButton:
        btn = QPushButton(text)
        btn.setCursor(Qt.CursorShape.PointingHandCursor)
        btn.setMinimumHeight(56)
        btn.setFont(QFont("Segoe UI", 13, QFont.Weight.Bold))
        effect_font = btn.font()
        effect_font.setLetterSpacing(QFont.SpacingType.PercentageSpacing, 110)
        btn.setFont(effect_font)
        return btn

    def set_mode(self, mode: DriveMode, *, animate: bool = True) -> None:
        if mode == self._mode:
            return
        self._mode = mode
        self._refresh_styles(animate=animate)
        self.modeChanged.emit(self._mode)

    @property
    def mode(self) -> DriveMode:
        return self._mode

    def _refresh_styles(self, *, animate: bool) -> None:
        for btn, mode in ((self._city_btn, DriveMode.CITY), (self._sport_btn, DriveMode.SPORT)):
            selected = mode == self._mode
            accent = self._ACCENT[mode]
            if selected:
                btn.setStyleSheet(
                    f"""
                    QPushButton {{
                        background-color: {accent};
                        color: #0B0B0C;
                        border: none;
                        border-radius: 12px;
                    }}
                    """
                )
                if animate:
                    self._pulse(btn)
            else:
                btn.setStyleSheet(
                    """
                    QPushButton {
                        background-color: #1E1F22;
                        color: #9AA0A6;
                        border: 1px solid #2A2C30;
                        border-radius: 12px;
                    }
                    QPushButton:hover {
                        border: 1px solid #3B3D42;
                        color: #F1F1F1;
                    }
                    """
                )

    def _pulse(self, btn: QPushButton) -> None:
        anim = QPropertyAnimation(btn, b"minimumHeight", self)
        anim.setDuration(160)
        anim.setStartValue(50)
        anim.setEndValue(56)
        anim.setEasingCurve(QEasingCurve.Type.OutBack)
        anim.start(QPropertyAnimation.DeletionPolicy.DeleteWhenStopped)
        # keep a reference alive until it finishes
        self._active_anim = anim


# ========================================================================
# Connection indicator
# ========================================================================
class ConnectionIndicator(QWidget):
    """Small pulsing dot + label showing ECU link status."""

    def __init__(self, parent: QWidget | None = None) -> None:
        super().__init__(parent)
        self._connected = False
        self._opacity = 1.0

        layout = QHBoxLayout(self)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.setSpacing(8)
        layout.setAlignment(Qt.AlignmentFlag.AlignCenter)

        self._dot = QLabel()
        self._dot.setFixedSize(12, 12)

        self._text = QLabel("DISCONNECTED")
        self._text.setFont(QFont("Segoe UI", 10, QFont.Weight.Bold))

        layout.addWidget(self._dot)
        layout.addWidget(self._text)

        self._animation = QPropertyAnimation(self, b"dotOpacity", self)
        self._animation.setDuration(900)
        self._animation.setStartValue(0.25)
        self._animation.setEndValue(1.0)
        self._animation.setEasingCurve(QEasingCurve.Type.InOutSine)
        self._animation.setLoopCount(-1)

        self._apply_style()

    def _get_dot_opacity(self) -> float:
        return self._opacity

    def _set_dot_opacity(self, v: float) -> None:
        self._opacity = v
        self._apply_style()

    dotOpacity = pyqtProperty(float, _get_dot_opacity, _set_dot_opacity)

    def set_connected(self, connected: bool) -> None:
        if connected == self._connected:
            return
        self._connected = connected
        self._text.setText("CONNECTED" if connected else "DISCONNECTED")
        if connected:
            self._animation.start()
        else:
            self._animation.stop()
            self._opacity = 1.0
        self._apply_style()

    def _apply_style(self) -> None:
        color = QColor("#22C55E") if self._connected else QColor("#EF4444")
        color.setAlphaF(self._opacity if self._connected else 1.0)
        self._dot.setStyleSheet(
            f"background-color: rgba({color.red()},{color.green()},{color.blue()},{color.alphaF():.2f});"
            "border-radius: 6px;"
        )
        self._text.setStyleSheet(
            f"color: {'#22C55E' if self._connected else '#EF4444'};"
        )
