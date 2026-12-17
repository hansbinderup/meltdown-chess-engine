"""Runs datagen workers (one engine process each) and shows live stats while they generate."""

from __future__ import annotations

import json
import queue
import signal
import subprocess
import tempfile
import threading
import time
from collections import Counter, deque
from dataclasses import dataclass, field
from pathlib import Path

from rich.console import Console, Group
from rich.constrain import Constrain
from rich.live import Live
from rich.panel import Panel
from rich.table import Table
from rich.text import Text

from meltdown_datagen.book import MAX_PHASE

# max width of the dashboard
MAX_WIDTH = 140

# a worker plays this many games unless the run is stopped earlier
GAMES_PER_WORKER = 10_000_000


@dataclass
class RunConfig:
    engine: Path
    output: Path
    workers: int
    target_positions: int
    min_nodes: int
    max_nodes: int
    positions_per_game: int
    seed: int
    hash_mb: int
    syzygy: str | None
    frc_percent: int = 40
    dfrc_percent: int = 50
    phase_balance: int = 100
    draw_keep: int = 100
    draw_share: int = 20
    min_ply: int = 16

    def worker_command(self, worker: int) -> list[str]:
        command = [
            str(self.engine),
            "datagen",
            f"output={self.output / f'worker_{worker:02d}.book'}",
            f"games={GAMES_PER_WORKER}",
            f"seed={self.seed + worker}",
            f"minnodes={self.min_nodes}",
            f"maxnodes={self.max_nodes}",
            f"positions={self.positions_per_game}",
            f"hash={self.hash_mb}",
            f"frc={self.frc_percent}",
            f"dfrc={self.dfrc_percent}",
            f"balance={self.phase_balance}",
            f"drawkeep={self.draw_keep}",
            f"drawshare={self.draw_share}",
            f"minply={self.min_ply}",
        ]
        if self.syzygy:
            command.append(f"syzygy={self.syzygy}")
        return command


@dataclass
class WorkerState:
    games: int = 0
    positions: int = 0
    last_game_ms: int = 0
    status: str = "starting"


@dataclass
class RunStats:
    started: float = field(default_factory=time.monotonic)
    games: int = 0
    positions: int = 0
    recorded: int = 0
    plies: int = 0
    discarded_openings: int = 0
    results: Counter = field(default_factory=Counter)
    result_positions: Counter = field(default_factory=Counter)  # drawn games keep fewer positions (--draw-keep)
    reasons: Counter = field(default_factory=Counter)
    phases: Counter = field(default_factory=Counter)
    starts: Counter = field(default_factory=Counter)
    recent: deque = field(default_factory=lambda: deque(maxlen=2000))  # (time, positions) for the current rate

    def add_game(self, game: dict) -> None:
        self.games += 1
        self.positions += game["kept"]
        self.recorded += game["recorded"]
        self.plies += game["plies"]
        self.discarded_openings += game["discarded_openings"]
        self.results[f"{game['result']:.1f}"] += 1
        self.result_positions[f"{game['result']:.1f}"] += game["kept"]
        self.reasons[game["reason"]] += 1
        self.starts[game.get("start", "Standard")] += 1
        for phase, count in enumerate(game["phases"]):
            self.phases[phase] += count
        self.recent.append((time.monotonic(), game["kept"]))

    @property
    def elapsed(self) -> float:
        return time.monotonic() - self.started

    def rate(self) -> float:
        """Positions per second over the last minute (or since start)."""
        now = time.monotonic()
        window = [(t, n) for t, n in self.recent if now - t <= 60]
        if not window:
            return 0.0
        span = max(now - window[0][0], 1.0) if len(window) > 1 else max(self.elapsed, 1.0)
        return sum(n for _, n in window) / span

    def to_json(self) -> dict:
        return {
            "elapsed_s": round(self.elapsed, 1),
            "games": self.games,
            "positions": self.positions,
            "recorded": self.recorded,
            "avg_plies": round(self.plies / self.games, 1) if self.games else 0,
            "discarded_openings": self.discarded_openings,
            "results": dict(self.results),
            "result_positions": dict(self.result_positions),
            "reasons": dict(self.reasons),
            "starts": dict(self.starts),
            "phases": {str(k): v for k, v in sorted(self.phases.items())},
        }


def _format_duration(seconds: float) -> str:
    seconds = int(seconds)
    hours, rest = divmod(seconds, 3600)
    minutes, seconds = divmod(rest, 60)
    return f"{hours}:{minutes:02d}:{seconds:02d}"


def _bar(fraction: float, width: int = 30, style: str = "cyan") -> Text:
    filled = round(fraction * width)
    return Text("█" * filled, style=style) + Text("░" * (width - filled), style="grey30")


def render(config: RunConfig, stats: RunStats, workers: list[WorkerState], stopping: bool) -> Constrain:
    rate = stats.rate()
    remaining = max(config.target_positions - stats.positions, 0)
    eta = _format_duration(remaining / rate) if rate > 0 else "-"
    progress = min(stats.positions / config.target_positions, 1.0) if config.target_positions else 0.0

    header = Table.grid(padding=(0, 2))
    header.add_column(style="bold")
    header.add_column()
    header.add_row("Progress", _bar(progress, 40) + Text(f" {stats.positions:,} / {config.target_positions:,} ({progress:.1%})"))
    header.add_row("Elapsed / ETA", f"{_format_duration(stats.elapsed)} / {eta}")
    header.add_row("Rate", f"{rate:,.1f} positions/s · {stats.games / max(stats.elapsed, 1):,.2f} games/s")
    header.add_row("Games", f"{stats.games:,} · avg {stats.plies / max(stats.games, 1):.0f} plies · {stats.discarded_openings:,} openings discarded")
    header.add_row("Nodes", f"{config.min_nodes:,}-{config.max_nodes:,} per move · {config.positions_per_game} positions per game")
    if config.frc_percent > 0:
        starts = " · ".join(f"{name} {stats.starts[key] / max(stats.games, 1):.0%}" for key, name in (("Standard", "standard"), ("Chess960", "frc"), ("DoubleChess960", "dfrc")))
        header.add_row("Starts", starts)
    header.add_row("Output", str(config.output))
    if stopping:
        header.add_row("Status", Text("stopping workers...", style="bold yellow"))

    results = Table(title="Results (white's view)", expand=True)
    results.add_column("Result")
    results.add_column("Games", justify="right")
    results.add_column("Positions", no_wrap=True)
    for key, label, style in (("1.0", "White wins", "white"), ("0.5", "Draw", "yellow"), ("0.0", "Black wins", "magenta")):
        share = stats.result_positions[key] / stats.positions if stats.positions else 0.0
        results.add_row(label, f"{stats.results[key]:,}", _bar(share, 12, style) + Text(f" {share:5.1%}"))

    reasons = Table(title="Game endings", expand=True)
    reasons.add_column("Reason")
    reasons.add_column("Games", justify="right")
    reasons.add_column("Share", justify="right")
    for reason, count in stats.reasons.most_common():
        reasons.add_row(reason, f"{count:,}", f"{count / stats.games:.1%}")
    if not stats.reasons:
        reasons.add_row(Text("waiting for the first game...", style="grey50"), "", "")

    total_phases = sum(stats.phases.values())
    phases = Table(title="Phase of kept positions (24 = all pieces)", expand=True)
    phases.add_column("Phase", justify="right")
    phases.add_column("Positions", justify="right")
    phases.add_column("Share", no_wrap=True)
    buckets = [(low, min(low + 2, MAX_PHASE)) for low in range(0, MAX_PHASE + 1, 3)]
    counts = [sum(stats.phases[p] for p in range(low, high + 1)) for low, high in buckets]
    peak = max(counts, default=0)
    for (low, high), count in zip(buckets, counts):
        share = count / total_phases if total_phases else 0.0
        phases.add_row(f"{low}-{high}", f"{count:,}", _bar(count / peak if peak else 0.0, 12, "green") + Text(f" {share:5.1%}"))

    tables = Table.grid(expand=True, padding=(0, 1))
    tables.add_column(ratio=1)
    tables.add_column(ratio=1)
    tables.add_row(Group(results, reasons), phases)

    # the dashboard gets hard to read when stretched across a wide terminal - capped when rendered, so it
    # still follows the terminal when it's resized
    return Constrain(Group(Panel(header, title="Meltdown datagen", border_style="cyan"), tables, _render_workers(workers)), MAX_WIDTH)


def _render_workers(workers: list[WorkerState]) -> Table:
    """One row per worker for a few workers, otherwise a summary - a row per worker doesn't fit with many cores."""
    style = lambda status: {"running": "green", "done": "blue"}.get(status, "red")  # noqa: E731

    if len(workers) <= 8:
        table = Table(title="Workers")
        table.add_column("#", justify="right")
        table.add_column("Status")
        table.add_column("Games", justify="right")
        table.add_column("Positions", justify="right")
        table.add_column("Last game", justify="right")
        for index, worker in enumerate(workers):
            table.add_row(str(index), Text(worker.status, style=style(worker.status)), f"{worker.games:,}", f"{worker.positions:,}", f"{worker.last_game_ms / 1000:.1f}s")
        return table

    statuses = Counter(worker.status for worker in workers)
    games = [worker.games for worker in workers]
    last_games = [worker.last_game_ms for worker in workers if worker.games > 0]

    table = Table(title=f"Workers ({len(workers)})")
    table.add_column("Status")
    table.add_column("Games per worker (min / avg / max)", justify="right")
    table.add_column("Last game (avg)", justify="right")
    table.add_row(
        Text(" · ".join(f"{count} {status}" for status, count in statuses.most_common())),
        f"{min(games):,} / {sum(games) / len(games):,.1f} / {max(games):,}",
        f"{sum(last_games) / len(last_games) / 1000:.1f}s" if last_games else "-",
    )
    return table


def _read_worker(index: int, process: subprocess.Popen, events: queue.Queue) -> None:
    assert process.stdout is not None
    for line in process.stdout:
        line = line.strip()
        if not line.startswith("{"):
            continue
        try:
            events.put((index, json.loads(line)))
        except json.JSONDecodeError:
            continue
    events.put((index, None))


def check_engine(config: RunConfig) -> str | None:
    """Runs the engine with the workers' arguments but no games. Catches an engine without datagen (it starts the
    UCI loop and waits forever) and an engine that is older than this tool (it rejects new arguments)."""
    with tempfile.TemporaryDirectory() as directory:
        command = [arg for arg in config.worker_command(0) if not arg.startswith(("games=", "output="))]
        command += ["games=0", f"output={Path(directory) / 'check.book'}"]
        try:
            result = subprocess.run(command, stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=30)
        except (OSError, subprocess.TimeoutExpired) as error:
            return f"could not run the engine {config.engine}: {error}"

    if result.returncode != 0 or result.stdout.strip():
        error = result.stderr.strip() or "no datagen support"
        return (f"{config.engine} can't run datagen ({error}) - it's probably older than this tool or built from "
                "another branch. Rebuild it with ./scripts/build.sh --release (or pass --engine)")
    return None


def run(config: RunConfig, console: Console) -> int:
    if not config.engine.exists():
        console.print(f"[red]engine not found: {config.engine}[/red] - build it first (eg. ./scripts/build.sh)")
        return 1

    problem = check_engine(config)
    if problem:
        console.print(f"[red]{problem}[/red]")
        return 1

    config.output.mkdir(parents=True, exist_ok=True)
    (config.output / "run.json").write_text(json.dumps({k: str(v) for k, v in vars(config).items()}, indent=2))

    stats = RunStats()
    workers = [WorkerState() for _ in range(config.workers)]
    events: queue.Queue = queue.Queue()
    processes: list[subprocess.Popen] = []
    stderr_logs = []

    for index in range(config.workers):
        log = (config.output / f"worker_{index:02d}.log").open("w")
        stderr_logs.append(log)
        process = subprocess.Popen(config.worker_command(index), stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=log, text=True, bufsize=1)
        processes.append(process)
        workers[index].status = "running"
        threading.Thread(target=_read_worker, args=(index, process, events), daemon=True).start()

    stopping = False
    interrupted = False

    def stop_workers() -> None:
        for process in processes:
            if process.poll() is None:
                process.terminate()

    def on_interrupt(_signum, _frame) -> None:
        nonlocal interrupted
        interrupted = True

    previous_handler = signal.signal(signal.SIGINT, on_interrupt)

    try:
        # alternate screen: redraws cleanly when the terminal is resized - the final dashboard is printed after
        with Live(render(config, stats, workers, stopping), console=console, refresh_per_second=2, screen=True) as live:
            running = config.workers
            last_render = 0.0
            while running > 0:
                try:
                    index, game = events.get(timeout=0.5)
                    if game is None:
                        running -= 1
                        code = processes[index].wait()
                        workers[index].status = "done" if code == 0 or stopping else f"failed ({code})"
                    else:
                        stats.add_game(game)
                        workers[index].games += 1
                        workers[index].positions += game["kept"]
                        workers[index].last_game_ms = game["ms"]
                except queue.Empty:
                    pass

                if not stopping and (interrupted or stats.positions >= config.target_positions):
                    stopping = True
                    stop_workers()

                if time.monotonic() - last_render >= 0.5:
                    live.update(render(config, stats, workers, stopping))
                    last_render = time.monotonic()

            live.update(render(config, stats, workers, stopping))

        console.print(render(config, stats, workers, stopping))
    finally:
        signal.signal(signal.SIGINT, previous_handler)
        stop_workers()
        for log in stderr_logs:
            log.close()

    (config.output / "stats.json").write_text(json.dumps(stats.to_json(), indent=2))
    console.print(f"\nGenerated {stats.positions:,} positions from {stats.games:,} games in {_format_duration(stats.elapsed)}.")
    console.print(f"Next: [bold]meltdown-datagen merge {config.output} -o <file>.book[/bold] to dedup and shuffle.")

    failed = [i for i, w in enumerate(workers) if w.status.startswith("failed")]
    if failed:
        console.print(f"[red]workers failed: {failed} - see worker_XX.log in {config.output}[/red]")
        return 1
    return 0
