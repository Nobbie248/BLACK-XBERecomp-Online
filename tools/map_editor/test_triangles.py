"""Run with the desktop editor dependencies and extracted Veblensk data."""
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch
import numpy as np
from editor import start,LEVELS,Part,QFileDialog,QPoint,Qt,K,L,unit_copy
from PySide6.QtTest import QTest

class TriangleTests(unittest.TestCase):
    def test_local_indices(self):
        faces=np.array([[0,1,2],[1,2,3],[2,3,0]],dtype='i')
        a,b=[Part(name,'Props',np.zeros((4,3)),faces) for name in ('a','b')]
        a.set_removed([1])
        np.testing.assert_array_equal(a.faces,faces[[0,2]])
        np.testing.assert_array_equal(b.faces,faces)
        for bad in ([-1],[3],[0,1,2],[1.5],[True]):
            with self.assertRaises(ValueError):a.set_removed(bad)
        self.assertEqual(a.removed,{1})
        a.set_removed([])
        np.testing.assert_array_equal(a.faces,b.faces)

    @unittest.skipUnless((LEVELS/'level_00/Unit_01.bin').is_file(),'Veblensk missing')
    def test_select_cut_undo_save(self):
        app,w=start()
        self.addCleanup(w.hide)
        v=w.view
        w.play.setCurrentIndex(1)
        app.processEvents()
        v.pos=np.array([40.35,65.,-.15]);v.pitch=-.72;v.yaw=.78
        i=next(i for i,a in enumerate(v.parts) if a.name=='Surface 4585A0.005')
        a=v.parts[i]
        v.select({i,i+1})
        self.assertFalse(w.triangles.isEnabled())
        v.select({i})
        QTest.mouseClick(w.triangles,L)
        self.assertEqual(v.edit_mesh,i)
        def click(j):
            f,r,u=v.basis()
            d=a.vertices()[a.faces[j]].mean(0)-v.pos
            scale=v.height()/(2*np.tan(np.deg2rad(33))*(d@f))
            pt=QPoint(round(v.width()/2+scale*(d@r)),round(v.height()/2-scale*(d@u)))
            QTest.mouseClick(v,L,Qt.ShiftModifier,pt)
        click(15);click(16)
        self.assertEqual(v.face_ids,{15,16})
        QTest.keyClick(v,K.Key_X)
        self.assertEqual(a.removed,{15,16})
        QTest.keyClick(v,K.Key_Delete)
        self.assertFalse(a.hidden)
        v.face_ids={15};v.changed.emit()
        QTest.mouseClick(w.delete_button,L)
        self.assertEqual(a.removed,{15,16,17})
        QTest.keyClick(v,K.Key_Z,Qt.ControlModifier)
        self.assertEqual(a.removed,{15,16})
        QTest.keyClick(v,K.Key_Z,Qt.ControlModifier|Qt.ShiftModifier)
        self.assertEqual(a.removed,{15,16,17})
        QTest.keyClick(v,K.Key_Escape)
        self.assertIsNone(v.edit_mesh)
        with self.assertRaises(ValueError):unit_copy(w.source,v.parts)
        v.duplicate()
        copy=v.parts[-1]
        v.toggle_triangles()
        v.face_ids={0}
        v.cut_triangles()
        self.assertEqual(copy.removed,{0,15,16,17})
        self.assertEqual(a.removed,{15,16,17})
        v.toggle_triangles()
        # Until the asynchronous preview finishes, old corner colours
        # must not be applied to a mesh with a different set of faces.
        v.preview.baked[i]=(a.transform.copy(),np.ones((len(a.original_faces),3,3)),frozenset())
        v.preview.prepare(v)
        with TemporaryDirectory() as folder:
            w.file=Path(folder)/'cuts.blackscene'
            self.assertTrue(w.save())
            data=json.loads(w.file.read_text())
            w.load(w.source,data,w.file)
            by_name={obj.name:obj for obj in v.parts}
            for obj in (a,copy):
                other=by_name[obj.name]
                self.assertEqual(other.removed,obj.removed)
                np.testing.assert_array_equal(other.faces,obj.faces)
            v.select({i});v.toggle_triangles()
            QTest.mouseClick(w.restore_faces,L)
            self.assertFalse(v.parts[i].removed)
            self.assertEqual(by_name[copy.name].removed,copy.removed)
            v.history()
            objpath=Path(folder)/'cut.obj'
            with patch.object(QFileDialog,'getSaveFileName',return_value=(str(objpath),'')):
                w.export()
            groups=objpath.read_text().split('\no ')
            for obj in (a,copy):
                group=next(t for t in groups if t.startswith(obj.name.replace(' ','_')+'\n'))
                self.assertEqual(group.count('\nf '),len(obj.faces))
        self.assertEqual(v.parts[i].removed,a.removed)

if __name__=='__main__':unittest.main()
