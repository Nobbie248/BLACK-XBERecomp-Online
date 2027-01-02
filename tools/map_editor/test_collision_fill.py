import unittest
import numpy as np
from collision_fill import make_face


class FillTest(unittest.TestCase):
    def test_concave_and_reversed(self):
        points=[[0,0,1],[2,0,1],[1,.5,1],[2,2,1],[0,2,1]]
        for loop in (points,points[::-1]):
            face=make_face(loop,[0,0,2],0x20000000,np.empty((0,3,3)))
            self.assertTrue((face.collision_tags==0x20000000).all())
            a,b,c=face.points[face.faces].transpose(1,0,2)
            normals=np.cross(b-a,c-a)
            self.assertTrue((normals[:,2]>0).all())
            self.assertAlmostEqual(normals[:,2].sum()/2,3.)

    def test_reject_invalid_faces(self):
        line=[[0,0,0],[1,0,0],[2,0,0]]
        crossed=[[0,0,0],[0,1,0],[2,0,0],[2,2,0]]
        for points in (line[:2],line,crossed):
            with self.assertRaises(ValueError):
                make_face(points,[0,0,1],0,np.empty((0,3,3)))
        with self.assertRaises(ValueError):
            make_face(crossed[:3],[0,0,1],0,np.array([crossed[2::-1]]))
