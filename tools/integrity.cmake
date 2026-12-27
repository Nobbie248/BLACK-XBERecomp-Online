set(BLACK_PORTABLE_SHA256 "" CACHE STRING "SHA-256 of a trusted matching prebuilt Black.dll")
if(BLACK_PORTABLE_SHA256)
    string(LENGTH "${BLACK_PORTABLE_SHA256}" pin_length)
    if(NOT pin_length EQUAL 64 OR NOT BLACK_PORTABLE_SHA256 MATCHES "^[a-fA-F0-9]+$")
        message(FATAL_ERROR "Invalid BLACK_PORTABLE_SHA256")
    endif()
endif()
string(TOLOWER "${BLACK_PORTABLE_SHA256}" dll_pin)
set_property(SOURCE src/app/game_code.cpp APPEND PROPERTY COMPILE_DEFINITIONS BLACK_DLL_PIN="${dll_pin}")
target_link_libraries(Black PRIVATE bcrypt shell32)
set(tool_header "${CMAKE_CURRENT_BINARY_DIR}/compiler_hashes.h")
# Anchor the locally built tool at link time. An incremental build must not
# silently bless a replacement dropped into the release folder.
add_custom_command(TARGET xbe_recomp POST_BUILD
    COMMAND "${CMAKE_COMMAND}" "-DRECOMP=$<TARGET_FILE:xbe_recomp>" "-DWRITE_REFERENCE=ON"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/hash_compiler.cmake" VERBATIM)
add_custom_target(black_tool_hashes
    COMMAND "${CMAKE_COMMAND}" "-DBIN=${XBE_LLVM_BIN}" "-DRECOMP=$<TARGET_FILE:xbe_recomp>"
            "-DHEADER=${tool_header}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/hash_compiler.cmake"
    BYPRODUCTS "${tool_header}" VERBATIM)
add_dependencies(black_tool_hashes xbe_recomp)
add_dependencies(Black black_tool_hashes)
add_dependencies(recompile_Black black_tool_hashes)
target_include_directories(Black PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
add_custom_command(TARGET Black_code POST_BUILD
    COMMAND "${CMAKE_COMMAND}" "-DEXE=$<TARGET_FILE:Black>" "-DDLL=$<TARGET_FILE:Black_code>"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/local_receipt.cmake" VERBATIM)
