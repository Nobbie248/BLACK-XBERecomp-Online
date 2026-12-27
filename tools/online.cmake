# Use the developer's local Epic C SDK. Do not vendor the SDK or credentials.
set(BLACK_EOS_SDK "$ENV{EOS_SDK_ROOT}" CACHE PATH "EOS SDK folder containing Include, Lib and Bin")
set(BLACK_EOS_CONFIG "$ENV{LOCALAPPDATA}" CACHE PATH "Folder containing BLCKONLINE.credentials.h")
set(eos_name EOSSDK-Win64-Shipping)
if(EXISTS "${BLACK_EOS_SDK}/Include/eos_sdk.h" AND EXISTS "${BLACK_EOS_CONFIG}/BLCKONLINE.credentials.h")
    set(black_eos_runtime "${BLACK_EOS_SDK}/Bin/${eos_name}.dll")
    set_property(SOURCE src/common/online.cpp APPEND PROPERTY INCLUDE_DIRECTORIES
        "${BLACK_EOS_SDK}/Include" "${BLACK_EOS_CONFIG}")
    set_property(SOURCE src/common/online.cpp APPEND PROPERTY COMPILE_DEFINITIONS BLACK_EOS)
    target_compile_definitions(Black PRIVATE BLACK_ONLINE)
    target_link_libraries(Black PRIVATE "${BLACK_EOS_SDK}/Lib/${eos_name}.lib" delayimp)
    target_link_options(Black PRIVATE "LINKER:/delayload:${eos_name}.dll")
    add_custom_command(TARGET Black POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${BLACK_EOS_SDK}/Bin/${eos_name}.dll" "$<TARGET_FILE_DIR:Black>" VERBATIM)
else()
    message(STATUS "EOS SDK or client settings unavailable. Building with LAN only.")
endif()
# The release packager must ignore stale DLLs in a LAN build.
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/eos-runtime.txt" CONTENT "@black_eos_runtime@" @ONLY)
