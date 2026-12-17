"""Parses fastchess output (the results file written by run-match.sh) line by line."""

from __future__ import annotations

import re
import time
from collections import Counter
from dataclasses import dataclass, field

_NUMBER = r"(-?[\d.]+|-?inf|nan)"

_STARTED = re.compile(r"^Started game (\d+) of (\d+) \((.+) vs (.+)\)$")
_FINISHED = re.compile(r"^Finished game (\d+) \((.+) vs (.+)\): (1-0|0-1|1/2-1/2|\*) \{(.*)\}$")
_MATCHUP = re.compile(r"^Results of (.+) vs (.+) \((.*)\):$")
_ELO = re.compile(rf"^Elo: {_NUMBER} \+/- {_NUMBER}, nElo: {_NUMBER} \+/- {_NUMBER}")
_LOS = re.compile(rf"^LOS: {_NUMBER} %, DrawRatio: {_NUMBER} %(?:, PairsRatio: {_NUMBER})?")
_GAMES = re.compile(rf"^Games: (\d+), Wins: (\d+), Losses: (\d+), Draws: (\d+), Points: {_NUMBER} \({_NUMBER} %\)")
_PENTA = re.compile(rf"^Ptnml\(0-2\): \[(\d+), (\d+), (\d+), (\d+), (\d+)\](?:, WL/DD Ratio: {_NUMBER})?")
_LLR = re.compile(rf"^LLR: {_NUMBER} \({_NUMBER}%\) \({_NUMBER}, {_NUMBER}\) \[{_NUMBER}, {_NUMBER}\]")
_SPRT_DONE = re.compile(r"SPRT \(.*\) completed - (H[01]) was accepted")
# written by run-match.sh before the fastchess output: "Info Concurrency: 32"
_INFO = re.compile(r"^Info ([^:]+): (.*)$")


def _float(value: str | None) -> float | None:
    if value is None:
        return None
    try:
        return float(value)
    except ValueError:
        return None


@dataclass
class Report:
    """One results block - fastchess prints one every `-ratinginterval` pairs and when the match ends."""

    games: int = 0
    wins: int = 0
    losses: int = 0
    draws: int = 0
    points_percent: float = 0.0
    elo: float | None = None
    elo_error: float | None = None
    nelo: float | None = None
    nelo_error: float | None = None
    los: float | None = None
    draw_ratio: float | None = None
    pairs_ratio: float | None = None
    penta: tuple[int, int, int, int, int] | None = None
    wl_dd_ratio: float | None = None
    llr: float | None = None
    llr_percent: float | None = None


@dataclass
class MatchState:
    dev: str | None = None
    base: str | None = None
    settings: str | None = None  # "8+0.08, 1t, 16MB, 8moves_v3.pgn"
    max_games: int | None = None
    started_games: int = 0
    finished_games: int = 0
    lower: float | None = None  # LLR bounds
    upper: float | None = None
    elo0: float | None = None
    elo1: float | None = None
    verdict: str | None = None  # "H0" / "H1"
    finished: bool = False  # the tournament is over (SPRT verdict, all rounds played or stopped)
    interrupted: bool = False  # stopped with ctrl+c - fastchess doesn't print final results then
    pausing: bool = False  # finishing the running game pairs before pausing (patched fastchess, see run-match.sh)
    paused: bool = False  # paused after the running game pairs - can be resumed (run-match.sh --resume)
    resumes: int = 0  # times a paused or interrupted match was resumed (the file holds every session)
    reports: list[Report] = field(default_factory=list)
    endings: Counter = field(default_factory=Counter)
    # results from dev's point of view: "W"/"D"/"L" per colour
    dev_white: Counter = field(default_factory=Counter)
    dev_black: Counter = field(default_factory=Counter)
    warnings: list[str] = field(default_factory=list)
    info: dict[str, str] = field(default_factory=dict)  # details of the run from the test scripts
    finish_times: list[float] = field(default_factory=list)  # wall clock of each live "Finished game" line

    _pending: Report | None = None

    @property
    def last(self) -> Report | None:
        return self.reports[-1] if self.reports else None

    def feed(self, line: str, now: float | None = None) -> None:
        line = line.rstrip("\r\n")
        stripped = line.strip()
        if not stripped:
            return

        # a resumed match: fastchess appends to the results file of the paused one
        if self.finished and self.verdict is None and stripped.startswith(("Loading config file", "Started game")):
            self.finished = self.paused = self.interrupted = self.pausing = False
            self.resumes += 1

        if match := _INFO.match(stripped):
            self.info[match.group(1).strip()] = match.group(2).strip()
            return
        if match := _FINISHED.match(stripped):
            self._finished_game(match, now)
            return
        if match := _STARTED.match(stripped):
            self.started_games = max(self.started_games, int(match.group(1)))
            self.max_games = int(match.group(2))
            if self.dev is None:
                self.dev, self.base = match.group(3), match.group(4)
            return
        if match := _MATCHUP.match(stripped):
            self._flush()
            # results are from the first engine's view - that's the dev engine (run-match.sh passes it first)
            self.dev, self.base = match.group(1), match.group(2)
            self.settings = match.group(3)
            self._pending = Report()
            return
        if stripped.startswith("-----"):
            self._flush()
            return
        if match := _SPRT_DONE.search(stripped):
            self._flush()
            self.verdict = match.group(1)
            self.finished = True
            return
        if stripped.startswith("Pausing:"):
            self.pausing = True
            return
        if stripped.startswith("Tournament was paused"):
            self._flush()
            self.paused = True
            self.pausing = False
            self.finished = True
            return
        if stripped.startswith("Tournament was interrupted"):
            self._flush()
            self.interrupted = True
            self.finished = True
            return
        if stripped.startswith(("Tournament finished", "Finished match")):
            self._flush()
            self.finished = True
            return
        if stripped.lower().startswith(("warning", "error")):
            self.warnings.append(stripped)
            return

        report = self._pending
        if report is None:
            return
        if match := _ELO.match(stripped):
            report.elo, report.elo_error, report.nelo, report.nelo_error = map(_float, match.groups())
        elif match := _LOS.match(stripped):
            report.los, report.draw_ratio, report.pairs_ratio = map(_float, match.groups())
        elif match := _GAMES.match(stripped):
            report.games, report.wins, report.losses, report.draws = map(int, match.groups()[:4])
            report.points_percent = _float(match.group(6)) or 0.0
        elif match := _PENTA.match(stripped):
            report.penta = tuple(int(v) for v in match.groups()[:5])  # type: ignore[assignment]
            report.wl_dd_ratio = _float(match.group(6))
        elif match := _LLR.match(stripped):
            report.llr, report.llr_percent, self.lower, self.upper, self.elo0, self.elo1 = map(_float, match.groups())

    def _flush(self) -> None:
        report, self._pending = self._pending, None
        if report is None or report.games == 0:
            return
        # the final results are printed again when the match ends - skip the duplicate
        if self.reports and self.reports[-1].games == report.games and self.reports[-1].llr == report.llr:
            return
        self.reports.append(report)

    def _finished_game(self, match: re.Match, now: float | None) -> None:
        _, white, black, result, annotation = match.groups()
        self.finished_games += 1
        self.endings[_ending(annotation)] += 1
        if now is not None:
            self.finish_times.append(now)

        if result == "*":
            return
        outcome = {"1-0": "W", "0-1": "L", "1/2-1/2": "D"}[result]  # white's view
        if white == self.dev:
            self.dev_white[outcome] += 1
        elif black == self.dev:
            self.dev_black[{"W": "L", "L": "W", "D": "D"}[outcome]] += 1

    def rate(self, window: float = 120.0) -> float:
        """Games per minute over the last couple of minutes (live lines only)."""
        if len(self.finish_times) < 2:
            return 0.0
        now = time.monotonic()
        recent = [t for t in self.finish_times if now - t <= window]
        if len(recent) < 2:
            return 0.0
        span = max(now - recent[0], recent[-1] - recent[0], 1.0)
        return len(recent) / span * 60


def _ending(annotation: str) -> str:
    """'White wins by adjudication' -> 'win by adjudication' - colour doesn't matter for the endings table."""
    text = annotation.strip()
    text = re.sub(r"^(White|Black) (wins|mates)", lambda m: "win by mate" if m.group(2) == "mates" else "win", text)
    text = re.sub(r"^(White|Black) loses", "loss", text)
    text = re.sub(r"^(White|Black) ", "", text)
    return (text[:1].lower() + text[1:]) if text else "unknown"
