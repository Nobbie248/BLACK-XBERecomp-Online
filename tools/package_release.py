"""Stage only known runtime files. Never archive a populated working directory."""
import ctypes
import hashlib
import os
import re
import subprocess
import sys
import zipfile
from pathlib import Path

# LLVM-20.1.8-win64.exe, GitHub release llvmorg-20.1.8
# Installer SHA256 3197846a2b19063687dd56e93e34cd941e3548d907f23a6131571321bdf9fe7b
LLVM = {
    'clang.exe': '57e32b1ea2456f12f97bf802453171bbff12d56b2c486b4eca0c75343c0cda2c',
    'lld-link.exe': '6590ac0122cd5e11fcd05cc9cd5b7ad01cb89961487b9b81c4330fb59abcb5d9',
}


def digest(path):
    h = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            h.update(block)
    return h.hexdigest()


def verify_tools(out):
    pins = re.findall(r'"([0-9a-f]{64})"', (out/'compiler_hashes.h').read_text())
    if len(pins) != 3:
        raise ValueError('Missing compiler build references')
    for name, pin in zip([*LLVM, 'xbe_recomp.exe'], pins):
        if digest(out/'compiler'/name) != pin or LLVM.get(name, pin) != pin:
            raise ValueError(f'Unverified compiler {name}. Check the SDK build and LLVM version.')


def verify_resource(exe, name, reference):
    # Read RCDATA as data only. Never run the game during packaging.
    api = ctypes.WinDLL('kernel32', use_last_error=True)
    ptr, text, dword = ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_uint32
    for fn, result, args in [
        (api.LoadLibraryExW, ptr, [text, ptr, dword]),
        (api.FindResourceW, ptr, [ptr, text, ptr]),
        (api.SizeofResource, dword, [ptr, ptr]),
        (api.LoadResource, ptr, [ptr, ptr]),
        (api.LockResource, ptr, [ptr]),
        (api.FreeLibrary, ctypes.c_int, [ptr]),
    ]:
        fn.restype, fn.argtypes = result, args
    module = api.LoadLibraryExW(str(exe.resolve()), None, 0x22)  # DATAFILE | IMAGE_RESOURCE
    if not module:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        resource = api.FindResourceW(module, name, 10)
        size = api.SizeofResource(module, resource) if resource else 0
        data = api.LockResource(api.LoadResource(module, resource)) if size else None
        if not data or ctypes.string_at(data, size) != reference.read_bytes():
            raise ValueError(f'Missing or stale embedded {reference.name}. Build both release passes.')
    finally:
        api.FreeLibrary(module)


def verify_imports(exe, library):
    verify_resource(exe, 'BLACK_IMPORTS', library)


def package(out, d3d, crt, dest):
    if re.search(r'^BLACK_PORTABLE_SHA256:STRING=.+$', (out/'CMakeCache.txt').read_text(), re.M):
        raise ValueError('A pinned portable build cannot be used for a first-run compiler package')
    verify_tools(out)
    verify_imports(out/'BLACK.exe', out/'compiler/BLACK.lib')
    verify_resource(out/'BLACK.exe', 'BLACK_HOOK_CONFIG', out/'compiler/config/game.toml')
    files = {'BLACK.exe': out/'BLACK.exe', d3d.name: d3d}
    for name in ('dxcompiler.dll', 'dxil.dll', 'FSR/license.txt'):
        files[name] = out/name
    files['THIRD_PARTY.txt'] = Path(__file__).resolve().parents[1]/'THIRD_PARTY.txt'
    shaders = [p for p in (out/'FSR/shaders').rglob('*') if p.suffix in ('.h', '.hlsl', '.hlsli')]
    if not shaders:
        raise ValueError('Missing FSR shaders')
    for path in shaders:
        files[path.relative_to(out).as_posix()] = path
    for lib in ('msvcp140.dll', 'vcruntime140.dll', 'vcruntime140_1.dll'):
        files[lib] = crt/lib
        if lib != 'vcruntime140_1.dll':
            files['compiler/'+lib] = crt/lib
    compiler = out/'compiler'
    for name in [*LLVM, 'xbe_recomp.exe', 'BLACK.lib', 'LLVM-LICENSE.txt', 'config/game.toml',
                 'include/cpu/x86_context.h', 'include/cpu/x86_ops.h']:
        files['compiler/'+name] = compiler/name
    sdk = Path((out/'sdk_dir.txt').read_text().strip())
    for source, prefix in [(sdk/'runtime/cpu/freestanding', 'include/freestanding'),
                           (sdk/'xdk', 'xdk')]:
        paths = list(source.glob('*/layout.toml' if prefix == 'xdk' else '*'))
        if not paths:
            raise ValueError(f'Missing SDK inputs in {source}')
        for path in paths:
            if path.is_file():
                name = prefix+'/'+path.relative_to(source).as_posix()
                if digest(compiler/name) != digest(path):
                    raise ValueError(f'Stale compiler input {name}')
                files['compiler/'+name] = compiler/name
    eos = (out/'eos-runtime.txt').read_text().strip()
    if eos:
        src = Path(eos)
        lib = out/src.name
        if digest(lib) != digest(src):
            raise ValueError('Epic runtime differs from the configured SDK')
        subprocess.run(['powershell.exe', '-NoProfile', '-NonInteractive', '-Command',
                        "$s=Get-AuthenticodeSignature -LiteralPath '" + str(lib.resolve()).replace("'", "''") +
                        "'; if($s.Status -ne 'Valid' -or $s.SignerCertificate.Subject -notmatch '^CN=Epic Games Inc\\.,'){exit 1}"],
                       check=True, env={k: v for k, v in os.environ.items() if k.upper() != 'PSMODULEPATH'})
        verify_resource(out/'BLACK.exe', 'BLACK_EOS_DLL', lib)
        files[src.name] = lib
    checksum = ''.join(f'{digest(path)}  {name}\n' for name, path in sorted(files.items()))
    temp = dest.with_suffix('.zip.tmp')
    with zipfile.ZipFile(temp, 'w', zipfile.ZIP_DEFLATED, compresslevel=3) as archive:
        archive.writestr('assets/', b'')
        for name, path in files.items():
            archive.write(path, name)
        archive.writestr('SHA256SUMS.txt', checksum)
    with zipfile.ZipFile(temp) as archive:
        for line in checksum.splitlines():
            expected, name = line.split('  ', 1)
            if hashlib.sha256(archive.read(name)).hexdigest() != expected:
                raise ValueError(f'Archive mismatch for {name}')
    temp.replace(dest)
    print(f'Created {dest} with {len(files)} verified files')


if __name__ == '__main__':
    package(*map(Path, sys.argv[1:]))
