"""meltdown-datagen: generate, inspect and merge training data for the Meltdown tuner."""

from __future__ import annotations

import argparse
import os
import time
from pathlib import Path

from rich.console import Console

from meltdown_datagen.report import merge_command, stats_command
from meltdown_datagen.rescore import rescore
from meltdown_datagen.run import RunConfig, run

def _find_repo_root() -> Path:
    """The Meltdown repository: next to this file when run from source, else the current directory or a parent of it
    (eg. when installed with nix or a non-editable pip install)."""
    source_root = Path(__file__).resolve().parents[2]
    for candidate in (source_root, Path.cwd(), *Path.cwd().parents):
        if (candidate / "datagen" / "pyproject.toml").exists():
            return candidate
    return Path.cwd()


REPO_ROOT = _find_repo_root()
DEFAULT_ENGINE = REPO_ROOT / ".build" / "meltdown-chess-engine"
DEFAULT_DATA_DIR = REPO_ROOT / "datagen" / "data"


def _positive(value: str) -> int:
    number = int(value.replace("_", "").replace(",", ""))
    if number <= 0:
        raise argparse.ArgumentTypeError("must be positive")
    return number


def _percent(value: str) -> int:
    number = int(value)
    if not 0 <= number <= 100:
        raise argparse.ArgumentTypeError("must be between 0 and 100")
    return number


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="meltdown-datagen", description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)

    run_parser = commands.add_parser("run", help="generate training data with a live dashboard")
    run_parser.add_argument("--engine", type=Path, default=DEFAULT_ENGINE, help=f"engine binary (default: {DEFAULT_ENGINE})")
    run_parser.add_argument("--output", type=Path, help="output directory (default: datagen/data/<timestamp>)")
    run_parser.add_argument("-j", "--workers", type=_positive, default=max((os.cpu_count() or 2) - 1, 1), help="engine processes (default: cores - 1)")
    run_parser.add_argument("-n", "--positions", type=_positive, default=1_000_000, help="stop after this many positions (default: 1,000,000)")
    run_parser.add_argument("--nodes", type=_positive, help="fixed soft node limit per move (sets --min-nodes and --max-nodes)")
    run_parser.add_argument("--min-nodes", type=_positive, default=20000, help="min soft node limit per move (default: 20000)")
    run_parser.add_argument("--max-nodes", type=_positive, default=20000, help="max soft node limit per move (default: 20000)")
    run_parser.add_argument("--positions-per-game", type=_positive, default=10, help="max positions kept per game (default: 10)")
    run_parser.add_argument("--frc", type=_percent, default=40, help="percent of games starting from a random Chess960 position (default: 40)")
    run_parser.add_argument("--dfrc", type=_percent, default=50, help="percent of the Chess960 games where black gets another setup than white (default: 50)")
    run_parser.add_argument("--draw-keep", type=_percent, default=100, help="percent of the kept positions written for drawn games (default: 100)")
    run_parser.add_argument("--draw-share", type=_percent, default=20, help="max percent of drawn positions in the output, 100 = no limit (default: 20)")
    run_parser.add_argument("--min-ply", type=int, default=16, help="skip positions before this ply, random moves included (default: 16)")
    run_parser.add_argument("--phase-balance", type=_percent, default=100, help="strength of the game phase balancing of the kept positions, 0 = uniform sample (default: 100)")
    run_parser.add_argument("--seed", type=int, default=None, help="base seed - worker i uses seed + i (default: time based)")
    run_parser.add_argument("--hash", type=_positive, default=16, help="hash size in MB per worker (default: 16)")
    run_parser.add_argument("--syzygy", help="syzygy table path for exact endgame results")

    stats_parser = commands.add_parser("stats", help="show the distribution of a training data set")
    stats_parser.add_argument("paths", type=Path, nargs="+", help=".book files or directories")
    stats_parser.add_argument("--reference", type=Path, help="compare against another .book file (eg. lichess-big3-resolved)")
    stats_parser.add_argument("--json", action="store_true", help="print the stats as json")

    rescore_parser = commands.add_parser("rescore", help="replace the search scores of a book with new ones from the current engine (results stay)")
    rescore_parser.add_argument("book", type=Path, help=".book file to rescore")
    rescore_parser.add_argument("-o", "--output", type=Path, required=True, help="rescored output file")
    rescore_parser.add_argument("--engine", type=Path, default=DEFAULT_ENGINE, help=f"engine binary (default: {DEFAULT_ENGINE})")
    rescore_parser.add_argument("-j", "--workers", type=_positive, default=max((os.cpu_count() or 2) - 1, 1), help="engine processes (default: cores - 1)")
    rescore_parser.add_argument("--nodes", type=_positive, default=20000, help="soft node limit per position (default: 20000)")
    rescore_parser.add_argument("--hash", type=_positive, default=16, help="hash size in MB per worker (default: 16)")

    merge_parser = commands.add_parser("merge", help="merge .book files: drop duplicates and invalid lines, shuffle")
    merge_parser.add_argument("paths", type=Path, nargs="+", help=".book files or directories")
    merge_parser.add_argument("-o", "--output", type=Path, required=True, help="merged output file")
    merge_parser.add_argument("--seed", type=int, default=0, help="shuffle seed (default: 0)")

    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    console = Console()

    if args.command == "run":
        min_nodes = args.nodes or args.min_nodes
        max_nodes = args.nodes or args.max_nodes
        if max_nodes < min_nodes:
            console.print("[red]--max-nodes must be >= --min-nodes[/red]")
            return 2

        seed = args.seed if args.seed is not None else int(time.time())
        output = args.output or DEFAULT_DATA_DIR / time.strftime("%Y%m%d-%H%M%S")
        config = RunConfig(
            engine=args.engine.resolve(),
            output=output.resolve(),
            workers=args.workers,
            target_positions=args.positions,
            min_nodes=min_nodes,
            max_nodes=max_nodes,
            positions_per_game=args.positions_per_game,
            frc_percent=args.frc,
            dfrc_percent=args.dfrc,
            phase_balance=args.phase_balance,
            draw_keep=args.draw_keep,
            draw_share=args.draw_share,
            min_ply=args.min_ply,
            seed=seed,
            hash_mb=args.hash,
            syzygy=args.syzygy,
        )
        return run(config, console)

    if args.command == "rescore":
        return rescore(args.engine.resolve(), args.book, args.output, args.nodes, args.workers, args.hash, console)

    if args.command == "stats":
        return stats_command(args.paths, args.reference, args.json, console)

    if args.command == "merge":
        return merge_command(args.paths, args.output, args.seed, console)

    return 2
