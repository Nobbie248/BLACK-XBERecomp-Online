"""Check a fresh four-seat Treneska trace after one guest walks downhill."""
import re
import sys
from pathlib import Path

runner = int(sys.argv[1])
assert runner in (2, 3, 4)
root = Path(__file__).resolve().parents[1] / 'out'
expected = {'1237d198','3137dda3','3137dd9b'}
for seat in range(1, 5):
    folder = root / f'p{seat}'
    trace = (folder / 'combat.log').read_text(errors='replace')
    if seat == 1:
        triggers = set(re.findall(rf'^host accepts trigger (\w+) wave 0 P{runner}$',trace,re.M))
        assert expected <= triggers, triggers
    spawns = re.findall(r'^spawn (\w+) wave 0 ',trace,re.M)
    assert all(spawns.count(key)==1 for key in expected), (seat, spawns)
    main = re.search(r'^new actor (\w+) ',trace,re.M).group(1)
    others = dict(re.findall(r'^model P(\d) (\w+) ',trace,re.M))
    assert set(map(int, others)) == {2,3,4} - {2 if seat==1 else seat}, others
    assert len({main,*others.values()}) == 3
    print(f'PASS P{seat} three distinct soldiers and three matching encounters triggered by P{runner}')
