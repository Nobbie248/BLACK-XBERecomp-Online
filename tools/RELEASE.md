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

Publish only `BLACK.zip` on [Nobbie248/BLACK-XBERecomp-Online Releases](https://github.com/Nobbie248/BLACK-XBERecomp-Online/releases). The in-game updater reads the latest stable release. The revised V3 ZIP supports this format. The original V3 executable that fetched standalone files needs a one-time manual update.

1. Increment the internal version in `src/common/updates.cpp` for each new release. Run `release.bat` and copy its `BLACK-XBERecomp.zip` to `out/BLACK.zip`. The first link creates `compiler/BLACK.lib`. The second build sets `BLACK_EMBED_IMPORTS=1` to embed a snapshot in the EXE. Packaging compares that resource with the final import library.
2. Use Python 3.11+ with cryptography installed and run `tools/sign_update.ps1` under PowerShell 7 with the original signing key. The script audits the package, embeds the signed manifest and verifies the resulting ZIP. Keep `out/update.bin` locally.
3. Run `python tools/verify_update.py 14 out/BLACK.zip --exe out/build/release/BLACK.exe` with the appropriate internal version. Publish the verified ZIP unchanged. Recompressing or reordering entries breaks range updates.

V4.0.0 embeds the matching recompiler hook definitions alongside the import library. Test an EXE-only upgrade with an older compiler folder. After the rebuild, compare the work folder's `game.toml` and `host-imports.lib` against the release ZIP. The original `compiler/config/game.toml` should stay unchanged. Check that a second launch reuses the DLL.

The updater reads the first 179 bytes to check the signed version and requests the prefix through BLACK.exe on confirmation. Only BLACK.exe is authenticated and installed. From V3.0.4 the signed EXE carries its own import library. When rebuilding Black.dll, the game links against that copy in the compiler work folder. An older compiler/BLACK.lib can stay in place. Keep the other compiler files installed. V3.0.7 and newer Server releases also embed the matching EOS runtime in the signed EXE. On startup BLACK checks the local runtime and replaces missing or mismatched copies before the first EOS call. The package audit checks the embedded copy against the signed Epic DLL. The updater still transfers only the EXE. Keep it under the legacy 64 MiB size limit.

Test upgrades with an older compiler folder and EOS DLL. Check that the first launch restores the exact packaged runtime, that a second launch leaves it untouched, and that a locked mismatched DLL disables Server without blocking LAN or solo play. Changes to the compiler tools or other dependencies may still require a full package. The internal ZIP checksums alone do not authenticate the other files.
