"""Local Versus compiler tests. Never write to the installed test slot."""
import unittest
from arena import cut_strip, join_strip, np, spawn_text
from scene import strip


class ArenaTest(unittest.TestCase):
    def test_spawn_fallback(self):
        self.assertEqual(spawn_text([]),'')
        self.assertEqual(spawn_text([dict(category='Weapon'),dict(category='DM spawn',hidden=2)]),'')

    def test_transformed_spawn(self):
        pose=np.eye(4)
        pose[:3,3]=[.5,2,-1]
        marker=dict(category='DM spawn',origin=[3,5,6],matrix=pose.tolist())
        self.assertEqual(spawn_text([marker,dict(marker,origin=[0,0,0])]),'-3.5 5.0 7.0')
        with self.assertRaises(ValueError):
            spawn_text([dict(marker,origin=[float('nan'),0,0])])

    def test_strip_cuts_keep_winding(self):
        src=np.array([0,1,2,3,4,4,5,5,6,7,8,9],dtype='<u2')
        faces=strip(src,0,len(src))
        for bits in range(1<<len(faces)):
            removed={i for i in range(len(faces)) if bits&(1<<i)}
            result=cut_strip(src,removed)
            join_strip(result,[10,11,12])
            want=np.vstack((np.delete(faces,sorted(removed),axis=0),[10,11,12]))
            np.testing.assert_array_equal(strip(np.array(result,dtype='<u2'),0,len(result)),want)


class NativeMapTest(unittest.TestCase):
    def test_moved_wall_traces_and_lighting(self):
        from arena import LEVELS,UNIT,structure,u,bake_lighting,props
        from weapon_collision import weapon_collision,layout,decode,triangles,SCALE
        from lighting import Preview
        from sunlight import scene,trace
        path=LEVELS/UNIT
        if not path.is_file():self.skipTest('Veblensk game data unavailable')
        src=path.read_bytes()
        out=bytearray(src)
        parts=list(structure(src,u(src,4)))
        for a in parts:
            if a.name in {f'Surface 4585A0.{i:03}' for i in range(5,9)}:
                a.transform[:3,3]=[-3.8,-1.2,0]
        weapon_collision(src,out,parts)
        original=Preview()
        original.reset(path)
        uv=bake_lighting(out,parts+list(props(src)))
        self.assertEqual(len(uv),4)
        self.assertEqual(len(out),len(src))
        baked=Preview()
        baked.reset(path)
        baked.raw=out
        lm=next(a.material[0] for a in parts if a.name=='Surface 3671F0.004')
        self.assertGreater((baked.image(lm).astype(int)-original.image(lm)).max(),30)
        for a in parts:
            if a.name in uv:
                image=baked.image(a.material[0])
                x,y=(uv[a.name]*image.shape[:2][::-1]).astype(int).reshape(-1,2).T
                self.assertGreater(np.ptp(image[y,x,0]),0)
        def mesh(data):
            return scene([np.array([f for group in decode(data) for points,_ in group
                                    for f in triangles(points)],'f')/SCALE])
        # Probe both footprints, including the space directly above the pavement.
        old=mesh(src)
        new=mesh(out)
        for offset,near,far in ((0,old,new),(1,new,old)):
            samples=np.mgrid[44:46:.05,68:70:.05].reshape(2,-1).T
            origins=np.column_stack((-samples[:,0]+3.8*offset,np.full(len(samples),-1.),
                                     samples[:,1]-1.2*offset)).astype('f')
            down=np.array([0,-1,0],'f')
            self.assertGreater(np.count_nonzero(trace(far,origins,down)-trace(near,origins,down)>.4),30)
        # Every leaf must still be reachable and contained by the split planes.
        root,tree,table,n=layout(out)
        import struct
        leaves=list(decode(out))
        bounds={}
        visited=set()
        for i in reversed(range(n-1)):
            boxes=[]
            for side in range(2):
                x,y,j,axis,leaf=struct.unpack_from('<ffHBB',out,tree+24*i+12*side)
                if leaf==1:
                    visited.add(j)
                    v=np.array([pt for face,_ in leaves[j] for pt in face])/SCALE
                    box=np.array([v.min(0),v.max(0)])
                else:box=bounds[j]
                self.assertLessEqual(min(x,y),box[0,axis])
                self.assertGreaterEqual(max(x,y),box[1,axis])
                boxes.append(box)
            bounds[i]=np.stack([np.min(boxes,axis=(0,1)),np.max(boxes,axis=(0,1))])
        self.assertEqual(len(visited),n)
