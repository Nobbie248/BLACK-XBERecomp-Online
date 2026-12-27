# Record a local build outside the game directory. Do not ship this file.
file(SHA256 "${EXE}" exe_hash)
file(SHA256 "${DLL}" dll_hash)
set(dir "$ENV{LOCALAPPDATA}/BLACK-XBERecomp/Code")
file(MAKE_DIRECTORY "${dir}")
file(WRITE "${dir}/${exe_hash}.sha256" "${dll_hash}")
