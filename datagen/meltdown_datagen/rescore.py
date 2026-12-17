"""Rescoring of an existing book: new search scores from the current engine, same game results."""

from __future__ import annotations

import json
import subprocess
import tempfile
import threading
import time
from pathlib import Path

from rich.console import Console
from rich.progress import BarColumn, MofNCompleteColumn, Progress, TextColumn, TimeElapsedColumn, TimeRemainingColumn


def _count_lines(path: Path) -> int:
    with path.open("rb") as file:
        return sum(chunk.count(b"\n") for chunk in iter(lambda: file.read(1 << 20), b""))


def rescore(engine: Path, book: Path, output: Path, nodes: int, workers: int, hash_mb: int, console: Console) -> int:
    if not engine.exists():
        console.print(f"[red]engine not found: {engine}[/red] - build it first (eg. ./scripts/build.sh)")
        return 1
    if not book.exists():
        console.print(f"[red]book not found: {book}[/red]")
        return 1
    if output.resolve() == book.resolve():
        console.print("[red]--output must be another file than the book[/red]")
        return 1

    total = _count_lines(book)
    console.print(f"rescoring {total:,} positions of {book} at {nodes:,} nodes with {workers} workers")

    with tempfile.TemporaryDirectory(dir=output.parent.resolve()) as directory:
        parts = [Path(directory) / f"part_{index:02d}.book" for index in range(workers)]
        logs = [Path(directory) / f"part_{index:02d}.log" for index in range(workers)]
        processes = []
        for index in range(workers):
            command = [str(engine), "rescore", f"input={book}", f"output={parts[index]}", f"nodes={nodes}",
                       f"part={index}", f"parts={workers}", f"hash={hash_mb}"]
            processes.append(subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                              stderr=logs[index].open("w"), text=True, bufsize=1))

        rescored = [0] * workers
        skipped = [0] * workers

        def read(index: int, process: subprocess.Popen) -> None:
            assert process.stdout is not None
            for line in process.stdout:
                if line.startswith("{"):
                    try:
                        progress = json.loads(line)
                    except json.JSONDecodeError:
                        continue
                    rescored[index] = progress["rescored"]
                    skipped[index] = progress["skipped"]

        threads = [threading.Thread(target=read, args=(i, p), daemon=True) for i, p in enumerate(processes)]
        for thread in threads:
            thread.start()

        columns = (TextColumn("rescoring"), BarColumn(), MofNCompleteColumn(), TextColumn("{task.fields[rate]}"),
                   TimeElapsedColumn(), TimeRemainingColumn())
        start = time.monotonic()
        try:
            with Progress(*columns, console=console) as bar:
                task = bar.add_task("rescore", total=total, rate="")
                while any(process.poll() is None for process in processes):
                    done = sum(rescored) + sum(skipped)
                    rate = done / max(time.monotonic() - start, 1e-9)
                    bar.update(task, completed=done, rate=f"{rate:,.0f} pos/s")
                    time.sleep(0.5)
                for thread in threads:
                    thread.join()
                bar.update(task, completed=sum(rescored) + sum(skipped))
        except KeyboardInterrupt:
            for process in processes:
                process.terminate()
            console.print("[yellow]stopped - the book was not written[/yellow]")
            return 1

        failed = [index for index, process in enumerate(processes) if process.returncode != 0]
        if failed:
            for index in failed:
                console.print(f"[red]worker {index} failed:[/red] {logs[index].read_text().strip()}")
            console.print("[red]the book was not written[/red] - an engine older than this tool has no rescore command")
            return 1

        with output.open("wb") as out:
            for part in parts:
                with part.open("rb") as file:
                    while chunk := file.read(1 << 20):
                        out.write(chunk)

    console.print(f"wrote {sum(rescored):,} positions to {output} ({sum(skipped):,} skipped: no result, invalid or no legal moves)")
    return 0
