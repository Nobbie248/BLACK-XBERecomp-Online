"""Standalone local desktop editor. No guest code or live process required."""
import sys, os, json, math, time, hashlib
from pathlib import Path
from typing import NamedTuple
sys.path.insert(0,str(Path(os.environ['LOCALAPPDATA'])/'BlackCoopBuild/EditorLib'))
from PySide6.QtCore import Qt,QTimer,Signal,QPoint
from PySide6.QtWidgets import (QApplication,QDialog,QMainWindow,QWidget,QLabel,QVBoxLayout,QHBoxLayout,
    QComboBox,QPushButton,QListWidget,QFileDialog,QMessageBox,QDoubleSpinBox,QCheckBox,
    QLineEdit,QAbstractItemView,QListWidgetItem)
from PySide6.QtGui import QSurfaceFormat,QCursor,QKeySequence,QShortcut,QPainter,QColor,QPen
from PySide6.QtOpenGLWidgets import QOpenGLWidget
from OpenGL import GL as gl
from scene import *
from project_save import save_project
import gameplay as gp
from PySide6.QtWidgets import QDockWidget,QTreeWidget,QTreeWidgetItem

K=Qt.Key
L,M,R=Qt.LeftButton,Qt.MiddleButton,Qt.RightButton
def norm(v):return v/max(np.linalg.norm(v),1e-9)
def rotation(axis,angle):
    x,y,z=norm(axis)
    cross=np.array([[0,-z,y],[z,0,-x],[-y,x,0]])
    return np.eye(3)+math.sin(angle)*cross+(1-math.cos(angle))*(cross@cross)
def button(label,fn):
    b=QPushButton(label)
    b.clicked.connect(lambda checked=False:fn())
    return b

class Overlay(QWidget):
    def __init__(self,view):
        super().__init__(view)
        self.setAttribute(Qt.WA_TransparentForMouseEvents)
        self.setAttribute(Qt.WA_NoSystemBackground)
        self.setStyleSheet("background:transparent")
    def paintEvent(self,event):
        self.parent().draw_overlay(self)

COLORS={'Collision':(.45,.88,.59),'Props':(.38,.78,.96),'Glass':(.69,.54,.98),
        'Structure':(.65,.74,.83),'Blocker':(1.,.69,.23),'Kill volume':(1.,.3,.32)}

class PartState(NamedTuple):
    pose:np.ndarray
    hidden:int
    removed:frozenset
    collision_removed:frozenset
    offset:object
    flipped:frozenset
    uv_edits:tuple

class View(QOpenGLWidget):
    changed=Signal()
    pasted_collision=Signal()
    def __init__(self):
        super().__init__()
        self.setFocusPolicy(Qt.StrongFocus)
        self.setMouseTracking(True)
        self.overlay=Overlay(self)
        self.parts=[];self.selected=set();self.layers={'Structure','Props','Glass','Campaign'};self.category=''
        self.undo=[];self.redo=[];self.keys=set();self.fly=False;self.drag=None
        from lighting import Preview
        self.preview=Preview()
        self.edit_mesh=None
        self.face_ids=set()
        self.collision_filter=None
        self.collision_clip=[]
        self.vertex_mode=False
        self.corners=[]
        self.fill_hint=''
        self.removed_view=False
        self.bake_revision=0
        self.bake_job=None
        self.bake_timer=QTimer(self)
        self.bake_timer.setSingleShot(True)
        self.bake_timer.timeout.connect(self.refresh_bake)
        self.mode='';self.axis=None;self.speed=6.;self.dist=6.;self.wire=False;self.wire_objects=set()
        self.pos=np.array([4.23,52.60,1.15]);self.yaw=.96;self.pitch=-.18
        self.timer=QTimer(self);self.timer.timeout.connect(self.advance)
        self.gizmo=[]
    def basis(self):
        c,s=math.cos(self.yaw),math.sin(self.yaw)
        f=np.array([s*math.cos(self.pitch),c*math.cos(self.pitch),math.sin(self.pitch)])
        r=np.array([c,-s,0])
        return f,r,np.cross(r,f)
    def set_parts(self,parts):
        self.invalidate_job()
        self.wire_objects.clear()
        self.edit_mesh=None;self.face_ids.clear()
        self.vertex_mode=False
        self.parts=parts;self.selected.clear();self.undo.clear();self.redo.clear()
        self.mode='';self.axis=None;self.flyoff();self.build()
    def visible_items(self):
        mode=self.collision_filter
        for i,a in enumerate(self.parts):
            if a.hidden:continue
            if self.collision_edit:
                kind=a.collision_type()
                if not kind or (a.kind=='Versus' and 'Versus' not in self.layers):continue
                if mode=='All':
                    if a.kind=='Structure':continue
                elif isinstance(mode,int):
                    if kind!='Collision':continue
                elif mode!=kind:continue
            elif a.kind not in self.layers or (a.kind=='Campaign' and self.category and a.category!=self.category):continue
            if self.collision_edit or a.kind=='Collision' or getattr(a,'category','')=='Blocker':
                indices=a.collider_ids(self.removed_view,mode if isinstance(mode,int) else None)
                if not len(indices):continue
                self.collider_rows[i]=indices
                self.draw_faces[i]=a.original_faces[indices]
            else:self.draw_faces[i]=a.faces
            yield i,a

    @property
    def collision_edit(self):return self.collision_filter is not None

    def build(self):
        self.corners.clear();self.fill_hint=''
        self.draw_faces={};self.collider_rows={}
        items=list(self.visible_items())
        self.preview.dirty=True
        self.spans={}
        self.markers=set() if self.collision_edit else {i for i,a in items if hasattr(a,'category')}
        count=sum(map(len,self.draw_faces.values()))
        self.xyz=np.empty((count,3,3),'f')
        self.ids=np.empty(count,'i')
        self.base=np.empty((count,3),'f')
        j=0
        for i,a in items:
            sl=slice(j,j+len(self.draw_faces[i]));j=sl.stop
            self.spans[i]=sl
            self.ids[sl]=i
            self.xyz[sl]=a.vertices(self.collision_edit)[self.draw_faces[i]]
            if self.collision_edit:
                self.base[sl]=(1.,.38,.28) if self.removed_view else COLORS[a.collision_type()]
            else:self.base[sl]=gp.color(a) if hasattr(a,'category') else {'Structure':(.62,.67,.74),'Glass':(.55,.83,.97),'Props':(.45,.75,.81),'Collision':(.52,.87,.56)}[a.kind]
        self.shade()
        self.update()
    def shade(self):
        n=np.cross(self.xyz[:,1]-self.xyz[:,0],self.xyz[:,2]-self.xyz[:,0])
        n/=np.maximum(np.linalg.norm(n,axis=1,keepdims=True),1e-7)
        light=.42+.49*np.abs(n@np.array([.37,-.46,.81],dtype='f'))+.08*np.abs(n[:,2])
        colors=self.base.copy()
        for i in self.selected:
            if i in self.spans and i!=self.edit_mesh:colors[self.spans[i]]=[1,.56,.14]
        self.colors=np.repeat(colors*light[:,None],3,axis=0).astype('f')
    def select(self,ids):
        self.selected=set(ids)
        if self.edit_mesh is not None and self.selected!={self.edit_mesh}:
            self.edit_mesh=None;self.face_ids.clear()
        self.shade();self.changed.emit();self.update()

    def can_cut(self,i):
        a=self.parts[i]
        if self.collision_edit or a.kind=='Collision' or getattr(a,'category','')=='Blocker':
            return a.collision_type() not in (None,'Kill volume')
        return a.editable()

    def toggle_vertices(self):
        if not self.collision_edit or self.removed_view or self.mode or self.fly:return
        self.vertex_mode=not self.vertex_mode
        self.edit_mesh=None;self.face_ids.clear();self.gizmo=[]
        self.corners.clear();self.fill_hint=''
        self.select(self.selected);self.setFocus()

    def pick_vertex(self,p):
        f,r,u=self.basis()
        points=self.xyz.reshape(-1,3)
        delta=points-self.pos
        z=delta@f
        scale=self.height()/(2*math.tan(math.radians(33))*np.maximum(z,.025))
        dx=(delta@r)*scale+self.width()/2-p.x()
        dy=-(delta@u)*scale+self.height()/2-p.y()
        dist=dx*dx+dy*dy
        hits=np.flatnonzero((z>.025)&(z<4000)&(dist<=100))
        seen=set()
        for k in hits[np.lexsort((z[hits],dist[hits]))]:
            point=tuple(points[k])
            if point in seen:continue
            seen.add(point)
            if not self.wire:
                # Check the actual corner, not the mouse ray beside its edge.
                ray=norm(delta[k])
                t,valid=self.ray_hits(ray)
                if np.any(valid & (t<np.linalg.norm(delta[k])-.002)):continue
            return point

    def fill_face(self):
        if not self.vertex_mode or self.mode or self.fly:return
        from collision_fill import make_face
        mode=self.collision_filter
        tag=mode if isinstance(mode,int) else 0
        try:
            obj=make_face(self.corners,self.pos,tag,self.xyz)
        except ValueError as e:
            self.fill_hint=str(e);self.update();self.setFocus();return
        self.place_colliders([obj],duplicate=True)
        count=len(obj.faces)
        self.fill_hint=f"Added {count} collision triangle{'s' if count!=1 else ''}   /   Esc to finish"
        self.update()

    def toggle_triangles(self):
        if self.mode or self.fly or len(self.selected)!=1:return
        i=next(iter(self.selected))
        if i not in self.spans or not self.can_cut(i):return
        self.edit_mesh=i if self.edit_mesh is None else None
        self.face_ids.clear()
        self.gizmo=[]
        self.select([i]);self.setFocus()

    def edit_surface(self,action):
        if self.edit_mesh is None or self.edit_mesh in self.collider_rows or self.mode or self.fly:return
        a=self.parts[self.edit_mesh]
        if not self.face_ids or not a.editable():return
        rows=a.active_rows()[sorted(self.face_ids)]
        old=self.state()
        if action=='flip':
            a.flipped=a.flipped.symmetric_difference(rows.tolist())
            a.refresh_faces()
        elif action in ('u','v') and hasattr(a,'uv'):
            a.mirror(rows,int(action=='v'))
        else:return
        self.build();self.record(old);self.setFocus()

    def cut_triangles(self,reset=False):
        if self.edit_mesh is None or self.mode or self.fly:return
        i=self.edit_mesh
        part=self.parts[i]
        if i in self.collider_rows:
            if not reset and not self.face_ids:return
            old=self.state()
            if reset:part.set_collision_removed([])
            else:
                ids=self.collider_rows[i][sorted(self.face_ids)].tolist()
                part.set_collision_removed(part.collision_removed.symmetric_difference(ids))
            self.face_ids.clear()
            self.build();self.record(old)
            if i not in self.spans:self.select([])
            self.setFocus()
            return
        if reset:
            removed=frozenset()
        else:
            if not self.face_ids or len(self.face_ids)>=len(part.faces):return
            # Picking uses the compact draw buffer. Persist original IDs
            # so consecutive cuts still refer to the same source triangles.
            active=part.active_rows()
            removed=part.removed.union(active[sorted(self.face_ids)].tolist())
        if removed==part.removed:return
        old=self.state()
        part.set_removed(removed)
        self.face_ids.clear()
        self.build();self.record(old);self.setFocus()

    def paintGL(self):
        gl.glClearColor(.099,.12,.15,1);gl.glClear(gl.GL_COLOR_BUFFER_BIT|gl.GL_DEPTH_BUFFER_BIT)
        if not self.parts or not len(self.xyz):self.overlay.update();return
        gl.glEnable(gl.GL_DEPTH_TEST);gl.glDisable(gl.GL_CULL_FACE)
        gl.glMatrixMode(gl.GL_PROJECTION);gl.glLoadIdentity()
        h=.025*math.tan(math.radians(33));w=h*self.width()/max(1,self.height())
        gl.glFrustum(-w,w,-h,h,.025,4000.)
        gl.glMatrixMode(gl.GL_MODELVIEW)
        f,r,u=self.basis()
        v=np.eye(4);v[:3,:3]=[r,u,-f];v[:3,3]=-v[:3,:3]@self.pos
        gl.glLoadMatrixf(np.ascontiguousarray(v.T,'f'))
        gl.glEnableClientState(gl.GL_VERTEX_ARRAY);gl.glEnableClientState(gl.GL_COLOR_ARRAY)
        gl.glVertexPointer(3,gl.GL_FLOAT,0,self.xyz)
        gl.glColorPointer(3,gl.GL_FLOAT,0,self.colors)
        if self.wire or not len(self.xyz):pass
        elif self.collision_edit or not self.preview.mode and 'Glass' not in self.layers and not self.markers and not self.wire_objects:
            gl.glDrawArrays(gl.GL_TRIANGLES,0,len(self.xyz)*3)
        else:self.preview.draw(self)
        gl.glDisableClientState(gl.GL_COLOR_ARRAY)
        gl.glPolygonMode(gl.GL_FRONT_AND_BACK,gl.GL_LINE)
        gl.glEnable(gl.GL_POLYGON_OFFSET_LINE);gl.glPolygonOffset(-1,-1)
        if self.wire:
            gl.glEnable(gl.GL_BLEND)
            gl.glBlendFunc(gl.GL_SRC_ALPHA,gl.GL_ONE_MINUS_SRC_ALPHA)
            gl.glDepthMask(False)
            gl.glEnable(gl.GL_FOG)
            gl.glFogi(gl.GL_FOG_MODE,gl.GL_EXP)
            gl.glFogf(gl.GL_FOG_DENSITY,.075)
            gl.glFogfv(gl.GL_FOG_COLOR,[.099,.12,.15,1.])
            gl.glColor4f(.52,.75,.88,.28)
            gl.glDrawArrays(gl.GL_TRIANGLES,0,len(self.xyz)*3)
            gl.glDisable(gl.GL_FOG);gl.glDepthMask(True);gl.glDisable(gl.GL_BLEND)
        else:
            gl.glColor3f(.42,.78,.91)
            for i in self.wire_objects.intersection(self.spans):
                sl=self.spans[i]
                gl.glDrawArrays(gl.GL_TRIANGLES,sl.start*3,(sl.stop-sl.start)*3)
        for i in self.markers:
            a=self.parts[i]
            if np.linalg.norm(a.center()-self.pos)<.9:continue
            sl=self.spans[i]
            gl.glColor3f(*gp.color(a))
            gl.glDrawArrays(gl.GL_TRIANGLES,sl.start*3,(sl.stop-sl.start)*3)
            if hasattr(a,'bounds') and (i in self.selected or self.category=='Trigger'):
                corners=np.array([[a.bounds[(j>>k)&1,k] for k in range(3)] for j in range(8)])
                corners=corners@a.transform[:3,:3].T+a.center()
                gl.glBegin(gl.GL_LINES)
                for j in range(8):
                    for bit in (1,2,4):
                        if not j&bit:
                            gl.glVertex3fv(corners[j]);gl.glVertex3fv(corners[j|bit])
                gl.glEnd()
        if self.collision_edit and not self.wire:
            gl.glColor3f(.13,.23,.27)
            gl.glDrawArrays(gl.GL_TRIANGLES,0,len(self.xyz)*3)
        gl.glColor3f(1,.72,.25)
        for i in self.selected:
            if i in self.spans:
                sl=self.spans[i];gl.glDrawArrays(gl.GL_TRIANGLES,sl.start*3,(sl.stop-sl.start)*3)
        gl.glDisable(gl.GL_POLYGON_OFFSET_LINE);gl.glPolygonMode(gl.GL_FRONT_AND_BACK,gl.GL_FILL)
        if self.edit_mesh in self.spans and self.face_ids:
            sl=self.spans[self.edit_mesh]
            faces=np.asarray(sorted(self.face_ids),dtype='uint32')+sl.start
            gl.glEnable(gl.GL_POLYGON_OFFSET_FILL);gl.glPolygonOffset(-2,-2)
            gl.glEnable(gl.GL_BLEND);gl.glBlendFunc(gl.GL_SRC_ALPHA,gl.GL_ONE_MINUS_SRC_ALPHA)
            batches=[(faces,(1.,.32,.03,.76))]
            if self.edit_mesh not in self.collider_rows:
                # The editor draws both sides. Tint the selection lightly so the
                # winding remains clear and the underlying texture stays visible.
                a,b,c=self.xyz[faces].transpose(1,0,2)
                front=np.sum(np.cross(b-a,c-a)*(self.pos-a),axis=1)>=0
                batches=[(faces[front],(.1,.87,1.,.37)),(faces[~front],(1.,.12,.4,.4))]
            for group,color in batches:
                if not len(group):continue
                indices=(group[:,None]*3+np.arange(3,dtype='uint32')).ravel()
                gl.glColor4f(*color)
                gl.glDrawElements(gl.GL_TRIANGLES,len(indices),gl.GL_UNSIGNED_INT,indices)
            gl.glDisable(gl.GL_BLEND);gl.glDisable(gl.GL_POLYGON_OFFSET_FILL)
        if self.vertex_mode and not self.fly:
            gl.glPointSize(5*self.devicePixelRatioF())
            gl.glColor3f(.88,.95,1.)
            gl.glDepthRange(0,.99999)
            gl.glDrawArrays(gl.GL_POINTS,0,len(self.xyz)*3)
            gl.glDepthRange(0,1);gl.glPointSize(1)
        gl.glDisableClientState(gl.GL_VERTEX_ARRAY);gl.glDisable(gl.GL_DEPTH_TEST)
        self.overlay.update()
    def resizeEvent(self,e):
        self.overlay.setGeometry(self.rect())
        super().resizeEvent(e)
    def draw_overlay(self,widget):
        f,r,u=self.basis()
        p=QPainter(widget);p.setRenderHint(QPainter.Antialiasing)
        p.setPen(QColor('#e9f0f7'))
        text='Fly   •   WASD   Q/E   Shift fast   Enter finish' if self.fly else 'Perspective   /   '+str(len(self.selected))+' selected'
        if self.collision_edit and not self.fly:
            text=('Removed collision   /   X to restore' if self.removed_view else 'Collision   /   Select a shape   /   Edit triangles to cut faces')
        if self.mode:text={'G':'Move','R':'Rotate','S':'Scale'}[self.mode]+'   /   '+('XYZ'[self.axis] if self.axis is not None else 'Free')+'    Enter apply    Esc cancel'
        if self.edit_mesh is not None and not self.fly:
            count=len(self.face_ids)
            text=f'Triangles   /   {count} selected     Shift + click   Multi-select     X   Remove     Esc   Done'
            if self.edit_mesh in self.collider_rows:
                action='Restore' if self.removed_view else 'Remove'
                text=f'Collision triangles   /   {count} selected     Shift + click   Multi-select     X   {action}     Esc   Done'
            elif count:
                text=f'{count} selected     N   Flip faces     U / V   Mirror texture     Cyan   Front     Pink   Back     Esc   Done'
            else:text='Triangles    /    Click faces     Shift + click   Multi-select     A   Select all     X   Remove     Esc   Done'
        if self.vertex_mode and not self.fly:
            text=self.fill_hint or f'Vertices   /   {len(self.corners)} picked     Click corners in order     F   Fill     Backspace   Undo pick     Esc   Done'
            screen=[]
            for point in self.corners:
                c=point-self.pos
                depth=c@f
                if depth<=.025:screen.append(None);continue
                sc=self.height()/(2*math.tan(math.radians(33))*depth)
                screen.append(QPoint(round(self.width()/2+sc*(c@r)),round(self.height()/2-sc*(c@u))))
            p.setPen(QPen(QColor('#ffb342'),2))
            for a,b in zip(screen,screen[1:]):
                if a is not None and b is not None:p.drawLine(a,b)
            if len(screen)>=3 and screen[0] is not None and screen[-1] is not None:
                p.setPen(QPen(QColor('#ffb342'),2,Qt.DashLine))
                p.drawLine(screen[0],screen[-1])
            for j,pt in enumerate(screen):
                if pt is None:continue
                p.setPen(QPen(QColor('#161b24'),1));p.setBrush(QColor('#ffb342'))
                p.drawEllipse(pt,9,9);p.drawText(pt+QPoint(-p.fontMetrics().horizontalAdvance(str(j+1))//2,4),str(j+1))
            p.setPen(QColor('#e9f0f7'))
        p.fillRect(12,12,p.fontMetrics().horizontalAdvance(text)+24,28,QColor(22,26,34,223));p.drawText(24,31,text)
        if self.preview.mode==3 and self.bake_timer.isActive():
            p.fillRect(12,44,182,28,QColor(22,26,34,223))
            p.drawText(24,63,'Updating shadows...')
        self.gizmo=[]
        if self.selected and not self.fly and self.edit_mesh is None and not self.vertex_mode:
            c=self.pivot()-self.pos; depth=f@c
            if depth>.03:
                sc=self.height()/(2*math.tan(math.radians(33))*depth)
                origin=QPoint(int(self.width()/2+sc*(c@r)),int(self.height()/2-sc*(c@u)))
                for i,color in enumerate(['#ff656e','#81d568','#56a6ff']):
                    end=origin+QPoint(round(78*r[i]),round(-78*u[i]))
                    self.gizmo.append(end)
                    p.setPen(QPen(QColor(color),3));p.drawLine(origin,end)
                    p.setBrush(QColor(color));p.drawEllipse(end,10,10)
                    p.setPen(QColor('#111522'));p.drawText(end+QPoint(-4,4),'XYZ'[i])
        for first,last in self.routes:
            a,b=self.parts[first],self.parts[last]
            if a.hidden or b.hidden:continue
            line=[]
            for obj in (a,b):
                c=obj.center()+[0,0,.25]-self.pos
                if c@f<.2:break
                sc=self.height()/(2*math.tan(math.radians(33))*(c@f))
                line.append(QPoint(int(self.width()/2+sc*(c@r)),int(self.height()/2-sc*(c@u))))
            if len(line)==2:
                p.setPen(QPen(QColor('#ffca65'),2,Qt.DashLine))
                p.drawLine(*line)
                p.setBrush(QColor('#ffca65'));p.drawEllipse(line[1],4,4)
        if not self.collision_edit and self.preview.mode==3 and self.preview.sun_fit:
            from sunlight import SUN
            depth=SUN@f
            if depth>.01:
                scale=self.height()/(2*math.tan(math.radians(33))*depth)
                sx=int(self.width()/2+scale*(SUN@r))
                sy=int(self.height()/2-scale*(SUN@u))
                if 0<sx<self.width() and 0<sy<self.height():
                    p.setPen(QPen(QColor('#ffcf75'),2))
                    p.setBrush(QColor(255,198,85,72))
                    p.drawEllipse(QPoint(sx,sy),12,12)
                    p.drawText(sx+18,sy+5,'Estimated sun')
        occupied=[]
        self.labels=[]
        for i in sorted(self.markers,key=lambda i:(i not in self.selected,np.linalg.norm(self.parts[i].center()-self.pos))):
            a=self.parts[i]
            if not hasattr(a,'category'):continue
            c=a.center()-self.pos
            z=c@f
            if z<=.05 or (z>45 and i not in self.selected):continue
            sc=self.height()/(2*math.tan(math.radians(33))*z)
            x=int(self.width()/2+sc*(c@r));y=int(self.height()/2-sc*(c@u)-.55*sc)
            if not (0<x<self.width() and 0<y<self.height()):continue
            if any(abs(x-X)<120 and abs(y-Y)<23 for X,Y in occupied):continue
            occupied.append((x,y))
            label=a.label.rsplit(' ',1)[0] if a.kind=='Campaign' else a.label
            size=p.fontMetrics().horizontalAdvance(label)+12
            self.labels.append((x,y,size,i))
            p.fillRect(x-size//2,y-18,size,21,QColor(12,18,23,218))
            p.setPen(QColor.fromRgbF(*gp.color(a)));p.drawText(x-size//2+6,y-3,label)
        p.end()
    def pivot(self):
        return np.mean([self.parts[i].origin+self.parts[i].pose(self.collision_edit)[:3,3] for i in self.selected],axis=0)
    def frame(self):
        if not self.selected:return
        pivot=self.pivot()
        self.dist=max(1.,max(np.linalg.norm(self.parts[i].vertices(self.collision_edit)-pivot,axis=1).max() for i in self.selected)*2.6)
        self.pos=self.pivot()-self.basis()[0]*self.dist;self.update()
    def ray_hits(self,ray):
        a,b,c=self.xyz.transpose(1,0,2)
        # Two-sided ray intersection. Test the triangles, not their pivots.
        e=b-a;g=c-a;h=np.cross(ray,g)
        dot=lambda x,y:np.einsum('ij,ij->i',x,y)
        det=dot(e,h);offset=self.pos-a;q=np.cross(offset,e)
        with np.errstate(divide='ignore',invalid='ignore'):
            x=dot(offset,h)/det;y=(q@ray)/det;t=dot(g,q)/det
            valid=(np.abs(det)>1e-8)&(x>=0)&(y>=0)&(x+y<=1)&(t>.025)
        return t,valid

    def pick(self,p,geometry=False,triangle=False):
        if not geometry and not triangle:
            for x,y,size,i in getattr(self,'labels',[]):
                if i in self.markers and abs(p.x()-x)<size/2 and y-18<=p.y()<=y+3:return i
        f,r,u=self.basis()
        ray=norm(f+((2*p.x()-self.width())*r+(self.height()-2*p.y())*u)*math.tan(math.radians(33))/self.height())
        t,valid=self.ray_hits(ray)
        for i in self.markers:
            if triangle or geometry or np.linalg.norm(self.parts[i].center()-self.pos)<.9:valid[self.spans[i]]=False
        if self.wire and not geometry and not triangle:
            # Only an edge should stop the ray in global wireframe.
            hits=np.flatnonzero(valid)
            if len(hits):
                q=self.xyz[hits]-self.pos
                depth=q@f
                scale=self.height()/(2*math.tan(math.radians(33))*np.maximum(depth,.025))
                screen=np.stack([(q@r)*scale+self.width()/2-p.x(),
                                 -(q@u)*scale+self.height()/2-p.y()],axis=2)
                edges=np.roll(screen,-1,axis=1)-screen
                frac=np.clip(-(edges*screen).sum(2)/np.maximum((edges*edges).sum(2),1e-9),0,1)
                valid[hits]=np.min(np.linalg.norm(screen+frac[:,:,None]*edges,axis=2),axis=1)<=4
        else:
            for i in (() if self.collision_edit else self.wire_objects.intersection(self.spans)):
                if not triangle or i!=self.edit_mesh:valid[self.spans[i]]=False
        if not valid.any():return None
        j=np.where(valid,t,np.inf).argmin()
        if triangle:
            # Respect nearer visible geometry, even if it is another
            # placement of the same asset. Never select through a wall.
            if self.edit_mesh is None or self.ids[j]!=self.edit_mesh:return None
            return int(j-self.spans[self.edit_mesh].start)
        self.dist=float(t[j])
        return int(self.ids[j])
    def insert(self,objects,delta=None,*,collision=False,replace=()):
        if self.fly or self.mode or self.edit_mesh is not None or not objects:return
        if self.collision_edit!=collision:return
        import copy,uuid
        old=self.state(replace)
        self.selected=set()
        for obj in objects:
            if obj.kind in ("Campaign","Versus") and obj.kind not in self.layers:continue
            a=copy.copy(obj)
            a.name='Copy '+uuid.uuid4().hex[:12]
            a.transform=obj.transform.copy()
            if a.collision_offset is not None:a.collision_offset=a.collision_offset.copy()
            if delta is not None:a.transform[:3,3]+=delta
            self.selected.add(len(self.parts))
            if hasattr(a,'material') and a.unit!=self.preview.path:
                from scene import textures
                original=textures(a.unit.read_bytes())
                dest=textures(self.preview.raw)
                names={v:k for k,v in original.items()}
                a.material=tuple(dest.get(names.get(t)) for t in a.material)
                a.override=dest.get(names.get(getattr(a,"override",None)))
                a.unit=self.preview.path
            self.parts.append(a)
        if not self.selected:return
        for i in replace:self.parts[i].hidden=2
        old.update({i:state._replace(hidden=2) for i,state in self.state().items()})
        self.build();self.select(self.selected);self.setFocus()
        self.record(old)
    def selected_colliders(self):
        items=[]
        for i in sorted(self.selected):
            if i not in self.collider_rows:continue
            rows=self.collider_rows[i]
            if self.edit_mesh is not None:rows=rows[sorted(self.face_ids)]
            if len(rows):items.append(self.parts[i].copy_collider(rows))
        return items

    def can_paste_collision(self,items):
        return bool(items) and all(a.kind!='Versus' or 'Versus' in self.layers for a in items)

    def place_colliders(self,items,duplicate=False):
        if self.mode or self.fly or not self.can_paste_collision(items):return
        delta=None
        if not duplicate:
            target=self.pos+self.basis()[0]*min(6,max(1,self.dist))
            delta=target-np.mean([a.center() for a in items],axis=0)
        # All copies are live. Reveal them even if the original was copied
        # from the removed-only view or a different collision filter.
        self.edit_mesh=None;self.face_ids.clear()
        self.removed_view=False
        mode=self.collision_filter
        if mode!='All':
            for a in items:
                matches=(hasattr(a,'collision_tags') and np.all(a.collision_tags==mode)
                         if isinstance(mode,int) else a.collision_type()==mode)
                if not matches:
                    self.collision_filter='All'
                    break
        self.pasted_collision.emit()
        self.insert(items,delta,collision=True)

    def copy_selected(self):
        if self.collision_edit:
            self.collision_clip=self.selected_colliders()
            self.changed.emit();self.setFocus()
            return
        import copy
        if self.selected:
            self.clip=[copy.copy(self.parts[i]) for i in sorted(self.selected)]
            for a in self.clip:a.transform=a.transform.copy()
    def paste(self):
        if self.collision_edit:return self.place_colliders(self.collision_clip)
        items=getattr(self,'clip',[])
        if items and all(a.kind in self.layers for a in items):
            self.insert(items,self.pos+self.basis()[0]*min(6,max(1,self.dist))-
                        np.mean([a.center() for a in items],axis=0))
    def duplicate(self):
        if self.collision_edit:return self.place_colliders(self.selected_colliders(),True)
        self.insert([self.parts[i] for i in sorted(self.selected)])
    def delete_selected(self):
        if self.edit_mesh is not None:
            self.cut_triangles()
            return
        if self.mode or self.fly or not self.selected:return
        old=self.state()
        for i in self.selected:
            a=self.parts[i]
            if self.collision_edit:
                a.set_collision_removed(a.collision_removed.symmetric_difference(self.collider_rows[i].tolist()))
            else:a.hidden=2
        self.record(old);self.build();self.select([])
    def state(self,ids=None):
        return {i:PartState(a.transform.copy(),a.hidden,a.removed,a.collision_removed,a.collision_offset,
                            a.flipped,a.uv_edits)
                for i in (self.selected if ids is None else ids) for a in [self.parts[i]]}
    def restore(self,states):
        self.face_ids.clear()
        changed=self.changed_meshes(states)
        for i,state in states.items():
            a=self.parts[i]
            a.transform=state.pose.copy();a.hidden=state.hidden
            a.collision_removed=state.collision_removed;a.collision_offset=state.offset
            a.removed=state.removed;a.flipped=state.flipped;a.uv_edits=state.uv_edits
            a.refresh_faces()
        self.build();self.select(i for i in states if i in self.spans)
        self.refresh_contacts(changed)
    def invalidate_job(self):
        self.bake_revision+=1
        self.bake_timer.stop()
        if self.bake_job is not None:
            self.bake_job[2].cancel()
            self.bake_job=None
    def refresh_contacts(self,ids):
        if self.preview.active and any(self.parts[i].kind in ('Props','Structure') for i in ids):
            self.bake_revision+=1
            self.bake_timer.start(300)
            self.overlay.update()
    def refresh_bake(self):
        # Only a snapshot enters the worker. GL uploads and disposal stay
        # on the GUI thread. Discard results after undo, edits or area loads.
        import copy
        from types import SimpleNamespace
        from concurrent.futures import ThreadPoolExecutor
        if self.bake_job is not None:
            revision,preview,job=self.bake_job
            if not job.done():
                self.bake_timer.start(100)
                return
            self.bake_job=None
            if revision==self.bake_revision:
                try:job.result()
                except Exception as ex:
                    QMessageBox.warning(self,'Cannot refresh lighting',str(ex))
                    return
                preview.mode=self.preview.mode
                preview.gpu={k:t for k,t in self.preview.gpu.items() if not isinstance(k,tuple)}
                preview.release=self.preview.release+[t for k,t in self.preview.gpu.items() if isinstance(k,tuple)]
                self.preview=preview
                self.update()
                return
        if not self.preview.active:return
        if self.mode:
            self.bake_timer.start(150)
            return
        preview=copy.copy(self.preview)
        preview.gpu={};preview.release=[]
        preview.images=self.preview.images.copy()
        preview.atlas=self.preview.atlas.copy()
        parts=[]
        for a in self.parts:
            obj=copy.copy(a)
            obj.transform=a.transform.copy()
            parts.append(obj)
        if not hasattr(self,'bake_pool'):self.bake_pool=ThreadPoolExecutor(max_workers=1)
        job=self.bake_pool.submit(preview.bake,SimpleNamespace(parts=parts))
        self.bake_job=(self.bake_revision,preview,job)
        self.bake_timer.start(100)
    def changed_meshes(self,states):
        return [i for i,s in states.items() for a in [self.parts[i]]
                if a.hidden!=s.hidden or a.removed!=s.removed or a.flipped!=s.flipped
                or not np.array_equal(a.transform,s.pose)]
    def record(self,old):
        self.refresh_contacts(self.changed_meshes(old))
        self.undo.append((old,self.state(old)));self.redo.clear();self.changed.emit()
    def history(self,redo=False):
        if self.mode:return
        src,dst=(self.redo,self.undo) if redo else (self.undo,self.redo)
        if not src:return
        if self.edit_mesh is not None:
            before,after=src[-1]
            i=self.edit_mesh
            if set(before)!={i}:return
            def edits(s):return s.removed,s.collision_removed,s.flipped,s.uv_edits
            if edits(before[i])==edits(after[i]):return
        pair=src.pop();dst.append(pair);self.restore(pair[int(redo)])
    def begin(self,mode,p,axis=None):
        if self.edit_mesh is not None or not self.selected:return
        self.mode=mode;self.axis=axis;self.anchor=p;self.old=self.state();self.center=self.pivot()
        self.update()
    def finish(self,cancel=False):
        if not self.mode:return
        self.mode='';self.drag=None
        if cancel:self.restore(self.old)
        else:self.record(self.old)
        self.update()
    def move(self,p,mods):
        dx,dy=p.x()-self.anchor.x(),self.anchor.y()-p.y()
        if mods&Qt.ShiftModifier:dx*=.1;dy*=.1
        f,r,u=self.basis();delta=np.zeros(3);rot=np.eye(3)
        axis=np.eye(3)[self.axis] if self.axis is not None else None
        if self.mode=='G':
            scale=max(.2,f@(self.center-self.pos))*2*math.tan(math.radians(33))/self.height()
            delta=(dx*r+dy*u)*scale
            if axis is not None:
                length=(r@axis)**2+(u@axis)**2
                delta=axis*((delta@axis)/length if length>.025 else dy*scale)
            if mods&Qt.ControlModifier:delta=np.round(delta,1)
        elif self.mode=='R':
            angle=(dx+dy)*.012
            if mods&Qt.ControlModifier:angle=round(angle/(math.pi/12))*math.pi/12
            rot=rotation(axis if axis is not None else f,angle)
        else:
            factor=math.exp(np.clip((dx+dy)*.005,-4,4))
            rot=np.eye(3)*factor if axis is None else np.eye(3)+(factor-1)*np.outer(axis,axis)
        for i,state in self.old.items():
            m,offset=state.pose,state.offset
            a=self.parts[i]
            if self.collision_edit and offset is not None:m=m@offset
            pose=m.copy();pose[:3,:3]=rot@m[:3,:3]
            pose[:3,3]=self.center+rot@(a.origin+m[:3,3]-self.center)+delta-a.origin
            a.set_pose(pose,self.collision_edit)
            self.xyz[self.spans[i]]=a.vertices(self.collision_edit)[self.draw_faces[i]]
        if self.preview.baked:self.preview.dirty=True
        self.shade();self.update()
    def flyoff(self):
        self.fly=False;self.keys.clear();self.timer.stop();self.unsetCursor();self.update()
    def advance(self):
        now=time.monotonic();dt=min(now-self.last,.08);self.last=now
        f,r,u=self.basis()
        vel=np.zeros(3)
        for ch,d in zip('WASDQE',[f,-r,-f,r,np.array([0,0,-1]),np.array([0,0,1])]):
            if ord(ch) in self.keys:vel+=d
        self.pos+=vel*self.speed*dt*(4 if K.Key_Shift in self.keys else 1)
        self.update()
    def mousePressEvent(self,e):
        self.setFocus()
        p=e.position().toPoint()
        if self.fly:
            if e.button()==R:self.pos,self.yaw,self.pitch=self.startcam
            self.flyoff();return
        if self.mode:self.finish(e.button()==R);return
        if e.button()==M:self.drag='pan' if e.modifiers()&Qt.ShiftModifier else 'orbit';self.prev=p;return
        if self.vertex_mode and e.button() in (L,R):
            self.fill_hint=''
            if e.button()==R:self.corners.clear()
            else:
                point=self.pick_vertex(p)
                if point is None:self.fill_hint='No vertex here. Click a white dot or press Z for wireframe'
                elif point in self.corners:self.corners.remove(point)
                else:self.corners.append(point)
            self.changed.emit();self.update();return
        if e.button()!=L:return
        if self.edit_mesh is not None:
            face=self.pick(p,triangle=True)
            if e.modifiers()&Qt.ShiftModifier:
                if face is not None:self.face_ids.symmetric_difference_update({face})
            else:self.face_ids=set() if face is None else {face}
            self.changed.emit();self.update();return
        for i,pt in enumerate(self.gizmo):
            if (pt-p).manhattanLength()<15:self.begin('G',p,i);self.drag='gizmo';return
        idx=self.pick(p)
        if idx is None:self.select([])
        else:self.select(self.selected^{idx} if e.modifiers()&Qt.ShiftModifier else {idx})
    def mouseReleaseEvent(self,e):
        if self.drag=='gizmo':self.finish()
        self.drag=None
    def mouseMoveEvent(self,e):
        p=e.position().toPoint()
        if self.mode:self.move(p,e.modifiers());return
        if self.fly:
            center=self.rect().center();q=p-center
            if q.isNull():return
            QCursor.setPos(self.mapToGlobal(center))
        elif self.drag:
            q=p-self.prev;self.prev=p
        else:return
        f,r,u=self.basis()
        if self.drag=='pan':self.pos+=(-q.x()*r+q.y()*u)*self.dist*.002
        else:
            target=self.pos+f*self.dist
            self.yaw+=q.x()*.004*(1 if self.fly else -1)
            self.pitch=np.clip(self.pitch-q.y()*.004*(1 if self.fly else -1),-1.56,1.56)
            if not self.fly:self.pos=target-self.basis()[0]*self.dist
        self.update()
    def wheelEvent(self,e):
        ratio=1.22**(e.angleDelta().y()/120)
        if self.fly:self.speed=np.clip(self.speed*ratio,.1,150.)
        else:
            new=np.clip(self.dist/ratio,.05,3000.)
            self.pos+=self.basis()[0]*(self.dist-new);self.dist=new
        self.update()
    def focusOutEvent(self,e):
        self.flyoff();self.finish(True);self.drag=None
    def keyReleaseEvent(self,e):
        if not e.isAutoRepeat():self.keys.discard(e.key())
    def wire_toggle(self,scope):
        if self.mode or self.fly:return
        if scope=='scene':self.wire=not self.wire
        elif scope=='reset':
            self.wire=False;self.wire_objects.clear()
        else:
            if self.collision_edit:return
            targets=self.selected-self.markers
            if not targets:return
            if targets<=self.wire_objects:self.wire_objects-=targets
            else:self.wire_objects.update(targets)
        self.preview.dirty=True
        self.changed.emit();self.update();self.setFocus()
    def keyPressEvent(self,e):
        key=e.key();mods=e.modifiers()
        if self.fly:
            if key==K.Key_Escape:self.pos,self.yaw,self.pitch=self.startcam
            if key in (K.Key_Escape,K.Key_Return,K.Key_Space):self.flyoff()
            else:self.keys.add(key)
            return
        if self.mode:
            if key in (K.Key_Return,K.Key_Enter,K.Key_Escape):self.finish(key==K.Key_Escape)
            if key in (88,89,90):
                self.axis=key-88;self.move(self.mapFromGlobal(QCursor.pos()),mods)
            return
        if self.collision_edit:
            if key==K.Key_1 and not mods:
                if not e.isAutoRepeat():self.toggle_vertices()
                return
            if self.vertex_mode:
                if key in (K.Key_Escape,K.Key_Enter,K.Key_Return):
                    if not e.isAutoRepeat():self.toggle_vertices()
                    return
                if key==K.Key_F and not mods:
                    if not e.isAutoRepeat():self.fill_face()
                    return
                if key in (K.Key_Backspace,K.Key_Delete,K.Key_X):
                    if self.corners:self.corners.pop()
                    self.fill_hint='';self.changed.emit();self.update();return
                if key not in (K.Key_F,K.Key_Z,K.Key_F5,K.Key_QuoteLeft,K.Key_AsciiTilde,K.Key_Period):return
            if mods&Qt.ControlModifier and key in (K.Key_C,K.Key_V):
                if not e.isAutoRepeat():
                    if key==K.Key_C:self.copy_selected()
                    else:self.paste()
                return
            if mods&Qt.ShiftModifier and key==K.Key_D:
                if not e.isAutoRepeat():self.duplicate()
                return
        if self.edit_mesh is not None:
            if not mods and self.edit_mesh not in self.collider_rows:
                if key==K.Key_A:
                    self.face_ids=set(range(len(self.draw_faces[self.edit_mesh])))
                    self.changed.emit();self.update();return
                operations={K.Key_N:'flip',K.Key_U:'u',K.Key_V:'v'}
                if key in operations:
                    if not e.isAutoRepeat():self.edit_surface(operations[key])
                    return
            if key in (K.Key_Escape,K.Key_Return,K.Key_Enter):
                if not e.isAutoRepeat():self.toggle_triangles()
                return
            if key in (K.Key_Delete,K.Key_X):
                if not e.isAutoRepeat():self.cut_triangles()
                return
            if key==K.Key_F5:super().keyPressEvent(e);return
            if key not in (K.Key_Z,K.Key_F,K.Key_Period,K.Key_AsciiTilde,K.Key_QuoteLeft):return
        if key in (K.Key_AsciiTilde,K.Key_QuoteLeft) or (key==K.Key_F and mods&Qt.ShiftModifier):
            self.startcam=self.pos.copy(),self.yaw,self.pitch
            self.fly=True;self.setCursor(Qt.BlankCursor);QCursor.setPos(self.mapToGlobal(self.rect().center()))
            self.last=time.monotonic();self.timer.start(12)
        elif key in (71,82,83) and not mods&Qt.ControlModifier:self.begin(chr(key),self.mapFromGlobal(QCursor.pos()))
        elif key in (K.Key_Period,K.Key_F):self.frame()
        elif key==K.Key_Z and mods&Qt.ControlModifier:self.history(bool(mods&Qt.ShiftModifier))
        elif key==K.Key_Z:
            if not e.isAutoRepeat():self.wire_toggle('reset' if mods&Qt.AltModifier else 'selection' if mods&Qt.ShiftModifier else 'scene')
        elif key==K.Key_C and mods&Qt.ControlModifier:self.copy_selected()
        elif key==K.Key_V and mods&Qt.ControlModifier:self.paste()
        elif key==K.Key_D and mods&Qt.ShiftModifier:self.duplicate()
        elif key in (K.Key_Delete,K.Key_X):
            if not e.isAutoRepeat():self.delete_selected()
        elif key==K.Key_H and not self.collision_edit:
            if mods&Qt.AltModifier:
                self.selected={i for i,a in enumerate(self.parts) if a.hidden==1 and a.kind in self.layers}
                old=self.state()
                for i in self.selected:self.parts[i].hidden=False
            else:
                old=self.state()
                for i in self.selected:self.parts[i].hidden=True
            self.record(old);self.build();self.select([])
        elif key==K.Key_Escape:self.select([])
        else:super().keyPressEvent(e)
class WalkView(View):
    """Modal preview with independent input, camera and OpenGL resources."""
    def __init__(self,source,walk,dialog):
        super().__init__()
        self.walk=walk
        self.dialog=dialog
        self.running=False
        self.hints=True
        self.show_collision=False
        self.layers={'Structure','Props','Glass'}
        self.set_parts(list(source.parts))
        # Copy only CPU-side lighting. GL texture names belong to each view.
        self.preview.reset(source.preview.path)
        self.preview.mode=source.preview.mode
        self.preview.images=source.preview.images.copy()
        self.preview.shadow_maps=source.preview.shadow_maps
        self.preview.baked=source.preview.baked
        self.sync_spawn()

    def build(self):
        # Keep part indices stable for the lighting cache. Omit translucent
        # beam meshes which otherwise draw as opaque solid cones.
        from playtest import BEAM
        import copy
        for i,p in enumerate(self.parts):
            if getattr(p,'resource_id',None)==BEAM:
                self.parts[i]=copy.copy(p);self.parts[i].hidden=True
        super().build()

    def sync_spawn(self):
        self.pos=self.walk.eye
        self.yaw=self.walk.yaw;self.pitch=-.12
        self.update()

    def resume(self):
        if self.running or not self.isVisible():return
        self.setFocus();self.running=True
        self.setCursor(Qt.BlankCursor)
        QCursor.setPos(self.mapToGlobal(self.rect().center()))
        self.last=time.monotonic();self.timer.start(12);self.update()

    def focusNextPrevChild(self,forward):
        return False

    def pause(self):
        self.running=False;self.timer.stop();self.keys.clear()
        self.unsetCursor();self.update()

    def focusOutEvent(self,e):
        self.pause()

    def mousePressEvent(self,e):
        if e.button()==L:self.resume()

    def mouseMoveEvent(self,e):
        if not self.running:return
        center=self.rect().center()
        q=e.position().toPoint()-center
        if q.isNull():return
        self.yaw+=q.x()*.003
        self.pitch=np.clip(self.pitch-q.y()*.003,-1.55,1.55)
        QCursor.setPos(self.mapToGlobal(center))

    def wheelEvent(self,e):
        e.accept()

    def keyPressEvent(self,e):
        key=e.key()
        if e.isAutoRepeat():return
        if key==K.Key_Escape:
            self.pause();self.dialog.accept();return
        if key==K.Key_Tab:
            if self.running:self.pause()
            else:self.resume()
            return
        if not self.running:return
        w=self.walk
        if key in (K.Key_R,K.Key_N):
            w.reset(key==K.Key_N);self.sync_spawn()
        elif key==K.Key_C:
            w.switch_layer();self.pos=w.eye
        elif key==K.Key_E:w.pickups(True)
        elif key==K.Key_F1:self.hints=not self.hints
        elif key==K.Key_V:self.show_collision=not self.show_collision
        elif key==K.Key_P and w.versus:
            w.source_campaign=not w.source_campaign;w.nearest=None
            w.say('Campaign pickups on' if w.source_campaign else 'Campaign pickups off')
        else:self.keys.add(key)

    def advance(self):
        if not self.running:return
        now=time.monotonic();dt=min(.08,now-self.last);self.last=now
        w=self.walk
        front=int(K.Key_W in self.keys)-int(K.Key_S in self.keys)
        side=int(K.Key_D in self.keys)-int(K.Key_A in self.keys)
        s,c=math.sin(self.yaw),math.cos(self.yaw)
        direction=norm(np.array([s*front+c*side,c*front-s*side]))
        crouch=K.Key_Control in self.keys
        speed=1.9 if crouch or w.crouch else 6.4 if K.Key_Shift in self.keys else 3.75
        if front or side or not w.grounded or crouch!=w.crouch:
            w.move(direction*speed*dt,dt,crouch)
        else:w.blocked=False
        w.pickups();w.notice-=dt
        self.pos=w.eye
        self.update()

    def paintGL(self):
        super().paintGL()
        if not self.show_collision:return
        # Use the actual triangles from the active walk test. A depth
        # prepass keeps hidden edges behind the front face of each blocker.
        world=self.walk.world
        nearby=((world.low<=self.pos+8)&(world.high>=self.pos-8)).all(1)
        tri=world.tri[nearby]
        if not len(tri):return
        gl.glEnable(gl.GL_DEPTH_TEST)
        gl.glEnableClientState(gl.GL_VERTEX_ARRAY)
        gl.glVertexPointer(3,gl.GL_FLOAT,0,tri)
        gl.glColorMask(False,False,False,False)
        gl.glDrawArrays(gl.GL_TRIANGLES,0,len(tri)*3)
        gl.glColorMask(True,True,True,True)
        gl.glPolygonMode(gl.GL_FRONT_AND_BACK,gl.GL_LINE)
        gl.glEnable(gl.GL_POLYGON_OFFSET_LINE);gl.glPolygonOffset(-2,-2)
        gl.glColor3f(.2,1.,.75)
        gl.glDrawArrays(gl.GL_TRIANGLES,0,len(tri)*3)
        gl.glPolygonMode(gl.GL_FRONT_AND_BACK,gl.GL_FILL)
        gl.glDisable(gl.GL_POLYGON_OFFSET_LINE)
        gl.glDisableClientState(gl.GL_VERTEX_ARRAY);gl.glDisable(gl.GL_DEPTH_TEST)

    def draw_overlay(self,widget):
        w=self.walk
        p=QPainter(widget);p.setRenderHint(QPainter.Antialiasing)
        cx,cy=self.width()//2,self.height()//2
        def label(x,y,text,color='#f2f5fa',center=False):
            width=p.fontMetrics().horizontalAdvance(text)+24
            if center:x-=width//2
            p.fillRect(x,y,width,28,QColor(14,18,24,218))
            p.setPen(QColor(color));p.drawText(x+12,y+19,text)
        f,r,u=self.basis()
        scale=cy/math.tan(math.radians(33))
        occupied=[]
        for i,item in w.available():
            delta=w.item_points[i]+[0,0,.22]-self.pos
            z=delta@f
            if z<.08 or z>22:continue
            x=int(cx+(delta@r)*scale/z);y=int(cy-(delta@u)*scale/z)
            if not (0<x<self.width() and 0<y<self.height()):continue
            distance=np.linalg.norm(delta)
            if w.world.ray(self.pos,delta/distance)<distance-.04:continue
            color='#ffc265' if item.category=='Weapon' else '#93e8bd'
            p.setBrush(QColor(color));p.setPen(QPen(QColor('#162129'),2))
            p.drawEllipse(QPoint(x,y),6,6)
            if distance<12 and not any(abs(x-a)<113 and abs(y-b)<31 for a,b in occupied):
                name=item.label.rsplit(' ',1)[0] if item.kind=='Campaign' else item.label
                label(x,y-41,name,color,True);occupied.append((x,y))
        p.setPen(QPen(QColor('#ffffff'),2))
        p.drawLine(cx-4,cy,cx+4,cy);p.drawLine(cx,cy-4,cx,cy+4)
        label(16,16,'TEST PLAY    /    '+('Collision layer' if w.layer else 'Edited geometry')+'    /    '+w.spawn_name,'#ffc265')
        x,y,z=w.feet
        state='Blocked' if w.blocked else 'Falling' if not w.grounded else 'Crouched' if w.crouch else 'Grounded'
        label(16,47,f'{state}     X {x:.2f}     Y {y:.2f}     Z {z:.2f} m')
        if self.hints:
            label(16,self.height()-78,'WASD  Walk     Shift  Run     Ctrl  Crouch     E  Pick up     R  Reset     N  Next spawn')
            keys='C  Switch collision     V  Edges'
            if w.versus:keys+='     P  Campaign pickups '+('on' if w.source_campaign else 'off')
            label(16,self.height()-46,keys+'     F1  Help     Esc  Exit')
        label(16,78,f'Collected  {len(w.collected)}     Remaining  {sum(1 for _ in w.available())}'+('     '+w.weapon if w.weapon else ''))
        if w.inventory:label(16,109,'     '.join(f'{k}  {n}' for k,n in w.inventory.items()))
        if w.notice>0:label(cx,cy-88,w.message,'#ffda93',True)
        if w.nearest is not None:
            a=w.items[w.nearest]
            name=a.label.rsplit(' ',1)[0] if a.kind=='Campaign' else a.label
            label(cx,cy+45,'E    Pick up '+name,'#93e8bd',True)
        if not self.running:label(cx,cy-14,'Click to resume     Esc  Exit','#ffda93',True)
        p.end()

class Editor(QMainWindow):
    def __init__(self):
        super().__init__()
        self.resize(1500,900)
        self.file=None;self.clean='';self.source=None
        self.graph={}
        self.view=View()
        self.view.routes=[]
        self.dock=QDockWidget('Script links',self)
        self.tree=QTreeWidget()
        self.tree.setHeaderLabels(['Reference order  /  double-click to frame'])
        self.tree.setMinimumWidth(355)
        self.tree.setHorizontalScrollBarPolicy(Qt.ScrollBarAsNeeded)
        self.tree.header().setStretchLastSection(False)
        self.tree.header().setSectionResizeMode(0,self.tree.header().ResizeMode.ResizeToContents)
        self.tree.itemDoubleClicked.connect(self.jump_link)
        self.dock.setWidget(self.tree)
        self.addDockWidget(Qt.LeftDockWidgetArea,self.dock)
        self.dock.hide()
        main=QWidget();self.setCentralWidget(main)
        base=QVBoxLayout(main);base.setSpacing(0);base.setContentsMargins(0,0,0,0)
        top=QHBoxLayout();top.setContentsMargins(14,9,14,9)
        base.addLayout(top)
        logo=QLabel("BLACK   /   MAP EDITOR");logo.setObjectName("brand");top.addWidget(logo)
        self.level=QComboBox();self.level.addItems(MISSIONS.values());self.level.setMinimumWidth(138)
        self.unit=QComboBox()
        self.play=QComboBox();self.play.addItems(['Campaign','Versus'])
        top.addWidget(self.play)
        self.play.currentIndexChanged.connect(self.switch_mode)
        top.addSpacing(18);top.addWidget(self.level);top.addWidget(self.unit)
        self.level.currentIndexChanged.connect(self.units);self.units()
        top.addWidget(button('Load area',self.load_area));top.addStretch()
        self.collision_button=button('Edit collision',self.change_collision)
        self.collision_button.setCheckable(True)
        self.collision_button.setToolTip('Isolate collision shapes and edit them independently of visible meshes.')
        self.collision_button.setStyleSheet('QPushButton:checked{background:#efa84c;color:#171a1f;font-weight:bold}')
        top.addWidget(self.collision_button)
        self.test_button=button('Test play   F5',self.test_play)
        self.test_button.setToolTip('Walk the current scene without saving. Select a spawn to start there.')
        self.test_button.setStyleSheet('background:#245d4c;color:#ebfff3;font-weight:bold')
        top.addWidget(self.test_button)
        top.addWidget(button('Open…',self.open_file));top.addWidget(button('Save as…',lambda:self.save(True)))
        save=button('Save   Ctrl+S',self.save);save.setObjectName('accent');top.addWidget(save)
        top.addWidget(button('Export OBJ',self.export))
        top.addWidget(button('Unit copy...',self.unit_export))
        bar=QHBoxLayout();bar.setContentsMargins(14,0,14,7);base.addLayout(bar)
        self.group=QComboBox();self.group.addItems(['All campaign markers',*gp.CATEGORIES,'Hide markers'])
        self.group.currentIndexChanged.connect(self.switch_mode)
        bar.addWidget(self.group)
        self.inspect=button('Script links',lambda:self.dock.setVisible(not self.dock.isVisible()))
        bar.addWidget(self.inspect)
        self.spawn=QComboBox();self.spawn.addItems(gp.TOOLS)
        self.weapon=QComboBox();self.weapon.addItems([f'Weapon {i}' for i in range(1,18)])
        self.spawn.currentTextChanged.connect(lambda name:self.weapon.setVisible(name=='Weapon'))
        self.place=button('Add at centre',self.add_marker)
        self.output=button('Export Versus layout',self.export_layout)
        self.arena_button=button('Build PVP1',self.build_arena)
        self.arena_button.setToolTip('Build a local Veblensk Unit 01 map for Versus > Test PVP1. The first DM spawn is optional.')
        for tool in (self.spawn,self.weapon,self.place,self.output,self.arena_button):
            tool.hide();bar.addWidget(tool)
        self.summary=QLabel();bar.addWidget(self.summary);bar.addStretch()
        self.collision_bar=QWidget()
        base.addWidget(self.collision_bar)
        row=QHBoxLayout(self.collision_bar);row.setContentsMargins(14,0,14,7)
        self.collision_types=QComboBox()
        for label,key in [('All collision','All'),('Map collision','Collision'),('Props','Props'),('Glass','Glass'),
                          ('Blockers','Blocker'),('Kill volumes','Kill volume'),('Edited walls / preview','Structure')]:
            self.collision_types.addItem(label,key)
        self.collision_types.setToolTip('Map flags are the raw values from the source triangles.')
        self.collision_types.currentIndexChanged.connect(self.change_collision)
        row.addWidget(self.collision_types)
        self.removed_check=QCheckBox('Show removed only')
        self.removed_check.clicked.connect(self.change_collision)
        row.addWidget(self.removed_check)
        self.vertex_button=button('Vertices   1',self.view.toggle_vertices)
        self.vertex_button.setCheckable(True)
        self.vertex_button.setStyleSheet(self.collision_button.styleSheet())
        self.vertex_button.setToolTip('Click vertices around a gap, then F to add collision. Right-click clears the picks.')
        row.addWidget(self.vertex_button)
        self.fill_button=button('Fill   F',self.view.fill_face)
        row.addWidget(self.fill_button)
        self.reset_pose=button('Reset offset',self.reset_collision_pose)
        row.addWidget(self.reset_pose)
        self.copy_collision=button('Copy  Ctrl+C',self.view.copy_selected)
        self.paste_collision=button('Paste  Ctrl+V',self.view.paste)
        self.duplicate_collision=button('Duplicate  Shift+D',self.view.duplicate)
        for tool in (self.copy_collision,self.paste_collision,self.duplicate_collision):row.addWidget(tool)
        self.view.pasted_collision.connect(self.reveal_paste)
        for kind,text in [('Collision','Map'),('Props','Props'),('Glass','Glass'),('Blocker','Blocker'),('Kill volume','Kill volume')]:
            key=QLabel(text);key.setStyleSheet('color:'+QColor.fromRgbF(*COLORS[kind]).name()+';font-weight:bold;padding:5px')
            row.addWidget(key)
        row.addStretch()
        self.collision_bar.hide()
        center=QHBoxLayout();center.setSpacing(0);base.addLayout(center,1)
        center.addWidget(self.view,1)
        panel=QWidget();panel.setFixedWidth(280);panel.setObjectName('panel');center.addWidget(panel)
        col=QVBoxLayout(panel);col.setContentsMargins(14,14,14,14);col.setSpacing(9)
        def section(label):
            w=QLabel(label);w.setObjectName('section');col.addWidget(w)
        section('VIEWPORT')
        modes=QComboBox();modes.addItems(['Solid','Textures','Original lighting','Rebaked lighting'])
        self.shading=modes
        col.addWidget(modes)
        def display(i):
            if i==3 and not self.view.preview.active and self.view.parts:
                bake()
                if not self.view.preview.active:
                    modes.setCurrentIndex(2)
                    return
            self.view.preview.mode=i
            self.view.update();self.view.setFocus()
        modes.currentIndexChanged.connect(display)
        modes.setCurrentIndex(1)
        def bake():
            QApplication.setOverrideCursor(Qt.WaitCursor)
            try:
                self.view.invalidate_job()
                count=self.view.preview.bake(self.view)
                self.bake_changed=True
                modes.setCurrentIndex(3)
                model='Estimated sun + sky   /   142° azimuth, 11° elevation' if self.view.preview.sun_fit else 'Local shadow preview'
                self.status.setText(f'   {count:,} original samples   /   '+model)
                self.view.update()
            except Exception as ex:QMessageBox.warning(self,'Cannot bake',str(ex))
            finally:QApplication.restoreOverrideCursor()
        self.bake_button=button('Rebake scene   /   Preview',bake)
        col.addWidget(self.bake_button)
        self.materials=QComboBox()
        self.materials.setSizeAdjustPolicy(QComboBox.AdjustToMinimumContentsLengthWithIcon)
        self.materials.activated.connect(self.set_material)
        col.addWidget(self.materials)
        self.match=QCheckBox('Apply to matching props in area')
        col.addWidget(self.match)
        layers=QHBoxLayout();col.addLayout(layers);self.layer_checks=[]
        for name in ['Structure','Props','Glass','Collision']:
            c=QCheckBox('Walls' if name=='Structure' else name);c.setChecked(name in self.view.layers)
            c.toggled.connect(lambda on,k=name:self.toggle(k,on));layers.addWidget(c);self.layer_checks.append(c)
        tools=QHBoxLayout();col.addLayout(tools)
        self.scene_wire=QCheckBox('Wireframe  Z')
        self.scene_wire.clicked.connect(lambda:self.view.wire_toggle('scene'))
        tools.addWidget(self.scene_wire)
        wires=QHBoxLayout();col.addLayout(wires)
        self.obj_wire=button('Wire selected   Shift+Z',lambda:self.view.wire_toggle('selection'))
        wires.addWidget(self.obj_wire)
        wires.addWidget(button('Reset  Alt+Z',lambda:self.view.wire_toggle('reset')))
        tools.addWidget(button('Frame   F',self.view.frame));tools.addWidget(button('Fly',self.fly))
        self.library_button=button('Object library    /    All missions',self.library)
        col.addWidget(self.library_button)
        ops=QHBoxLayout();col.addLayout(ops)
        self.duplicate_button=button('Duplicate  Shift+D',self.view.duplicate)
        self.delete_button=button('Delete  X',self.view.delete_selected)
        self.restore_faces=button('Restore all',lambda:self.view.cut_triangles(True))
        self.restore_faces.setToolTip('Restore removed triangles on this object only')
        ops.addWidget(self.duplicate_button);ops.addWidget(self.restore_faces);ops.addWidget(self.delete_button)
        self.triangles=button('Edit triangles',self.view.toggle_triangles)
        self.triangles.setToolTip('Select a single mesh. Click faces and press X to remove them from this placement.')
        col.addWidget(self.triangles)
        conversion=QHBoxLayout();col.addLayout(conversion)
        self.to_collision=button('To collision',self.convert_collision)
        self.keep_mesh=QCheckBox('Keep mesh');self.keep_mesh.setChecked(True)
        self.to_collision.setToolTip('Create independent map collision from the visible triangles of each selected mesh.')
        self.keep_mesh.setToolTip('Uncheck to replace each visible object with collision only.')
        conversion.addWidget(self.to_collision);conversion.addWidget(self.keep_mesh)
        face_tools=QHBoxLayout();face_tools.setSpacing(3);col.addLayout(face_tools)
        self.flip_button=button('Flip faces',lambda:self.view.edit_surface('flip'))
        self.flip_button.setToolTip('N   Reverse selected faces. Cyan faces point toward you. Pink faces point away.')
        self.mirror_u=button('Mirror U',lambda:self.view.edit_surface('u'))
        self.mirror_v=button('Mirror V',lambda:self.view.edit_surface('v'))
        self.mirror_u.setToolTip('U   Mirror selected texture coordinates horizontally')
        self.mirror_v.setToolTip('V   Mirror selected texture coordinates vertically')
        for tool in (self.flip_button,self.mirror_u,self.mirror_v):face_tools.addWidget(tool)
        section('SCENE')
        self.filter=QLineEdit();self.filter.setPlaceholderText("Filter objects…");col.addWidget(self.filter)
        self.filter.textChanged.connect(self.refresh)
        self.list=QListWidget();self.list.setUniformItemSizes(True)
        self.list.setSelectionMode(QAbstractItemView.ExtendedSelection)
        self.list.itemSelectionChanged.connect(self.from_list)
        self.list.itemDoubleClicked.connect(lambda item:self.view.frame());col.addWidget(self.list,1)
        self.info=QLabel();self.info.setWordWrap(True);col.addWidget(self.info)
        section('TRANSFORM   /   WORLD SPACE')
        self.xyz=[]
        for i,axis in enumerate("XYZ"):
            row=QHBoxLayout();col.addLayout(row)
            label=QLabel(axis);label.setStyleSheet("font-weight:700;color:"+['#ff7777','#91dd76','#69b5ff'][i]);row.addWidget(label)
            spin=QDoubleSpinBox();spin.setRange(-10000,10000);spin.setSingleStep(.1);spin.setDecimals(3);spin.setSuffix(' m')
            spin.editingFinished.connect(lambda j=i:self.apply_coord(j))
            self.xyz.append(spin);row.addWidget(spin,1)
        actions=QHBoxLayout();col.addLayout(actions)
        actions.addWidget(button('Undo',self.view.history));actions.addWidget(button('Redo',lambda:self.view.history(True)))
        section('NAVIGATION')
        help=QLabel("MMB   Orbit      Shift + MMB   Pan\nShift + ~   Fly      WASD   Move\nQ / E   Down / up      Wheel   Speed\n\nG   Move     R   Rotate     S   Scale\nX / Y / Z   Lock axis     Ctrl   Snap\nLMB   Apply     Esc   Cancel")
        help.setStyleSheet("color:#b8c4d2;line-height:140%");col.addWidget(help)
        self.status=QLabel();self.status.setObjectName("status");base.addWidget(self.status)
        self.view.changed.connect(self.selection)
        QShortcut(QKeySequence('F5'),self,activated=self.test_play)
        QShortcut(QKeySequence.Save,self,activated=self.save)
        QShortcut(QKeySequence.Open,self,activated=self.open_file)
        QShortcut(QKeySequence.SaveAs,self,activated=lambda:self.save(True))
        self.load_area()
    def reveal_paste(self):
        self.removed_check.setChecked(False)
        if self.view.collision_filter=='All':
            self.collision_types.blockSignals(True)
            self.collision_types.setCurrentIndex(0)
            self.collision_types.blockSignals(False)
        self.filter.clear()

    def change_collision(self,*args):
        v=self.view
        if v.mode:v.finish(True)
        v.flyoff()
        v.vertex_mode=False;v.edit_mesh=None;v.face_ids.clear();v.gizmo=[]
        on=self.collision_button.isChecked()
        v.collision_filter=self.collision_types.currentData() if on else None
        v.removed_view=on and self.removed_check.isChecked()
        # Showing the toolbar may immediately resize and paint the GL widget.
        # Swap draw buffers before Qt can render a normal mesh with collision indices.
        v.build();v.select(v.selected.intersection(v.spans))
        self.collision_bar.setVisible(on)
        self.summary.setVisible(not on)
        # Keep the normal placement toolbar out of the way while editing physics.
        for tool in (self.group,self.inspect,self.spawn,self.weapon,self.place,self.output,self.arena_button):
            if on:tool.hide()
            else:
                campaign=self.play.currentIndex()==0
                tool.setVisible(campaign if tool in (self.group,self.inspect) else not campaign and
                                (tool!=self.weapon or self.spawn.currentText()=='Weapon'))
        self.collision_button.setText('Done collision' if on else 'Edit collision')
        for tool in (self.shading,self.bake_button,self.library_button,*self.layer_checks,
                     self.inspect,self.group,self.spawn,self.weapon,self.output,self.arena_button):
            tool.setEnabled(not on)
        if on:self.dock.hide()
        self.filter.clear();v.setFocus()

    def convert_collision(self):
        v=self.view
        if v.collision_edit or v.fly or v.mode or v.edit_mesh is not None or not v.selected:return
        sources=sorted(v.selected)
        if not all(i in v.spans and v.parts[i].editable() for i in sources):return
        try:objects=[v.parts[i].as_collision() for i in sources]
        except ValueError as exc:
            QMessageBox.warning(self,'Cannot convert selection',str(exc));return
        self.removed_check.setChecked(False)
        self.collision_button.setChecked(True)
        self.collision_types.setCurrentIndex(self.collision_types.findData('Collision'))
        if not v.collision_edit:self.change_collision()
        self.filter.clear()
        v.insert(objects,collision=True,replace=() if self.keep_mesh.isChecked() else sources)
        count=sum(len(a.faces) for a in objects)
        self.status.setText(f'   Added {count:,} map collision triangles across {len(objects)} selected objects    /    Ctrl+Z to undo')

    def reset_collision_pose(self):
        v=self.view
        if not v.collision_edit or v.mode or v.edit_mesh is not None:return
        old=v.state()
        for i in v.selected:v.parts[i].collision_offset=None
        v.build();v.record(old);v.setFocus()

    def test_play(self):
        if self.view.mode or not self.source:return
        v=self.view
        v.flyoff()
        dialog=QDialog(self,Qt.Window|Qt.WindowMaximizeButtonHint|Qt.WindowCloseButtonHint)
        dialog.setWindowTitle('Test play   /   '+self.level.currentText()+'   •   BLACK Map Editor')
        layout=QVBoxLayout(dialog);layout.setContentsMargins(0,0,0,0)
        QApplication.setOverrideCursor(Qt.WaitCursor)
        try:
            from playtest import Walk
            walk=Walk(v.parts,self.play.currentIndex()==1,v.pos,v.basis()[0],v.yaw,v.selected,
                      collision_layer=v.collision_edit and v.collision_filter!='Structure' and any(
                          a.kind=='Collision' and not a.hidden and len(a.collider_ids()) for a in v.parts))
            view=WalkView(v,walk,dialog)
            layout.addWidget(view)
        except Exception as ex:
            dialog.deleteLater()
            QMessageBox.warning(self,'Cannot start test play',str(ex))
            return
        finally:QApplication.restoreOverrideCursor()
        cursor=QCursor.pos()
        dialog.setMinimumSize(760,440)
        dialog.resize(self.size())
        dialog.showMaximized()
        QTimer.singleShot(0,view.resume)
        dialog.exec()
        view.pause();dialog.deleteLater()
        QCursor.setPos(cursor);v.setFocus()
    def fly(self):
        self.view.setFocus()
        from PySide6.QtGui import QKeyEvent
        self.view.keyPressEvent(QKeyEvent(QKeyEvent.KeyPress,K.Key_QuoteLeft,Qt.ShiftModifier))
    def switch_mode(self,*args):
        v=self.view
        if v.mode:v.finish(True)
        if v.collision_edit:
            self.collision_button.setChecked(False);self.change_collision()
        versus=self.play.currentIndex()==1
        self.group.setVisible(not versus);self.inspect.setVisible(not versus)
        if versus:self.dock.hide()
        for tool in (self.spawn,self.place,self.output,self.arena_button):tool.setVisible(versus)
        self.weapon.setVisible(versus and self.spawn.currentText()=='Weapon')
        v.layers.difference_update(['Campaign','Versus'])
        v.category=''
        if versus:v.layers.add('Versus')
        elif self.group.currentText()!='Hide markers':
            v.layers.add('Campaign')
            if self.group.currentIndex():v.category=self.group.currentText()
        if self.source:
            v.build();v.select([]);v.setFocus()
    def add_marker(self):
        v=self.view
        if v.collision_edit or v.mode or v.fly or v.edit_mesh is not None:return
        category=self.spawn.currentText()
        label=self.weapon.currentText() if category=='Weapon' else category
        hit=v.pick(v.rect().center(),True)
        pos=v.pos+v.basis()[0]*(v.dist if hit is not None and v.dist<150 else 4)
        v.insert([gp.marker(label,pos,'Versus',category,np.degrees(-v.yaw))])
    def build_arena(self):
        if not self.source or self.view.mode or self.view.fly or self.view.collision_edit:return
        from arena import compile_arena
        QApplication.setOverrideCursor(Qt.CursorShape.WaitCursor)
        try:
            spawn=compile_arena(dict(version=1,versus=bool(self.play.currentIndex()),
                unit=self.source.relative_to(LEVELS).as_posix(),source=self.digest,rebake=self.view.preview.active or self.view.preview.mode==3,
                edits=json.loads(self.snapshot())))
        except (OSError,ValueError,KeyError,IndexError,TypeError) as e:
            error=str(e)
        else:
            self.status.setText('   Built PVP1    /    '+('First DM spawn' if spawn else 'Vanilla spawn')+
                                '    /    Open Versus > Test PVP1 in BLACK')
            return
        finally:
            QApplication.restoreOverrideCursor()
        QMessageBox.warning(self,'Cannot build PVP1',error)

    def export_layout(self):
        v=self.view
        items=gp.layout(v)
        kinds={a['kind'] for a in items}
        required={'DM':['DM spawn'],'TDM':['Red team spawn','Blue team spawn'],
                  'CTF':['Red team spawn','Blue team spawn','Red flag','Blue flag','Red capture zone','Blue capture zone']}
        ready=[key for key,names in required.items() if set(names)<=kinds]
        if 'DM spawn' not in kinds:ready.insert(0,'DM')
        name=QFileDialog.getSaveFileName(self,'Save Versus layout',str(MAPS/'Arena.versus.json'),'JSON (*.json)')[0]
        if name:
            changes=json.loads(self.snapshot())
            scenery={a.name:changes[a.name] for a in v.parts if a.name in changes and not hasattr(a,'category')}
            data=dict(version=1,scenery=scenery,unit=self.source.relative_to(LEVELS).as_posix(),source=self.digest,
                      coordinates='editor Z up, metres',modes=ready,campaign=False,placements=items)
            if 'DM spawn' not in kinds:data['dmSpawnFallback']='vanilla'
            try:Path(name).write_text(json.dumps(data,indent=2))
            except OSError as ex:QMessageBox.warning(self,'Export failed',str(ex))
    def set_material(self,index):
        v=self.view
        if v.mode or v.fly:return
        targets=set(v.selected)
        if self.match.isChecked():
            keys={v.parts[i].resource_id for i in targets if hasattr(v.parts[i],'resource_id')}
            targets.update(i for i,a in enumerate(v.parts) if getattr(a,'resource_id',None) in keys)
        for i in targets:
            a=v.parts[i]
            if hasattr(a,'uv'):
                a.override=self.materials.itemData(index)
        v.refresh_contacts(targets)
        v.preview.dirty=True;v.update();v.setFocus()
    def toggle(self,name,on):
        v=self.view
        if on:v.layers.add(name)
        else:v.layers.discard(name)
        v.build();v.select(v.selected.intersection(v.spans));self.refresh();v.setFocus()
    def units(self):
        self.unit.clear()
        folder=LEVELS/f"level_{list(MISSIONS)[self.level.currentIndex()]:02}"
        for path in sorted(folder.glob('Unit_*.bin')):self.unit.addItem(path.stem.replace('_',' '),str(path))
    def load_area(self):
        if self.source and not self.confirm():return
        self.load(Path(self.unit.currentData()))
    def load(self,path,data=None,project=None):
        QApplication.setOverrideCursor(Qt.WaitCursor)
        try:
            digest=hashlib.sha256(path.read_bytes()).hexdigest()
            if data and digest!=data['source']:raise ValueError('Different base area or game version')
            graph={}
            parts=read(path)+list(gp.campaign(path,graph))
            if not parts:raise ValueError("No meshes found")
            by_name={a.name:a for a in parts}
            if data:
                for name,t in data['edits'].items():
                    mat=np.asarray(t['matrix'],float)
                    if mat.shape!=(4,4) or not np.isfinite(mat).all() or np.max(np.abs(mat))>10000:raise ValueError('Invalid transform')
                    if name.startswith('Copy '):
                        points=np.asarray(t['points'],float)
                        faces=np.asarray(t['faces'],dtype=np.int32)
                        if (t['kind'] not in ('Props','Structure','Collision','Glass','Campaign','Versus') or points.ndim!=2 or
                            points.shape[1]!=3 or faces.ndim!=2 or faces.shape[1]!=3 or
                            not np.isfinite(points).all() or faces.min()<0 or faces.max()>=len(points)):
                            raise ValueError('Invalid copy')
                        a=Part(name,t['kind'],points@BASIS,faces)
                        if 'collision_source' in t:
                            if a.kind!='Collision' or t['collision_source'] not in ('Collision','Structure','Props','Glass'):
                                raise ValueError('Invalid collision source')
                            a.collision_source=t['collision_source']
                        if 'resource_id' in t:a.resource_id=t['resource_id']
                        if 'category' in t:
                            a.category=t['category'];a.label=t['label'];a.origin=np.array(t['origin'],float)
                        if 'material' in t:
                            a.material=tuple(t['material'])
                            a.uv=np.asarray(t['uv'],dtype='f')
                            if a.uv.shape!=(len(points),4):raise ValueError('Invalid texture coordinates')
                        parts.append(a);by_name[name]=a
                    if 'removed_triangles' in t:
                        by_name[name].set_removed(t['removed_triangles'])
                    obj=by_name[name]
                    obj.load_surface_edits(t)
                    if 'collision_tags' in t and name.startswith('Copy '):
                        tags=np.asarray(t['collision_tags'],dtype=np.uint32)
                        if obj.kind!='Collision' or tags.shape!=(len(obj.original_faces),):raise ValueError('Invalid map flags')
                        obj.collision_tags=tags
                    if 'collision_removed' in t:obj.set_collision_removed(t['collision_removed'])
                    if 'collision_offset' in t:
                        offset=np.asarray(t['collision_offset'],float)
                        if (obj.kind not in ('Structure','Glass','Props') or offset.shape!=(4,4)
                                or not np.isfinite(offset).all() or np.max(np.abs(offset))>10000
                                or not np.array_equal(offset[3],[0,0,0,1])):raise ValueError('Invalid collision offset')
                        obj.collision_offset=offset
                    by_name[name].override=t.get('override')
                    by_name[name].transform=mat;by_name[name].hidden=int(t['hidden'])
            for a in parts:
                if hasattr(a,'material'):a.unit=path
            if self.view.collision_edit:
                self.collision_button.setChecked(False);self.change_collision()
            combo=self.collision_types
            combo.blockSignals(True)
            while combo.count()>7:combo.removeItem(7)
            for tag in sorted({int(tag) for a in parts if hasattr(a,'collision_tags') for tag in a.collision_tags}):
                combo.addItem(f'Map flag  0x{tag:08X}',tag)
            combo.setCurrentIndex(0);combo.blockSignals(False)
            self.removed_check.setChecked(False)
            self.play.setCurrentIndex(int(bool(data and data.get('versus'))))
            self.graph=graph
            self.bykey={a.key:i for i,a in enumerate(parts) if hasattr(a,'key')}
            v=self.view;v.preview.reset(path);v.set_parts(parts)
            self.materials.clear()
            self.materials.addItem('Texture  /  Automatic',None)
            for label,t in sorted(textures(v.preview.raw).items()):self.materials.addItem(label,t)
            if (data and data.get('rebake')) or v.preview.mode==3:
                try:v.preview.bake(v)
                except (ValueError,ImportError) as ex:
                    QMessageBox.warning(self,'Cannot preview lighting',str(ex))
            self.file=project;self.source=path;self.digest=digest
            self.level.setCurrentIndex(list(MISSIONS).index(int(path.parent.name[-2:])))
            self.unit.setCurrentIndex(self.unit.findData(str(path)))
            if path.parent.name=='level_00':
                v.pos=np.array([4.228,52.602,1.17]);v.yaw=.95;v.pitch=-.24;v.dist=3.6
            else:
                lo,hi=(v.xyz.min(axis=(0,1)),v.xyz.max(axis=(0,1))) if len(v.xyz) else (np.zeros(3),np.ones(3))
                v.pitch=-.68;v.yaw=-.3;v.dist=max(7,np.linalg.norm(hi-lo)*.75)
                v.pos=(lo+hi)*.5-v.basis()[0]*v.dist
            if data:
                pos,yaw,pitch,dist=data['camera']
                if len(pos)==3 and np.isfinite([*pos,yaw,pitch,dist]).all():
                    v.pos=np.array(pos,float);v.yaw=yaw;v.pitch=pitch;v.dist=dist
            self.filter.clear();self.refresh();self.saved_mode=self.play.currentIndex();self.bake_changed=False;self.clean=self.snapshot();self.selection();v.setFocus()
        except Exception as ex:
            QApplication.restoreOverrideCursor()
            QMessageBox.warning(self,'Cannot open map',str(ex));return
        QApplication.restoreOverrideCursor()
    def library(self):
        if self.view.mode or self.view.fly or self.view.edit_mesh is not None:return
        from library_ui import Library
        if not hasattr(self,'browser'):self.browser=Library(self)
        self.browser.exec()
        self.view.setFocus()
    def refresh(self):
        v=self.view;name=self.filter.text().lower()
        self.list.blockSignals(True);self.list.clear();self.items={};self.last_spans=v.spans
        for i in sorted(v.spans,key=lambda i:0 if hasattr(v.parts[i],'category') else 1 if v.parts[i].kind=='Props' else 2):
            a=v.parts[i]
            label=getattr(a,'label',a.name)
            if name not in label.lower():continue
            item=QListWidgetItem(label)
            if hasattr(a,'category'):
                item.setForeground(QColor.fromRgbF(*gp.color(a)))
                item.setToolTip('Linked script IDs  '+', '.join(f'{x:016X}' for x in getattr(a,'refs',[])))
            item.setData(Qt.UserRole,i)
            self.list.addItem(item);self.items[i]=item
        count=sum(hasattr(v.parts[i],'category') for i in v.spans)
        self.summary.setText(f'{count} markers    /    Double-click to frame    /    R then Z to turn')
        self.list.blockSignals(False);self.selection()
    def from_list(self):
        self.view.select([it.data(Qt.UserRole) for it in self.list.selectedItems()])
        self.view.setFocus()
    def jump_link(self,item,column):
        key=item.data(0,Qt.UserRole)
        if key in self.bykey:
            self.group.setCurrentIndex(0)
            self.view.select([self.bykey[key]])
            self.view.frame()
            self.view.dist=max(4,self.view.dist)
            self.view.pos=self.view.pivot()-self.view.basis()[0]*self.view.dist
            self.view.setFocus()
    def script_tree(self,target):
        self.tree.clear()
        v=self.view;v.routes=[]
        key=getattr(target,'key',None)
        if key not in self.graph:
            QTreeWidgetItem(self.tree,['Select a campaign marker to trace it'])
            return
        root=QTreeWidgetItem(self.tree,[f'{self.graph[key][0]}   {key&0xffffffff:08X}'])
        root.setExpanded(True)
        for direction,title in [(1,'References'),(2,'Referenced by')]:
            branch=QTreeWidgetItem(root,[title])
            branch.setExpanded(True)
            expanded=set()
            def visit(parent,k,depth,anchor):
                if depth>12 or k in expanded:return
                expanded.add(k)
                for number,x in enumerate(self.graph[k][direction],1):
                    label=self.graph[x][0]
                    idx=self.bykey.get(x)
                    if idx is not None:
                        label=v.parts[idx].label.rsplit(' ',1)[0]
                        if anchor!=idx:v.routes.append((anchor,idx) if direction==1 else (idx,anchor))
                    item=QTreeWidgetItem(parent,[f'{number}. {label}   {x&0xffffffff:08X}'])
                    item.setData(0,Qt.UserRole,x)
                    item.setToolTip(0,f'{x:016X}')
                    if idx is not None:item.setForeground(0,QColor.fromRgbF(*gp.color(v.parts[idx])))
                    if idx is None or (direction==1 and v.parts[idx].category=='Actor start') or (direction==2 and v.parts[idx].category=='Actor start'):
                        visit(item,x,depth+1,idx if idx is not None else anchor)
                    if depth<2:item.setExpanded(True)
            visit(branch,key,0,self.bykey[key])
    def selection(self):
        v=self.view
        editing=v.edit_mesh is not None
        mesh=v.parts[next(iter(v.selected))] if len(v.selected)==1 else None
        idx=next(iter(v.selected)) if mesh is not None else None
        collider=idx in v.collider_rows
        for tool in (self.to_collision,self.keep_mesh):tool.setVisible(not editing and not v.collision_edit)
        self.to_collision.setEnabled(bool(v.selected) and all(i in v.spans and v.parts[i].editable() for i in v.selected))
        for tool in (self.flip_button,self.mirror_u,self.mirror_v):
            tool.setVisible(editing and not collider)
            tool.setEnabled(bool(v.face_ids) and (tool==self.flip_button or hasattr(mesh,'uv')))
        self.triangles.setEnabled(not v.vertex_mode and mesh is not None and idx in v.spans and v.can_cut(idx))
        if v.collision_edit:
            self.vertex_button.setChecked(v.vertex_mode)
            self.vertex_button.setEnabled(not v.removed_view)
            self.fill_button.setVisible(v.vertex_mode)
            self.fill_button.setEnabled(len(v.corners)>=3)
            for tool in (self.copy_collision,self.paste_collision,self.duplicate_collision,self.reset_pose):
                tool.setVisible(not v.vertex_mode)
            can_copy=bool(v.face_ids if editing else v.selected)
            self.copy_collision.setEnabled(can_copy)
            self.duplicate_collision.setEnabled(can_copy)
            self.paste_collision.setEnabled(v.can_paste_collision(v.collision_clip))
            count=len(v.collision_clip)
            self.paste_collision.setText(f'Paste ({count})  Ctrl+V' if count else 'Paste  Ctrl+V')
        self.reset_pose.setEnabled(not editing and not v.vertex_mode and any(v.parts[i].collision_offset is not None for i in v.selected))
        self.triangles.setToolTip('Cut or restore collision faces on this shape only' if collider else
            'Select one mesh. Click faces and press X to remove them from this placement.')
        self.triangles.setText('Done editing   Esc' if editing else 'Edit triangles')
        self.duplicate_button.setVisible(not editing and not v.collision_edit)
        self.restore_faces.setVisible(editing)
        self.restore_faces.setEnabled(editing and bool(mesh.collision_removed if collider else mesh.removed))
        self.delete_button.setText('Restore  X' if v.removed_view else 'Remove faces  X' if editing else 'Remove collision  X' if v.collision_edit else 'Delete  X')
        can_delete=bool(v.selected)
        if editing:can_delete=bool(v.face_ids) if collider else 0<len(v.face_ids)<len(mesh.faces)
        self.delete_button.setEnabled(can_delete and not v.vertex_mode)
        self.list.setEnabled(not editing and not v.vertex_mode)
        self.match.setEnabled(not editing and not v.collision_edit)
        self.place.setEnabled(not editing and not v.collision_edit)
        self.scene_wire.setChecked(v.wire)
        targets=v.selected-v.markers
        self.obj_wire.setEnabled(bool(targets) and not v.collision_edit)
        self.obj_wire.setText(('Fill selected' if targets and targets<=v.wire_objects else 'Wire selected')+'   Shift+Z')
        if not self.source:return
        v=self.view
        if self.last_spans is not v.spans:
            self.refresh();return
        self.list.blockSignals(True);self.list.clearSelection()
        for i in v.selected:
            if i in self.items:self.items[i].setSelected(True)
        if len(v.selected)==1:
            i=next(iter(v.selected))
            if i in self.items:self.list.scrollToItem(self.items[i])
            name=getattr(mesh,'label',mesh.name)
            self.info.setText(name+'    /    '+str(len(v.draw_faces.get(i,())))+' faces')
            if v.collision_edit and mesh.collision_type()=='Kill volume':self.info.setText('Kill volume   /   Box only. Move, rotate or scale.')
        else:self.info.setText(f"{len(v.selected)} selected")
        self.list.blockSignals(False)
        target=v.parts[next(iter(v.selected))] if v.selected else None
        self.script_tree(target)
        self.materials.setEnabled(not v.collision_edit and not editing and hasattr(target,'uv'))
        self.materials.setCurrentIndex(max(0,self.materials.findData(getattr(target,'override',None))))
        pos=v.pivot() if v.selected else (0,0,0)
        for i,w in enumerate(self.xyz):
            w.setEnabled(not editing and not v.vertex_mode and bool(v.selected));w.setValue(float(pos[i]))
        name=self.file.stem if self.file else 'Untitled'
        self.setWindowTitle(f"{name}   •   BLACK Map Editor")
        self.status.setToolTip(str(self.file or MAPS))
        self.status.setText(f"   {MISSIONS[int(self.source.parent.name[-2:])]}    /    {self.source.stem}      •      {len(v.spans):,} objects      •      {len(v.xyz):,} triangles      •      {name}     |     Local project")
    def apply_coord(self,j):
        v=self.view
        if not v.selected:return
        if v.edit_mesh is not None:return
        diff=self.xyz[j].value()-v.pivot()[j]
        if abs(diff)<.00051:return
        old=v.state()
        for i in v.selected:
            a=v.parts[i];pose=a.pose(v.collision_edit).copy();pose[j,3]+=diff
            a.set_pose(pose,v.collision_edit)
        v.build();v.record(old)
    def snapshot(self):
        edits={}
        for a in self.view.parts:
            added=a.name.startswith('Copy ')
            if added and a.hidden==2:continue
            if not added and not a.hidden and not a.removed and not a.flipped and not a.uv_edits and not a.collision_removed and a.collision_offset is None and not getattr(a,"override",None) and np.array_equal(a.transform,IDENTITY):continue
            entry=dict(matrix=a.transform.tolist(),hidden=a.hidden)
            if a.collision_removed:entry['collision_removed']=sorted(a.collision_removed)
            if a.collision_offset is not None:entry['collision_offset']=a.collision_offset.tolist()
            if added and hasattr(a,'collision_source'):entry['collision_source']=a.collision_source
            if added and hasattr(a,'collision_tags'):entry['collision_tags']=a.collision_tags.tolist()
            if a.flipped:entry['flipped']=sorted(a.flipped)
            if a.uv_edits:entry['face_uv']=[[j,*coords] for j,coords in a.uv_edits]
            if a.removed:entry['removed_triangles']=sorted(a.removed)
            if added:entry.update(kind=a.kind,points=a.points.tolist(),faces=a.original_faces.tolist())
            if added and hasattr(a,'resource_id'):entry['resource_id']=a.resource_id
            if added and hasattr(a,'category'):entry.update(category=a.category,label=a.label,origin=a.origin.tolist())
            if added and hasattr(a,'material'):entry.update(material=a.material,uv=a.uv.tolist())
            if getattr(a,"override",None):entry["override"]=a.override
            edits[a.name]=entry
        return json.dumps(edits)
    def confirm(self):
        if self.play.currentIndex()==getattr(self,'saved_mode',0) and self.snapshot()==self.clean and not getattr(self,'bake_changed',False):return True
        b=QMessageBox.StandardButton
        answer=QMessageBox.question(self,'Unsaved map','Save your changes before leaving?',b.Save|b.Discard|b.Cancel,b.Save)
        return answer==b.Discard or (answer==b.Save and self.save())
    def closeEvent(self,e):
        if not self.confirm():e.ignore()
    def save(self,copy=False):
        if self.view.mode:return False
        path=self.file
        if not path or copy:
            name=QFileDialog.getSaveFileName(self,'Save map variant',str(MAPS/(path.name if path else 'Untitled.blackscene')),'BLACK scene (*.blackscene)')[0]
            if not name:return False
            path=Path(name).with_suffix('.blackscene')
        v=self.view
        raw=self.snapshot()
        data=dict(version=1,versus=bool(self.play.currentIndex()),unit=str(self.source.relative_to(LEVELS).as_posix()),source=self.digest,
                  camera=[v.pos.tolist(),v.yaw,v.pitch,v.dist],edits=json.loads(raw),rebake=v.preview.active)
        try:
            saved=save_project(path,data,MAPS)
        except OSError as e:
            QMessageBox.warning(self,'Save failed',f'Keep the editor open and use Save As to choose another folder.\n\n{e}')
            return False
        self.file=saved;self.saved_mode=self.play.currentIndex();self.bake_changed=False;self.clean=raw;self.selection()
        if saved!=path:
            QMessageBox.information(self,'Recovery copy saved',
                f'Could not write to {path}.\n\nSaved your edits here instead:\n{saved}\n\nCtrl+S will now update this copy.')
        return True
    def open_file(self):
        if not self.confirm():return
        name=QFileDialog.getOpenFileName(self,'Open map variant',str(MAPS),'BLACK scene (*.blackscene)')[0]
        if not name:return
        try:
            data=json.loads(Path(name).read_text())
            # assets can be a junction. Keep the same path spelling as the
            # area selector and save(), and only accept known unit names.
            units={p.relative_to(LEVELS).as_posix():p for p in LEVELS.glob('level_*/Unit_*.bin')}
            path=units.get(data['unit'])
            if data['version']!=1:raise ValueError('Unsupported project version')
            if path is None:raise ValueError('Project area is missing from the installed levels')
        except Exception as e:QMessageBox.warning(self,'Open failed',str(e));return
        self.load(path,data,Path(name))
    def unit_export(self):
        if self.view.mode:return
        if any((a.removed or a.flipped or a.uv_edits or a.collision_removed or a.collision_offset is not None) and a.hidden!=2 for a in self.view.parts):
            QMessageBox.warning(self,'Triangle edits','Save the project or export OBJ. Unit copy cannot store per-object triangle edits.')
            return
        if QMessageBox.question(self,'Experimental unit copy',
                'Export prop placements and visible geometry? Static collision, culling and lighting will remain at their original positions. This file is for offline tests only.')!=QMessageBox.Yes:return
        folder=QFileDialog.getExistingDirectory(self,'Select an empty output folder',str(MAPS))
        if not folder:return
        dest=Path(folder)/self.source.name
        try:
            if dest.resolve().is_relative_to(LEVELS.resolve()):raise ValueError('Choose a folder outside the game levels.')
            if hashlib.sha256(self.source.read_bytes()).hexdigest()!=self.digest:raise ValueError('Source file changed')
            data=unit_copy(self.source,self.view.parts)
            with dest.open('xb') as f:f.write(data)
            self.status.setText('   Experimental unit written to '+str(dest))
        except (OSError,ValueError) as ex:QMessageBox.warning(self,'Unit export failed',str(ex))
    def export(self):
        name=QFileDialog.getSaveFileName(self,'Export visible layers',str(MAPS/'layout.obj'),'Wavefront OBJ (*.obj)')[0]
        if not name:return
        try:
            with Path(name).with_suffix('.obj').open('w') as f:
                j=1;vt=1
                for i in self.view.spans:
                    a=self.view.parts[i]
                    if hasattr(a,'category') and not self.view.collision_edit:continue
                    f.write('o '+a.name.replace(' ','_')+'\n')
                    np.savetxt(f,a.vertices(self.view.collision_edit),fmt='v %.7g %.7g %.7g')
                    faces=self.view.draw_faces[i]+j
                    if not self.view.collision_edit and hasattr(a,'uv'):
                        coords=a.face_uv()[:,:,:2].reshape(-1,2).copy()
                        coords[:,1]=1-coords[:,1]
                        np.savetxt(f,coords,fmt='vt %.8g %.8g')
                        pairs=np.column_stack((faces.ravel(),np.arange(vt,vt+len(coords))))
                        np.savetxt(f,pairs.reshape(-1,6),fmt='f %d/%d %d/%d %d/%d')
                        vt+=len(coords)
                    else:np.savetxt(f,faces,fmt='f %d %d %d')
                    j+=len(a.points)
            self.status.setText('   Visible layers exported to '+name)
        except OSError as e:QMessageBox.warning(self,'Export failed',str(e))

IDENTITY=np.eye(4)
def start():
    fmt=QSurfaceFormat();fmt.setVersion(2,1);fmt.setDepthBufferSize(24)
    QSurfaceFormat.setDefaultFormat(fmt)
    app=QApplication(sys.argv);app.setStyle("Fusion")
    app.setStyleSheet("""
    QWidget{background:#191d24;color:#d9e2ed;font:10pt 'Segoe UI'}
    QWidget#panel{background:#21262f}
    #panel QLabel,#panel QCheckBox{background:transparent}
    QLabel#brand{font:bold 11pt 'Segoe UI';color:#ffbe67}
    QLabel#section{font:bold 9pt 'Segoe UI';color:#90a2bc;padding-top:6px}
    QLabel#status{background:#12161b;color:#99afc5;padding:6px}
    QComboBox,QPushButton,QDoubleSpinBox,QLineEdit{border:1px solid #384252;background:#2b323e;border-radius:4px;padding:6px 9px}
    QPushButton:hover{background:#414c5f}
    QPushButton:disabled{color:#798494;background:#252a33}
    QPushButton#accent{background:#efa84c;color:#171a1f;font-weight:bold}
    QListWidget{border:1px solid #354051;border-radius:4px}
    QListWidget::item{padding:4px 9px}
    QListWidget::item:selected{background:#3e586f;color:white}
    QScrollBar:vertical{background:#1a1e25;width:10px}
    QScrollBar::handle:vertical{background:#505c6e;min-height:30px}
    """)
    try:MAPS.mkdir(parents=True,exist_ok=True)
    except OSError:pass  # Keep Save As available even if the default folder is unavailable.
    window=Editor();window.showMaximized();window.view.setFocus()
    return app,window

if __name__=='__main__':
    app,window=start()
    sys.exit(app.exec())
