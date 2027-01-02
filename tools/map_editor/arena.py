"""Compile an offline Versus test unit from a local Veblensk editor project."""
from pathlib import Path
import os
import sys
if __name__=='__main__' and os.getenv('LOCALAPPDATA'):
    sys.path.insert(0,str(Path(os.environ['LOCALAPPDATA'])/'BlackCoopBuild/EditorLib'))
import hashlib
import json
import struct
from collections import defaultdict
from scene import BASIS, LEVELS, LEGACY_MAPS, MAPS, ROOT, Part, collision, matrix, np, props, structure, u

UNIT='level_00/Unit_01.bin'
OUTPUT=ROOT/'out/build/release/hdd/X/Versus/pvp1.bin'

def require(check,why):
    if not check:raise ValueError(why)

def write(b,offset,*values):
    struct.pack_into('<'+'I'*len(values),b,offset,*map(int,values))

def edit(part,t):
    m=np.asarray(t['matrix'],float)
    require(m.shape==(4,4) and np.isfinite(m).all() and np.abs(m).max()<=10000,'Invalid transform')
    part.transform=m
    part.hidden=bool(t['hidden'])
    if 'removed_triangles' in t:part.set_removed(t['removed_triangles'])
    if 'collision_removed' in t:part.set_collision_removed(t['collision_removed'])
    if 'collision_offset' in t:
        offset=np.asarray(t['collision_offset'],float)
        require(offset.shape==(4,4) and np.isfinite(offset).all(),'Invalid collision offset')
        part.collision_offset=offset
    if t.get('override'):part.override=t['override']
    part.load_surface_edits(t)
    return part

def copy_mesh(t):
    points=np.array(t['points'],float)
    faces=np.array(t['faces'],dtype='i')
    require(points.ndim==faces.ndim==2 and points.shape[1]==faces.shape[1]==3 and
            np.isfinite(points).all() and faces.min()>=0 and faces.max()<len(points),'Invalid mesh')
    part=Part(t.get('_name','Copy '),t['kind'],points@BASIS,faces)
    if part.kind=='Versus':part.category=t['category']
    if 'material' in t:part.material=tuple(t['material'])
    if 'uv' in t:
        part.uv=np.asarray(t['uv'],dtype='f')
        require(part.uv.shape==(len(points),4) and np.isfinite(part.uv).all(),'Bad UVs')
    return edit(part,t)

def extend_collision(b,out,o,nodes,xyz,added):
    """Fit extra faces into the spare space left by welding identical positions.
    Keep every existing face ID and the tree location fixed. Give new triangles
    their own ranges in empty leaves, then refit split planes in physics().
    """
    old=len(xyz)
    count=old+len(added)
    tree=u(b,o+60)
    flags=u(b,o+64)
    require(flags==u(b,o+52)+16*old and tree-flags==16*((old+31)//32),
            'Unsupported collision table layout')
    flag_start=tree-16*((count+31)//32)
    face_start=flag_start-16*count
    nv=(face_start-u(b,o+56))//16
    require(nv>0,'Added collision exceeds this unit. Use a simpler mesh.')
    # Empty sibling leaves occur beside internal subtrees. Use their original
    # extent to keep new collision close to the geometry it will be tested with.
    centers={}
    empty=[]
    for i in reversed(range(len(nodes))):
        node=nodes[i]
        children=[]
        for side in (2,4):
            size,start=node[side:side+2]
            if size<0:children.append(centers[start])
            elif size:children.append(xyz[start:start+size].mean((0,1)))
        centers[i]=np.mean(children,axis=0) if children else np.zeros(3)
        for side in (2,4):
            if node[side]==0:empty.append((i,side))
    require(len(added)<=8*len(empty),'Too many new triangles for the map collision tree')
    available=np.array([centers[i] for i,side in empty],float)
    extra=np.asarray([tri for tri,tag in added],dtype='<f4')
    for j in range(0,len(extra),8):
        chunk=extra[j:j+8]
        near=np.argmin(np.sum((available-chunk.mean((0,1)))**2,axis=1))
        i,side=empty[near]
        nodes[i,side:side+2]=len(chunk),old+j
        available[near]=np.inf
    faces=np.ndarray((count,4),'<u4',out,o+face_start)
    faces[:old]=np.ndarray((old,4),'<u4',b,o+u(b,o+52))
    faces[old:,3]=[tag for tri,tag in added]
    out[o+flag_start:o+tree]=bytes(tree-flag_start)
    out[o+flag_start:o+flag_start+(old+1)//2]=b[o+flags:o+flags+(old+1)//2]
    write(out,o+40,count)
    write(out,o+48,nv,face_start)
    write(out,o+64,flag_start)
    write(out,o+tree+8,count)
    return faces,np.concatenate([xyz,extra]),nv


def physics(b,out,edits,copies):
    # The fixed-size hKDT stores ranges into the face array. Keep their order
    # and assign new faces to free slots. Refit both children bottom up.
    o=u(b,4)
    nf,nv=u(b,o+40),u(b,o+48)
    v=np.ndarray((nv,4),'<f4',out,o+u(b,o+56))
    f=np.ndarray((nf,4),'<u4',out,o+u(b,o+52))
    tree=o+u(b,o+60)
    require(b[o+28:o+32]==b'hKDT' and u(b,tree+8)==nf,'Wrong collision tree')
    nodes=np.ndarray((u(b,tree+4),8),'<i4',out,tree+u(b,tree))
    xyz=v[f[:,:3],:3]
    free=[]
    for a in collision(b,o):
        if a.name not in edits:continue
        edit(a,edits[a.name])
        xyz[a.source_rows]=(a.vertices()@BASIS)[a.faces]
        free.extend(a.source_rows if a.hidden else a.source_rows[sorted(a.collision_removed)])
    added=[]
    for t in copies:
        if t['kind']!='Collision' and t.get('category')!='Blocker':continue
        a=copy_mesh(t)
        if t.get('category')=='Blocker':a.origin=np.array(t['origin'])
        tags=t.get('collision_tags',[0]*len(a.faces))
        pts=a.vertices()@BASIS
        for j in a.collider_ids():added.append((pts[a.original_faces[j]],tags[j]))
    reused=min(len(free),len(added))
    if reused<len(added):
        f,xyz,nv=extend_collision(b,out,o,nodes,xyz,added[reused:])
        nf=len(f)
        v=v[:nv]
    # Prefer nearby leaves to reduce the growth of the broad phase.
    for tri,tag in added[:reused]:
        idx=free.pop(int(np.argmin(np.linalg.norm(xyz[free].mean(1)-tri.mean(0),axis=1))))
        xyz[idx]=tri;f[idx,3]=tag
    active=np.ones(nf,bool);active[free]=False
    points,indices=np.unique(xyz[active].reshape(-1,3),axis=0,return_inverse=True)
    require(len(points)>0,'Keep at least one map collision face')
    require(len(points)<=nv and np.isfinite(points).all(),'Collision vertex budget exceeded')
    v[:len(points),:3]=points
    v[:len(points)-1,3]=points[1:,0]
    f[active,:3]=indices.reshape(-1,3)
    boxes={}
    for i in reversed(range(len(nodes))):
        n=nodes[i]
        children=[]
        for side in (2,4):
            count,start=n[side:side+2]
            if count<0:box=boxes[start]
            else:
                ids=np.flatnonzero(active[start:start+count])+start
                n[side]=len(ids)
                f[start:start+len(ids)]=f[ids].copy()
                # Compaction may leave a second copy in the old slot. Clear
                # the unused tail for readers that scan the full face table.
                if len(ids)<count:f[start+len(ids):start+count]=0
                box=(xyz[ids].min((0,1)),xyz[ids].max((0,1))) if len(ids) else None
            if box is not None:
                children.append(box)
                n[6:].view('f')[side//2-1]=box[1 if side==2 else 0][n[1]]
        boxes[i]=(np.min([q[0] for q in children],0),np.max([q[1] for q in children],0)) if children else None
    require(boxes[0] is not None,'Keep at least one map collision face')
    low,high=boxes[0]
    for root in (o,tree+16):
        struct.pack_into('<3f',out,root,*low)
        struct.pack_into('<3f',out,root+16,*high)
    print('Collision:',nf-len(free),'active faces,',len(added),'added,',len(points),'vertices')

def placements(b,out,edits,copies):
    objects=list(props(b))
    slots=[a.source for a in objects if edits.get(a.name,{}).get('hidden')]
    def put(a,t,dest):
        edit(a,t)
        m=matrix(b,a.source)
        rot=BASIS@a.transform[:3,:3]@BASIS
        center=BASIS@a.origin
        m[:3,3]=rot@(m[:3,3]-center)+center+BASIS@a.transform[:3,3]
        m[:3,:3]=rot@m[:3,:3]
        out[dest:dest+80]=b[a.source:a.source+80]
        for j in range(4):struct.pack_into('<3f',out,dest+16*j,*m[:3,j])
    for a in objects:
        if a.name in edits and a.source not in slots:put(a,edits[a.name],a.source)
    for t in copies:
        if t['kind']!='Props':continue
        obj=next((a for a in objects if a.resource_id==t['resource_id'] and a.points.shape==np.shape(t['points'])
                  and np.allclose(a.points,t['points'],atol=.0001)),None)
        require(obj and slots,'Unmatched prop or no spare native prop slots')
        dest=obj.source if obj.source in slots else slots[-1]
        slots.remove(dest)
        put(obj,t,dest)
    for dest in slots:struct.pack_into('<3f',out,dest+48,0.,-150.,0.)

def join_strip(indices,more,parity=0):
    if not len(more):return
    if indices:indices.extend((indices[-1],more[0]))
    if len(indices)%2!=parity:indices.append(more[0])
    indices.extend(more)

def cut_strip(orig,removed):
    if not removed:return orig.tolist()
    windows=np.lib.stride_tricks.sliding_window_view(orig,3)
    ids=np.flatnonzero(np.all(windows!=np.roll(windows,1,axis=1),axis=1))
    result=[];start=0
    for j in ids[sorted(removed)]:
        if j>start:join_strip(result,orig[start:j+2],start%2)
        start=j+1
    if start<len(orig)-2:join_strip(result,orig[start:],start%2)
    return result or [0,0,0]
def bake_lighting(out,parts):
    from types import SimpleNamespace
    from lighting import Preview,swizzle_indices
    preview=Preview()
    preview.reset(LEVELS/UNIT)
    preview.bake(SimpleNamespace(parts=parts))
    maps=preview.shadow_maps
    ramps={}
    uv={}
    for i,(_,colors,_,_) in preview.baked.items():
        a=parts[i]
        if a.kind!='Structure':continue
        lm=getattr(a,'material',(None,))[0]
        if lm is None:continue
        require(lm in preview.atlas,'Unknown lightmap on '+a.name)
        # Moved surfaces can share their original UV island with stationary
        # geometry. Put a short grayscale ramp in unreferenced texels instead.
        # Linear sampling interpolates the baked corner values across each face.
        if lm not in ramps:
            if lm not in maps:maps[lm]=preview.image(lm).copy()
            image=maps[lm]
            h,w=image.shape[:2]
            free=np.ones((h,w),bool)
            free.flat[preview.atlas[lm][0]]=False
            edges=np.diff(np.pad(free.astype(int),((0,0),(1,1))),axis=1)
            rows,starts=np.where(edges==1)
            ends=np.where(edges==-1)[1]
            require(len(rows)>0,'No free lightmap texels for '+a.name)
            j=np.argmax(ends-starts)
            y,x=rows[j],starts[j]
            size=min(32,ends[j]-x)
            require(size>=2,'No space for lighting on '+a.name)
            image[y,x:x+size]=np.rint(np.linspace(0,255,size))[:,None]
            ramps[lm]=(x,y,size,w,h)
        x,y,size,w,h=ramps[lm]
        coords=np.full((*colors.shape[:2],2),(y+.5)/h,dtype='<f4')
        coords[:,:,0]=(x+.5+colors.mean(2)*(size-1))/w
        uv[a.name]=coords
    for lm,image in maps.items():
        h,w=image.shape[:2]
        require(u(out,lm+52)==11 and (w,h)==(u(out,lm+56),u(out,lm+60)) and
                lm+128+w*h<=u(out,28)+u(out,u(out,28)+16),'Invalid lightmap allocation')
        pixels=np.frombuffer(out,'u1',w*h,lm+128)
        pixels[swizzle_indices(w,h)]=image[:,:,0]
    print('Rebaked:',len(maps),'lightmaps,',len(uv),'relit surfaces')
    return uv

def geometry(b,out,edits,copies,light_uv):
    # Repack material batches inside their original allocation. Weld only
    # identical vertex records (including lightmap UVs). Leave section and
    # draw counts unchanged so native visibility references remain valid.
    changes=defaultdict(list)
    for a in structure(b,u(b,4)):
        if a.name in edits:changes[a.source[0]].append(edit(a,edits[a.name]))
    extra=defaultdict(list)
    for t in copies:
        if t['kind']!='Structure':continue
        a=copy_mesh(t)
        require(hasattr(a,'uv'),'Copied surface has no UVs')
        extra[tuple(t['material'])].append(a)
    start=u(b,28)
    dest=start+u(b,start+16)
    end=u(b,48)
    for sec in range(start,start+48*(u(b,144)&65535),48):
        table=sec+u(b,sec+16)
        count=u(b,sec+20)
        newtable=dest
        write(out,sec+16,newtable-sec)
        dest=(newtable+36*count+15)&~15
        center=np.frombuffer(b,'<f4',3,sec)
        radius=struct.unpack_from('<f',b,sec+12)[0]
        for j in range(count):
            r=table+j*36
            row=newtable+j*36
            first=r+8+u(b,r+20)
            v=r+8+u(b,r+12)
            stride=u(b,r+28)
            prefix=sec+u(b,r)
            require(sec+u(b,r+4)==first-16 and v==first+48*u(b,r+24),'Unknown vertex format')
            f=dest+first-prefix
            vb=f+v-first
            out[row:row+36]=b[r:r+36]
            write(out,row,dest-sec,f-16-sec)
            write(out,row+12,vb-row-8)
            write(out,row+20,f-row-8)
            out[dest:vb]=b[prefix:v]
            for field in (-12,-8,-4):
                ptr=u(b,first+field)
                if ptr:write(out,f+field,(ptr+first-f)&0xffffffff)
            mat=tuple(first-16+x for x in struct.unpack_from('<ii',b,first-12))
            additions=extra.pop(mat,[]) if b[first-16]==1 else []
            strips=[]
            for k in range(first,v,48):
                orig=np.frombuffer(b,'<u2',u(b,k+36),k+u(b,k+40))
                strips.append(orig)
            n=max(int(x.max()) for x in strips)+1
            require(v+n*stride<=first+u(b,first+40),'Bad vertex range')
            raw=np.ndarray((n,stride),'u1',b,v).copy()
            for k in range(first,v,48):
                for a in changes.get(k,[]):
                    if a.hidden:continue
                    ids=(a.source[1]-v)//stride
                    raw[ids,:12]=np.ascontiguousarray(a.vertices()@BASIS,'<f4').view('u1').reshape(-1,12)
            # Split only edited corners so adjacent faces retain their original
            # UVs, including at seams. Lightmap UVs stay attached to their corners.
            more=[]
            patches=defaultdict(list)
            removed=defaultdict(set)
            for k in range(first,v,48):
                for a in changes.get(k,[]):
                    if a.hidden:
                        removed[k].update(a.source_rows)
                        continue
                    changed=set(a.flipped).union(dict(a.uv_edits))
                    if a.name in light_uv:changed.update(range(len(a.original_faces)))
                    removed[k].update(a.source_rows[sorted(a.removed|changed)])
                    if not changed:continue
                    rows=np.flatnonzero(np.isin(a.active_rows(),list(changed)))
                    if not len(rows):continue
                    ids=(a.source[1]-v)//stride
                    corners=raw[ids[a.faces[rows]]].reshape(-1,stride).copy()
                    if a.uv_edits:
                        require(stride in (24,28),'Unsupported texture coordinates')
                        uv=np.ascontiguousarray(a.face_uv()[rows,:,:2],'<f4')
                        start_uv=12 if stride==28 else 16
                        corners[:,start_uv:start_uv+8]=uv.view('u1').reshape(-1,8)
                    if a.name in light_uv:
                        require(stride==28,'Missing lightmap coordinates')
                        corners[:,20:28]=light_uv[a.name][rows].view('u1').reshape(-1,8)
                    more.append(corners)
                    patches[k].append(np.arange(n,n+len(corners)).reshape(-1,3))
                    n+=len(corners)
            for a in additions:
                pts=(a.vertices()@BASIS)[a.faces]
                uv=a.face_uv()
                if a.name in light_uv:uv[:,:,2:]=light_uv[a.name]
                corners=np.concatenate((pts,uv),axis=2).astype('<f4').view('u1').reshape(-1,stride)
                more.append(corners)
                patches[first].append(np.arange(n,n+len(corners)).reshape(-1,3))
                n+=len(corners)
            if more:raw=np.concatenate([raw,*more])
            unique,remap=np.unique(raw,axis=0,return_inverse=True)
            remap=remap.ravel()
            require(len(unique)<65536,'Mesh index overflow')
            dest=(vb+unique.size+15)&~15
            out[vb:vb+unique.size]=unique.tobytes()
            for q,orig in enumerate(strips):
                k=first+48*q
                head=f+48*q
                ids=cut_strip(orig,removed[k])
                for patch in patches[k]:
                    for face in patch:join_strip(ids,face)
                idx=remap[ids].astype('<u2')
                if changes.get(k) or additions:
                    pts=unique[np.unique(idx),:12].copy().view('<f4')
                    struct.pack_into('<3f',out,head,*pts.max(0))
                    struct.pack_into('<3f',out,head+16,*pts.min(0))
                    radius=max(radius,float(np.linalg.norm(pts-center,axis=1).max())+.01)
                write(out,head+36,len(idx),dest-head)
                require(dest+idx.nbytes<=end,'Too much scenery for this unit')
                out[dest:dest+idx.nbytes]=idx.tobytes()
                dest=(dest+idx.nbytes+15)&~15
        struct.pack_into('<f',out,sec+12,radius)
    require(not extra,'Missing material in base unit')
    print('Geometry:',end-dest,'bytes free')

def spawn_text(copies):
    for t in copies:
        if t.get('category')!='DM spawn' or t.get('hidden'):continue
        pos=np.asarray(t['origin'],float)+np.asarray(t['matrix'],float)[:3,3]
        require(pos.shape==(3,) and np.isfinite(pos).all() and np.max(abs(pos))<1000,'Invalid spawn')
        return ' '.join(map(str,pos@BASIS))
    return ''

def compile_arena(data,dest=OUTPUT):
    require(data['version']==1 and data['versus'] and data['unit']==UNIT,'Choose Veblensk Unit 01 in Versus')
    b=(LEVELS/UNIT).read_bytes()
    require(len(b)==10526464 and hashlib.sha256(b).hexdigest()==data['source'],'Different Veblensk unit')
    edits=data['edits']
    copies=[dict(v,_name=k) for k,v in edits.items() if k.startswith('Copy ') and not v['hidden']]
    out=bytearray(b)
    physics(b,out,edits,copies)
    placements(b,out,edits,copies)
    surfaces=list(structure(b,u(b,4)))
    for a in surfaces:
        if a.name in edits:edit(a,edits[a.name])
    added=[copy_mesh(t) for t in copies if t['kind'] in ('Structure','Props')]
    from weapon_collision import weapon_collision
    weapon_collision(b,out,surfaces+[a for a in added if a.kind=='Structure'])
    light_uv={}
    if data.get('rebake'):
        objects=list(props(b))
        for a in objects:
            if a.name in edits:edit(a,edits[a.name])
        light_uv=bake_lighting(out,surfaces+objects+added)
    geometry(b,out,edits,copies,light_uv)
    require(len(out)==len(b),'Size mismatch')
    spawn=spawn_text(copies)
    dest.parent.mkdir(parents=True,exist_ok=True)
    tmp=dest.with_suffix('.tmp')
    tmp.write_bytes(out)
    tmp.replace(dest)
    dest.with_suffix('.bin.spawn').write_text(spawn)
    print(dest,'spawn',spawn or 'vanilla')
    return spawn

if __name__=='__main__':
    import sys
    project=Path(sys.argv[1]) if len(sys.argv)>1 else MAPS/'pvp1.blackscene'
    if len(sys.argv)==1 and not project.exists():project=LEGACY_MAPS/project.name
    compile_arena(json.loads(project.read_text(encoding='utf-8')))
