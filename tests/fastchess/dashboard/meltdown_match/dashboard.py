"""Renders the match state and follows a results file (or stdin) live."""

from __future__ import annotations

import datetime as dt
import math
import os
import re
import select
import signal
import sys
import time
from pathlib import Path
from typing import IO

from rich.console import Console, Group, RenderableType
from rich.constrain import Constrain
from rich.live import Live
from rich.panel import Panel
from rich.table import Table
from rich.text import Text

from meltdown_match.chart import Band, Chart, HLine, Series
from meltdown_match.parser import Report, MatchState

MAX_WIDTH = 160

# charts go side by side from this width
SIDE_BY_SIDE = 110

_PENTA_LABELS = ("0  LL", "½  LD", "1  DD/WL", "1½ WD", "2  WW")
_PENTA_STYLES = ("red", "red3", "yellow", "green3", "green")


def _duration(seconds: float) -> str:
    seconds = int(max(seconds, 0))
    hours, rest = divmod(seconds, 3600)
    minutes, seconds = divmod(rest, 60)
    return f"{hours}:{minutes:02d}:{seconds:02d}"


def _bar(fraction: float, width: int, style: str) -> Text:
    fraction = min(max(fraction, 0.0), 1.0)
    filled = round(fraction * width)
    return Text("█" * filled, style=style) + Text("░" * (width - filled), style="grey30")


def _fmt(value: float | None, spec: str = "{:.2f}", missing: str = "-") -> str:
    return spec.format(value) if value is not None else missing


def start_time_from_name(path: Path) -> dt.datetime | None:
    """run-match.sh names its files results_<config>_<ddmmyyyy-HHMMSS>.txt."""
    match = re.search(r"(\d{8}-\d{6})", path.name)
    if not match:
        return None
    try:
        return dt.datetime.strptime(match.group(1), "%d%m%Y-%H%M%S")
    except ValueError:
        return None


class Dashboard:
    def __init__(self, state: MatchState, source: str, started: dt.datetime | None) -> None:
        self.state = state
        self.source = source
        self.started = started  # unknown for a results file without the run-match.sh timestamp
        self.ended: dt.datetime | None = None
        self.stopping = False

    # ---------------------------------------------------------------- header

    @property
    def _fixed_games(self) -> bool:
        """A match with a fixed number of games (eg. the release configs) - no LLR in the reports."""
        last = self.state.last
        return last is not None and last.llr is None and self.state.elo0 is None

    def _status(self) -> Text:
        state = self.state
        if state.verdict == "H1":
            return Text("✔ H1 accepted - passed", style="bold green")
        if state.verdict == "H0":
            return Text("✘ H0 accepted - failed", style="bold red")
        if state.paused:
            return Text("⏸ paused after the running game pairs - continue with run-match.sh --resume", style="bold yellow")
        if state.interrupted:
            return Text("interrupted - the running games were dropped (the stats are from the last report)", style="bold yellow")
        if state.finished and self._fixed_games:
            return Text("✔ finished - all games played", style="bold green")
        if state.finished:
            return Text("finished without a verdict", style="bold yellow")
        if state.pausing:
            return Text("pausing - finishing the running game pairs (ctrl-c again to stop now)", style="bold yellow")
        if self.stopping:
            return Text("stopping - waiting for fastchess...", style="bold yellow")
        return Text("running", style="bold cyan")

    def _header(self) -> Panel:
        state, last = self.state, self.state.last
        grid = Table.grid(padding=(0, 2))
        grid.add_column(style="bold")
        grid.add_column()

        match = f"{state.dev or '?'} vs {state.base or '?'}"
        if state.settings:
            match += f"  ({state.settings})"
        grid.add_row("Match", match)
        for key, value in state.info.items():
            grid.add_row(key, value)
        if self._fixed_games:
            grid.add_row("SPRT", "off - fixed number of games" + (f" ({state.max_games:,})" if state.max_games else ""))
        else:
            bounds = f"elo0={_fmt(state.elo0)}  elo1={_fmt(state.elo1)}" if state.elo0 is not None else "- (shown with the first report)"
            grid.add_row("SPRT", bounds)
        grid.add_row("Status", self._status())

        end = self.ended or dt.datetime.now()
        elapsed = (end - self.started).total_seconds() if self.started else 0.0
        rate = state.rate()
        if rate <= 0 and elapsed > 0 and state.finished_games:
            rate = state.finished_games / elapsed * 60
        games = f"{state.finished_games:,} finished"
        if self._fixed_games and state.max_games:
            games += f" of {state.max_games:,}"
        if last:
            games += f" · {last.games:,} in the last report"
        if rate > 0:
            games += f" · {rate:,.1f} games/min"
        grid.add_row("Games", games)

        eta = self._eta(rate)
        label = "Elapsed" if not state.resumes else f"Elapsed (resumed {state.resumes}x)"
        grid.add_row(label, (_duration(elapsed) if self.started else "-") + (f" · {eta}" if eta else ""))
        grid.add_row("Source", self.source)
        title = "Meltdown match" if self._fixed_games else "Meltdown SPRT"
        return Panel(grid, title=title, border_style="cyan")

    def _eta(self, rate: float) -> str:
        """Games to the bound the LLR is heading for, assuming it keeps its average drift so far - a rough guide,
        the LLR is a random walk."""
        state, last = self.state, self.state.last
        if self._fixed_games and not state.finished and state.max_games and rate > 0:
            remaining = state.max_games - state.finished_games
            return f"~{_duration(remaining / rate * 60)} left"
        if state.finished or not last or last.llr is None or state.lower is None or state.upper is None:
            return ""
        if last.games < 200 or abs(last.llr) < 0.3:
            return ""
        drift = last.llr / last.games
        target = state.upper if drift > 0 else state.lower
        remaining = (target - last.llr) / drift
        text = f"~{remaining:,.0f} more games to {'H1' if drift > 0 else 'H0'} at the current trend"
        if rate > 0:
            text += f" (~{_duration(remaining / rate * 60)})"
        return text

    def summary(self) -> Text:
        """The result in plain lines (like OpenBench) - printed below the dashboard when the match is over, so it's
        easy to read and copy from the terminal."""
        state, last = self.state, self.state.last
        lines = [f"{state.dev or '?'} vs {state.base or '?'}" + (f"  ({state.settings})" if state.settings else "")]
        lines.append(f"Result | {self._status().plain}")
        if last is not None:
            lines.append(f"Elo    | {_fmt(last.elo, '{:+.2f}')} ± {_fmt(last.elo_error)} (95%) · nElo {_fmt(last.nelo, '{:+.2f}')} ± {_fmt(last.nelo_error)}")
            if last.llr is not None:
                lines.append(f"LLR    | {last.llr:+.2f} ({state.lower:+.2f}, {state.upper:+.2f}) [{_fmt(state.elo0)}, {_fmt(state.elo1)}]")
            lines.append(f"Games  | N: {last.games:,}  W: {last.wins:,}  L: {last.losses:,}  D: {last.draws:,}  ({last.points_percent:.2f} %)")
            if last.penta is not None:
                lines.append(f"Penta  | {list(last.penta)}")
        else:
            lines.append("Games  | no results reported")
        return Text("\n".join(lines), style="bold")

    # ---------------------------------------------------------------- tables

    def _results(self, last: Report | None) -> Table:
        state = self.state
        table = Table(title=f"Results ({state.dev or 'dev'}'s view)", expand=True, show_header=False)
        table.add_column(style="bold", no_wrap=True)
        table.add_column(no_wrap=True)
        if last is None:
            table.add_row("", Text("waiting for the first report (every 10 pairs)...", style="grey50"))
            return table

        elo_style = "green" if (last.elo or 0) > 0 else "red" if (last.elo or 0) < 0 else ""
        table.add_row("Elo", Text(f"{_fmt(last.elo, '{:+.2f}')} ± {_fmt(last.elo_error)}", style=elo_style))
        table.add_row("nElo", f"{_fmt(last.nelo, '{:+.2f}')} ± {_fmt(last.nelo_error)}")
        table.add_row("LOS", f"{_fmt(last.los, '{:.1f}')} %")

        if last.llr is not None and state.lower is not None and state.upper is not None:
            fraction = (last.llr - state.lower) / (state.upper - state.lower)
            style = "green" if last.llr > 0 else "red"
            llr = Text(f"{state.lower:+.2f} ") + _llr_bar(fraction, 24, style) + Text(f" {state.upper:+.2f}")
            table.add_row("LLR", Text(f"{last.llr:+.2f} ({_fmt(last.llr_percent, '{:.1f}')}%)", style=f"bold {style}"))
            table.add_row("", llr)

        table.add_row("Score", f"{last.points_percent:.2f} %")
        for label, count, style in (("Wins", last.wins, "green"), ("Losses", last.losses, "red"), ("Draws", last.draws, "yellow")):
            share = count / last.games if last.games else 0.0
            table.add_row(label, _bar(share, 16, style) + Text(f" {count:,} ({share:.1%})"))
        ratios = f"draws {_fmt(last.draw_ratio, '{:.1f}')} %"
        if last.pairs_ratio is not None:
            ratios += f" · pairs {_fmt(last.pairs_ratio)}"
        if last.wl_dd_ratio is not None:
            ratios += f" · WL/DD {_fmt(last.wl_dd_ratio)}"
        table.add_row("Ratios", Text(ratios, style="grey70"))
        return table

    def _penta(self, last: Report | None) -> Table:
        table = Table(title="Pentanomial (game pairs)", expand=True)
        table.add_column("Pair score", no_wrap=True)
        table.add_column("Pairs", justify="right")
        table.add_column("Share", no_wrap=True)
        if last is None or last.penta is None:
            table.add_row(Text("-", style="grey50"), "", "")
            return table
        total = sum(last.penta)
        peak = max(last.penta) or 1
        for label, count, style in zip(_PENTA_LABELS, last.penta, _PENTA_STYLES):
            share = count / total if total else 0.0
            table.add_row(label, f"{count:,}", _bar(count / peak, 14, style) + Text(f" {share:5.1%}"))
        return table

    def _endings(self) -> Table:
        state = self.state
        table = Table(title="Game endings", expand=True)
        table.add_column("Ending")
        table.add_column("Games", justify="right")
        table.add_column("Share", justify="right")
        total = sum(state.endings.values())
        for ending, count in state.endings.most_common(7):
            bad = any(word in ending for word in ("time", "disconnect", "illegal", "stall", "crash"))
            table.add_row(Text(ending, style="bold red" if bad else ""), f"{count:,}", f"{count / total:.1%}")
        if not total:
            table.add_row(Text("waiting for the first game...", style="grey50"), "", "")
        return table

    def _colours(self) -> Table:
        state = self.state
        table = Table(title=f"{state.dev or 'Dev'} by colour", expand=True)
        table.add_column("Colour")
        table.add_column("W / L / D", justify="right")
        table.add_column("Score", justify="right")
        for name, counts in (("White", state.dev_white), ("Black", state.dev_black)):
            games = sum(counts.values())
            score = (counts["W"] + counts["D"] / 2) / games if games else 0.0
            table.add_row(name, f"{counts['W']:,} / {counts['L']:,} / {counts['D']:,}", f"{score:.1%}" if games else "-")
        return table

    # ---------------------------------------------------------------- charts

    def _charts(self, height: int) -> tuple[Chart, Chart]:
        state = self.state
        reports = [r for r in state.reports if r.games > 0]
        origin = [(0.0, 0.0)] if reports else []

        llr = Chart("LLR", height=height, y_format="{:+.2f}", min_span=1.0)
        llr_points = origin + [(r.games, r.llr) for r in reports if r.llr is not None]
        if state.lower is not None and state.upper is not None:
            # the LLR can overshoot a bound by a lot with wide SPRT bounds - keep the bounds in view
            low, high = state.lower * 1.15, state.upper * 1.15
            llr_points = [(x, max(min(y, high), low)) for x, y in llr_points]
        llr.series.append(Series(llr_points, "bold cyan"))
        if state.lower is not None and state.upper is not None:
            llr.lines.append(HLine(state.upper, "green", f"H1 {state.upper:+.2f}"))
            llr.lines.append(HLine(state.lower, "red", f"H0 {state.lower:+.2f}"))
        llr.lines.append(HLine(0.0, "grey37", priority=0))

        elo = Chart("Elo ± error", height=height, y_format="{:+.1f}", min_span=4.0)
        # the Elo is infinite (and the error nan) while one side has scored everything - eg. in a short match
        points = [r for r in reports if r.elo is not None and r.elo_error is not None and math.isfinite(r.elo) and math.isfinite(r.elo_error)]
        # the first reports have huge error bars - keep them from flattening the rest of the chart
        if len(points) > 10:
            points = points[len(points) // 20:]
        if points:
            limit = max(abs(points[-1].elo or 0) + 3 * (points[-1].elo_error or 0), 10.0)
            clamp = lambda v: max(min(v, limit), -limit)  # noqa: E731
            elo.bands.append(Band([(r.games, clamp(r.elo - r.elo_error), clamp(r.elo + r.elo_error)) for r in points], "grey50"))
            elo.series.append(Series([(r.games, clamp(r.elo)) for r in points], "bold magenta"))
        elo.lines.append(HLine(0.0, "grey62", "0", priority=1))
        if state.elo1 is not None and state.elo1 != 0:
            elo.lines.append(HLine(state.elo1, "green", f"elo1 {state.elo1:+g}"))
        if state.elo0 is not None and state.elo0 != 0:
            elo.lines.append(HLine(state.elo0, "red", f"elo0 {state.elo0:+g}"))
        return llr, elo

    # ---------------------------------------------------------------- layout

    def render(self, width: int, height: int) -> RenderableType:
        width = min(width, MAX_WIDTH)
        last = self.state.last

        tables = Table.grid(expand=True, padding=(0, 1))
        tables.add_column(ratio=1)
        tables.add_column(ratio=1)
        tables.add_row(self._results(last), self._penta(last))

        details = Table.grid(expand=True, padding=(0, 1))
        details.add_column(ratio=1)
        details.add_column(ratio=1)
        details.add_row(self._endings(), self._colours())

        # what's left of the screen goes to the charts (header ~10 rows, tables ~16, endings ~10)
        side_by_side = width >= SIDE_BY_SIDE
        spare = height - 38
        chart_height = max(min(spare // (1 if side_by_side else 2) - 3, 18), 6)
        llr, elo = self._charts(chart_height)

        if self._fixed_games:
            charts = elo  # no LLR without an SPRT
        elif side_by_side:
            charts = Table.grid(expand=True, padding=(0, 2))
            charts.add_column(ratio=1)
            charts.add_column(ratio=1)
            charts.add_row(llr, elo)
        else:
            charts = Group(llr, Text(""), elo)

        warnings: list[RenderableType] = []
        if self.state.warnings:
            recent = "\n".join(self.state.warnings[-3:])
            warnings.append(Panel(Text(recent, style="yellow"), title=f"fastchess warnings ({len(self.state.warnings)})", border_style="yellow"))

        return Constrain(Group(self._header(), tables, Panel(charts, border_style="grey37"), details, *warnings), width)


# -------------------------------------------------------------------- following


def _drain_file(handle: IO[str], state: MatchState, partial: str, live_lines: bool) -> str:
    chunk = handle.read()
    if not chunk:
        return partial
    data = partial + chunk
    lines = data.split("\n")
    now = time.monotonic() if live_lines else None
    for line in lines[:-1]:
        state.feed(line, now)
    return lines[-1]


def follow_file(path: Path, console: Console, follow: bool, refresh: float) -> int:
    state = MatchState()
    dashboard = Dashboard(state, str(path), start_time_from_name(path))

    with path.open("r", errors="replace") as handle:
        # the history so far: no live timestamps - the rate is taken from the elapsed time
        partial = _drain_file(handle, state, "", live_lines=False)
        if state.resumes:
            dashboard.started = None  # the file's timestamp is the first session - the pauses aren't known
        if not follow or state.finished:
            dashboard.ended = dt.datetime.fromtimestamp(path.stat().st_mtime)
            console.print(dashboard.render(console.width, console.height))
            console.print(dashboard.summary())
            return 0

        interrupted = False

        def on_interrupt(_signum, _frame) -> None:
            nonlocal interrupted
            interrupted = True

        previous = signal.signal(signal.SIGINT, on_interrupt)
        try:
            with Live(console=console, screen=True, auto_refresh=False) as live:
                while not interrupted and not state.finished:
                    partial = _drain_file(handle, state, partial, live_lines=True)
                    live.update(dashboard.render(console.width, console.height), refresh=True)
                    time.sleep(refresh)
        finally:
            signal.signal(signal.SIGINT, previous)

    if state.finished:
        dashboard.ended = dt.datetime.now()
    console.print(dashboard.render(console.width, console.height))
    console.print(dashboard.summary())
    if interrupted and not state.finished:
        console.print("[grey50]stopped following - the match keeps running[/grey50]")
    return 0


def follow_stream(stream: IO[str], label: str, console: Console, refresh: float, history: Path | None = None) -> int:
    """Reads fastchess output from a pipe until it ends. ctrl+c is left to fastchess (run-match.sh pauses it with the
    first and stops it with the second), a third one stops the dashboard. The history (the results file of a resumed
    match) is read first."""
    state = MatchState()
    if history is not None and history.is_file():
        with history.open("r", errors="replace") as handle:
            _drain_file(handle, state, "", live_lines=False)
    dashboard = Dashboard(state, label, dt.datetime.now())
    interrupts = 0

    def on_interrupt(_signum, _frame) -> None:
        nonlocal interrupts
        interrupts += 1
        dashboard.stopping = True

    previous = signal.signal(signal.SIGINT, on_interrupt)
    fd = stream.fileno()
    partial = b""
    try:
        with Live(console=console, screen=True, auto_refresh=False) as live:
            last_render = 0.0
            while interrupts < 3:
                ready, _, _ = select.select([fd], [], [], refresh)
                if ready:
                    chunk = os.read(fd, 65536)
                    if not chunk:
                        break
                    lines = (partial + chunk).split(b"\n")
                    partial = lines[-1]
                    now = time.monotonic()
                    for line in lines[:-1]:
                        state.feed(line.decode(errors="replace"), now)
                if time.monotonic() - last_render >= refresh:
                    live.update(dashboard.render(console.width, console.height), refresh=True)
                    last_render = time.monotonic()
    except InterruptedError:
        pass
    finally:
        signal.signal(signal.SIGINT, previous)

    if partial:
        state.feed(partial.decode(errors="replace"))
    state.finished = state.finished or interrupts < 3
    dashboard.stopping = False
    dashboard.ended = dt.datetime.now()
    console.print(dashboard.render(console.width, console.height))
    console.print(dashboard.summary())
    return 0


def _llr_bar(fraction: float, width: int, style: str) -> Text:
    """The LLR between the bounds, with a marker for 0."""
    fraction = min(max(fraction, 0.0), 1.0)
    filled = round(fraction * width)
    zero = width // 2
    text = Text()
    for i in range(width):
        if i < filled:
            text.append("█", style=style)
        elif i == zero:
            text.append("│", style="grey62")
        else:
            text.append("░", style="grey30")
    return text



