"""Local walk test. The editor never launches a campaign or writes game data."""
import math
import numpy as np
from sunlight import scene,trace
from scene import BEAM

RADIUS=.31
HEIGHT=1.8
STEP=.34
SPAWNS=('DM spawn','Red team spawn','Blue team spawn','Spectator camera')
ITEMS=('Weapon','Health pack','Ammo','Grenades','Pickup','Collectible')


def triangles(parts,versus,collision_layer=False):
    items=[]
    for a in parts:
        if a.hidden:continue
        if a.kind=='Versus':
            if not versus or a.category!='Blocker':continue
        elif not hasattr(a,'collision_source') and a.kind not in ('Props','Glass','Collision' if collision_layer else 'Structure'):continue
        if not a.collision_type():continue
        faces=a.original_faces[a.collider_ids()] if a.collision_removed else a.faces
        if len(faces):items.append(a.vertices(True)[faces])
    if not items:raise ValueError('This area has no testable geometry.')
    return np.concatenate(items).astype('f')

class World:
    """Resolve a vertical cylinder against a triangle soup, including thin walls."""
    def __init__(self,tri):
        self.model=scene([tri])
        self.tri=tri
        self.low=tri.min(1);self.high=tri.max(1)
        self.bottom=float(self.low[:,2].min())-3
        self.cell=None

    def ray(self,point,direction):
        return float(trace(self.model,np.asarray(point,'f')[None,:],np.asarray(direction,'f'))[0])

    def intervals(self,xy):
        # Cache a small neighbourhood, then clip each candidate triangle
        # against the player's circular footprint to get occupied Z ranges.
        cell=tuple(np.floor(xy/2))
        if cell!=self.cell:
            origin=np.array(cell)*2
            near=((self.low[:,0]<=origin[0]+2+RADIUS)&(self.high[:,0]>=origin[0]-RADIUS)&
                  (self.low[:,1]<=origin[1]+2+RADIUS)&(self.high[:,1]>=origin[1]-RADIUS))
            self.local=self.tri[near]
            self.mn=self.low[near,:2];self.mx=self.high[near,:2]
            self.cell=cell
        t=self.local[((self.mn<=xy+RADIUS)&(self.mx>=xy-RADIUS)).all(1)]
        if not len(t):return np.empty(0),np.empty(0)
        e=np.roll(t,-1,axis=1)-t
        p=t[:,:,:2]-xy
        d=e[:,:,:2]
        dot=lambda x,y:np.einsum('...i,...i->...',x,y)
        length=dot(d,d)
        b=dot(p,d)
        c=dot(p,p)-RADIUS**2
        disc=b*b-length*c
        root=np.sqrt(np.maximum(0,disc))
        den=np.maximum(length,1.e-16)
        lo=np.maximum(0,(-b-root)/den);hi=np.minimum(1,(-b+root)/den)
        vertical=length<1.e-16
        lo[vertical]=0;hi[vertical]=1
        valid=(lo<=hi)&(disc>=0)&(~vertical|(c<=0))
        za=t[:,:,2]+lo*e[:,:,2];zb=t[:,:,2]+hi*e[:,:,2]
        low=np.where(valid,np.minimum(za,zb),np.inf).min(1)
        high=np.where(valid,np.maximum(za,zb),-np.inf).max(1)
        # The minimum or maximum may lie on the disk inside a large
        # sloping face, with none of the triangle edges touching the disk.
        n=np.cross(e[:,0],e[:,1])
        use=np.flatnonzero(abs(n[:,2])>1.e-8)
        if len(use):
            grad=-n[use,:2]/n[use,2:3]
            z=t[use,0,2]-dot(grad,p[use,0])
            offset=RADIUS*grad/np.maximum(1.e-10,np.linalg.norm(grad,axis=1,keepdims=True))
            for sign in (-1,1):
                point=offset*sign
                q=point[:,None,:]-p[use]
                cross=d[use,:,0]*q[:,:,1]-d[use,:,1]*q[:,:,0]
                inside=(cross*n[use,2:3]>=-1.e-9).all(1)
                ix=use[inside]
                height=(z+dot(grad,point))[inside]
                low[ix]=np.minimum(low[ix],height)
                high[ix]=np.maximum(high[ix],height)
        valid=low<=high
        return low[valid],high[valid]

    def spawn(self,target):
        # Try nearby clear ground without landing on roofs above the spawn.
        for radius in (0,.45,.9,1.5,2.5,4.,6.):
            for a in np.arange(12 if radius else 1)*math.pi/6:
                xy=target[:2]+np.array([math.cos(a),math.sin(a)])*radius
                lo,hi=self.intervals(xy)
                floors=hi[(hi<=target[2]+STEP)&(hi>=target[2]-12)]
                if not len(floors):continue
                z=floors.max()
                if not np.any((lo<z+HEIGHT)&(hi>z+.001)):
                    return np.r_[xy,z]
        return None

class Walk:
    def __init__(self,parts,versus,eye,direction,yaw,selected=(),collision_layer=False):
        self.parts=parts
        self.versus=versus
        self.layer=collision_layer
        self.world=World(triangles(parts,versus,self.layer))
        self.spawns=[]
        self.items=[]
        self.kills=[]
        self.message='';self.notice=0.
        self.source_campaign=not versus
        self.crouch=False
        self.start_yaw=yaw
        for i,a in enumerate(parts):
            if a.hidden or not hasattr(a,'category'):continue
            if a.kind=='Versus' and not versus:continue
            if a.category in SPAWNS:
                self.spawns.append((i,a))
            elif a.category=='Kill volume' and not a.collision_removed:
                try:self.kills.append((a.origin,np.linalg.inv(a.transform)))
                except np.linalg.LinAlgError:pass
            elif a.category in ITEMS:self.items.append(a)
        self.spawns.sort(key=lambda pair:(pair[0] not in selected,SPAWNS.index(pair[1].category)))
        self.items.sort(key=lambda a:a.kind=='Campaign')
        self.item_points=np.array([a.center() for a in self.items]).reshape(-1,3)
        hit=self.world.ray(eye,direction)
        self.here=eye+direction*hit if hit<4000 else eye.copy()
        # A camera aimed at a vertical surface needs room to walk toward it.
        if .5<hit<4000:
            self.here[:2]-=np.array([math.sin(yaw),math.cos(yaw)])*min(4.,hit*.35)
        self.eye_start=eye.copy()
        self.index=0
        if not self.reset():raise ValueError('No clear ground here. Aim at a floor or place a spawn in an open area.')

    def say(self,text):
        self.message=text;self.notice=2.

    def reset(self,cycle=False):
        if cycle:self.index=(self.index+1)%(len(self.spawns)+1)
        for offset in range(len(self.spawns)+1):
            idx=(self.index+offset)%(len(self.spawns)+1)
            if idx==len(self.spawns):
                point=self.world.spawn(self.here)
                if point is None:point=self.world.spawn(self.eye_start)
                yaw=self.start_yaw;name='Editor view'
            else:
                _,a=self.spawns[idx]
                point=self.world.spawn(a.center())
                yaw=math.atan2(a.transform[1,0],a.transform[0,0])
                name=a.category+' '+str(idx+1)
            if point is None:continue
            self.index=idx;self.spawn_name=name
            self.feet=point;self.yaw=yaw;self.speed_z=0.;self.grounded=True
            self.crouch=False;self.blocked=False
            self.collected=set();self.weapon='';self.nearest=None
            self.inventory={}
            self.say(name if not offset else 'Spawn blocked  /  '+name)
            return True
        return False

    def switch_layer(self):
        if not self.layer and not any(a.kind=='Collision' and not a.hidden and len(a.collider_ids()) for a in self.parts):
            self.say('No collision layer in this unit');return
        try:world=World(triangles(self.parts,self.versus,not self.layer))
        except ValueError:
            self.say('No ground on the other layer');return
        point=world.spawn(self.feet)
        if point is None:
            self.say('No safe ground on the other layer');return
        self.world=world;self.feet=point;self.layer=not self.layer
        self.grounded=True;self.speed_z=0.;self.nearest=None
        self.say('Collision layer' if self.layer else 'Edited geometry')

    @property
    def eye(self):
        return self.feet+[0,0,1.06 if self.crouch else 1.61]

    def move(self,delta,dt,crouch=False):
        # Substeps keep thin walls solid even on a slow frame.
        steps=max(1,math.ceil(np.linalg.norm(delta)/.095),math.ceil(dt/.025))
        self.blocked=False
        if crouch:self.crouch=True
        elif self.crouch:
            lo,hi=self.world.intervals(self.feet[:2])
            self.crouch=bool(np.any((lo<self.feet[2]+HEIGHT)&(hi>self.feet[2]+.001)))
        height=1.24 if self.crouch else HEIGHT
        for _ in range(steps):
            xy=self.feet[:2];z=self.feet[2]
            step=STEP if self.grounded else .001
            advance=delta/steps
            options=[advance]
            if np.any(advance):
                options.extend([advance*[1,0],advance*[0,1]])
                options.sort(key=lambda d:-np.dot(d,d))
                options.append(np.zeros(2))
            for d in options:
                lo,hi=self.world.intervals(xy+d)
                floor=hi[hi<=z+step+.0001].max(initial=-np.inf)
                if not np.any((hi>z+step+.0001)&(lo<max(floor,z)+height-.001)):
                    self.feet[:2]=xy+d
                    break
                self.blocked=True
            self.speed_z=max(-20.,self.speed_z-18*dt/steps)
            z+=self.speed_z*dt/steps
            self.grounded=z<=floor
            if self.grounded:z=floor;self.speed_z=0.
            self.feet[2]=z
            if z<self.world.bottom or self.in_kill_volume():
                self.reset();self.say('Out of bounds  /  Reset');return

    def in_kill_volume(self):
        for origin,inverse in self.kills:
            x,y,z=(inverse@np.r_[self.feet-origin+[0,0,.5],1])[:3]
            if abs(x)<=1 and abs(y)<=1 and 0<=z<=2:return True
        return False

    def available(self):
        for i,a in enumerate(self.items):
            if i not in self.collected and (a.kind!='Campaign' or self.source_campaign):
                yield i,a

    def pickups(self,take=False):
        self.nearest=None
        best=1.35
        for i,a in self.available():
            p=self.item_points[i]
            dist=np.linalg.norm(self.feet[:2]-p[:2])
            if dist>=best or not -.35<=p[2]-self.feet[2]<=1.65:continue
            ray=p+[0,0,.16]-(self.feet+[0,0,.85])
            length=np.linalg.norm(ray)
            if length>.01 and self.world.ray(self.feet+[0,0,.85],ray/length)<length-.04:continue
            self.nearest=i;best=dist
        if take and self.nearest is not None:
            i=self.nearest
            item=self.items[i]
            label=item.label.rsplit(' ',1)[0] if item.kind=='Campaign' else item.label
            if item.category=='Weapon':self.weapon=label
            else:
                kind=label.split()[0] if item.category=='Pickup' else item.category
                self.inventory[kind]=self.inventory.get(kind,0)+1
            self.collected.add(i);self.nearest=None
            self.say('Picked up   '+label)
