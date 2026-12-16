"""A small braille line chart for rich - fills the width it's given."""

from __future__ import annotations

from dataclasses import dataclass, field

from rich.console import Console, ConsoleOptions, RenderResult
from rich.text import Text

# braille dot bits by (x, y) within a 2x4 cell
_DOTS = ((0x01, 0x02, 0x04, 0x40), (0x08, 0x10, 0x20, 0x80))


@dataclass
class Series:
    points: list[tuple[float, float]]
    style: str
    priority: int = 2


@dataclass
class Band:
    """A filled area between low and high - eg. the error bars."""

    points: list[tuple[float, float, float]]  # x, low, high
    style: str
    priority: int = 0


@dataclass
class HLine:
    y: float
    style: str
    label: str = ""
    priority: int = 1
    dashed: bool = True


@dataclass
class Chart:
    title: str
    height: int = 10
    series: list[Series] = field(default_factory=list)
    bands: list[Band] = field(default_factory=list)
    lines: list[HLine] = field(default_factory=list)
    y_format: str = "{:.2f}"
    min_span: float = 1.0  # smallest y range, so noise around a flat line isn't blown up
    x_label: str = "games"

    def _y_range(self) -> tuple[float, float]:
        values = [y for s in self.series for _, y in s.points]
        values += [v for b in self.bands for _, low, high in b.points for v in (low, high)]
        values += [line.y for line in self.lines]
        if not values:
            return -1.0, 1.0
        low, high = min(values), max(values)
        if high - low < self.min_span:
            middle = (high + low) / 2
            low, high = middle - self.min_span / 2, middle + self.min_span / 2
        margin = (high - low) * 0.05
        return low - margin, high + margin

    def _x_range(self) -> tuple[float, float]:
        xs = [x for s in self.series for x, _ in s.points] + [x for b in self.bands for x, _, _ in b.points]
        if not xs:
            return 0.0, 1.0
        return 0.0, max(max(xs), 1.0)

    def __rich_console__(self, console: Console, options: ConsoleOptions) -> RenderResult:
        y_low, y_high = self._y_range()
        x_low, x_high = self._x_range()
        labels = [self.y_format.format(v) for v in (y_high, (y_high + y_low) / 2, y_low)]
        label_width = max(len(label) for label in labels)
        width = max(options.max_width - label_width - 2, 10)
        height = self.height
        dots_x, dots_y = width * 2, height * 4

        bits = [[0] * width for _ in range(height)]
        styles: list[list[tuple[int, str] | None]] = [[None] * width for _ in range(height)]

        def to_dot(x: float, y: float) -> tuple[int, int]:
            dx = round((x - x_low) / (x_high - x_low) * (dots_x - 1)) if x_high > x_low else 0
            dy = round((y_high - y) / (y_high - y_low) * (dots_y - 1)) if y_high > y_low else 0
            return min(max(dx, 0), dots_x - 1), min(max(dy, 0), dots_y - 1)

        def plot(dx: int, dy: int, style: str, priority: int) -> None:
            cx, cy = dx // 2, dy // 4
            current = styles[cy][cx]
            if current is not None and priority < current[0]:
                return  # a cell has one colour - keep the more important layer readable
            if current is not None and priority > current[0]:
                bits[cy][cx] = 0
            bits[cy][cx] |= _DOTS[dx % 2][dy % 4]
            styles[cy][cx] = (priority, style)

        for band in self.bands:
            # one column per dot - the latest point of each column wins
            columns: dict[int, tuple[int, int]] = {}
            for x, low, high in band.points:
                dx, top = to_dot(x, high)
                _, bottom = to_dot(x, low)
                columns[dx] = (top, bottom)
            previous = None
            for dx in sorted(columns):
                # fill gaps between sparse points so the band stays continuous
                if previous is not None:
                    for gap in range(previous[0] + 1, dx):
                        for dy in range(previous[1][0], previous[1][1] + 1):
                            if gap % 2 == 0 and dy % 2 == 0:
                                plot(gap, dy, band.style, band.priority)
                top, bottom = columns[dx]
                for dy in range(top, bottom + 1):
                    if dx % 2 == 0 and dy % 2 == 0:  # sparse dots read as shading
                        plot(dx, dy, band.style, band.priority)
                previous = (dx, columns[dx])

        for line in self.lines:
            if not y_low <= line.y <= y_high:
                continue
            _, dy = to_dot(x_low, line.y)
            for dx in range(dots_x):
                if not line.dashed or (dx // 2) % 2 == 0:
                    plot(dx, dy, line.style, line.priority)

        for series in self.series:
            previous = None
            for x, y in series.points:
                current = to_dot(x, y)
                if previous is None:
                    plot(*current, series.style, series.priority)
                else:
                    for dx, dy in _line(previous, current):
                        plot(dx, dy, series.style, series.priority)
                previous = current

        # right hand labels of the horizontal lines, eg. the bounds
        right_labels: dict[int, tuple[str, str]] = {}
        for line in self.lines:
            if line.label and y_low <= line.y <= y_high:
                right_labels[to_dot(x_low, line.y)[1] // 4] = (line.label, line.style)

        yield Text(self.title, style="bold")
        for row in range(height):
            if row == 0:
                label = labels[0]
            elif row == height // 2:
                label = labels[1]
            elif row == height - 1:
                label = labels[2]
            else:
                label = ""
            text = Text(label.rjust(label_width) + " ┤" if label else " " * label_width + " │", style="grey50")
            chars = []
            for col in range(width):
                style = styles[row][col]
                chars.append((chr(0x2800 + bits[row][col]), style[1] if style else ""))
            # merge runs of the same style to keep the output small
            run_text, run_style = "", None
            for char, style in chars:
                if style != run_style and run_text:
                    text.append(run_text, style=run_style or "")
                    run_text = ""
                run_text += char
                run_style = style
            text.append(run_text, style=run_style or "")
            if row in right_labels:
                label_text, label_style = right_labels[row]
                # overwrite the end of the row with the label
                text = text[: len(text) - len(label_text) - 1]
                text.append(" " + label_text, style=label_style)
            yield text

        x_axis = Text(" " * label_width + " └" + "─" * width, style="grey50")
        yield x_axis
        left, right = f"{x_low:,.0f}", f"{x_high:,.0f} {self.x_label}"
        yield Text(" " * (label_width + 2) + left + right.rjust(max(width - len(left), 0)), style="grey50")


def _line(start: tuple[int, int], end: tuple[int, int]) -> list[tuple[int, int]]:
    """Bresenham - the dots from start to end."""
    (x0, y0), (x1, y1) = start, end
    points = []
    dx, dy = abs(x1 - x0), -abs(y1 - y0)
    sx, sy = (1 if x0 < x1 else -1), (1 if y0 < y1 else -1)
    error = dx + dy
    while True:
        points.append((x0, y0))
        if x0 == x1 and y0 == y1:
            return points
        doubled = 2 * error
        if doubled >= dy:
            error += dy
            x0 += sx
        if doubled <= dx:
            error += dx
            y0 += sy
