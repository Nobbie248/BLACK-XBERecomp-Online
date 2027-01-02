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
    def window(self):
        from editor import QApplication,Editor
        self.enterContext(patch('editor.QMessageBox.warning',side_effect=lambda w,t,m:self.fail(t+' '+m)))
        app=QApplication.instance()
        if app is None:app,w=start()
        else:w=Editor();w.showMaximized()
        self.addCleanup(w.hide)
        return app,w

    @unittest.skipUnless((LEVELS/'level_00/Unit_01.bin').is_file(),'Veblensk missing')
    def test_flip_mirror_and_convert(self):
        from arena import compile_arena
        from scene import structure,u,BASIS
        app,w=self.window()
        v=w.view
        w.play.setCurrentIndex(1)
        app.processEvents()
        i=next(i for i,a in enumerate(v.parts) if a.name=='Surface 4585A0.005')
        a=v.parts[i]
        v.select({i});v.toggle_triangles()
        orig=a.original_faces.copy()
        uv=a.uv.copy()
        v.face_ids={0};v.cut_triangles()
        v.face_ids={1};v.changed.emit()
        QTest.keyClick(v,K.Key_N)
        np.testing.assert_array_equal(a.faces[1],orig[2,::-1])
        self.assertEqual(a.flipped,{2})
        QTest.mouseClick(w.mirror_u,L)
        QTest.keyClick(v,K.Key_V)
        corners=uv[orig[2,::-1]].copy()
        corners[:,:2]=corners[:,:2].min(0)+corners[:,:2].max(0)-corners[:,:2]
        np.testing.assert_allclose(a.face_uv()[1],corners,atol=1e-6)
        np.testing.assert_array_equal(a.face_uv()[0],uv[orig[1]])
        np.testing.assert_array_equal(a.original_faces,orig)
        np.testing.assert_array_equal(a.uv,uv)
        v.history();v.history();self.assertFalse(a.uv_edits)
        v.history();self.assertFalse(a.flipped)
        v.history(True);v.history(True);v.history(True)
        QTest.keyClick(v,K.Key_Escape)
        before=w.snapshot()
        QTest.mouseClick(w.to_collision,L)
        self.assertTrue(v.collision_edit)
        self.assertFalse(a.hidden)
        clone=v.parts[-1]
        self.assertEqual(v.selected,{len(v.parts)-1})
        np.testing.assert_allclose(clone.points[clone.faces],a.vertices()[a.faces],atol=1e-5)
        v.history();self.assertEqual(w.snapshot(),before)
        v.history(True)
        with TemporaryDirectory() as folder:
            w.file=Path(folder)/'flip.blackscene'
            self.assertTrue(w.save())
            data=json.loads(w.file.read_text())
            w.load(w.source,data,w.file)
            other=v.parts[i]
            np.testing.assert_array_equal(other.faces,a.faces)
            np.testing.assert_array_equal(other.face_uv(),a.face_uv())
            dest=Path(folder)/'test.bin'
            compile_arena(data,dest)
            b=dest.read_bytes()
            root=u(b,4)
            original=w.source.read_bytes()
            self.assertEqual(u(b,root+40),u(original,root+40)+len(clone.faces))
            tree=root+u(b,root+60)
            nodes=np.ndarray((u(b,tree+4),8),'<i4',b,tree+u(b,tree))
            ids=[i for row in nodes for size,j in row[2:6].reshape(2,2) for i in range(j,j+size)]
            self.assertEqual(sorted(ids),list(range(u(b,root+40))))
            vertices=np.ndarray((u(b,root+48),4),'<f4',b,root+u(b,root+56))
            faces=np.ndarray((u(b,root+40),4),'<u4',b,root+u(b,root+52))
            np.testing.assert_allclose(vertices[faces[-len(clone.faces):,:3],:3]@BASIS,
                                       clone.points[clone.faces],atol=1e-5)
            # Match the flipped face in the repacked strip by position, then
            # check both diffuse UVs and the untouched lightmap.
            target=a.vertices()[a.faces[1]]
            matches=[]
            for part in structure(b,root):
                tri=part.points[part.faces]
                hits=np.flatnonzero(np.max(abs(tri-target),axis=(1,2))<1e-5)
                for row in hits:matches.append(part.face_uv()[row])
            self.assertEqual(len(matches),1)
            np.testing.assert_allclose(matches[0],corners,atol=1e-6)

    @unittest.skipUnless((LEVELS/'level_00/Unit_01.bin').is_file(),'Veblensk missing')
    def test_replace_selection_with_collision(self):
        app,w=self.window()
        v=w.view
        ids=[next(i for i in v.spans if v.parts[i].kind==kind) for kind in ('Structure','Props')]
        v.parts[ids[1]].transform[1,3]+=1.5
        v.select(ids)
        before=w.snapshot()
        w.keep_mesh.setChecked(False)
        QTest.mouseClick(w.to_collision,L)
        self.assertEqual(len(v.selected),2)
        for i,j in zip(ids,sorted(v.selected)):
            a,c=v.parts[i],v.parts[j]
            self.assertEqual(a.hidden,2)
            self.assertEqual(c.kind,'Collision')
            self.assertEqual(c.collision_type(),'Collision')
            np.testing.assert_allclose(c.points[c.faces],a.vertices()[a.faces],atol=1e-5)
        after=w.snapshot()
        v.history();self.assertEqual(w.snapshot(),before)
        v.history(True);self.assertEqual(w.snapshot(),after)

    @unittest.skipUnless((LEVELS/'level_00/Unit_01.bin').is_file(),'Veblensk missing')
    def test_vertex_fill(self):
        from scene import BASIS
        from arena import compile_arena
        from playtest import triangles
        app,w=self.window()
        v=w.view
        w.play.setCurrentIndex(1)
        QTest.mouseClick(w.collision_button,L)
        w.collision_types.setCurrentIndex(1)
        # Free two game collision slots. Select the edges of separate shapes.
        i=next(i for i in v.spans if len(v.draw_faces[i])==2)
        v.select({i});v.delete_selected()
        with TemporaryDirectory() as folder:
            w.file=Path(folder)/'filled.blackscene'
            v.pos=np.array([0.,0.,100.]);v.yaw=v.pitch=0.
            loop=np.array([[-1,4,99],[1,4,99],[1,4,101],[-1,4,101]])
            for a,b,x in ((0,3,-2),(1,2,2)):
                points=np.array([loop[a],loop[b],[x,4,100]])
                obj=Part('side','Collision',points@BASIS,[[0,1,2]])
                v.insert([obj],collision=True)
            before=w.snapshot()
            QTest.mouseClick(w.vertex_button,L)
            self.assertTrue(v.vertex_mode)
            app.processEvents()
            scale=v.height()/(2*np.tan(np.deg2rad(33))*4)
            for x,y,z in loop:
                pt=QPoint(round(v.width()/2+scale*x),round(v.height()/2-scale*(z-100)))
                QTest.mouseClick(v,L,Qt.NoModifier,pt)
            np.testing.assert_array_equal(v.corners,loop)
            self.assertTrue(w.fill_button.isEnabled())
            QTest.keyClick(v,K.Key_F)
            face=v.parts[-1]
            self.assertEqual(len(face.faces),2)
            self.assertEqual(v.selected,{len(v.parts)-1})
            np.testing.assert_array_equal(face.points,loop)
            self.assertEqual(len(triangles([face],True)),2)
            QTest.keyClick(v,K.Key_Z,Qt.ControlModifier)
            self.assertEqual(w.snapshot(),before)
            QTest.keyClick(v,K.Key_Z,Qt.ControlModifier|Qt.ShiftModifier)
            QTest.keyClick(v,K.Key_Escape)
            self.assertFalse(v.vertex_mode)
            self.assertTrue(w.save())
            data=json.loads(w.file.read_text())
            w.load(w.source,data,w.file)
            np.testing.assert_array_equal(v.parts[-1].points,loop)
            np.testing.assert_array_equal(v.parts[-1].faces,face.faces)
            # Empty space above the map keeps mouse picking deterministic.
            # Only the new face should consume the two freed slots.
            for key in list(data['edits']):
                if key.startswith('Copy ') and key!=face.name:del data['edits'][key]
            dest=Path(folder)/'test.bin'
            compile_arena(data,dest)
            from scene import u
            b=dest.read_bytes()
            root=u(b,4)
            vertices=np.ndarray((u(b,root+48),4),'<f4',b,root+u(b,root+56))
            faces=np.ndarray((u(b,root+40),4),'<u4',b,root+u(b,root+52))
            exported=vertices[faces[:,:3],:3]@BASIS
            for tri in face.points[face.faces]:
                self.assertEqual(np.all(exported==tri,axis=(1,2)).sum(),1)

    @unittest.skipUnless((LEVELS/'level_00/Unit_01.bin').is_file(),'Veblensk missing')
    def test_collision_editor(self):
        app,w=self.window()
        v=w.view
        w.play.setCurrentIndex(1)
        app.processEvents()
        before=w.snapshot()
        QTest.mouseClick(w.collision_button,L)
        self.assertTrue(v.collision_edit)
        w.collision_types.setCurrentIndex(w.collision_types.findData('Collision'))
        count=len(v.xyz)
        total=0
        for j in range(7,w.collision_types.count()):
            w.collision_types.setCurrentIndex(j)
            total+=len(v.xyz)
        self.assertEqual(count,total)
        w.collision_types.setCurrentIndex(1)
        i=next(i for i in v.spans if len(v.draw_faces[i])==1)
        v.select({i})
        QTest.mouseClick(w.triangles,L)
        self.assertEqual(v.edit_mesh,i)
        v.face_ids={0}
        QTest.keyClick(v,K.Key_X)
        self.assertNotIn(i,v.spans)
        v.history();self.assertIn(i,v.spans)
        v.history(True);self.assertNotIn(i,v.spans)
        QTest.mouseClick(w.removed_check,L)
        self.assertEqual(set(v.spans),{i})
        v.select({i})
        QTest.mouseClick(w.delete_button,L)
        self.assertEqual(w.snapshot(),before)
        QTest.mouseClick(w.removed_check,L)
        v.select({i});v.delete_selected()
        w.collision_types.setCurrentIndex(w.collision_types.findData('Props'))
        j=next(iter(v.spans))
        prop=v.parts[j]
        initial=prop.vertices()
        v.select({j})
        w.xyz[0].setValue(prop.center()[0]+1)
        w.apply_coord(0)
        np.testing.assert_array_equal(prop.vertices(),initial)
        np.testing.assert_allclose(prop.vertices(True),initial+[1,0,0],atol=.00051)
        QTest.mouseClick(w.reset_pose,L)
        self.assertIsNone(prop.collision_offset)
        v.history()
        v.toggle_triangles();v.face_ids={0};v.cut_triangles()
        self.assertEqual(prop.collision_removed,{0})
        self.assertFalse(prop.removed)
        with TemporaryDirectory() as folder:
            w.file=Path(folder)/'collision.blackscene'
            self.assertTrue(w.save())
            data=json.loads(w.file.read_text())
            w.load(w.source,data,w.file)
            self.assertFalse(v.collision_edit)
            self.assertEqual(v.parts[i].collision_removed,{0})
            self.assertEqual(v.parts[j].collision_removed,{0})
            np.testing.assert_allclose(v.parts[j].vertices(True),prop.vertices(True))
            np.testing.assert_array_equal(v.parts[j].vertices(),initial)

    @unittest.skipUnless((LEVELS/'level_00/Unit_01.bin').is_file(),'Veblensk missing')
    def test_collision_clipboard(self):
        app,w=self.window()
        v=w.view
        w.play.setCurrentIndex(1)
        app.processEvents()
        QTest.mouseClick(w.collision_button,L)
        i=next(i for i in v.spans if v.parts[i].name=='Collision 00852')
        a=v.parts[i]
        before=w.snapshot()
        v.select({i});v.toggle_triangles()
        v.face_ids={1};v.changed.emit()
        QTest.keyClick(v,K.Key_C,Qt.ControlModifier)
        self.assertTrue(w.paste_collision.isEnabled())
        QTest.keyClick(v,K.Key_V,Qt.ControlModifier)
        j=len(v.parts)-1
        self.assertEqual(v.selected,{j})
        self.assertIsNone(v.edit_mesh)
        self.assertFalse(v.mode)
        copy=v.parts[j]
        self.assertEqual(copy.collision_source,'Collision')
        self.assertEqual(len(copy.faces),1)
        np.testing.assert_array_equal(copy.collision_tags,a.collision_tags[[1]])
        np.testing.assert_allclose(copy.center(),v.pos+v.basis()[0]*min(6,max(1,v.dist)))
        v.history();self.assertEqual(before,w.snapshot())
        v.history(True);self.assertEqual(v.selected,{j})
        v.select({i});v.delete_selected()
        QTest.mouseClick(w.removed_check,L)
        v.select({i})
        QTest.mouseClick(w.copy_collision,L)
        QTest.mouseClick(w.paste_collision,L)
        self.assertFalse(v.removed_view or w.removed_check.isChecked())
        self.assertFalse(v.parts[-1].collision_removed)
        self.assertEqual(a.collision_removed,{0,1})
        self.assertEqual(len(v.parts[-1].faces),2)
        # Copy an offset prop and glass together without cloning either visual.
        ids=[next(i for i in v.spans if v.parts[i].kind==kind) for kind in ('Props','Glass')]
        prop=v.parts[ids[0]]
        m=prop.transform.copy();m[0,3]+=1
        prop.set_pose(m,True)
        v.build();v.select(ids)
        QTest.keyClick(v,K.Key_D,Qt.ShiftModifier)
        self.assertEqual(len(v.selected),2)
        self.assertFalse(v.mode)
        for original,k in zip(sorted(ids),sorted(v.selected)):
            src=v.parts[original];dst=v.parts[k]
            self.assertEqual(dst.kind,'Collision')
            self.assertFalse(hasattr(dst,'material'))
            self.assertEqual(dst.collision_source,src.kind)
            np.testing.assert_allclose(dst.vertices()[dst.faces],src.vertices(True)[src.faces],atol=2e-5)
        v.copy_selected()
        w.collision_types.setCurrentIndex(1)
        v.paste()
        self.assertEqual(v.collision_filter,'All')
        self.assertEqual(len(v.selected),2)
        self.assertTrue(v.selected.issubset(v.spans))
        with TemporaryDirectory() as folder:
            w.file=Path(folder)/'clipboard.blackscene'
            self.assertTrue(w.save())
            saved=w.snapshot()
            w.load(w.source,json.loads(w.file.read_text()),w.file)
            self.assertEqual(json.loads(w.snapshot()),json.loads(saved))
            self.assertNotIn(j,v.spans)
            self.assertEqual(v.parts[j].collision_source,'Collision')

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
        app,w=self.window()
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
