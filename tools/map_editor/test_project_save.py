import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

from project_save import save_project


class ProjectSaveTests(unittest.TestCase):
    def setUp(self):
        self.root=Path(self.enterContext(TemporaryDirectory()))
        self.path=self.root/'original'/'pvp1.blackscene'
        self.local=self.root/'maps'
        self.data={'version':1,'edits':{'wall':{}}}

    def test_save_and_replace(self):
        for n in (1,2):
            self.data['version']=n
            self.assertEqual(save_project(self.path,self.data,self.local),self.path)
            self.assertEqual(json.loads(self.path.read_text()),self.data)
        self.assertEqual(list(self.path.parent.iterdir()),[self.path])

    def test_blocked_folder_recovers_without_overwriting_another_map(self):
        existing=self.local/self.path.name
        self.local.mkdir()
        existing.write_text('older')
        from project_save import NamedTemporaryFile
        def create(**args):
            if args['dir']==self.path.parent:raise FileNotFoundError('Blocked by Windows')
            return NamedTemporaryFile(**args)
        with patch('project_save.NamedTemporaryFile',side_effect=create):
            saved=save_project(self.path,self.data,self.local)
        self.assertEqual(saved.parent,self.local)
        self.assertEqual(existing.read_text(),'older')
        self.assertEqual(json.loads(saved.read_text()),self.data)
        self.assertEqual(save_project(saved,self.data,self.local),saved)

    def test_both_replacements_fail(self):
        self.path.parent.mkdir()
        self.path.write_text('original')
        with patch.object(Path,'replace',side_effect=PermissionError('Denied')):
            with self.assertRaisesRegex(OSError,'Recovery save also failed'):
                save_project(self.path,self.data,self.local)
        self.assertEqual(self.path.read_text(),'original')
        self.assertFalse(list(self.root.rglob('*.tmp')))
