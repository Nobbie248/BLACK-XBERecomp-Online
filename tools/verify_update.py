"""Read-only BLACK release audit. Never extract or execute the supplied files."""
import argparse
import hashlib
import io
from pathlib import Path
import struct
import zipfile

from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.asymmetric.utils import encode_dss_signature

# Public P-256 coordinates pinned independently of the downloaded EXE.
KEY = bytes([
    186,9,130,47,243,80,47,103,133,161,185,85,106,118,45,157,
    251,133,82,45,151,124,174,160,224,115,203,126,65,219,155,230,
    52,153,29,107,33,166,195,115,123,61,196,73,67,174,217,108,
    0,206,0,227,85,112,132,105,67,78,169,45,29,85,251,149])


def verify(archive, manifest, version, exe=None):
    if len(manifest) != 100:
        raise ValueError("Invalid manifest length")
    key = ec.EllipticCurvePublicKey.from_encoded_point(ec.SECP256R1(), b'\x04' + KEY)
    sig = encode_dss_signature(int.from_bytes(manifest[36:68], 'big'),
                               int.from_bytes(manifest[68:], 'big'))
    key.verify(sig, manifest[:36], ec.ECDSA(hashes.SHA256()))
    if struct.unpack_from('<I', manifest)[0] != version:
        raise ValueError("Release version mismatch")
    digest = manifest[4:36].hex()
    if exe and hashlib.sha256(exe.read_bytes()).hexdigest() != digest:
        raise ValueError("Standalone BLACK.exe differs from signed update")
    with zipfile.ZipFile(io.BytesIO(archive)) as z:
        names = z.namelist()
        if len(set(n.casefold() for n in names)) != len(names):
            raise ValueError("Duplicate archive path")
        if sum(f.file_size for f in z.infolist()) > 1024**3:
            raise ValueError("Unexpected archive size")
        for name in names:
            if (name.startswith('/') or '..' in name.split('/') or ':' in name or
                    chr(92) in name or name.lower().endswith(('.xbe', '.iso', '.credentials.h'))
                    or name.lower() == 'black.dll' or
                    (name.lower().startswith('assets/') and name != 'assets/')):
                raise ValueError("Unexpected archive path")
        entries = z.read('SHA256SUMS.txt').decode().splitlines()
        checks = {name: value for value, name in (line.split('  ', 1) for line in entries)}
        if len(checks) != len(entries) or set(checks) != set(names) - {'assets/', 'SHA256SUMS.txt'}:
            raise ValueError("Archive inventory mismatch")
        if checks.get('BLACK.exe') != digest:
            raise ValueError("Packaged BLACK.exe differs from signed update")
        for name, expected in checks.items():
            with z.open(name) as stream:
                if hashlib.file_digest(stream, 'sha256').hexdigest() != expected:
                    raise ValueError("Archive checksum mismatch")
    print(f'v{version} BLACK.exe SHA256 {digest}')
    print('ZIP SHA256', hashlib.sha256(archive).hexdigest())
    print('Verified signed EXE digest and internal ZIP checksums. Malware status unknown.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('version', type=int)
    parser.add_argument('zip', type=Path)
    parser.add_argument('manifest', type=Path)
    parser.add_argument('--exe', type=Path)
    args = parser.parse_args()
    verify(args.zip.read_bytes(), args.manifest.read_bytes(), args.version, args.exe)
