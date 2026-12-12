cmake_minimum_required(VERSION 3.16)
project(qnx_llm_rt C CXX)

# Builds natively on Linux (stand-in backends) or for QNX 8.0 with
#   cmake -DCMAKE_TOOLCHAIN_FILE=cmake/qnx-x86_64.toolchain.cmake ...
#
# -DCT_LLAMA_DIR=/path/to/llama.cpp   build the real generator (otherwise --fake only)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(CT_LLAMA_DIR "" CACHE PATH "llama.cpp source tree (optional)")

if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
  set(CT_QNX ON)
  add_compile_definitions(_QNX_SOURCE)
  set(PLATFORM_SRC src/platform/platform_qnx.c)
  set(FRONTEND_SRC src/devllm/frontend_resmgr.c)
  set(CT_SYS_LIBS m)          # pthreads and resmgr live in libc on QNX
  set(CT_NET_LIBS socket)     # AF_UNIX support for llmcat
else()
  set(CT_QNX OFF)
  set(PLATFORM_SRC src/platform/platform_posix.c)
  set(FRONTEND_SRC src/devllm/frontend_sock.c)
  find_package(Threads REQUIRED)
  set(CT_SYS_LIBS Threads::Threads m)
  set(CT_NET_LIBS "")
endif()

add_compile_options($<$<COMPILE_LANGUAGE:C>:-Wall> $<$<COMPILE_LANGUAGE:C>:-Wextra>)

add_library(ct_platform STATIC ${PLATFORM_SRC})
target_link_libraries(ct_platform PUBLIC ${CT_SYS_LIBS})

add_library(ct_core STATIC src/devllm/devllm.c src/servo/arm.c src/servo/rtstats.c)
target_link_libraries(ct_core PUBLIC ${CT_SYS_LIBS})

# --- real-time servo loop ---
add_executable(rt_servo src/servo/rt_servo.c)
target_link_libraries(rt_servo ct_core ct_platform)

# --- /dev/llm server ---
add_executable(devllm src/devllm/devllm_main.c ${FRONTEND_SRC})
target_link_libraries(devllm ct_core ct_platform)

if(CT_LLAMA_DIR)
  set(LLAMA_BUILD_COMMON OFF CACHE BOOL "" FORCE)
  set(LLAMA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(LLAMA_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
  set(LLAMA_BUILD_SERVER OFF CACHE BOOL "" FORCE)
  set(LLAMA_CURL OFF CACHE BOOL "" FORCE)
  set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
  set(GGML_OPENMP OFF CACHE BOOL "" FORCE)   # plain pthreads: one code path for QNX and Linux
  set(GGML_NATIVE OFF CACHE BOOL "" FORCE)   # QEMU guest CPU != build host CPU
  add_subdirectory(${CT_LLAMA_DIR} llama EXCLUDE_FROM_ALL)
  add_library(ct_llm STATIC src/llm/llm_llama.cpp)
  target_link_libraries(ct_llm PUBLIC llama)
  target_compile_definitions(devllm PRIVATE CT_WITH_LLAMA)
  target_link_libraries(devllm ct_llm)
endif()

# --- client ---
add_executable(llmcat src/tools/llmcat.c)
target_link_libraries(llmcat ${CT_NET_LIBS})

# --- tests ---
enable_testing()
add_executable(test_core tests/test_core.c)
target_link_libraries(test_core ct_core ct_platform)
add_test(NAME test_core COMMAND test_core)

install(TARGETS rt_servo devllm llmcat test_core RUNTIME DESTINATION bin)
