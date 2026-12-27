from pathlib import Path
from math import hypot,dist,sqrt
root=Path(__file__).resolve().parents[1]/'out'
def rows(slot,key):
 return [list(row.split()) for row in (root/f'p{slot}'/f'{key}.txt').read_text().splitlines() if row.strip()]
positions=[]
for i in range(1,5):
 r=rows(i,'trace')[-1]
 positions.append(tuple(map(float,r[2:5])))
for i in range(1,5):
 r=rows(i,'roster')[-1]
 assert int(r[0])==i and int(r[1])==15-(1<<(i-1)),r
 for k,p in enumerate(positions):
  if k!=i-1: assert dist(p,list(map(float,r[2+k*3:5+k*3])))<.01
 print(f'P{i} received all three peers')
f=rows(1,'trace')[0]
x,z=map(float,[f[5],f[7]])
n=hypot(x,z)
for i,(tx,tz) in enumerate([(z,-x),(-z,x),(x,z)],2):
 dx=positions[i-1][0]-positions[0][0]
 dz=positions[i-1][2]-positions[0][2]
 # Veblensk blocks the right lane, so P3 uses the forward-right diagonal.
 if i==3: tx,tz=(tx+tz)/sqrt(2),(tz-tx)/sqrt(2)
 error=hypot(dx-1.5*tx/n,dz-1.5*tz/n)
 print(f'P{i} distance {hypot(dx,dz):.4f} m, horizontal target error {error:.4f} m')
 assert error<.01
