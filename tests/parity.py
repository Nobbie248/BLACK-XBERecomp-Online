"""Verify the four-seat Treneska combat and campaign trace described in COOP.md."""
from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parents[1] / "out"
prefix = sys.argv[1] if len(sys.argv)>1 else "parity"
logs = {i:(root/f"{prefix}-p{i}.log").read_text(errors="replace") for i in range(1,5)}
host = logs[1]
for i in (3,4):
    shots = re.findall(rf"^shooting P{i} (\w+) id (\d+)",host,re.M)
    assert shots and any(f"remote shot {key} id {n}\n" in logs[i] for key,n in shots), i
    assert any(float(h)<1200 for h in re.findall(r"^eyes .* health (\S+)", logs[i],re.M)), i
    assert f"fixture goal {i+10} state 2 step 2" in logs[i], i
    assert re.search(rf"^host hit 3137dda3 .* P{i}$",host,re.M), i
    assert "guest hit 3137dda3 " in logs[i], i
    assert "spectating P" in logs[i] and "respawn P" in logs[i], i
    print(f"P{i} targeted, damaged, respawned, shot enemy and advanced objective")
assert host.count("host death 3137dda3\n")==1
for seat,trace in logs.items():
    pickup = "pickup local 337e47f6 " if seat==3 else "pickup remote 337e47f6 slot 21 removed 1"
    assert pickup in trace
    for goal in (13,14):
        assert f"{goal} state 2 step 2" in trace
    assert "10 state 3 step 1" in trace
    if seat!=1:
        assert trace.count("remote death 3137dda3 state ")==1
    assert " ResultsScreen " in (root/f"{prefix}-front-p{seat}.log").read_text()
    print(f"P{seat} pickup, objectives, enemy death and results verified")
