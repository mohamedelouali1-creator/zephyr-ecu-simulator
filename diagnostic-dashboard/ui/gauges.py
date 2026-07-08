"""
gauges.py

Custom-painted QWidget gauges used across the dashboard:
  - RoundGauge:    circular arc gauge (tachometer, speedometer)
  - VerticalGauge: vertical bar gauge (temp, fuel, oil pressure)

Both widgets expose an animated `value` Qt property so the needle / bar
level can be tweened with QPropertyAnimation whenever set_value() is called.
"""

from __future__ import annotations

import math

from PyQt6.QtCore import Qt, QRectF, QPointF, pyqtProperty, QPropertyAnimation, QEasingCurve
from PyQt6.QtGui import QPainter, QColor, QPen, QFont, QConicalGradient
from PyQt6.QtWidgets import QWidget

TEXT_PRIMARY = "#F1F1F1"
TEXT_SECONDARY = "#9AA0A6"
TRACK_BG = "#1E1F22"
BORDER = "#2A2C30"


class RoundGauge(QWidget):
    """Circular arc gauge, e.g. tachometer or speedometer.

    Arc runs from `start_angle` (degrees, Qt convention: 0 = 3 o'clock,
    positive = counter-clockwise) spanning `span_angle` degrees clockwise.
    Default matches the spec: start at 135 deg (7-8 o'clock position),
    spanning 270 deg clockwise.
    """

    def __init__(
        self,
        minimum: float = 0.0,
        maximum: float = 7000.0,
        unit: str = "RPM",
        redline: float | None = None,
        major_step: float | None = None,
        value_format: str = "{:.0f}",
        color: str = "#F1F1F1",
        redline_color: str = "#EF4444",
        parent: QWidget | None = None,
    ):
        super().__init__(parent)
        self._min = minimum
        self._max = maximum
        self._unit = unit
        self._redline = redline
        self._major_step = major_step or (maximum - minimum) / 7
        self._value_format = value_format
        self._color = QColor(color)
        self._redline_color = QColor(redline_color)

        self._value = minimum
        self._display_value = minimum
        self._connected = True

        self._start_angle = 135.0
        self._span_angle = -270.0  # negative = clockwise in Qt's angle system

        self._anim = QPropertyAnimation(self, b"displayValue", self)
        self._anim.setDuration(200)
        self._anim.setEasingCurve(QEasingCurve.Type.OutCubic)

        self.setMinimumSize(160, 160)

    # -- animated property -------------------------------------------------
    def getDisplayValue(self) -> float:
        return self._display_value

    def setDisplayValue(self, v: float) -> None:
        self._display_value = v
        self.update()

    displayValue = pyqtProperty(float, fget=getDisplayValue, fset=setDisplayValue)

    # -- public API ----------------------------------------------------------
    def set_value(self, value: float) -> None:
        self._connected = True
        value = max(self._min, min(self._max, value))
        self._value = value
        self._anim.stop()
        self._anim.setStartValue(self._display_value)
        self._anim.setEndValue(value)
        self._anim.start()

    def set_unit(self, unit: str) -> None:
        self._unit = unit
        self.update()

    def set_disconnected(self) -> None:
        self._connected = False
        self._anim.stop()
        self._display_value = self._min
        self.update()

    # -- painting --------------------------------------------------------
    def paintEvent(self, _event) -> None:
        painter = QPainter(self)
        painter.setRenderHint(QPainter.RenderHint.Antialiasing)

        side = min(self.width(), self.height())
        rect = QRectF(
            (self.width() - side) / 2 + side * 0.08,
            (self.height() - side) / 2 + side * 0.08,
            side * 0.84,
            side * 0.84,
        )

        pen_width = max(6.0, side * 0.06)

        # Background arc (full range)
        bg_pen = QPen(QColor(TRACK_BG), pen_width, Qt.PenStyle.SolidLine, Qt.PenCapStyle.RoundCap)
        painter.setPen(bg_pen)
        painter.drawArc(rect, int(self._start_angle * 16), int(self._span_angle * 16))

        # Redline zone
        if self._redline is not None and self._redline < self._max:
            redline_frac = (self._redline - self._min) / (self._max - self._min)
            redline_span = self._span_angle * (1 - redline_frac)
            redline_start = self._start_angle + self._span_angle * redline_frac
            red_pen = QPen(self._redline_color, pen_width, Qt.PenStyle.SolidLine, Qt.PenCapStyle.RoundCap)
            painter.setPen(red_pen)
            painter.drawArc(rect, int(redline_start * 16), int(redline_span * 16))

        # Value arc
        if self._connected:
            frac = 0.0
            if self._max > self._min:
                frac = (self._display_value - self._min) / (self._max - self._min)
            frac = max(0.0, min(1.0, frac))
            value_pen = QPen(self._color, pen_width, Qt.PenStyle.SolidLine, Qt.PenCapStyle.RoundCap)
            painter.setPen(value_pen)
            painter.drawArc(rect, int(self._start_angle * 16), int(self._span_angle * frac * 16))
        else:
            frac = 0.0

        # Graduations
        self._draw_graduations(painter, rect)

        # Min/max end labels
        self._draw_end_labels(painter, rect)

        # Needle
        if self._connected:
            self._draw_needle(painter, rect, frac)

        # Center value text
        self._draw_center_text(painter, rect)

    def _angle_for_frac(self, frac: float) -> float:
        return self._start_angle + self._span_angle * frac

    def _draw_graduations(self, painter: QPainter, rect: QRectF) -> None:
        center = rect.center()
        radius = rect.width() / 2
        pen = QPen(QColor(TEXT_SECONDARY), 2)
        painter.setPen(pen)

        steps = max(1, round((self._max - self._min) / self._major_step))
        for i in range(steps + 1):
            frac = i / steps
            angle_deg = self._angle_for_frac(frac)
            angle_rad = math.radians(angle_deg)
            outer = radius * 1.02
            inner = radius * 0.88
            x1 = center.x() + outer * math.cos(angle_rad)
            y1 = center.y() - outer * math.sin(angle_rad)
            x2 = center.x() + inner * math.cos(angle_rad)
            y2 = center.y() - inner * math.sin(angle_rad)
            painter.drawLine(QPointF(x1, y1), QPointF(x2, y2))

    def _draw_end_labels(self, painter: QPainter, rect: QRectF) -> None:
        """Small numeric labels at the start (min) and end (max) ticks,
        like a real instrument cluster (e.g. '0' ... '7000')."""
        center = rect.center()
        radius = rect.width() / 2
        font = QFont("Segoe UI", max(6, int(rect.width() * 0.045)))
        painter.setFont(font)
        painter.setPen(QColor(TEXT_SECONDARY))

        label_radius = radius * 0.78
        for frac, text in ((0.0, self._format_end_label(self._min)), (1.0, self._format_end_label(self._max))):
            angle_rad = math.radians(self._angle_for_frac(frac))
            x = center.x() + label_radius * math.cos(angle_rad)
            y = center.y() - label_radius * math.sin(angle_rad)
            label_rect = QRectF(x - 30, y - 8, 60, 16)
            painter.drawText(label_rect, Qt.AlignmentFlag.AlignCenter, text)

    @staticmethod
    def _format_end_label(value: float) -> str:
        if value == int(value):
            return str(int(value))
        return f"{value:g}"

    def _draw_needle(self, painter: QPainter, rect: QRectF, frac: float) -> None:
        center = rect.center()
        outer_radius = rect.width() / 2 * 0.72
        inner_radius = rect.width() / 2 * 0.22  # leaves a gap so the needle
        # doesn't visually cut through the center value text
        angle_rad = math.radians(self._angle_for_frac(frac))
        cos_a, sin_a = math.cos(angle_rad), math.sin(angle_rad)
        base = QPointF(center.x() + inner_radius * cos_a, center.y() - inner_radius * sin_a)
        tip = QPointF(center.x() + outer_radius * cos_a, center.y() - outer_radius * sin_a)

        pen = QPen(QColor(self._color), 3, Qt.PenStyle.SolidLine, Qt.PenCapStyle.RoundCap)
        painter.setPen(pen)
        painter.drawLine(base, tip)

        painter.setBrush(QColor(self._color))
        painter.setPen(Qt.PenStyle.NoPen)
        painter.drawEllipse(center, 5, 5)

    def _draw_center_text(self, painter: QPainter, rect: QRectF) -> None:
        center = rect.center()
        side = rect.width()

        value_font = QFont("Segoe UI", max(10, int(side * 0.14)))
        value_font.setBold(True)
        painter.setFont(value_font)
        painter.setPen(QColor(TEXT_PRIMARY) if self._connected else QColor(TEXT_SECONDARY))
        value_text = self._value_format.format(self._display_value) if self._connected else "--"
        value_rect = QRectF(rect.x(), center.y() - side * 0.14, rect.width(), side * 0.2)
        painter.drawText(value_rect, Qt.AlignmentFlag.AlignCenter, value_text)

        unit_font = QFont("Segoe UI", max(7, int(side * 0.06)))
        painter.setFont(unit_font)
        painter.setPen(QColor(TEXT_SECONDARY))
        unit_rect = QRectF(rect.x(), center.y() + side * 0.06, rect.width(), side * 0.12)
        painter.drawText(unit_rect, Qt.AlignmentFlag.AlignCenter, self._unit)


class VerticalGauge(QWidget):
    """Vertical bar gauge used for temp / fuel / oil pressure.

    `color` is used below `alert_threshold`; `alert_color` is used once
    the value crosses it. `alert_direction` is 'above' (value turns alert
    color when >= threshold, e.g. temp) or 'below' (value turns alert
    color when <= threshold, e.g. fuel, oil pressure).
    """

    def __init__(
        self,
        minimum: float,
        maximum: float,
        label: str,
        unit: str,
        color: str,
        alert_color: str,
        alert_threshold: float,
        alert_direction: str = "above",
        value_format: str = "{:.0f}",
        parent: QWidget | None = None,
    ):
        super().__init__(parent)
        self._min = minimum
        self._max = maximum
        self._label = label
        self._unit = unit
        self._color = QColor(color)
        self._alert_color = QColor(alert_color)
        self._alert_threshold = alert_threshold
        self._alert_direction = alert_direction
        self._value_format = value_format

        self._value = minimum
        self._display_value = minimum
        self._connected = True

        self._anim = QPropertyAnimation(self, b"displayValue", self)
        self._anim.setDuration(200)
        self._anim.setEasingCurve(QEasingCurve.Type.OutCubic)

        self.setMinimumSize(80, 200)

    def getDisplayValue(self) -> float:
        return self._display_value

    def setDisplayValue(self, v: float) -> None:
        self._display_value = v
        self.update()

    displayValue = pyqtProperty(float, fget=getDisplayValue, fset=setDisplayValue)

    def set_value(self, value: float) -> None:
        self._connected = True
        value = max(self._min, min(self._max, value))
        self._value = value
        self._anim.stop()
        self._anim.setStartValue(self._display_value)
        self._anim.setEndValue(value)
        self._anim.start()

    def set_disconnected(self) -> None:
        self._connected = False
        self._anim.stop()
        self._display_value = self._min
        self.update()

    def _is_alert(self) -> bool:
        if self._alert_direction == "above":
            return self._value >= self._alert_threshold
        return self._value <= self._alert_threshold

    def paintEvent(self, _event) -> None:
        painter = QPainter(self)
        painter.setRenderHint(QPainter.RenderHint.Antialiasing)

        w = self.width()
        h = self.height()

        label_h = 20
        value_h = 24
        bar_top = 8
        bar_bottom = h - value_h - 8
        bar_h = max(10, bar_bottom - bar_top)
        bar_w = max(14, w * 0.32)
        bar_x = (w - bar_w) / 2

        # Track
        track_rect = QRectF(bar_x, bar_top, bar_w, bar_h)
        painter.setPen(QPen(QColor(BORDER), 1))
        painter.setBrush(QColor(TRACK_BG))
        painter.drawRoundedRect(track_rect, bar_w / 3, bar_w / 3)

        # Fill
        if self._connected:
            frac = 0.0
            if self._max > self._min:
                frac = (self._display_value - self._min) / (self._max - self._min)
            frac = max(0.0, min(1.0, frac))
            fill_h = bar_h * frac
            fill_color = self._alert_color if self._is_alert() else self._color
            fill_rect = QRectF(bar_x, bar_top + (bar_h - fill_h), bar_w, fill_h)
            painter.setPen(Qt.PenStyle.NoPen)
            painter.setBrush(fill_color)
            painter.drawRoundedRect(fill_rect, bar_w / 3, bar_w / 3)

        # Value text
        value_font = QFont("Segoe UI", 11)
        value_font.setBold(True)
        painter.setFont(value_font)
        painter.setPen(QColor(TEXT_PRIMARY) if self._connected else QColor(TEXT_SECONDARY))
        value_text = f"{self._value_format.format(self._display_value)} {self._unit}" if self._connected else "--"
        painter.drawText(
            QRectF(0, bar_bottom + 4, w, value_h),
            Qt.AlignmentFlag.AlignCenter,
            value_text,
        )

        # Label
        label_font = QFont("Segoe UI", 9)
        painter.setFont(label_font)
        painter.setPen(QColor(TEXT_SECONDARY))
        painter.drawText(
            QRectF(0, h - label_h, w, label_h),
            Qt.AlignmentFlag.AlignCenter,
            self._label,
        )
