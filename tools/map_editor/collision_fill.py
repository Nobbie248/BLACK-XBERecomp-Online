"""Create a standalone map collider from an ordered loop of world-space corners."""
import numpy as np
from scene import BASIS, Part


def orient(a,b,c):
    x,y=b-a
    u,v=c-a
    return x*v-y*u


def triangulate(points,eye):
    """Clip ears in the dominant plane. Keep the actual heights of the picks."""
    if len(points)<3:raise ValueError('Pick at least three vertices')
    p=np.asarray(points,dtype=float)
    if not np.isfinite(p).all():raise ValueError('Invalid vertex')
    p=p-p[0]
    if np.any(np.linalg.norm(np.roll(p,-1,axis=0)-p,axis=1)<1e-5):
        raise ValueError('Pick distinct corners')
    normal=np.cross(p,np.roll(p,-1,axis=0)).sum(axis=0)
    if np.linalg.norm(normal)<1e-7:raise ValueError('Pick corners around the perimeter, not in a line')
    q=np.delete(p,np.argmax(abs(normal)),axis=1)
    order=list(range(len(q)))
    # Collision faces should face the side being edited, regardless of click order.
    if normal@(eye-points[0])<0:order.reverse()
    outline=q[order]
    sign=np.sign(sum(orient(q[0],outline[i-1],corner) for i,corner in enumerate(outline)))
    eps=1e-9
    for i,a in enumerate(q):
        b=q[i-1]
        for j in range(i-1):
            if j==0 and i==len(q)-1:continue
            c,d=q[j],q[j-1]
            if np.any(np.maximum(a,b)<np.minimum(c,d)-eps) or np.any(np.maximum(c,d)<np.minimum(a,b)-eps):continue
            if orient(a,b,c)*orient(a,b,d)<=0 and orient(c,d,a)*orient(c,d,b)<=0:
                raise ValueError('Edges cross. Pick corners around the perimeter')
    faces=[]
    while len(order)>=3:
        for i,b in enumerate(order):
            a,c=order[i-1],order[(i+1)%len(order)]
            if sign*orient(q[a],q[b],q[c])<=eps:continue
            if any(min(sign*orient(q[u],q[v],q[k]) for u,v in ((a,b),(b,c),(c,a)))>=-eps
                   for k in order if k not in (a,b,c)):continue
            faces.append((a,b,c))
            order.pop(i)
            break
        else:raise ValueError('Invalid outline. Try filling smaller sections')
    return faces


def make_face(points,eye,tag,existing):
    pts=np.asarray(points,dtype=float)
    faces=triangulate(pts,np.asarray(eye))
    # Reject duplicates even when the winding or first corner differs.
    for tri in pts[faces]:
        matches=existing
        for v in tri:
            matches=matches[np.any(np.all(abs(matches-v)<1e-5,axis=2),axis=1)]
            if not len(matches):break
        if len(matches):raise ValueError('This collision face already exists')
    part=Part('Face','Collision',pts@BASIS,faces)
    part.collision_source='Collision'
    part.collision_tags=np.full(len(faces),tag,dtype=np.uint32)
    return part
