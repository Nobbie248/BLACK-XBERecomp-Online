"""Editor-only regression checks using the user's extracted Veblensk unit."""
from types import SimpleNamespace
import unittest
import numpy as np
from scene import LEVELS,read
from lighting import Preview

class LightingTest(unittest.TestCase):
    def setUp(self):
        path=LEVELS/'level_00/Unit_01.bin'
        if not path.is_file():self.skipTest('Veblensk game data unavailable')
        self.v=SimpleNamespace(parts=read(path))
        self.preview=Preview()
        self.preview.reset(path)

    def change(self,name,point,radius):
        for lm,(pix,p,n,owner,inside) in self.preview.atlas.items():
            if lm not in self.preview.shadow_maps:continue
            index=next(i for i,a in enumerate(self.v.parts) if a.name==name)
            selected=(owner==index)&inside&(np.linalg.norm(p-point,axis=1)<radius)
            if selected.any():
                new=self.preview.shadow_maps[lm].reshape(-1,3)[pix[selected],0]
                old=self.preview.image(lm).reshape(-1,3)[pix[selected],0]
                return new.astype(int)-old
        self.fail('No changed receiver for '+name)

    def test_lift_wall_and_pavement(self):
        parts=[a for a in self.v.parts if a.name in {f'Surface 4585A0.{i:03}' for i in range(5,9)}]
        self.assertEqual(len(parts),4)
        for a in parts:a.transform[:3,3]=[-3.8,-1.2,0]
        self.preview.bake(self.v)
        self.assertGreater(self.change('Surface 3671F0.004',[45,69.4,-3],1).max(),30)
        self.assertGreater(self.change('Surface 44EB00.001',[44,68,-3.58],1).mean(),25)
        for a in parts:a.transform[:3,3]=0
        self.preview.bake(self.v)
        self.assertFalse(self.preview.shadow_maps)
        self.assertFalse(self.preview.baked)

    def test_bin_self_shadow(self):
        # Move the bin and lid as a group, matching the Veblensk edit.
        for a in self.v.parts:
            if a.name in {f'Surface 4585A0.{i:03}' for i in range(5,9)}:
                a.transform[:3,3]=[-1.16,-.79,0]
        i=next(i for i,a in enumerate(self.v.parts) if a.name=='Surface 4585A0.005')
        self.preview.bake(self.v)
        color=self.preview.baked[i][1].mean(axis=(1,2))*255
        floor=color[[19,20]]
        lid=color[[15,16]]
        np.testing.assert_allclose(floor,[13,23],atol=8)
        np.testing.assert_allclose(lid,[66,75],atol=12)

    def test_overhang_blocks_ambient(self):
        from sunlight import moved_lighting,scene
        floor=np.array([[[0,0,0],[1,0,0],[0,1,0]]],'f')
        roof=np.array([[[-2,-2,.1],[3,-2,.1],[3,3,.1]],
                       [[-2,-2,.1],[3,3,.1],[-2,3,.1]]],'f')
        part=SimpleNamespace(vertices=lambda:floor[0],faces=np.array([[0,1,2]]))
        def sample(tris):
            return moved_lighting([part],[0],scene(tris),True)[0]
        shut,dark=sample([floor,roof])
        opened,bright=sample([floor])
        self.assertLess(shut.max(),.1)
        self.assertGreater(opened.min(),.99)
        self.assertLess(dark.max(),bright.min()*.1)

    def test_open_road_does_not_gain_a_skylight_hotspot(self):
        # Removing the mid-block wall exposes the asphalt below its rubble.
        # The replacement light must stay in range of the surrounding street.
        for a in self.v.parts:
            if a.name in ('Surface 60A830.000','Surface 60B780.000',
                          'Surface 610AE0.019','Surface 617050.002','Surface 617050.003') or (
                          a.name.startswith('Surface 60E330.') and 1<=int(a.name[-3:])<=6):
                a.hidden=2
        self.preview.bake(self.v)
        lm=0x178300
        pix,p,n,owner,inside=self.preview.atlas[lm]
        road=inside&(n[:,2]>.98)&(np.abs(p[:,2]+3.69)<.05)
        area=road&(np.linalg.norm(p[:,:2]-[85.7,34.4],axis=1)<4)
        base=self.preview.image(lm).reshape(-1,3)[pix,0]
        result=self.preview.shadow_maps[lm].reshape(-1,3)[pix,0]
        self.assertLessEqual(int(result[area].max()),int(base[area].max())+5)
        patch=road&(np.linalg.norm(p[:,:2]-[84.11,35.70],axis=1)<.1)
        self.assertEqual(patch.sum(),1)
        self.assertGreater(result[patch].item(),base[patch].item())
        self.assertLess(result[patch].item(),120)

    def test_car_relocation(self):
        car=next(a for a in self.v.parts if a.name=='Prop A073E0')
        car.transform[1,3]-=5
        self.preview.bake(self.v)
        road='Surface 42B640.000'
        self.assertGreater(self.change(road,[16,46.7,-3.69],1).mean(),30)
        self.assertLess(self.change(road,[16,41.7,-3.69],1).mean(),-20)

if __name__=='__main__':unittest.main()
