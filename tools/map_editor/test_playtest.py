"""Geometry, spawn and pickup checks for the editor walk test."""
import unittest
import numpy as np
from scene import Part,BASIS
from gameplay import marker
from playtest import Walk,RADIUS

def quad(vertices,kind='Structure'):
    return Part('Panel',kind,np.array(vertices)@BASIS,[[0,1,2],[0,2,3]])

def floor(z=0,y=-10,kind='Structure'):
    return quad([[-10,y,z],[10,y,z],[10,10,z],[-10,10,z]],kind)

def wall(y):
    return quad([[-3,y,0],[3,y,0],[3,y,3],[-3,y,3]])

def item(name,point,category=None):
    return marker(name,np.array(point,dtype=float),'Versus',category or name)

def start(parts):
    return Walk([floor(),item('DM spawn',[0,0,0])]+parts,True,np.array([0.,0.,1.6]),np.array([0.,0.,-1.]),0.)

class WalkTests(unittest.TestCase):
    def test_wall_and_slide(self):
        w=start([wall(1)])
        w.move(np.array([1.,2.]),.08)
        self.assertTrue(w.blocked)
        self.assertAlmostEqual(w.feet[0],1.)
        self.assertLessEqual(w.feet[1],1-RADIUS+.001)
        self.assertGreater(w.feet[1],.5)

    def test_step_crouch_and_ceiling(self):
        w=start([floor(.25,1),floor(1.7,2)])
        w.move(np.array([0.,1.]),.1)
        self.assertAlmostEqual(w.feet[2],.25)
        w.move(np.array([0.,2.]),.1)
        self.assertTrue(w.blocked)
        w.move(np.array([0.,2.]),.1,True)
        self.assertGreater(w.feet[1],2)
        w.move(np.zeros(2),.1)
        self.assertTrue(w.crouch)
        w.move(np.array([0.,-2.]),.1)
        w.move(np.zeros(2),.1)
        self.assertFalse(w.crouch)

    def test_pickups_and_occlusion(self):
        weapon=item('Weapon 9',[.3,0,0],'Weapon')
        pack=item('Health pack',[-.5,0,0])
        w=start([wall(.7),weapon,pack,item('Ammo',[0,1,0])])
        w.pickups(True);w.pickups(True);w.pickups(True)
        self.assertEqual(w.weapon,'Weapon 9')
        self.assertEqual(w.inventory,{'Health pack':1})
        self.assertEqual(len(w.collected),2)
        self.assertFalse(pack.hidden or weapon.hidden)
        w.reset()
        self.assertFalse(w.collected or w.inventory or w.weapon)

    def test_cut_vs_collision_layer(self):
        panel=wall(1)
        panel.set_removed([1])
        solid=wall(1);solid.kind='Collision'
        w=start([panel,solid,floor(kind='Collision')])
        # The lower left corner is clear of the remaining diagonal.
        w.feet[0]=-2.8
        w.move(np.array([0.,2.]),.1)
        self.assertAlmostEqual(w.feet[1],2.)
        w.switch_layer();w.reset()
        self.assertTrue(w.layer)
        w.feet[0]=-2.8
        w.move(np.array([0.,2.]),.1)
        self.assertTrue(w.blocked)

    def test_unsaved_transform_and_campaign_items(self):
        panel=wall(1)
        panel.transform[0,3]=8
        campaign=marker('Ammo 7 ABC',np.array([0.,2.2,0.]),'Campaign','Pickup')
        w=start([panel,campaign])
        w.move(np.array([0.,2.]),.1)
        self.assertAlmostEqual(w.feet[1],2.)
        w.pickups(True)
        self.assertFalse(w.collected)
        w.source_campaign=True
        w.pickups(True)
        self.assertEqual(w.inventory,{'Ammo':1})
        np.testing.assert_array_equal(panel.transform[:3,3],[8.,0.,0.])

    def test_collision_is_independent(self):
        for kind in ('Glass','Props','Structure','Collision'):
            panel=wall(1);panel.kind=kind
            original=panel.vertices()
            pose=np.eye(4);pose[0,3]=8
            panel.set_pose(pose,True)
            if kind!='Collision':np.testing.assert_array_equal(panel.vertices(),original)
            np.testing.assert_allclose(panel.vertices(True),original+[8,0,0])
            panel.set_pose(np.eye(4),True)
            self.assertIsNone(panel.collision_offset)
            panel.set_collision_removed([1])
            np.testing.assert_array_equal(panel.collider_ids(),[0])
            self.assertEqual(len(panel.faces),2)
            panel.set_collision_removed([0,1])
            for bad in ([-1],[2],[True],[0.1]):
                with self.assertRaises(ValueError):panel.set_collision_removed(bad)
            w=start([panel,floor(kind='Collision')])
            if kind=='Collision':w.switch_layer()
            w.move(np.array([0.,2.]),.1)
            self.assertAlmostEqual(w.feet[1],2.)

    def test_pasted_collision_in_both_previews(self):
        source=wall(5);source.kind='Props'
        copy=source.copy_collider(source.collider_ids())
        copy.transform[1,3]=-4
        w=start([source,copy,floor(kind='Collision')])
        for layer in (False,True):
            if layer:w.switch_layer();w.reset()
            self.assertEqual(w.layer,layer)
            w.move(np.array([0.,2.]),.1)
            self.assertTrue(w.blocked)
        copy.set_collision_removed([0,1])
        self.assertFalse(source.collision_removed)
        for category in ('Kill volume','Blocker'):
            source=item(category,[0,4,0])
            clone=source.copy_collider(source.collider_ids())
            clone.transform[1,3]-=2
            self.assertEqual(clone.category,category)
            np.testing.assert_array_equal(source.center(),[0,4,0])
            w=start([source,clone])
            w.move(np.array([0.,2.]),.1)
            if category=='Kill volume':self.assertIn('Out of bounds',w.message)
            else:self.assertTrue(w.blocked)

    def test_collision_flags_and_volumes(self):
        panel=wall(1);panel.kind='Collision'
        panel.collision_tags=np.array([0,7])
        panel.set_collision_removed([0])
        np.testing.assert_array_equal(panel.collider_ids(True,0),[0])
        np.testing.assert_array_equal(panel.collider_ids(False,7),[1])
        for category in ('Blocker','Kill volume'):
            volume=item(category,[0,2,0])
            if category=='Kill volume':
                with self.assertRaises(ValueError):volume.set_collision_removed([1])
            volume.set_collision_removed(list(range(len(volume.faces))))
            w=start([volume])
            w.move(np.array([0.,2.]),.1)
            self.assertAlmostEqual(w.feet[1],2.)
            self.assertFalse(w.in_kill_volume())

    def test_spawn_blocker_and_kill_volume(self):
        w=start([item('Blocker',[0,2,0]),item('Red team spawn',[4,0,0]),
                 item('Kill volume',[4,2,0])])
        w.move(np.array([0.,2.]),.1)
        self.assertTrue(w.blocked)
        w.reset(True)
        self.assertAlmostEqual(w.feet[0],4.)
        w.move(np.array([0.,2.]),.1)
        self.assertAlmostEqual(w.feet[1],0.)
        self.assertIn('Out of bounds',w.message)

if __name__=='__main__':unittest.main()
