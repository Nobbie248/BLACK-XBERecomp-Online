"""Measure unique render samples on four local Treneska instances."""
from pathlib import Path
import statistics
import sys

for i in range(1, 5):
    folder = Path(__file__).resolve().parents[1] / "out" / f"p{i}"
    roster = (folder / "roster.txt").read_text().splitlines()[-1].split()
    assert int(roster[1]) == 15 ^ (1 << (i-1)), roster
    with (folder / "motion.txt").open("rb") as f:
        f.seek(max(0, f.seek(0, 2) - 900000))
        # Every valid remote seat shares one timestamp per local render.
        times = sorted({float(line.split()[0]) for line in f.readlines()[1:]
                        if len(line.split()) == 11 and line.endswith(b"\n")})
    seconds = float(sys.argv[1])
    times = [t for t in times if t >= times[-1] - seconds]
    assert times[-1] - times[0] > seconds - .5
    dt = sorted((b-a)*1000 for a, b in zip(times, times[1:]))
    print(f"P{i} {1000/statistics.mean(dt):.1f} updates/s, "
          f"p95 {dt[int(.95*len(dt))]:.1f} ms, max {max(dt):.1f} ms")
