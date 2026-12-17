"""meltdown-match: live dashboard for a fastchess match (tests/fastchess/run-match.sh).

Follows a results file - by default the newest one in tests/fastchess/outputs - or reads fastchess output from stdin
with '-'. Stop following with ctrl+c (the match keeps running)."""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

from rich.console import Console

from meltdown_match.dashboard import follow_file, follow_stream


def _find_outputs() -> Path | None:
    """tests/fastchess/outputs of the Meltdown repository: next to this file when run from source, else the current
    directory or a parent of it (eg. when installed with nix)."""
    source_root = Path(__file__).resolve().parents[4]
    for candidate in (source_root, Path.cwd(), *Path.cwd().parents):
        outputs = candidate / "tests" / "fastchess" / "outputs"
        if outputs.is_dir():
            return outputs
    return None


def _newest_results() -> Path | None:
    outputs = _find_outputs()
    if outputs is None:
        return None
    files = sorted(outputs.glob("results_*.txt"), key=lambda p: p.stat().st_mtime)
    return files[-1] if files else None


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="meltdown-match", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("results", nargs="?", help="fastchess results file or '-' for stdin (default: newest tests/fastchess/outputs/results_*.txt)")
    parser.add_argument("--once", action="store_true", help="print the dashboard for the current state and exit")
    parser.add_argument("--refresh", type=float, default=1.0, help="seconds between updates (default: 1)")
    parser.add_argument("--label", default="stdin", help="source shown in the dashboard when reading stdin")
    parser.add_argument("--history", type=Path, help="with '-': results file read before stdin (a resumed match)")
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    console = Console()

    if args.results == "-":
        return follow_stream(sys.stdin, args.label, console, args.refresh, args.history)

    path = Path(args.results) if args.results else _newest_results()
    if path is None:
        console.print("[red]no results file found[/red] - pass one, eg. meltdown-match tests/fastchess/outputs/results_<time>.txt")
        return 1
    if not path.is_file():
        console.print(f"[red]not a file: {path}[/red]")
        return 1
    return follow_file(path, console, follow=not args.once, refresh=args.refresh)


if __name__ == "__main__":
    raise SystemExit(main())
