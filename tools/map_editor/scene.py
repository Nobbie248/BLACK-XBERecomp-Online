"""Read BLACK USA unit meshes. All transforms in the editor use Z up."""
from pathlib import Path
import struct
import numpy as np

ROOT = Path(__file__).resolve().parents[2]
LEVELS = ROOT / "assets" / "levels"
MAPS = ROOT / "out" / "maps"
MISSIONS = {0:"Veblensk",1:"Treneska",5:"Naszran Town",3:"Foundry",4:"Asylum",6:"Dockyard",7:"Bridge",8:"Gulag"}
BASIS = np.array([[-1.,0,0],[0,0,1],[0,1,0]])
def u(b,i):
    return struct.unpack_from("<I",b,i)[0]

def matrix(b,i):
    m=np.frombuffer(b,"<f4",16,i).reshape(4,4).T.copy()
    m[3]=[0,0,0,1]
    return m

def strip(b,offset,count):
    idx=np.frombuffer(b,"<u2",count,offset)
    f=np.lib.stride_tricks.sliding_window_view(idx,3).copy()
    f[1::2]=f[1::2,::-1]
    return f[(f[:,0]!=f[:,1]) & (f[:,0]!=f[:,2]) & (f[:,1]!=f[:,2])].astype(np.int32)

def groups(f):
    # Separate disconnected islands even when batched under one material.
    parents=list(range(int(f.max())+1))
    def find(k):
        while parents[k]!=k:
            parents[k]=parents[parents[k]]
            k=parents[k]
        return k
    for a,b,c in f.tolist():
        root=find(a)
        parents[find(b)]=parents[find(c)]=root
    index={}
    for j,k in enumerate(f[:,0].tolist()):
        index.setdefault(find(k),[]).append(j)
    return index.values()

class Part:
    def __init__(self,name,kind,points,faces,source=None):
        self.name,self.kind,self.source=name,kind,source
        self.points=np.ascontiguousarray(points@BASIS,dtype='f')
        # Resource instances can share their source indices. Never edit the
        # shared buffer in place, including on duplicates and undo.
        self.original_faces=np.asarray(faces,dtype='i')
        self.faces=self.original_faces
        self.removed=frozenset()
        self.origin=(self.points.min(0)+self.points.max(0))*.5
        self.transform=np.eye(4)
        self.hidden=False
    def editable(self):
        return self.kind in ('Structure','Props','Glass') and len(self.original_faces)>1

    def set_removed(self,indices):
        if not isinstance(indices,(list,frozenset)) or any(
                type(j) is not int or not 0<=j<len(self.original_faces) for j in indices):
            raise ValueError('Invalid triangle IDs for '+self.name)
        removed=frozenset(indices)
        if removed and (not self.editable() or len(removed)>=len(self.original_faces)):
            raise ValueError('Keep at least one triangle on an editable mesh')
        if removed==self.removed:return
        self.removed=removed
        self.faces=np.delete(self.original_faces,sorted(removed),axis=0) if removed else self.original_faces

    def vertices(self):
        return (self.points-self.origin)@self.transform[:3,:3].T+self.origin+self.transform[:3,3]
    def center(self):
        return self.origin+self.transform[:3,3]

def mesh_batches(b):
    # The section table addresses each mesh relative to its own embedded
    # descriptor. All strip headers precede one shared vertex buffer.
    root=u(b,28)
    for section in range(root,root+48*(u(b,144)&65535),48):
        table=section+u(b,section+16)
        for index in range(u(b,section+20)):
            row=table+index*36
            first=row+8+u(b,row+20)
            vertices=row+8+u(b,row+12)
            stride=u(b,row+28)
            if vertices-first!=48*u(b,row+24) or stride<12:
                raise ValueError(f'Invalid mesh descriptor at {row:X}')
            for off in range(first,vertices,48):
                yield first,off,vertices,stride

def structure(b,end):
    for first,off,start,stride in mesh_batches(b):
        shader=b[first-16]
        if shader==10:continue  # effect cards
        mode,n,d=struct.unpack_from('<III',b,off+32)
        if mode!=6 or n<3 or off+d+n*2>end:continue
        f=strip(b,off+d,n)
        if not len(f):continue
        count=int(f.max())+1
        if start+count*stride>first+u(b,first+40):raise ValueError('Invalid shared vertex range')
        v=np.ndarray((count,3),'<f4',b,start,(stride,4))
        ids=np.unique(f)
        weld=np.empty(count,dtype=np.int32)
        weld[ids]=np.unique(np.round(v[ids],4),axis=0,return_inverse=True)[1].reshape(-1)
        for k,rows in enumerate(groups(weld[f])):
            ix,tri=np.unique(f[rows].ravel(),return_inverse=True)
            a=Part(f"Surface {off:06X}.{k:03}","Structure",v[ix],tri.reshape(-1,3),
                   (off,start+stride*ix))
            if stride==28 and shader==1:
                a.material=tuple(first-16+d for d in struct.unpack_from('<ii',b,first-12))
                a.uv=np.ndarray((count,4),'<f4',b,start+12,(stride,4))[ix]
            elif stride==24 and shader in (0,2):
                tex=first-16+struct.unpack_from('<i',b,first-12)[0]
                if 0<tex<len(b)-128 and u(b,tex)==0x40001:
                    a.material=(None,tex)
                    a.uv=np.zeros((len(ix),4),'f')
                    a.uv[:,:2]=np.ndarray((count,2),'<f4',b,start+16,(stride,4))[ix]
            yield a

def collision(b,o):
    if not o or b[o+28:o+32]!=b'hKDT':return
    nf,nv=u(b,o+40),u(b,o+48)
    if not nf or not nv:return
    v=np.ndarray((nv,3),'<f4',b,o+u(b,o+56),(16,4))
    f=np.ndarray((nf,3),'<u4',b,o+u(b,o+52),(16,4))
    if f.max()>=nv:return
    # Group neighbouring faces by plane so floors and walls can move separately.
    normals=np.cross(v[f[:,1]]-v[f[:,0]],v[f[:,2]]-v[f[:,0]])
    normals/=np.maximum(np.linalg.norm(normals,axis=1,keepdims=True),1e-9)
    cells={}
    for j,n in enumerate(np.round(normals,1).tolist()):
        cells.setdefault(tuple(n),[]).append(j)
    k=0
    for rows in cells.values():
        ids,tri=np.unique(f[rows].ravel(),return_inverse=True)
        tri=tri.reshape(-1,3)
        for group in groups(tri):
            ix,faces=np.unique(tri[group].ravel(),return_inverse=True)
            yield Part(f"Collision {k:05}","Collision",v[ids[ix]],faces.reshape(-1,3))
            k+=1

def resource(b,o):
    table=o+u(b,o+28)
    links=o+u(b,o+32)
    parts=b[o+105]
    verts,faces,uv=[],[],[]
    total=0
    for j in range(min(u(b,o+36),256)):
        entry=table+j*28
        _,vo,_,fo,batches,stride,_=struct.unpack_from('<7I',b,entry)
        if stride not in (20,24,28,32,36,40,44,48) or batches>128:continue
        node=b[links+j*6+4]
        pose=matrix(b,o+u(b,o+84)+node*64) if node<parts-1 else np.eye(4)
        for k in range(batches):
            h=entry+fo+48*k
            mode,n,delta=struct.unpack_from('<III',b,h+32)
            if mode!=6 or not 3<=n<=65535 or h+delta+2*n>len(b):continue
            f=strip(b,h+delta,n)
            if not len(f):continue
            ids,fi=np.unique(f.ravel(),return_inverse=True)
            if entry+vo+int(ids[-1])*stride+12>len(b):continue
            v=np.ndarray((int(ids[-1])+1,3),'<f4',b,entry+vo,(stride,4))[ids]
            if not np.isfinite(v).all() or np.abs(v).max()>100:continue
            p=v@pose[:3,:3].T+pose[:3,3]
            if not np.isfinite(p).all() or np.abs(p).max()>100:continue
            tc=np.ndarray((int(ids[-1])+1,2),'<f4',b,entry+vo+stride-8,(stride,4))[ids]
            uv.append(np.column_stack((np.nan_to_num(tc).clip(-4096,4096),np.zeros_like(tc))))
            verts.append(p);faces.append(fi.reshape(-1,3)+total);total+=len(ids)
    if verts:return np.concatenate(verts),np.concatenate(faces),np.concatenate(uv)
    # A marked proxy keeps placements editable for unsupported resources.
    r=max(.05,min(2,struct.unpack_from('<f',b,o+12)[0]*.45))
    return np.array([[r,0,0],[-r,0,0],[0,r,0],[0,-r,0],[0,0,r],[0,0,-r]]),np.array([[i,j,k] for i in (0,1) for j in (2,3) for k in (4,5)]),None

def textures(b):
    root=u(b,36)
    if not root:return {}
    result={}
    for i in range(u(b,root+8)):
        t=root+u(b,root+24+16*i)
        if t+128<=len(b) and u(b,t)==0x40001 and u(b,t+52) in (12,14,15):
            name=b[t+68:t+124].split(bytes(1))[0].decode('ascii','ignore')
            if name:result[name.lower()]=t
    return result

def glass(b):
    tex=textures(b)
    base=next((v for k,v in tex.items() if k in ('glass','glass1')),None)
    for obj in range(u(b,28),u(b,28)+48*(u(b,144)&65535),48):
        rel=u(b,obj+24)
        if not rel:continue
        table=obj+rel
        if table+12>len(b):continue
        first=obj+u(b,table)
        n=u(b,table+4)&65535
        if first+112*n>len(b):continue
        for j in range(n):
            off=first+j*112
            xyz=np.ndarray((4,3),'<f4',b,off+16,(16,4))
            if not np.isfinite(xyz).all() or np.abs(xyz).max()>10000:continue
            a=Part(f'Glass {off:06X}','Glass',xyz,[[0,1,2],[0,2,3]],off)
            a.uv=np.array([[0,0,0,0],[1,0,0,0],[1,1,0,0],[0,1,0,0]],'f')
            a.material=(None,base)
            yield a

def props(b):
    tex=textures(b)
    r=u(b,32)
    if not r:return
    resources={b[i:i+8]:r+u(b,i+8) for i in range(r+128,r+128+16*u(b,r+8),16)}
    cache={}
    for i in range(u(b,44),len(b)-79,80):
        key=b[i+64:i+72]
        if key not in resources:continue
        if key not in cache:cache[key]=resource(b,resources[key])
        v,f,uv=cache[key]
        m=matrix(b,i)
        label="Proxy" if len(v)==6 and len(f)==8 else "Prop"
        a=Part(f"{label} {i:06X}","Props",v@m[:3,:3].T+m[:3,3],f,i)
        a.resource_id=key.hex()
        if uv is not None:
            # Leave unresolved prop bindings unassigned for manual selection.
            base=None
            a.material=(None,base)
            a.uv=uv
        yield a

def read(path):
    b=path.read_bytes()
    end=u(b,4)
    return [*structure(b,end),*props(b),*glass(b),*collision(b,end)]

if __name__=='__main__':
    from collections import Counter
    for p in sorted(LEVELS.glob('level_*/Unit_*.bin')):
        parts=read(p)
        print(p.parent.name,p.stem,Counter(a.kind for a in parts),sum(len(a.faces) for a in parts),sum(a.name.startswith('Proxy') for a in parts))
def unit_copy(path,parts):
    """Experimental scenery/placement copy. Never rewrite the collision tree."""
    b=bytearray(path.read_bytes())
    for a in parts:
        if a.kind in ("Versus","Campaign"):continue
        if a.name.startswith('Copy ') and a.hidden==2:continue
        if a.removed:
            raise ValueError('Triangle edits are local to each object. Use Save As or OBJ to keep them.')
        if a.name.startswith('Copy ') or a.hidden==2:
            raise ValueError('Added and deleted objects require Save As or OBJ.')
        if a.hidden:
            raise ValueError('Restore hidden objects with Alt+H before exporting a unit. Use OBJ for a visible-only layout.')
        if np.array_equal(a.transform,np.eye(4)):continue
        if a.kind in ('Collision','Glass'):
            raise ValueError('Edited collision requires a tree rebuild. Use Save As or OBJ instead.')
        coords=a.vertices()@BASIS
        if not np.isfinite(coords).all() or np.abs(coords).max()>10000:raise ValueError('Invalid object position')
        if a.kind=='Structure':
            off,locations=a.source
            bounds=np.ndarray((2,3),'<f4',b,off,(16,4))
            bounds[0]=np.maximum(bounds[0],coords.max(0))
            bounds[1]=np.minimum(bounds[1],coords.min(0))
            for x,point in zip(locations,coords):
                struct.pack_into('<3f',b,x,*point)
        else:
            m=matrix(b,a.source)
            rot=BASIS@a.transform[:3,:3]@BASIS
            if not np.allclose(rot.T@rot,np.eye(3),atol=.0001):
                raise ValueError('Scaled props are only supported in projects and OBJ.')
            center=BASIS@a.origin
            m[:3,3]=rot@(m[:3,3]-center)+center+BASIS@a.transform[:3,3]
            m[:3,:3]=rot@m[:3,:3]
            for j in range(4):struct.pack_into('<3f',b,a.source+16*j,*m[:3,j])
    return b
