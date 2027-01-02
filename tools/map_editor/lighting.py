import numpy as np
from PIL import Image
from OpenGL import GL as gl
from scene import u

def swizzle_indices(w,h):
    y,x=np.indices((h,w))
    idx=np.zeros_like(x)
    bit=1
    for j in range(12):
        for axis,size in [(x,w),(y,h)]:
            if 1<<j<size:
                idx+=((axis>>j)&1)*bit;bit*=2
    return idx

class Preview:
    def __init__(self):
        self.mode=0
        self.gpu={}
        self.release=[]
    def reset(self,path):
        self.release.extend(self.gpu.values())
        self.gpu={}
        self.images={}
        self.path=path
        self.raw=path.read_bytes()
        self.baked={}
        self.shadow_maps={}
        self.active=False
        self.atlas={}
        self.sun_fit=False
        self.dirty=True
    def image(self,t):
        if t in self.images:return self.images[t]
        self.images[t]=None
        b=self.raw
        if not isinstance(t,int) or t<0 or t+128>len(b) or u(b,t)!=0x40001:return
        fmt,w,h=[u(b,t+i) for i in (52,56,60)]
        bc={12:1,14:2,15:3}.get(fmt)
        if not 4<=w<=2048 or not 4<=h<=2048 or w%4 or h%4:return
        if bc:
            data=b[t+128:t+128+w*h//(2 if bc==1 else 1)]
            try:im=np.asarray(Image.frombytes('RGBA',(w,h),data,'bcn',bc))[:,:,:3]
            except (OSError,ValueError):return
        elif fmt==11:
            if t+128+w*h>len(b):return
            idx=swizzle_indices(w,h)
            if idx.max()>=w*h:return
            im=np.repeat(np.frombuffer(b,'u1',w*h,t+128)[idx,None],3,axis=2)
        else:return
        self.images[t]=np.ascontiguousarray(im)
        return self.images[t]
    def texture(self,t):
        if t in self.gpu:return self.gpu[t]
        im=self.shadow_maps[t[1]] if isinstance(t,tuple) else self.image(t)
        if im is None:return 0
        name=int(gl.glGenTextures(1))
        gl.glBindTexture(gl.GL_TEXTURE_2D,name)
        gl.glTexImage2D(gl.GL_TEXTURE_2D,0,gl.GL_RGB,im.shape[1],im.shape[0],0,gl.GL_RGB,gl.GL_UNSIGNED_BYTE,im)
        if isinstance(t,tuple) or u(self.raw,t+52)==11:
            for param in (gl.GL_TEXTURE_WRAP_S,gl.GL_TEXTURE_WRAP_T):
                gl.glTexParameteri(gl.GL_TEXTURE_2D,param,gl.GL_CLAMP_TO_EDGE)
        gl.glGenerateMipmap(gl.GL_TEXTURE_2D)
        gl.glTexParameteri(gl.GL_TEXTURE_2D,gl.GL_TEXTURE_MIN_FILTER,gl.GL_LINEAR_MIPMAP_LINEAR)
        self.gpu[t]=name
        return name
    def bake(self,v):
        from scipy.spatial import cKDTree
        from sunlight import relight
        sun=self.path.parent.name=='level_00'
        maps,corners=relight(v.parts,self.image,self.atlas,sun)
        samples=[];rgb=[];count=0
        for a in v.parts:
            if not hasattr(a,'material') or a.name.startswith('Copy '):continue
            lm=a.material[0]
            im=maps.get(lm,self.image(lm))
            if im is None:continue
            count+=len(a.points)
            # Removed objects and the old locations of moved meshes are not
            # valid sources of illumination for newly placed geometry.
            if a.hidden or not np.array_equal(a.transform,np.eye(4)):continue
            x,y=np.clip(a.uv[:,2:]*[im.shape[1],im.shape[0]],0,[im.shape[1]-1,im.shape[0]-1]).astype(int).T
            used=np.unique(a.faces) if a.removed else slice(None)
            samples.append(a.points[used])
            rgb.append(im[y[used],x[used]])
        if not count:raise ValueError('No original lightmap samples in this area')
        result={}
        if samples:
            tree=cKDTree(np.concatenate(samples))
            values=np.concatenate(rgb)/255.
            for i,a in enumerate(v.parts):
                if a.hidden or a.kind not in ('Props','Structure'):continue
                if not a.name.startswith('Copy ') and np.array_equal(a.transform,np.eye(4)):continue
                d,j=tree.query(a.vertices(),k=np.arange(1,min(6,len(values))+1))
                weights=1/(.01+d*d)
                rgb=(values[j]*weights[:,:,None]).sum(1)/weights.sum(1)[:,None]
                color=rgb[a.faces]
                if i in corners:
                    visibility,incident=corners[i]
                    color=np.clip(incident+visibility*color*(.2 if sun else 1.),0,1)
                result[i]=(a.transform.copy(),color,a.removed,a.flipped)
        for key in list(self.gpu):
            if isinstance(key,tuple):self.release.append(self.gpu.pop(key))
        self.shadow_maps=maps
        self.sun_fit=sun and bool(maps)
        self.baked=result
        self.dirty=True
        self.active=True
        return count
    def prepare(self,v):
        uv=np.zeros((len(v.xyz),3,4),'f')
        self.lit=np.ones_like(v.xyz)
        batches={}
        for i,sl in v.spans.items():
            a=v.parts[i]
            if hasattr(a,'category') or i in v.wire_objects:continue
            mat=getattr(a,'material',(None,None))
            # A background bake can still describe the mesh before a cut.
            changed=(i in self.baked and self.baked[i][2:]==(a.removed,a.flipped) and
                     np.array_equal(self.baked[i][0],a.transform))
            mat=(a.kind=='Glass',mat[0],getattr(a,'override',None) or mat[1],changed)
            if hasattr(a,'uv'):uv[sl]=a.face_uv()
            if changed and mat[2]:self.lit[sl]*=self.baked[i][1]
            batches.setdefault(mat,[]).append(np.arange(3*sl.start,3*sl.stop,dtype='uint32'))
        self.groups={key:np.concatenate(ix) for key,ix in batches.items()}
        self.uv=[np.ascontiguousarray(uv[:,:,:2]),np.ascontiguousarray(uv[:,:,2:])]
        self.dirty=False
    def draw(self,v):
        if self.release:gl.glDeleteTextures(self.release);self.release.clear()
        if self.dirty:self.prepare(v)
        target=gl.GL_TEXTURE_2D
        for j in range(2):
            gl.glClientActiveTexture(gl.GL_TEXTURE0+j)
            gl.glEnableClientState(gl.GL_TEXTURE_COORD_ARRAY)
            gl.glTexCoordPointer(2,gl.GL_FLOAT,0,self.uv[j])
        for (pane,lm,base,changed),idx in sorted(self.groups.items(),key=lambda pair:pair[0][0]):
            if pane:
                gl.glEnable(gl.GL_BLEND)
                gl.glBlendFunc(gl.GL_SRC_ALPHA,gl.GL_ONE_MINUS_SRC_ALPHA)
                gl.glDepthMask(False)
            tex=self.texture(base) if self.mode else 0
            if self.mode==3 and lm in self.shadow_maps:lm=('contact',lm)
            for j,name in enumerate([tex,self.texture(lm) if self.mode==2 or (self.mode==3 and not changed) else 0]):
                gl.glActiveTexture(gl.GL_TEXTURE0+j)
                if name:
                    gl.glEnable(target);gl.glBindTexture(target,name)
                else:gl.glDisable(target)
            if pane:
                gl.glDisableClientState(gl.GL_COLOR_ARRAY)
                gl.glColor4f(.61,.85,1.,.32 if tex else .21)
            elif self.mode==3 and changed and tex:gl.glColorPointer(3,gl.GL_FLOAT,0,self.lit)
            elif tex:gl.glDisableClientState(gl.GL_COLOR_ARRAY);gl.glColor3f(1,1,1)
            else:gl.glColorPointer(3,gl.GL_FLOAT,0,v.colors)
            gl.glDrawElements(gl.GL_TRIANGLES,len(idx),gl.GL_UNSIGNED_INT,idx)
            gl.glEnableClientState(gl.GL_COLOR_ARRAY)
        gl.glDepthMask(True);gl.glDisable(gl.GL_BLEND)
        for j in (1,0):
            gl.glActiveTexture(gl.GL_TEXTURE0+j);gl.glDisable(target)
            gl.glClientActiveTexture(gl.GL_TEXTURE0+j);gl.glDisableClientState(gl.GL_TEXTURE_COORD_ARRAY)
