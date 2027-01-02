from PySide6.QtWidgets import QDialog,QListWidget,QVBoxLayout,QLineEdit,QLabel,QListWidgetItem,QComboBox,QListView
from PySide6.QtGui import QPixmap,QIcon,QPainter,QPolygon,QColor
from PySide6.QtCore import QPoint,QSize,Qt,QTimer
from scene import *

def icon(a):
    pix=QPixmap(146,112)
    pix.fill(QColor('#11161d'))
    p=QPainter(pix)
    p.setPen(Qt.NoPen)
    p.setRenderHint(QPainter.Antialiasing)
    xyz=(a.points-a.origin)@np.array([[.8,.3,.52],[-.6,.4,.693],[0,-.866,.5]])
    xy=np.rint(xyz[:,:2]*min(67/max(.001,abs(xyz[:,0]).max()),51/max(.001,abs(xyz[:,1]).max()))+[73,56]).astype(int)
    tri=xyz[a.faces]
    n=np.cross(tri[:,1]-tri[:,0],tri[:,2]-tri[:,0])
    n/=np.maximum(1e-10,np.linalg.norm(n,axis=1)[:,None])
    light=(np.abs(n@[-.34,-.79,.51])*13).astype(int)
    colors=[QColor(54+i*9,83+i*11,95+i*11) for i in range(15)]
    points=[QPoint(*q) for q in xy.tolist()]
    for i in tri[:,:,2].mean(1).argsort():
        p.setBrush(colors[light[i]])
        p.drawPolygon(QPolygon([points[j] for j in a.faces[i]]))
    p.end()
    return QIcon(pix)

class Library(QDialog):
    def __init__(self,parent):
        super().__init__(parent)
        self.setWindowTitle('Object library')
        self.resize(1050,740)
        layout=QVBoxLayout(self)
        self.level=QComboBox()
        self.level.addItems(['All missions',*MISSIONS.values()])
        layout.addWidget(self.level)
        self.query=QLineEdit()
        self.query.setPlaceholderText('Filter by mission, area or resource ID')
        layout.addWidget(self.query)
        self.grid=QListWidget()
        self.grid.setViewMode(QListView.IconMode)
        self.grid.setMovement(QListView.Static)
        self.grid.setResizeMode(QListView.Adjust)
        self.grid.setIconSize(QSize(146,112))
        self.grid.setGridSize(QSize(164,164))
        layout.addWidget(self.grid)
        self.status=QLabel()
        layout.addWidget(self.status)
        self.assets={}
        self.paths=iter(sorted(LEVELS.glob('level_*/Unit_*.bin')))
        self.grid.itemDoubleClicked.connect(self.place)
        self.level.currentIndexChanged.connect(self.filter)
        self.query.textChanged.connect(self.filter)
        self.timer=QTimer(self)
        self.timer.timeout.connect(self.scan)
        self.timer.start(25)
    def visible(self,refs):
        name=self.level.currentText() if self.level.currentIndex() else ''
        return any(r.startswith(name) and self.query.text().lower() in r.lower() for r in refs)
    def filter(self):
        for a,item,refs in self.assets.values():
            item.setHidden(not self.visible(refs))
    def scan(self):
        path=next(self.paths,None)
        if path is None:
            self.timer.stop()
            self.grid.setUpdatesEnabled(False)
            while self.grid.count():self.grid.takeItem(0)
            for a,item,refs in sorted(self.assets.values(),key=lambda row:-len(row[0].faces)):
                self.grid.addItem(item)
            self.filter()
            self.grid.setUpdatesEnabled(True)
            self.status.setText(f'{len(self.assets)} unique placed props   /   Double-click to add in front of the camera')
            return
        level=MISSIONS[int(path.parent.name[-2:])]
        self.status.setText('Reading '+level+'   /   Double-click a prop to add')
        b=path.read_bytes()
        for a in props(b):
            a.unit=path
            key=b[a.source+64:a.source+72].hex().upper()
            if key not in self.assets:
                item=QListWidgetItem(icon(a),level+'\n'+key)
                item.setData(Qt.UserRole,key)
                self.grid.addItem(item)
                self.assets[key]=(a,item,set())
            _,item,refs=self.assets[key]
            ref=f'{level} {path.stem} {key}'
            if ref not in refs:
                refs.add(ref)
                item.setToolTip('\n'.join(sorted(refs)))
                item.setHidden(not self.visible(refs))
    def place(self,item):
        a=self.assets[item.data(Qt.UserRole)][0]
        v=self.parent().view
        if a.kind not in v.layers:
            self.status.setText('Enable the Props layer first')
            return
        self.accept()
        v.insert([a],v.pos+v.basis()[0]*min(5,max(1,v.dist*.8))-a.center())
