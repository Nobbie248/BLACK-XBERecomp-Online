"""Check a late Treneska entry after P4 has three concurrent waves."""
from pathlib import Path
from collections import Counter
import re
import sys

root = Path(sys.argv[1])
logs = [(root / f"rpg{i}" / "combat.log").read_text(errors="replace") for i in range(1,5)]
assert "area 101 controller P2 local P2" in logs[1]
assert "spawn 3137dda3 " in logs[1]
shots = []
for seat, log in enumerate(logs,1):
    early, marker, area = log.partition(f"area 103 controller P4 local P{seat}")
    assert marker and "remote shot 197" not in early
    waves = re.findall(r"^spawn 197fe3b8 wave (\d+) ",area,re.M)
    assert sorted(waves)==["0","1","2"], (seat,waves)
    for key,source in [("8ae6efe8",4),("337e47f6",2)]:
        if seat==source:
            assert f"pickup local {key} " in log
        else:
            assert re.search(rf"^pickup remote {key} slot \d+ removed 1$",log,re.M)
    if seat!=4:
        assert re.search(r"^prop (?:applied|retry) 3668b89 .*stage 2 -> 6",area,re.M)
        assert len(re.findall(r"^spawn 197",area,re.M))==6
    if seat in (2,3):
        assert re.search(r"^audit report \d+ area 259 owner 4 enemies 6 ",area,re.M)
    shots.append([(key,int(n)) for key,n in re.findall(r"^(?:enemy|remote) shot (\w+) id (\d+)",area,re.M)])
    print(f"P{seat} waves {waves}, both pickups accounted for")
# Compare the common playback interval only. Leave the in-flight tail out.
start=max(min(n for _,n in seq) for seq in shots)
end=min(max(n for _,n in seq) for seq in shots)-5
windows=[Counter(pair for pair in seq if start<=pair[1]<=end) for seq in shots]
assert len(windows[-1])>=100 and max(windows[-1].values())==1
for seat, window in enumerate(windows,1):
    assert window==windows[-1], (seat,windows[-1]-window,window-windows[-1])
print(f"PASS all four seats matched {len(windows[-1])} shots from {start} through {end}")
