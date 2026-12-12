"""Reading training data in the tuner's format: "<fen> [<result>] <score>".

The score is optional, so the lichess-big3-resolved data ("<fen> [<result>]") can be read as well.
"""

from __future__ import annotations

import re
from collections import Counter
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterable, Iterator

RESULTS = ("1.0", "0.5", "0.0")
MAX_PHASE = 24
PHASE_VALUES = {"n": 1, "b": 1, "r": 2, "q": 4}

_LINE = re.compile(r"^(?P<fen>[1-8pnbrqkPNBRQK/]+ [wb] [KQkq-]+ (?:-|[a-h][36])(?: \d+ \d+)?) \[(?P<result>[01]\.[05])\](?: (?P<score>-?\d+))?\s*$")


@dataclass(frozen=True)
class Entry:
    fen: str
    result: str
    score: int | None

    @property
    def position_key(self) -> str:
        """The position without the move counters - used to find duplicates."""
        return " ".join(self.fen.split(" ")[:4])

    @property
    def side_to_move(self) -> str:
        return self.fen.split(" ")[1]

    @property
    def phase(self) -> int:
        return phase_of(self.fen)

    @property
    def pieces(self) -> int:
        return sum(c.isalpha() for c in self.fen.split(" ")[0])


def phase_of(fen: str) -> int:
    """Game phase like the engine computes it: 24 with all pieces, 0 with only kings and pawns."""
    placement = fen.split(" ")[0].lower()
    return min(MAX_PHASE, sum(PHASE_VALUES.get(c, 0) for c in placement))


def parse_line(line: str) -> Entry | None:
    match = _LINE.match(line.strip())
    if match is None:
        return None

    score = match.group("score")
    return Entry(match.group("fen"), match.group("result"), int(score) if score is not None else None)


def book_files(paths: Iterable[Path]) -> list[Path]:
    """Expands directories to the .book files in them."""
    files: list[Path] = []
    for path in paths:
        if path.is_dir():
            files.extend(sorted(path.glob("*.book")))
        else:
            files.append(path)
    return files


def read_entries(paths: Iterable[Path], stats: BookStats | None = None) -> Iterator[Entry]:
    for path in book_files(paths):
        with path.open() as file:
            for line in file:
                entry = parse_line(line)
                if entry is None:
                    if stats is not None and line.strip():
                        stats.invalid += 1
                    continue
                yield entry


@dataclass
class BookStats:
    """Distribution of a set of training positions - used to spot biased data."""

    positions: int = 0
    invalid: int = 0
    duplicates: int = 0
    results: Counter = field(default_factory=Counter)
    side_to_move: Counter = field(default_factory=Counter)
    phases: Counter = field(default_factory=Counter)
    pieces: Counter = field(default_factory=Counter)
    scores: Counter = field(default_factory=Counter)  # bucketed by 50

    def add(self, entry: Entry) -> None:
        self.positions += 1
        self.results[entry.result] += 1
        self.side_to_move[entry.side_to_move] += 1
        self.phases[entry.phase] += 1
        self.pieces[entry.pieces] += 1
        if entry.score is not None:
            bucket = max(-1000, min(1000, (entry.score // 50) * 50))
            self.scores[bucket] += 1

    def share(self, counter: Counter, key) -> float:
        total = sum(counter.values())
        return counter[key] / total if total else 0.0

    def to_json(self) -> dict:
        return {
            "positions": self.positions,
            "invalid": self.invalid,
            "duplicates": self.duplicates,
            "results": dict(self.results),
            "side_to_move": dict(self.side_to_move),
            "phases": {str(k): v for k, v in sorted(self.phases.items())},
            "pieces": {str(k): v for k, v in sorted(self.pieces.items())},
            "scores": {str(k): v for k, v in sorted(self.scores.items())},
        }
