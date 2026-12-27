"""Verify split Treneska runs recorded by the local four-seat harness."""
from pathlib import Path
from collections import Counter
import re
import sys

base = Path(sys.argv[1]) if len(sys.argv)>1 else Path(__file__).resolve().parents[1]/"out"
logs = {i:(base/f"rpg{i}"/"combat.log").read_text(errors="replace") for i in range(1,5)}
def controllers(i, area):
    return re.findall(rf"^area {area} controller P([1-4]) local P{i}$", logs[i], re.M)
def first(i):
    return logs[i].split("area 103 controller P1")[0]
def ids(i):
    return Counter(re.findall(r"^spawn (197[0-9a-f]+) wave (\d+)", first(i), re.M))

assert controllers(4,103)==["4"], "P4 never obtained or lost its grant"
assert controllers(2,101)[-1]=="2" and not controllers(2,103)
assert re.search(r"^spawn 3137dda3 ",logs[2],re.M), "opening patrol missing"
assert len(ids(4))>=4 and max(ids(4).values())==1
assert not ids(2)
shots = Counter(re.findall(r"^enemy shot (197\w+) id (\d+)",logs[4],re.M))
assert shots and max(shots.values())==1
for i in (1,3):
    assert controllers(i,103)[0]=="4"
    assert ids(i)==ids(4), (i,ids(i),ids(4))
    received=Counter(re.findall(r"^remote shot (197\w+) id (\d+)",first(i),re.M))
    assert received==shots,(i,shots-received,received-shots)
assert not re.search(r"^remote shot 197",logs[2],re.M)
print(f"PASS independent patrol, {len(ids(4))} shared encounters and {len(shots)} shots on both followers")
if "--handoff" in sys.argv:
    for i in (1,3):
        assert controllers(i,103)[-1]=="1"
        assert "mob 197" in logs[i].split("area 103 controller P1")[-1]
    assert ids(1)==ids(3)==ids(4)
    def later(i):
        return logs[i].split("area 103 controller P1")[-1]
    def waves(i):
        return Counter(re.findall(r"^spawn (197[0-9a-f]+) wave (\d+)",later(i),re.M))
    assert waves(1)==waves(3)
    assert not (waves(1) & ids(4)) and all(n==1 for n in waves(1).values())
    print("Matched additional waves after handoff:",len(waves(1)))
    print("PASS P1 takeover with live enemies and no duplicate spawns")
