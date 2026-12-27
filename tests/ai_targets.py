"""Count actual host discharges by native enemy class and selected player."""
import sys
from collections import Counter, defaultdict
from pathlib import Path


def collect(path, bullets, rockets, spawns):
    classes, targets = {}, {}
    with path.open(errors="replace") as trace:
        for line in trace:
            row = line.split()
            if len(row) < 4 or not line.endswith("\n"):
                continue
            if row[0] == "archetype":
                classes[row[1]] = int(row[3], 16)
                spawns[classes[row[1]]] += 1
                targets.pop(row[1], None)
            elif row[0] == "target":
                targets[row[1]] = row[-1]
            elif row[0] == "duel" and len(row) >= 6 and row[1] in classes:
                bullets[classes[row[1]]][row[5]] += 1
            elif row[:2] == ["rocket", "sent"] and row[2] in classes:
                # The launcher trace records velocity, not the victim.
                rockets[classes[row[2]]][targets.get(row[2], "?")] += 1


if __name__ == "__main__":
    bullets, rockets = defaultdict(Counter), defaultdict(Counter)
    spawns = Counter()
    for filename in sys.argv[1:]:
        collect(Path(filename), bullets, rockets, spawns)
    print("class spawns   P1   P2   P3   P4    rockets by last known target")
    missing = False
    for code in range(0x24, 0x2B):
        counts = [bullets[code][seat] for seat in "1234"]
        print(f"  {code:x} {spawns[code]:6}", *(f"{count:4}" for count in counts), dict(rockets[code]))
        missing |= not all(counts)
    sys.exit(int(missing))
