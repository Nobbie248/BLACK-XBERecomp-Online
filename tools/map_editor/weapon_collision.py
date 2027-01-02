"""Veblensk's packed weapon traces. These use the drawing mesh, not hKDT."""
from collections import Counter, defaultdict
from itertools import permutations
import struct

from scene import BASIS, np, u

SCALE=65536/1000
DEFAULT_MATERIAL=7


def layout(b):
    root=u(b,8)
    leaves,nodes=struct.unpack_from('<HH',b,root+40)
    tree=root+u(b,root+32)
    table=root+u(b,root+36)
    if not (nodes+1==leaves and tree+24*nodes==table and table+16*leaves<u(b,12)):
        raise ValueError('Unknown weapon collision tree')
    return root,tree,table,leaves


def decode(b):
    _,_,table,count=layout(b)
    for i in range(count):
        off=table+16*i
        faces,vertices,size,x,y,z,stride,n,m=struct.unpack_from('<IIHbbbBBB',b,off)
        if stride!=8 or vertices!=faces+8*n or size!=(8*n+6*m+3)&~3 or off+faces+size>u(b,12):
            raise ValueError('Invalid weapon collision leaf')
        xyz=np.ndarray((m,3),'<u2',b,off+vertices).astype(int)+np.array([x,y,z])*32768
        points=list(map(tuple,xyz.tolist()))
        records=[]
        for j in range(n):
            a,c,d,e,tag=struct.unpack_from('<4BI',b,off+faces+j*8)
            ids=(a,c,d) if e==255 else (a,c,d,e)
            records.append((tuple(points[idx] for idx in ids),tag))
        yield records


def triangles(points):
    yield points[:3]
    if len(points)==4:yield points[2],points[1],points[3]


def quantize(vertices):
    return np.floor((vertices@BASIS)*SCALE).astype(np.int32)


def key(face):
    return tuple(sorted(face))


def patches(parts):
    erase=[]
    insert=[]
    for a in parts:
        copy=a.name.startswith('Copy ')
        moved=copy or a.hidden or not np.array_equal(a.pose(True),np.eye(4))
        cut=a.removed|a.collision_removed
        if not moved and not cut and not a.flipped:continue
        src=quantize(a.points)[a.original_faces]
        dst=quantize(a.vertices(True))[a.original_faces] if not a.hidden else None
        for j,face in enumerate(src.tolist()):
            if not moved and j not in cut and j not in a.flipped:continue
            original=tuple(map(tuple,face))
            if not copy:erase.append(original)
            if a.hidden or j in cut:continue
            target=tuple(map(tuple,dst[j].tolist()))
            if j in a.flipped:target=target[::-1]
            if len(set(target))==3:insert.append((original,target))
    return erase,insert


def update(records,erase,insert):
    # Render positions can round one quantization unit either side of a
    # boundary. Match all three corners, independent of strip order.
    from scipy.spatial import cKDTree
    index=defaultdict(list)
    tags={}
    for i,group in enumerate(records):
        for j,(points,tag) in enumerate(group):
            for k,face in enumerate(triangles(points)):
                sig=key(face)
                index[sig].append((i,j,k))
                tags[sig]=tag
    keys=list(index)
    tree=cKDTree(np.asarray(keys).mean(1))
    def find(face,available=False):
        sig=key(face)
        if sig in index and (not available or index[sig]):return sig
        center=np.mean(face,axis=0)
        nearest=None
        for n in tree.query_ball_point(center,1.733):
            other=keys[n]
            if available and not index[other]:continue
            distance=min(np.sum(np.subtract(face,order)**2) for order in permutations(other))
            if distance<=3 and (nearest is None or distance<nearest[0]):nearest=distance,other
        return nearest[1] if nearest else None
    remove=set()
    for face in sorted(erase,key=lambda face:key(face) not in index):
        sig=find(face,True)
        if sig and index[sig]:remove.add(index[sig].pop())
    for i,group in enumerate(records):
        kept=[]
        for j,(points,tag) in enumerate(group):
            faces=list(triangles(points))
            remain=[face for k,face in enumerate(faces) if (i,j,k) not in remove]
            if len(remain)==len(faces):kept.append((points,tag))
            elif remain:kept.append((remain[0],tag))
        records[i]=kept
    additions=[(target,tags.get(find(source),DEFAULT_MATERIAL)) for source,target in insert]
    return additions,len(remove)


def pack(groups,extra):
    # All leaves must remain populated. Weld vertices across nearby strips
    # to make space inside the fixed allocation, without growing the unit.
    from scipy.spatial import cKDTree
    points=[Counter(p for face,_ in g for p in face) for g in groups]
    centers=np.array([np.mean(list(c),0) if c else [0.,0.,0.] for c in points])
    used=np.array([i for i,g in enumerate(groups) if g])
    if not len(used):raise ValueError('Keep some weapon collision geometry')
    def move(i,j,item):
        groups[i].remove(item)
        points[i].subtract(item[0])
        points[i]+=Counter()
        groups[j].append(item)
        points[j].update(item[0])
    for j,g in enumerate(groups):
        if not g:
            donors=[i for i in range(max(j-32,0),min(j+33,len(groups))) if len(groups[i])>1]
            if not donors:donors=[i for i in used if len(groups[i])>1]
            if not donors:raise ValueError('Too few weapon collision faces')
            i=min(donors,key=lambda i:abs(j-i))
            move(i,j,groups[i][-1])
            centers[j]=centers[i]
    # Transfer records only where the destination already contains more
    # of their vertices. This keeps unrelated material flags and quads intact.
    where=defaultdict(set)
    for i,c in enumerate(points):
        for p in c:where[p].add(i)
    for i,g in enumerate(groups):
        for item in g.copy():
            if len(g)<=1:break
            face=item[0]
            saved=sum(points[i][p]==1 for p in face)
            if not saved:continue
            nearby=set.union(*(where[p] for p in face))-{i}
            best=None
            for j in nearby:
                if len(groups[j])>=8:continue
                cost=sum(p not in points[j] for p in face)
                if cost<saved and (best is None or (cost,j)<best):best=cost,j
            if best is not None:
                j=best[1]
                move(i,j,item)
                for p in face:
                    if p not in points[i]:where[p].discard(i)
                    where[p].add(j)
    if extra:
        tree=cKDTree(centers)
        nearest=tree.query(np.array([face for face,_ in extra]).mean(1),k=min(128,len(groups)))[1]
        for item,options in zip(extra,nearest):
            j=next((n for n in options if len(groups[n])<8),None)
            if j is None:
                free=np.flatnonzero([len(g)<8 for g in groups])
                if not len(free):raise ValueError('Too many weapon surfaces in this map')
                j=free[np.argmin(np.linalg.norm(centers[free]-np.mean(item[0],0),axis=1))]
            groups[j].append(item)


def encode(out,groups):
    root,tree,table,count=layout(out)
    dest=table+count*16
    boxes=[]
    for i,group in enumerate(groups):
        off=table+16*i
        ids={}
        rows=bytearray()
        for face,tag in group:
            indices=[ids.setdefault(point,len(ids)) for point in face]
            if len(indices)==3:indices.append(255)
            rows.extend(struct.pack('<4BI',*indices,tag))
        xyz=np.array(list(ids),dtype=np.int64)
        lo,hi=xyz.min(0),xyz.max(0)
        base=lo//32768
        packed=xyz-base*32768
        size=(len(rows)+6*len(ids)+3)&~3
        if size>256 or dest+size>u(out,12):
            raise ValueError('Weapon collision exceeds this unit. Simplify added walls.')
        if packed.max()>65535 or np.abs(base).max()>127:
            raise ValueError('Weapon collision outside the map range')
        struct.pack_into('<IIHbbbBBB',out,off,dest-off,dest-off+len(rows),size,*base,8,len(group),len(ids))
        out[dest:dest+size]=(rows+packed.astype('<u2').tobytes()).ljust(size,b'\0')
        dest+=size
        boxes.append(np.array([lo-1,hi+1])/SCALE)
    out[dest:u(out,12)]=bytes(u(out,12)-dest)
    nodes={}
    for i in reversed(range(count-1)):
        children=[]
        for side in range(2):
            pos=tree+24*i+12*side
            idx,axis,kind=struct.unpack_from('<HBB',out,pos+8)
            box=boxes[idx] if kind==1 else nodes[idx]
            children.append(box)
            struct.pack_into('<ff',out,pos,box[1-side,axis],box[side,axis])
        nodes[i]=np.array([np.minimum(children[0][0],children[1][0]),
                           np.maximum(children[0][1],children[1][1])])
    struct.pack_into('<3f',out,root,*nodes[0][1])
    struct.pack_into('<3f',out,root+16,*nodes[0][0])
    return u(out,12)-dest


def weapon_collision(b,out,parts):
    erase,insert=patches(parts)
    if not erase and not insert:return
    groups=list(decode(b))
    extra,removed=update(groups,erase,insert)
    pack(groups,extra)
    free=encode(out,groups)
    print('Weapon traces:',removed,'removed,',len(extra),'added,',free,'bytes free')
