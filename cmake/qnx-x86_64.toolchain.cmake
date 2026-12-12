# CMake toolchain file for QNX SDP 8.0, x86_64 target (QEMU/KVM guest).
#
# STATUS: UNTESTED (no SDP installed when written). Use after
#   source ~/qnx800/qnxsdp-env.sh      # sets QNX_HOST and QNX_TARGET
#
#   cmake -B build-qnx -S . \
#     -DCMAKE_TOOLCHAIN_FILE=cmake/qnx-x86_64.toolchain.cmake \
#     -DCT_LLAMA_DIR=/path/to/llama.cpp
#
# qcc is QNX's compiler driver; -Vgcc_ntox86_64 selects the x86_64 GCC
# (CMake's QNX platform module passes it via CMAKE_<LANG>_COMPILER_TARGET).

set(CMAKE_SYSTEM_NAME QNX)
set(CMAKE_SYSTEM_VERSION 8.0.0)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

if(NOT DEFINED ENV{QNX_HOST} OR NOT DEFINED ENV{QNX_TARGET})
  message(FATAL_ERROR "QNX_HOST/QNX_TARGET not set: source qnxsdp-env.sh from the QNX SDP 8.0 install first")
endif()

set(QNX_HOST   "$ENV{QNX_HOST}")
set(QNX_TARGET "$ENV{QNX_TARGET}")

set(CMAKE_C_COMPILER   "${QNX_HOST}/usr/bin/qcc")
set(CMAKE_CXX_COMPILER "${QNX_HOST}/usr/bin/q++")
set(CMAKE_C_COMPILER_TARGET   gcc_ntox86_64)
set(CMAKE_CXX_COMPILER_TARGET gcc_ntox86_64_cxx)
set(CMAKE_AR     "${QNX_HOST}/usr/bin/ntox86_64-ar"     CACHE FILEPATH "")
set(CMAKE_RANLIB "${QNX_HOST}/usr/bin/ntox86_64-ranlib" CACHE FILEPATH "")
set(CMAKE_STRIP  "${QNX_HOST}/usr/bin/ntox86_64-strip"  CACHE FILEPATH "")

set(CMAKE_SYSROOT "${QNX_TARGET}")
set(CMAKE_FIND_ROOT_PATH "${QNX_TARGET}" "${QNX_TARGET}/x86_64")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# _QNX_SOURCE exposes the QNX extensions (ThreadCtl, resmgr, RMSK_*) alongside POSIX.
set(CMAKE_C_FLAGS_INIT   "-D_QNX_SOURCE")
set(CMAKE_CXX_FLAGS_INIT "-D_QNX_SOURCE")

# The QEMU guest gets `-cpu host` on a Ryzen 3900X (Zen 2): AVX2/FMA/F16C are safe.
# Keep GGML_NATIVE OFF (set in CMakeLists.txt) so the binary doesn't depend on the build host.
set(GGML_AVX2 ON CACHE BOOL "" FORCE)
set(GGML_FMA  ON CACHE BOOL "" FORCE)
set(GGML_F16C ON CACHE BOOL "" FORCE)
