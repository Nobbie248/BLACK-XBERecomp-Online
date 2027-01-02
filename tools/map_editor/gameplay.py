import numpy as np
import struct
from scene import Part,BASIS,u

CATEGORIES=['Actor start','AI point','Wave','Trigger','Objective','Weapon','Pickup','Collectible']
TOOLS=['DM spawn','Red team spawn','Blue team spawn','Red flag','Blue flag','Red capture zone','Blue capture zone','Weapon','Health pack','Ammo','Grenades','Control point','Kill volume','Blocker','Spectator camera']
COLORS={'Actor start':(1,.23,.13),'AI point':(.33,.75,1),'Wave':(1,.52,.16),'Trigger':(.61,.42,1),'Objective':(1,.85,.1),'Weapon':(.25,.83,1),'Pickup':(.24,1,.43),'Collectible':(1,.44,.86)}

def marker(label,pos,kind='Campaign',category=None,angle=0):
    # Arrow tip indicates facing. Pivot is the authored ground position.
    points=np.array([[-.22,-.22,.05],[.22,-.22,.05],[0,.42,.05],[0,0,.53],[0,0,0]])
    faces=[[0,1,3],[1,2,3],[2,0,3],[0,4,1],[1,4,2],[2,4,0]]
    if category in ('Blocker','Kill volume','Red capture zone','Blue capture zone'):
        points=np.array([[x,y,z] for z in (0,2) for y in (-1,1) for x in (-1,1)])
        faces=[[a,b,c] for x,y,z,w in [(0,1,3,2),(4,5,7,6),(0,1,5,4),(2,3,7,6),(0,2,6,4),(1,3,7,5)] for a,b,c in [(x,y,z),(x,z,w)]]
    a=Part(label,kind,(points+pos)@BASIS,faces)
    a.origin=np.asarray(pos,float)
    a.label=label;a.category=category
    rad=np.deg2rad(angle)
    c,s=np.cos(rad),np.sin(rad)
    a.transform[:2,:2]=[[c,-s],[s,c]]
    return a

def color(a):
    if a.category.startswith('Red'):return (1,.18,.14)
    if a.category.startswith('Blue'):return (.17,.46,1)
    return COLORS.get(a.category,(.28,.95,.72))

def campaign(path,graph=None):
    stage=path.parent/'stg_0001'/('StUnit'+path.stem.split('_')[1]+'.bin')
    if not stage.exists():return
    b=stage.read_bytes()
    root=u(b,4);table=root+u(b,root+4)
    rows={}
    for row in range(table,table+16*u(b,root),16):
        k,rel,key=struct.unpack_from('<IiQ',b,row)
        rows[key]=(k,row+rel)
    ends=sorted({p for k,p in rows.values()}|{table})
    ends=dict(zip(ends,ends[1:]))
    links={}
    for key,(k,p) in rows.items():
        links[key]=[x for x in struct.unpack_from('<%dQ'%((ends[p]-p)//8),b,p) if x in rows and x!=key]
    actors={key for key,(k,p) in rows.items() if 0<=k<=10 and any(rows[x][0] in range(55,62) for x in links[key])}
    if graph is not None:
        for key,(kind,p) in rows.items():
            name={11:'Trigger',15:'Logic T15',16:'Timer T16',17:'Group T17',25:'Group T25',27:'Action T27',28:'Objective link',44:'Pickup'}.get(kind,f'Node T{kind}')
            if key in actors:name=f'Actor T{kind}'
            if 55<=kind<=61:name=f'AI point T{kind}'
            graph[key]=[name,links[key],[]]
        for key,refs in links.items():
            for x in refs:graph[x][2].append(key)
    def outputs(key):
        todo=list(links[key]);seen=set()
        while todo:
            x=todo.pop()
            if x in seen:continue
            seen.add(x)
            if rows[x][0] in (15,16,17,25,27,41,42):todo.extend(links[x])
        return seen
    for key,(k,p) in rows.items():
        if key not in actors and k not in (11,44,55,56,57,58,59,60,61):continue
        pos=np.frombuffer(b,'<f4',3,p+(64 if k==44 else 16))@BASIS
        if not np.isfinite(pos).all() or abs(pos).max()>5000:continue
        uid=f'{key:016X}'
        yaw=0
        if k==44:
            group=u(b,p+80)
            category={2:'Weapon',3:'Collectible'}.get(group,'Pickup')
            title={0:'Health',1:'Ammo',2:'Weapon',3:'Collectible'}.get(group,'Pickup')
            title+=f' {b[p+84]}'
        elif k==11:
            category=title='Trigger'
            yaw=struct.unpack_from('<f',b,p+28)[0]
            targets=outputs(key)
            goals=[x for x in targets if rows[x][0]==28]
            waveactors=[x for x in targets if rows[x][0] in range(2,11) and any(rows[y][0] in range(55,62) for y in links[x])]
            if goals:
                label=f'Objective link {uid}'
                obj=marker(label,pos+[0,0,.7],category='Objective')
                obj.key=key;obj.refs=goals
                yield obj
            if waveactors:
                wave=marker(f'Wave link {uid}',pos+[0,0,1.4],category='Wave')
                wave.key=key;wave.refs=waveactors
                yield wave
        else:
            category='Actor start' if key in actors else 'AI point';title=f'{category} T{k}'
            yaw=struct.unpack_from('<f',b,p+28)[0]
        a=marker(f'{title} {uid}',pos,category=category,angle=yaw if np.isfinite(yaw) else 0)
        a.key=key
        a.refs=links[key]
        if k==11:
            a.bounds=np.ndarray((2,3),'<f4',b,p+48,(16,4)).copy()@BASIS
        yield a

def layout(v):
    items=[]
    for a in v.parts:
        if a.kind!='Versus' or a.hidden:continue
        if a.collision_removed and len(a.collision_removed)==len(a.original_faces):continue
        items.append(dict(id=a.name,kind=a.category,label=a.label,position=a.center().tolist(),
                          basis=a.transform[:3,:3].tolist()))
        if a.collision_removed:items[-1]["collision_removed"]=sorted(a.collision_removed)
    return items
