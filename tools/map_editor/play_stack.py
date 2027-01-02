from scene import *
import json,hashlib,os
from gameplay import campaign
import shutil
if __name__!='__main__':raise ImportError('Run directly for this local Veblensk preview')
folder=ROOT/'out'/'map-play'
project=json.loads((MAPS/'Untitled.blackscene').read_text())
path=LEVELS/project['unit']
assert path==LEVELS/'level_00/Unit_01.bin'
stage=path.parent/'stg_0001/StUnit01.bin'
b=bytearray(path.read_bytes())
assert hashlib.sha256(b).hexdigest()==project['source']
s=bytearray(stage.read_bytes())
defs={a.name:a for a in campaign(path)}
source=next(a for a in props(bytes(b)) if a.name=='Prop A073E0')
o=u(s,4);t=o+u(s,o+4)
assert t+16*u(s,o)==len(s)
new=[]
for name,a in project['edits'].items():
    if name in defs and np.allclose(a['matrix'],defs[name].transform) and not a['hidden']:continue
    assert a['resource_id']==source.resource_id and np.allclose(source.points,a['points']) and not a['hidden']
    source.transform=np.asarray(a['matrix'])
    entry=unit_copy(path,[source])[source.source:source.source+80]
    key=0x90cd810c70fe0000+len(new)
    assert struct.pack('<Q',key) not in s
    struct.pack_into('<Q',entry,72,key)
    b.extend(entry)
    new.append(key)
assert len(new)==3
struct.pack_into('<H',b,146,259)
# Keep the original mission script intact. Only add level prop placements.
assert len(list(props(bytes(b))))==259
(folder/'assets').mkdir(exist_ok=True)
for src in (ROOT/'assets').rglob('*'):
    dst=folder/src.relative_to(ROOT)
    if src.is_dir():dst.mkdir(exist_ok=True)
    elif src not in (path,stage) and not dst.exists():os.link(src,dst)
for src,data in [(path,b),(stage,s)]:
    dst=folder/src.relative_to(ROOT)
    assert not dst.exists() or not dst.samefile(src)
    dst.write_bytes(data)
build=ROOT/'out/build/release'
for name in ['BLACK.exe','Black.dll','dxil.dll','dxcompiler.dll','EOSSDK-Win64-Shipping.dll']:
    if not (folder/name).exists():os.link(build/name,folder/name)
print(folder)
