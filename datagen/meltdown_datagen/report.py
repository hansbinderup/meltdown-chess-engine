"""Stats report and merging (dedup + shuffle) of training data files."""

from __future__ import annotations

import json
import random
from pathlib import Path

from rich.console import Console, Group
from rich.table import Table
from rich.text import Text

from meltdown_datagen.book import MAX_PHASE, BookStats, book_files, read_entries


def collect(paths: list[Path]) -> BookStats:
    stats = BookStats()
    seen: set[str] = set()
    for entry in read_entries(paths, stats):
        key = entry.position_key
        if key in seen:
            stats.duplicates += 1
        else:
            seen.add(key)
        stats.add(entry)
    return stats


def _share_cell(share: float, reference: float | None) -> Text:
    text = Text(f"{share:.1%}")
    if reference is not None:
        diff = share - reference
        style = "green" if abs(diff) < 0.02 else "yellow" if abs(diff) < 0.05 else "red"
        text += Text(f" ({diff:+.1%})", style=style)
    return text


def render_report(stats: BookStats, reference: BookStats | None = None) -> Group:
    ref_note = " (diff vs reference)" if reference else ""

    summary = Table(title="Summary", show_header=False)
    summary.add_column(style="bold")
    summary.add_column(justify="right")
    summary.add_row("Positions", f"{stats.positions:,}")
    summary.add_row("Duplicates", f"{stats.duplicates:,} ({stats.duplicates / max(stats.positions, 1):.1%})")
    summary.add_row("Invalid lines", f"{stats.invalid:,}")
    summary.add_row("White to move", _share_cell(stats.share(stats.side_to_move, "w"), reference.share(reference.side_to_move, "w") if reference else None))

    results = Table(title=f"Results{ref_note}")
    results.add_column("Result")
    results.add_column("Positions", justify="right")
    results.add_column("Share", justify="right")
    for key, label in (("1.0", "White wins"), ("0.5", "Draw"), ("0.0", "Black wins")):
        ref = reference.share(reference.results, key) if reference else None
        results.add_row(label, f"{stats.results[key]:,}", _share_cell(stats.share(stats.results, key), ref))

    phases = Table(title=f"Game phase{ref_note}")
    phases.add_column("Phase", justify="right")
    phases.add_column("Positions", justify="right")
    phases.add_column("Share", justify="right")
    phases.add_column("", ratio=1)
    total = sum(stats.phases.values()) or 1
    for low in range(0, MAX_PHASE + 1, 3):
        high = min(low + 2, MAX_PHASE)
        count = sum(stats.phases[p] for p in range(low, high + 1))
        share = count / total
        ref = None
        if reference:
            ref_total = sum(reference.phases.values()) or 1
            ref = sum(reference.phases[p] for p in range(low, high + 1)) / ref_total
        phases.add_row(f"{low}-{high}", f"{count:,}", _share_cell(share, ref), Text("█" * round(share * 60), style="green"))

    parts = [summary, results, phases]

    if stats.scores:
        scores = Table(title="Search score (white's view, engine units)")
        scores.add_column("Score", justify="right")
        scores.add_column("Positions", justify="right")
        scores.add_column("", ratio=1)
        score_total = sum(stats.scores.values())
        for low in range(-1000, 1001, 200):
            count = sum(v for k, v in stats.scores.items() if low <= k < low + 200)
            scores.add_row(f"{low}..{low + 199}", f"{count:,}", Text("█" * round(count / score_total * 60), style="cyan"))
        parts.append(scores)

    return Group(*parts)


def stats_command(paths: list[Path], reference: Path | None, as_json: bool, console: Console) -> int:
    files = book_files(paths)
    if not files:
        console.print("[red]no .book files found[/red]")
        return 1

    stats = collect(files)
    reference_stats = collect([reference]) if reference else None

    if as_json:
        console.print_json(json.dumps(stats.to_json()))
    else:
        console.print(render_report(stats, reference_stats))
    return 0


def merge_command(paths: list[Path], output: Path, seed: int, console: Console) -> int:
    files = [f for f in book_files(paths) if f.resolve() != output.resolve()]
    if not files:
        console.print("[red]no .book files found[/red]")
        return 1

    stats = BookStats()
    seen: set[str] = set()
    lines: list[str] = []
    for entry in read_entries(files, stats):
        key = entry.position_key
        if key in seen:
            stats.duplicates += 1
            continue
        seen.add(key)
        stats.add(entry)
        score = f" {entry.score}" if entry.score is not None else ""
        lines.append(f"{entry.fen} [{entry.result}]{score}\n")

    random.Random(seed).shuffle(lines)

    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open("w") as file:
        file.writelines(lines)

    console.print(render_report(stats))
    console.print(f"\nMerged {len(files)} files into {output}: {len(lines):,} positions, {stats.duplicates:,} duplicates and {stats.invalid:,} invalid lines dropped.")
    console.print("Point the tuner at it by replacing tuner/training-data/lichess-big3-resolved.book (or TRAINING_DATA_PATH in tuner/meson.build) and set s_positions.")
    return 0
