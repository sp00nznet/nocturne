# =============================================================================
# Nocturne (Terminal Reality, 1999; v1.0 from the CD) - static recompilation
# host (32-bit, MSVC or clang-cl x86, on pcrecomp's runtime/native32)
#
#   py -3 tools/catalog.py && py -3 run_lift.py
#   build.cmd                # vcvarsall amd64_x86 + CMake + Ninja -> build/nocturne_recomp.exe
#   build\nocturne_recomp.exe --run
# =============================================================================
cmake_minimum_required(VERSION 3.20)
# The C runtime linked in: a test VM has no 32-bit VC++ redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
project(nocturne_recomp C)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "the host must be 32-bit: use build.cmd (vcvarsall amd64_x86)")
endif()
if(NOT MSVC)
  message(FATAL_ERROR "runtime/native32 is MSVC x86 inline assembly (MSVC or clang-cl)")
endif()
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

set(PCRECOMP "${CMAKE_SOURCE_DIR}/../pcrecomp" CACHE PATH "pcrecomp checkout")
include(${PCRECOMP}/cmake/pcrecomp_gen.cmake)
include(${PCRECOMP}/cmake/pcrecomp_present.cmake)

add_executable(nocturne_recomp
  src/runtime/host.c
  src/runtime/ddraw.c
  src/runtime/renderer.c
  src/runtime/sound.c
  ${PCRECOMP}/runtime/native32/native32.c
  ${PCRECOMP}/runtime/native32/modules32.c
  ${PCRECOMP}/runtime/recomp32/image_loader.c
  ${PCRECOMP}/runtime/recomp32/recomp_trace.c
)
# The generated C at /Od (-DPCRECOMP_GEN_OPT=ON for /O2).
pcrecomp_gen_sources(nocturne_recomp)
# The window: the shared presenter (Direct3D 11, the F10 menu, the ini).
pcrecomp_present(nocturne_recomp)
target_include_directories(nocturne_recomp PRIVATE
  src/runtime src/recomp/gen ${PCRECOMP}/runtime ${PCRECOMP}/runtime/native32 ${PCRECOMP}/runtime/recomp32)
target_compile_definitions(nocturne_recomp PRIVATE RECOMP_RETADDR=0u _CRT_SECURE_NO_WARNINGS
                                                   RECOMP_FLAT_MEMORY RECOMP_LOCAL_REGS)
# Linked high and not relocatable, so the guest's 0x00400000..0x02A20000 is
# free (held from process start by native32_hold_image). /NXCOMPAT is
# load-bearing: a native call into guest code faults, and that fault is the
# callback trampoline. The first thread's 256 KB stack; the lifted code runs
# on a 16 MB one.
target_link_options(nocturne_recomp PRIVATE /BASE:0x60000000 /FIXED:NO /DYNAMICBASE:NO
                                            /NXCOMPAT /LARGEADDRESSAWARE /STACK:0x40000
                                            /MANIFESTUAC:NO)
set_source_files_properties(src/runtime/host.c src/runtime/ddraw.c src/runtime/renderer.c src/runtime/sound.c
                            PROPERTIES COMPILE_OPTIONS "/W3")
target_link_libraries(nocturne_recomp PRIVATE user32 gdi32 kernel32 advapi32 winmm d3d9)

option(NOCTURNE_TRACE "record a ring buffer of lifted function entries" OFF)
if(NOCTURNE_TRACE)
  target_compile_definitions(nocturne_recomp PRIVATE RECOMP_TRACE=1)
endif()
