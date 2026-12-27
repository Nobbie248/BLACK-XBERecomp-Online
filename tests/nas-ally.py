"""Check campaign ally ownership and motion from four isolated local runs."""
from pathlib import Path
import re
import sys

stationary = "--stationary-fire" in sys.argv
if stationary:
    sys.argv.remove("--stationary-fire")
root = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parents[1] / "out"
keys = []
for seat in range(1, 5):
    log = (root / f"rpg{seat}" / "combat.log").read_text(errors="replace")
    match = re.search(r"campaign ally (\w+) actor \w+ brain (\w+) seat " + str(seat), log)
    assert match, f"Missing NPC on P{seat}"
    key, brain = match.groups()
    keys.append(key)
    skipped = f"ally brain skipped {brain}" in log
    assert skipped == (seat != 1), f"Unexpected NPC authority on P{seat}"
    rows = re.findall(rf"ally sync {key} dist ([\d.]+) speed ([\d.]+) bones (\d+)", log)
    if seat == 1:
        assert not rows
    else:
        assert any((stationary or float(speed) > 1) and int(count) > 0 for _, speed, count in rows), seat
    print(f"P{seat} ally {key}, guest AI skips {skipped}, samples {len(rows)}")
assert len(set(keys)) == 1
print("PASS shared campaign ally identity, host authority and animation data")

# Compare discharges only for a capture which included ally gunfire.
def effects(seat, event):
    data = (root / f"rpg{seat}" / "combat.log").read_text(errors="replace")
    return re.findall(r"^ally " + event + r" (\w+) (\d+)", data, re.M)

shots = effects(1, "fire")
if stationary:
    assert shots, "No host discharges recorded"
if shots:
    for seat in range(2, 5):
        for event in ("muzzle", "tracer"):
            assert effects(seat, event) == shots, (seat, event)
    print(f"PASS {len(shots)} ally shots matched on all three guests")
