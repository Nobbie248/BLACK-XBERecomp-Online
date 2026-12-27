file(SHA256 "${RECOMP}" recomp)
if(WRITE_REFERENCE)
    file(WRITE "${RECOMP}.sha256" "${recomp}")
    return()
endif()
file(READ "${RECOMP}.sha256" expected)
if(NOT recomp STREQUAL expected)
    message(FATAL_ERROR "Recompiler differs from its link-time digest. Rebuild xbe_recomp from trusted sources.")
endif()
file(SHA256 "${BIN}/clang.exe" clang)
file(SHA256 "${BIN}/lld-link.exe" linker)
file(CONFIGURE OUTPUT "${HEADER}" CONTENT [=[
constexpr const char* compilerHashes[] = {"@clang@", "@linker@", "@recomp@"};
]=] @ONLY)
