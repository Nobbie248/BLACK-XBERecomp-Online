"""Check the four-player Treneska reconnect recording described in COOP.md."""
from collections import Counter
from pathlib import Path
import re
import sys

base = Path(sys.argv[1]) if len(sys.argv)>1 else Path(__file__).resolve().parents[1]/"out"
logs = {}
for seat in range(1, 5):
    folder = base / f"rpg{seat}"
    text = logs[seat] = (folder/"combat.log").read_text(errors="replace")
    mask = int((folder/"roster.txt").read_text().splitlines()[-1].split()[1])
    assert mask == (15 ^ (1 << (seat-1))), (seat, mask)
    assert "pickup remote ed181d44 slot 1 removed 1" in text, seat
    if seat != 1:
        assert "joined mission 2 attempt 1 beside P1" in text, seat
        assert "goal advance 13 state 2 step 2" in text, seat

assert len(set(re.findall(r"peer session P2 (\w+)", logs[1]))) >= 2
assert len(set(re.findall(r"peer session P4 (\w+)", logs[1]))) >= 2
assert logs[4].index("tunnel stream activated unit 3") < logs[4].index("joined mission")
assert "area 103 controller P1 local P4" in logs[4]
def enemies(seat):
    return Counter(re.findall(r"^spawn (197\w+) wave (\d+)", logs[seat], re.M))
expected = enemies(1)
assert len(expected) >= 4 and enemies(4)==expected, (expected,enemies(4))
print(f"PASS four seats, restarted P2/P4, pickup, objective, tunnel and {len(expected)} enemy waves")
