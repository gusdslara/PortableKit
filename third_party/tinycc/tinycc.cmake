# TinyCC (libtcc): compiles a C corpus (psp_recomp --lang c) on the player's device.
#
# Builds the unmodified upstream source in source.zip as the shared library
# `tcc` (libtcc.so), LGPL-2.1-or-later. It stays a separate, replaceable
# shared object; see README.md in this folder.
#
# Include once per CMake project. Defines the target `tcc` and the variable
# PORTABLEKIT_TINYCC_TARGET (TinyCC's name for the code generator in use).

if(TARGET tcc)
    return()
endif()

set(PORTABLEKIT_TINYCC_DIR "${CMAKE_CURRENT_LIST_DIR}")
set(PORTABLEKIT_TINYCC_REV "43c7708b85681a2fd4451c8a541af4494a8919b2")
set(PORTABLEKIT_TINYCC_SHA256 "f660447b16d6e0efe27ba8a9122aa45ee950f84b574eeb8dd1e86bc8ad34c0ea")

file(SHA256 "${PORTABLEKIT_TINYCC_DIR}/source.zip" _portablekit_tinycc_sha)
if(NOT _portablekit_tinycc_sha STREQUAL PORTABLEKIT_TINYCC_SHA256)
    message(FATAL_ERROR "third_party/tinycc/source.zip: checksum mismatch")
endif()

set(PORTABLEKIT_TINYCC_EXTRACT "${CMAKE_BINARY_DIR}/tinycc-${PORTABLEKIT_TINYCC_REV}")
set(PORTABLEKIT_TINYCC_SOURCE "${PORTABLEKIT_TINYCC_EXTRACT}/tinycc-${PORTABLEKIT_TINYCC_REV}")
if(NOT EXISTS "${PORTABLEKIT_TINYCC_SOURCE}/libtcc.c")
    file(ARCHIVE_EXTRACT INPUT "${PORTABLEKIT_TINYCC_DIR}/source.zip"
         DESTINATION "${PORTABLEKIT_TINYCC_EXTRACT}")
endif()

# Target selection follows the binary being built, not the build machine.
if(ANDROID_ABI STREQUAL "arm64-v8a" OR
   (NOT ANDROID AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$"))
    set(PORTABLEKIT_TINYCC_TARGET "arm64")
    set(_portablekit_tinycc_defs "#define TCC_TARGET_ARM64 1")
elseif(ANDROID_ABI STREQUAL "armeabi-v7a")
    # Android armeabi-v7a: EABI, VFP registers, soft-float calling convention.
    set(PORTABLEKIT_TINYCC_TARGET "arm")
    set(_portablekit_tinycc_defs "#define TCC_TARGET_ARM 1\n#define TCC_ARM_EABI 1\n#define TCC_ARM_VFP 1")
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$" OR ANDROID_ABI STREQUAL "x86_64")
    set(PORTABLEKIT_TINYCC_TARGET "x86_64")
    set(_portablekit_tinycc_defs "#define TCC_TARGET_X86_64 1")
else()
    message(FATAL_ERROR "TinyCC: no code generator for ${CMAKE_SYSTEM_PROCESSOR} ${ANDROID_ABI}")
endif()
if(ANDROID)
    string(APPEND _portablekit_tinycc_defs "\n#define TCC_TARGET_ANDROID 1")
endif()

# Only in-memory linking and relocatable objects are used: no system
# headers, libraries, crt files, run-time backtraces or bounds checking.
set(PORTABLEKIT_TINYCC_CONFIG "${CMAKE_BINARY_DIR}/tinycc-config/config.h")
file(WRITE "${PORTABLEKIT_TINYCC_CONFIG}.in"
"#define TCC_VERSION \"0.9.28-43c7708\"
${_portablekit_tinycc_defs}
#define CONFIG_TCCDIR \"\"
#define CONFIG_TCC_SYSINCLUDEPATHS \"\"
#define CONFIG_TCC_LIBPATHS \"\"
#define CONFIG_TCC_CRTPREFIX \"\"
#define CONFIG_TCC_ELFINTERP \"\"
#define CONFIG_TCC_PREDEFS 1
#define CONFIG_TCC_BACKTRACE 0
#define CONFIG_TCC_BCHECK 0
")
configure_file("${PORTABLEKIT_TINYCC_CONFIG}.in" "${PORTABLEKIT_TINYCC_CONFIG}" COPYONLY)
# tccdefs_.h is upstream include/tccdefs.h converted to a C string by
# upstream conftest.c (-DC2STR); kept here so cross builds need no host tool.
configure_file("${PORTABLEKIT_TINYCC_DIR}/tccdefs_.h"
               "${CMAKE_BINARY_DIR}/tinycc-config/tccdefs_.h" COPYONLY)

add_library(tcc SHARED "${PORTABLEKIT_TINYCC_SOURCE}/libtcc.c")
target_include_directories(tcc
    PRIVATE "${CMAKE_BINARY_DIR}/tinycc-config" "${PORTABLEKIT_TINYCC_SOURCE}"
    PUBLIC "${PORTABLEKIT_TINYCC_SOURCE}")
target_compile_definitions(tcc PRIVATE ONE_SOURCE=1)
set_target_properties(tcc PROPERTIES
    C_VISIBILITY_PRESET default
    OUTPUT_NAME tcc)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(tcc PRIVATE -O2 -w -fno-strict-aliasing)
endif()
if(ANDROID)
    target_link_libraries(tcc PRIVATE dl m)
    target_link_options(tcc PRIVATE "-Wl,-z,max-page-size=16384")
elseif(UNIX)
    target_link_libraries(tcc PRIVATE ${CMAKE_DL_LIBS} m pthread)
endif()
