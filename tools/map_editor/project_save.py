"""Atomic saves for local BLACK scene projects."""
import json
import os
from pathlib import Path
from tempfile import NamedTemporaryFile
from uuid import uuid4


def write_project(path,content):
    path.parent.mkdir(parents=True,exist_ok=True)
    tmp=None
    try:
        with NamedTemporaryFile(dir=path.parent,suffix='.tmp',delete=False) as stream:
            tmp=Path(stream.name)
            stream.write(content)
            stream.flush()
            os.fsync(stream.fileno())
        tmp.replace(path)
    finally:
        if tmp is not None:tmp.unlink(missing_ok=True)


def save_project(path,data,folder):
    content=json.dumps(data,indent=2).encode('utf-8')
    try:
        write_project(path,content)
    except OSError as original:
        # Never overwrite a same-named project when redirecting a failed save.
        recover=folder/f'{path.stem}-recovered-{uuid4().hex[:8]}.blackscene'
        try:
            write_project(recover,content)
        except OSError as failure:
            raise OSError(f'{original}\nRecovery save also failed: {failure}') from failure
        return recover
    return path
