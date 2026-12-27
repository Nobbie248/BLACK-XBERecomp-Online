# Windows release integrity

Use a clean checkout, a trusted SDK and LLVM 20.1.8 for Windows x64. Run release.bat for the normal first-run compiler ZIP. Existing build directories reuse their CMake settings. To switch between LAN and Server, reconfigure CMake with the intended EOS settings before packaging.

## Release checks

- Compare the installer digest with the LLVM-20.1.8-win64.exe asset in the [LLVM release metadata](https://api.github.com/repos/llvm/llvm-project/releases/tags/llvmorg-20.1.8). The two release tool digests in tools/package_release.py came from extracting that installer. Review new versions before changing the pins.
- CMake records the locally compiled xbe_recomp.exe digest at link time. The build checks it before game code generation. BLACK.exe embeds the three tool digests and checks the tools before first-run compilation. The recompiler reference depends on the integrity of the build host and source checkout.
- The Server package requires a valid Epic Games signature and an exact match to the configured SDK runtime. The LAN package omits the runtime. The release excludes game assets, generated game DLLs, work files and personal settings.
- SHA256SUMS.txt covers the packaged files. Publish the ZIP digest through a trusted channel. Checksums in the ZIP alone cannot authenticate the publisher.

## Game code loading

Normal builds store a local DLL digest under %LOCALAPPDATA%/BLACK-XBERecomp/Code, keyed by the executable digest. The receipt survives compiler removal. A missing or mismatched receipt requires rebuilding with the original compiler package. Receipts are local integrity checks and assume a trusted Windows user profile.

For a compiler-free build, first build a trusted matching DLL. Keep that exact DLL. Configure CMake with -DBLACK_PORTABLE_SHA256:STRING=<64 hexadecimal digits> using its SHA-256 digest, then build only the Black target. Pair the resulting EXE with the original matching DLL. Rebuilding the DLL afterwards may change its digest. Reset the CMake option to an empty string before making regular packages. Never distribute local receipts.

The HLSL compatibility changes are applied to a generated build-directory copy. Leave sdk/runtime/gpu/shaders.cpp unchanged.

## Co-op update audit

Publish `BLACK.exe` and the matching signed `update.bin` together on [Nobbie248/BLACK-XBERecomp-Online Releases](https://github.com/Nobbie248/BLACK-XBERecomp-Online/releases). The game checks the latest stable release. Keep the existing signing key so installed clients can verify updates.

Use Python 3.11+ with cryptography installed. Package the matching build as out/BLACK.zip before running tools/sign_update.ps1. The signing step now checks the package before replacing out/update.bin. Keep the original published manifest for each version.

For a read-only check of v2, run `python tools/verify_update.py 2 out/BLACK.zip out/update.bin --exe out/build/release/BLACK.exe`. The manifest authenticates BLACK.exe only. Compare the printed ZIP hash with the published asset digest as a separate check. These checks do not establish malware status or provide Windows Authenticode signing.
