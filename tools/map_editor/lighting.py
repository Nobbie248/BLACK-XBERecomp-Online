import numpy as np
from PIL import Image
from OpenGL import GL as gl
from scene import u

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
            y,x=np.indices((h,w))
            idx=np.zeros_like(x)
            bit=1
            for j in range(12):
                for axis,size in [(x,w),(y,h)]:
                    if 1<<j<size:
                        idx+=((axis>>j)&1)*bit;bit*=2
            if idx.max()>=w*h:return
            im=np.repeat(np.frombuffer(b,'u1',w*h,t+128)[idx,None],3,axis=2)
        else:return
        self.images[t]=np.ascontiguousarray(im)
        return self.images[t]
    def texture(self,t):
        if t in self.gpu:return self.gpu[t]
        im=self.image(t)
        if im is None:return 0
        name=int(gl.glGenTextures(1))
        gl.glBindTexture(gl.GL_TEXTURE_2D,name)
        gl.glTexImage2D(gl.GL_TEXTURE_2D,0,gl.GL_RGB,im.shape[1],im.shape[0],0,gl.GL_RGB,gl.GL_UNSIGNED_BYTE,im)
        gl.glGenerateMipmap(gl.GL_TEXTURE_2D)
        gl.glTexParameteri(gl.GL_TEXTURE_2D,gl.GL_TEXTURE_MIN_FILTER,gl.GL_LINEAR_MIPMAP_LINEAR)
        self.gpu[t]=name
        return name
    def bake(self,v):
        from scipy.spatial import cKDTree
        samples=[];rgb=[]
        for a in v.parts:
            if not hasattr(a,'material') or a.name.startswith('Copy '):continue
            im=self.image(a.material[0])
            if im is None:continue
            x,y=((a.uv[:,2:]%1)*[im.shape[1],im.shape[0]]).astype(int).T
            samples.append(a.points)
            rgb.append(im[y%len(im),x%im.shape[1]])
        if not samples:raise ValueError('No original lightmap samples in this area')
        tree=cKDTree(np.concatenate(samples))
        values=np.concatenate(rgb)/255.
        result={}
        for i in v.spans:
            a=v.parts[i]
            if a.kind=='Collision':continue
            d,j=tree.query(a.vertices(),k=min(6,len(values)))
            weights=1/(.01+d*d)
            result[i]=(a.transform.copy(),np.average(values[j],axis=1,weights=weights[:,:,None].repeat(3,axis=2)))
        self.baked=result;self.dirty=True
        return len(values)
    def prepare(self,v):
        uv=np.zeros((len(v.xyz),3,4),'f')
        self.lit=np.ones_like(v.xyz)
        batches={}
        for i,sl in v.spans.items():
            a=v.parts[i]
            if hasattr(a,'category') or i in v.wire_objects:continue
            mat=getattr(a,'material',(None,None))
            mat=(a.kind=='Glass',mat[0],getattr(a,'override',None) or mat[1])
            if hasattr(a,'uv'):uv[sl]=a.uv[a.faces]
            if not hasattr(a,'material'):self.lit[sl]=v.base[sl,None,:]
            if i in self.baked:
                m,rgb=self.baked[i]
                if np.array_equal(m,a.transform):self.lit[sl]*=rgb[a.faces]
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
        for (pane,lm,base),idx in sorted(self.groups.items(),key=lambda pair:pair[0][0]):
            if pane:
                gl.glEnable(gl.GL_BLEND)
                gl.glBlendFunc(gl.GL_SRC_ALPHA,gl.GL_ONE_MINUS_SRC_ALPHA)
                gl.glDepthMask(False)
            tex=self.texture(base) if self.mode else 0
            for j,name in enumerate([tex,self.texture(lm) if self.mode==2 or (self.mode==3 and not self.baked) else 0]):
                gl.glActiveTexture(gl.GL_TEXTURE0+j)
                if name:
                    gl.glEnable(target);gl.glBindTexture(target,name)
                else:gl.glDisable(target)
            if pane:
                gl.glDisableClientState(gl.GL_COLOR_ARRAY)
                gl.glColor4f(.61,.85,1.,.32 if tex else .21)
            elif self.mode==3 and self.baked:gl.glColorPointer(3,gl.GL_FLOAT,0,self.lit)
            elif tex:gl.glDisableClientState(gl.GL_COLOR_ARRAY);gl.glColor3f(1,1,1)
            else:gl.glColorPointer(3,gl.GL_FLOAT,0,v.colors)
            gl.glDrawElements(gl.GL_TRIANGLES,len(idx),gl.GL_UNSIGNED_INT,idx)
            gl.glEnableClientState(gl.GL_COLOR_ARRAY)
        gl.glDepthMask(True);gl.glDisable(gl.GL_BLEND)
        for j in (1,0):
            gl.glActiveTexture(gl.GL_TEXTURE0+j);gl.glDisable(target)
            gl.glClientActiveTexture(gl.GL_TEXTURE0+j);gl.glDisableClientState(gl.GL_TEXTURE_COORD_ARRAY)
