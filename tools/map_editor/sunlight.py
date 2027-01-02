"""Preview changes to baked Xbox lightmaps in world space."""
import numpy as np

def direction(az,el):
    a,h=np.deg2rad([az,el])
    return np.array([np.cos(a)*np.cos(h),np.sin(a)*np.cos(h),np.sin(h)],'f')

# Estimated from Veblensk facade visibility, not an authored light.
SUN=direction(142,11)
# Rounded fit to 25,700 Veblensk samples, in 8-bit lightmap units.
AMBIENT,CONTACT,SKY,DIRECT=55.,21.,202.,139.
# Separate fit for upward-facing Veblensk surfaces before local occlusion.
UP_AMBIENT=86.

def scene(tris):
    from embreex.rtcore_scene import EmbreeScene
    from embreex.mesh_construction import TriangleMesh
    s=EmbreeScene()
    mesh=TriangleMesh(s,np.concatenate(tris).astype('f'))
    return s,mesh

def receivers(parts,image):
    """Map lightmap texel centres and filter borders to the nearest UV triangle.
    Resolve overlapping borders against the entire original atlas, even for
    triangles on different objects or floors. Cache this across transform edits.
    """
    charts={}
    for i,a in enumerate(parts):
        lm=getattr(a,'material',(None,))[0]
        if lm is None or a.name.startswith('Copy ') or image(lm) is None:continue
        charts.setdefault(lm,[]).append((i,a))
    for lm,items in charts.items():
        h,w=image(lm).shape[:2]
        xyz=np.concatenate([a.points[a.original_faces] for _,a in items])
        uv=np.concatenate([a.uv[a.original_faces,2:] for _,a in items])*[w,h]-.5
        owner=np.repeat([i for i,_ in items],[len(a.original_faces) for _,a in items])
        finite=np.isfinite(uv).all((1,2))
        uv[~finite]=0
        low=np.clip(np.ceil(uv.min(1)-1.45),0,[w,h]).astype(int)
        high=np.clip(np.floor(uv.max(1)+1.45)+1,0,[w,h]).astype(int)
        size=high-low
        edges=uv[:,1:]-uv[:,:1]
        det=np.linalg.det(edges)
        normals=np.cross(xyz[:,1]-xyz[:,0],xyz[:,2]-xyz[:,0])
        length=np.linalg.norm(normals,axis=1)
        normals/=np.maximum(1.e-9,length[:,None])
        counts=np.where((abs(det)>1.e-8)&(length>1.e-8),size.prod(1),0)
        # Process bounded batches, including long thin strips.
        best=np.full(w*h,np.inf)
        points=np.empty((w*h,3),'f')
        face=np.full(w*h,-1,int)
        ends=np.cumsum(counts)
        start=0
        while start<len(counts):
            stop=max(start+1,np.searchsorted(ends,ends[start]-counts[start]+120000,side='right'))
            ids=np.arange(start,stop)
            start=stop
            f=np.repeat(ids,counts[ids])
            if not len(f):continue
            offset=np.arange(len(f))-(ends[f]-counts[f]-ends[ids[0]]+counts[ids[0]])
            xy=low[f]+np.column_stack((offset%size[f,0],offset//size[f,0]))
            p=xy-uv[f,0]
            a,b=edges[f,0],edges[f,1]
            s=(p[:,0]*b[:,1]-p[:,1]*b[:,0])/det[f]
            t=(p[:,1]*a[:,0]-p[:,0]*a[:,1])/det[f]
            weights=np.column_stack((1-s-t,s,t))
            # Closest edge for pixels outside the triangle. A thin wall may
            # have no fully covered pixel and still contribute to filtering.
            outside=np.where(weights.min(1)<-1.e-6)[0]
            dist=np.zeros(len(f))
            dist[outside]=np.inf
            for j in range(3):
                k=(j+1)%3
                d=uv[f[outside],k]-uv[f[outside],j]
                r=xy[outside]-uv[f[outside],j]
                frac=np.clip((d*r).sum(1)/np.maximum((d*d).sum(1),1.e-15),0,1)
                ds=((r-frac[:,None]*d)**2).sum(1)
                take=ds<dist[outside]
                chosen=outside[take]
                dist[chosen]=ds[take]
                weights[chosen]=0
                weights[chosen,j]=1-frac[take]
                weights[chosen,k]=frac[take]
            pix=xy[:,1]*w+xy[:,0]
            use=np.where((dist<=1.45**2)&(dist<best[pix]))[0]
            np.minimum.at(best,pix[use],dist[use])
            use=use[dist[use]==best[pix[use]]]
            face[pix[use]]=f[use]
            points[pix[use]]=np.einsum('ij,ijk->ik',weights[use],xyz[f[use]])
        ix=np.where(face>=0)[0]
        yield lm,(ix,points[ix],normals[face[ix]],owner[face[ix]],best[ix]==0)

def trace(model,p,d):
    if model is None:return np.full(len(p),np.inf,'f')
    return model[0].run(p,np.broadcast_to(d,p.shape).copy(),query='DISTANCE')

def coverage(static,removed,added,p,n):
    """Measure local obscuration by edited geometry, ignoring blocked rays."""
    old=np.zeros(len(p),'f')
    new=np.zeros_like(old)
    fixed=np.zeros_like(old)
    sky=np.zeros_like(old)
    rays=64
    for i in range(rays):
        d=direction(i*137.508,np.degrees(np.arcsin((i+.5)*2/rays-1)))
        cos=n@d
        hit=cos>0
        origin=p[hit]+.018*n[hit]
        limit=trace(static,origin,d)
        weight=cos[hit]*(4/rays)
        fixed[hit]+=weight*np.maximum(0,1-limit/4)**2
        for model,out in ((removed,old),(added,new)):
            if model is None:continue
            dist=trace(model,origin,d)
            out[hit]+=weight*(dist<limit)*np.maximum(0,1-dist/4)**2
            if d[2]>0:
                sky[hit]+=weight*.5*((limit>1.e25)&(dist<1.e25))*(1 if out is old else -1)
    return old,new,fixed,sky


def repair(p,n,core,base,old,new,fixed):
    # Infer the unshadowed surface from nearby similarly oriented texels.
    # Compare in world space, never between neighbours in a packed atlas.
    from scipy.spatial import cKDTree
    values=base.copy()
    reveal=np.clip((old-new-.012)/.10,0,1)
    cast=np.maximum(new-old,0)
    donors=np.flatnonzero(core&(old<.017))
    targets=np.flatnonzero(reveal>0)
    if not len(donors):reveal.fill(0)
    if len(donors) and len(targets):
        coord=np.column_stack((p,n*5,fixed*3))
        tree=cKDTree(coord[donors])
        for start in range(0,len(targets),8192):
            ix=targets[start:start+8192]
            d,j=tree.query(coord[ix],k=np.arange(1,min(32,len(donors))+1))
            other=donors[j]
            height=np.abs(((p[other]-p[ix,None])*n[ix,None]).sum(2))
            valid=(height<.18)&((n[other]*n[ix,None]).sum(2)>.965)&(d<7)
            # Prefer samples with similar occlusion from remaining objects.
            w=valid/(d*d+.1)**1.5
            weight=w.sum(1)
            # Only suppress the ray estimate where a matching receiver
            # actually supplied a replacement brightness.
            reveal[ix]*=weight>0
            estimate=(w*base[other]).sum(1)/np.maximum(weight,1.e-8)
            estimate*=np.clip(1+(w*fixed[other]).sum(1)/np.maximum(weight,1.e-8)-fixed[ix],.45,1.3)
            values[ix]+=reveal[ix]*np.maximum(0,estimate-base[ix])
    return values*(1-.88*(1-np.exp(-2.5*cast))),reveal

def moved_lighting(parts,indices,model,sun):
    # Sample each face corner a little inside its triangle to avoid firing
    # rays from an ambiguous shared edge. Preserve hard edges and concavities.
    triangles=[parts[i].vertices()[parts[i].faces] for i in indices]
    if not triangles:return {}
    tri=np.concatenate(triangles).astype('f')
    n=np.cross(tri[:,1]-tri[:,0],tri[:,2]-tri[:,0])
    n/=np.maximum(1.e-9,np.linalg.norm(n,axis=1,keepdims=True))
    n=np.repeat(n,3,axis=0)
    p=(tri*.88+tri.mean(1,keepdims=True)*.12).reshape(-1,3)+n*.012
    # Trace against the entire edited model, including the receiver itself.
    # Keep ambient visibility separate so nearby surface samples cannot leak
    # into cavities, and direct light is attenuated only by its own shadow ray.
    light=np.zeros(len(p),'f')
    visibility=np.zeros(len(p),'f')
    rays=128
    for ix in np.array_split(np.arange(len(p)),1+len(p)//32768):
        pos,norm=p[ix],n[ix]
        if sun:
            light[ix]=DIRECT*np.maximum(0,norm@SUN)*(trace(model,pos,SUN)>1.e25)
        total=np.zeros(len(ix),'f')
        for j in range(rays):
            d=direction(j*137.508,np.degrees(np.arcsin((j+.5)*2/rays-1)))
            weight=np.maximum(0,norm@d)
            dist=trace(model,pos,d)
            total+=weight
            # Cosine-weighted openness with a smooth transition to full
            # ambient at four metres. Nearby walls and lids block most of it.
            visibility[ix]+=weight*np.clip(dist/4,0,1)
            if sun and d[2]>0:
                light[ix]+=SKY*weight*(dist>1.e25)*(2/rays)
        visibility[ix]/=np.maximum(total,1.e-8)
    if sun:
        ambient=AMBIENT+(UP_AMBIENT-AMBIENT)*np.maximum(n[:,2],0)**2
        light+=.8*ambient*visibility
    split=np.cumsum([len(t) for t in triangles])[:-1]
    return dict(zip(indices,zip(np.split(visibility.reshape(-1,3,1),split),
                                np.split((light/255).reshape(-1,3,1),split))))

def relight(parts,image,cache,sun):
    fixed=[];removed=[];added=[];bounds=[];moved=[]
    stationary=np.zeros(len(parts),bool)
    for i,a in enumerate(parts):
        if a.kind not in ('Structure','Props'):continue
        copy=a.name.startswith('Copy ')
        if not copy and not a.hidden and np.array_equal(a.transform,np.eye(4)):
            stationary[i]=True
            fixed.append(a.points[a.faces])
            if a.removed:
                cut=a.points[a.original_faces[sorted(a.removed)]]
                removed.append(cut)
                bounds.append((cut.min((0,1)),cut.max((0,1))))
            continue
        if not a.hidden and (getattr(a,'override',None) or getattr(a,'material',(None,None))[1]):
            moved.append(i)
        for dest,pts in ((removed,None if copy else a.points),(added,None if a.hidden else a.vertices())):
            if pts is None:continue
            dest.append(pts[a.original_faces if dest is removed else a.faces])
            bounds.append((pts.min(0),pts.max(0)))
    if not bounds or not fixed:return {},{}
    static=scene(fixed)
    old=scene(removed) if removed else None
    new=scene(added) if added else None
    if not cache:cache.update(receivers(parts,image))
    output={}
    lo,hi=map(np.array,zip(*bounds))
    for lm,(pix,p,n,owner,core) in cache.items():
        if not len(p):continue
        keep=stationary[owner]
        if not keep.any():continue
        # Include sky-facing receivers below changes, plus side walls and
        # ceilings near the object. The sun test follows the whole ray.
        local=np.zeros(len(p),bool)
        solar=np.zeros(len(p),bool)
        mn,mx=p.min(0),p.max(0)
        for a,b in zip(lo,hi):
            if np.any(mx<a-6) or np.any(mn>b+6):continue
            local|=((p>=a-6)&(p<=b+6)).all(1)
        if sun:
            # Only trace direct light if a changed triangle can intercept it.
            for a,b in zip(lo,hi):
                if np.any(np.where(SUN>0,b<mn,a>mx)):continue
                near,far=(a-p)/SUN,(b-p)/SUN
                solar|=np.maximum(0,np.minimum(near,far).max(1))<=np.maximum(near,far).min(1)
            solar&=keep&((n@SUN)>0)
        local&=keep
        if not local.any() and not solar.any():continue
        base=image(lm).reshape(-1,3)[pix].astype('f')
        result=base.copy()
        reveal=np.zeros(len(p),'f')
        if local.any():
            idx=np.flatnonzero(local)
            occ=np.concatenate([np.column_stack(coverage(static,old,new,p[j],n[j]))
                                for j in np.array_split(idx,1+len(idx)//32768)])
            value,reveal[local]=repair(p[local],n[local],core[local],base[local].mean(1),*occ[:,:3].T)
            delta=value-base[local].mean(1)
            if sun:
                # A repaired footprint already includes ambient skylight.
                # Fade out extra brightening as the local estimate takes
                # over. Keep the ray estimate for unsupported surfaces and
                # shadows cast by newly placed geometry.
                light=SKY*occ[:,3]+CONTACT*(occ[:,0]-occ[:,1])
                stronger=np.where(np.abs(light)>np.abs(delta),light,delta)
                delta=stronger-np.maximum(stronger-delta,0)*reveal[local]
            result[local]+=delta[:,None]
        if solar.any():
            origin=p[solar]+.025*n[solar]
            clear=trace(static,origin,SUN)>1.e25
            before=trace(old,origin,SUN)>1.e25
            after=trace(new,origin,SUN)>1.e25
            amount=(after.astype('f')-before)*clear*(n[solar]@SUN)*DIRECT
            # Avoid counting contact shadows twice.
            result[solar]+=amount[:,None]*(1-reveal[solar,None])
        result=np.clip(np.rint(result),0,255).astype('uint8')
        if np.any(result!=base):
            out=image(lm).copy()
            out.reshape(-1,3)[pix]=result
            output[lm]=out
    corners=moved_lighting(parts,moved,scene(fixed+added),sun) if moved else {}
    return output,corners
