"""Validate spectator cycle order and orbit positions for the four-seat test."""
from pathlib import Path
import math
import itertools

for seat,order in [(3,[4,1,2,4,2,1,4]),(4,[1,2,3,1,3,2,1])]:
    path=Path(__file__).resolve().parents[1]/'out'/f'p{seat}'/'orbit.txt'
    frames=[list(map(float,line.split())) for line in path.read_text().splitlines()]
    groups=[(int(key),list(rows)) for key,rows in itertools.groupby(frames,key=lambda f:f[0])]
    assert [k for k,_ in groups]==[seat]+order, [k for k,_ in groups]
    for row in frames:
        _,x,y,z,u,v,w,a,b,c,r=row
        assert .249<=r<=2.901
        assert math.dist((x-r*u,y-r*v,z-r*w),(a,b,c))<.001
    first=groups[1][1]
    assert max(math.dist(f[7:10],first[0][7:10]) for f in first)>.5
    assert max(f[5] for f in first)-min(f[5] for f in first)>.04
    print(f'PASS P{seat} targets {order}, horizontal and vertical orbit, {len(frames)} camera samples')
