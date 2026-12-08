cmake_minimum_required(VERSION 3.16)
project(pfd-recomp C)

# Two kinds of build:
#  - normal: the C sources are generated from your PRAY.EXE at build time and
#    compiled into PrayForDeath (set PRAY_EXE);
#  - PFD_JIT: DeadAgain, the runtime alone, as released. It holds no code of
#    the game: the setup translates the user's PRAY.EXE and the executable
#    compiles that at startup with libtcc (runtime/jit.c). Set TCC_DIR to a
#    TinyCC build (libtcc.a, libtcc.h).
option(PFD_JIT "Build DeadAgain: the runtime that compiles the translated game at startup" OFF)
set(TCC_DIR "" CACHE PATH "TinyCC build with libtcc.a and libtcc.h (PFD_JIT)")
set(PRAY_EXE "" CACHE FILEPATH "Path to PRAY.EXE from Pray for Death (1996)")
if(NOT PFD_JIT AND (NOT PRAY_EXE OR NOT EXISTS "${PRAY_EXE}"))
  message(FATAL_ERROR "Set -DPRAY_EXE=/path/to/PRAY.EXE (from your copy of the game)")
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(SDL2 REQUIRED)

option(PFD_DEBUG_TRACE "Call tracing, shadow-stack checks and snapshot support" OFF)

set(GEN_DIR ${CMAKE_BINARY_DIR}/gen)
file(MAKE_DIRECTORY ${GEN_DIR})
if(PFD_JIT)
  # cpu.h goes into the executable: jit.c puts it in front of the game code
  set(GEN_SOURCES ${GEN_DIR}/cpu_h.c)
  add_custom_command(
    OUTPUT ${GEN_DIR}/cpu_h.c
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/bin2c.py ${GEN_DIR}/cpu_h.c cpu_h_src=${CMAKE_SOURCE_DIR}/runtime/cpu.h
    DEPENDS ${CMAKE_SOURCE_DIR}/tools/bin2c.py ${CMAKE_SOURCE_DIR}/runtime/cpu.h
    VERBATIM)
else()
set(GEN_SOURCES ${GEN_DIR}/game_dispatch.c ${GEN_DIR}/game_version.c)
foreach(i RANGE 0 15)
  if(i LESS 10)
    list(APPEND GEN_SOURCES ${GEN_DIR}/game_0${i}.c)
  else()
    list(APPEND GEN_SOURCES ${GEN_DIR}/game_${i}.c)
  endif()
endforeach()

file(GLOB TOOL_SOURCES ${CMAKE_SOURCE_DIR}/tools/*.py)
add_custom_command(
  OUTPUT ${GEN_SOURCES} ${GEN_DIR}/game_funcs.h
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/recomp.py ${PRAY_EXE} ${GEN_DIR}
  DEPENDS ${PRAY_EXE} ${TOOL_SOURCES} ${CMAKE_SOURCE_DIR}/symbols/pray.sym ${CMAKE_SOURCE_DIR}/symbols/pray11.sym
  COMMENT "Recompiling PRAY.EXE to C"
  VERBATIM)
endif()

# Fonts of the settings menu (SIL Open Font License, see res/fonts) and the window icon
add_custom_command(
  OUTPUT ${GEN_DIR}/fonts.c
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/bin2c.py ${GEN_DIR}/fonts.c
          font_title=${CMAKE_SOURCE_DIR}/res/fonts/Anton-Regular.ttf
          font_body=${CMAKE_SOURCE_DIR}/res/fonts/BarlowSemiCondensed-SemiBold.ttf
          font_gothic=${CMAKE_SOURCE_DIR}/res/fonts/PirataOne-Regular.ttf
          icon_png=${CMAKE_SOURCE_DIR}/res/icon/pfd_icon.png
  DEPENDS ${CMAKE_SOURCE_DIR}/tools/bin2c.py ${CMAKE_SOURCE_DIR}/res/fonts/Anton-Regular.ttf
          ${CMAKE_SOURCE_DIR}/res/fonts/BarlowSemiCondensed-SemiBold.ttf
          ${CMAKE_SOURCE_DIR}/res/fonts/PirataOne-Regular.ttf
          ${CMAKE_SOURCE_DIR}/res/icon/pfd_icon.png
  COMMENT "Embedding fonts and the window icon"
  VERBATIM)
list(APPEND GEN_SOURCES ${GEN_DIR}/fonts.c)

file(GLOB RUNTIME_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/runtime/*.c)

# Program icon (res/icon, drawn by tools/make_icon.py) and version info for the exe.
if(WIN32)
  enable_language(RC)
  set(WIN_RESOURCES ${CMAKE_SOURCE_DIR}/res/icon/pfd.rc)
endif()

add_executable(PrayForDeath WIN32 ${RUNTIME_SOURCES} ${GEN_SOURCES} ${WIN_RESOURCES})
target_include_directories(PrayForDeath PRIVATE ${CMAKE_SOURCE_DIR}/runtime ${CMAKE_SOURCE_DIR}/third_party ${GEN_DIR})
target_link_libraries(PrayForDeath PRIVATE SDL2::SDL2main SDL2::SDL2)
if(NOT WIN32)
  target_link_libraries(PrayForDeath PRIVATE m)
endif()
# The generated code relies on wrap-around arithmetic and type punning through memcpy.
target_compile_options(PrayForDeath PRIVATE -fwrapv -fno-strict-aliasing)
if(PFD_DEBUG_TRACE)
  target_compile_definitions(PrayForDeath PRIVATE PFD_FNTRACE)
endif()
if(PFD_JIT)
  target_compile_definitions(PrayForDeath PRIVATE PFD_JIT)
  target_include_directories(PrayForDeath PRIVATE ${TCC_DIR})
  target_link_libraries(PrayForDeath PRIVATE ${TCC_DIR}/libtcc.a)
  if(NOT WIN32)
    target_link_libraries(PrayForDeath PRIVATE dl pthread)
  endif()
  set_target_properties(PrayForDeath PROPERTIES OUTPUT_NAME DeadAgain)
endif()
# Generated files are large and warning-heavy by nature; keep the runtime strict.
set_source_files_properties(${GEN_SOURCES} PROPERTIES COMPILE_OPTIONS "-w;-O1")

# tools/pfd-hd (HD sprites from captured sprites) is a shelved experiment, not built.

# DeadAgain-Setup (setup/): finds the game in the user's CD image or folder,
# installs it, translates PRAY.EXE with the C recompiler (tools/recomp) and puts
# DeadAgain next to it. Built with PFD_JIT; needs capstone 5.0 and the
# libtcc1.a for the target (and, for Windows, TinyCC's msvcrt.def/kernel32.def).
if(PFD_JIT)
  set(CAPSTONE_INCLUDE "" CACHE PATH "capstone 5.0 include dir")
  set(CAPSTONE_LIB "" CACHE FILEPATH "libcapstone.a for the target")
  set(TCC_LIBTCC1 "" CACHE FILEPATH "libtcc1.a for the target")
  set(TCC_WIN32_LIB "" CACHE PATH "TinyCC win32/lib (msvcrt.def, kernel32.def)")
  set(SETUP_BLOBS
      sym_pray=${CMAKE_SOURCE_DIR}/symbols/pray.sym
      sym_pray11=${CMAKE_SOURCE_DIR}/symbols/pray11.sym
      sym_pray11_map=${CMAKE_SOURCE_DIR}/symbols/pray11.map
      tcc_libtcc1=${TCC_LIBTCC1}
      icon_png=${CMAKE_SOURCE_DIR}/res/icon/pfd_icon.png
      font_body=${CMAKE_SOURCE_DIR}/res/fonts/BarlowSemiCondensed-SemiBold.ttf
      font_gothic=${CMAKE_SOURCE_DIR}/res/fonts/PirataOne-Regular.ttf)
  if(WIN32)
    list(APPEND SETUP_BLOBS tcc_msvcrt_def=${TCC_WIN32_LIB}/msvcrt.def tcc_kernel32_def=${TCC_WIN32_LIB}/kernel32.def)
  endif()
  add_custom_command(
    OUTPUT ${GEN_DIR}/setup_blobs.c
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/bin2c.py ${GEN_DIR}/setup_blobs.c ${SETUP_BLOBS}
    DEPENDS ${CMAKE_SOURCE_DIR}/tools/bin2c.py ${CMAKE_SOURCE_DIR}/symbols/pray.sym ${CMAKE_SOURCE_DIR}/symbols/pray11.sym
            ${CMAKE_SOURCE_DIR}/symbols/pray11.map ${TCC_LIBTCC1}
    VERBATIM)
  file(GLOB SETUP_SOURCES ${CMAKE_SOURCE_DIR}/setup/*.c)
  add_executable(DeadAgainSetup WIN32 ${SETUP_SOURCES} ${CMAKE_SOURCE_DIR}/tools/recomp/recomp.c ${GEN_DIR}/setup_blobs.c ${WIN_RESOURCES})
  set_target_properties(DeadAgainSetup PROPERTIES OUTPUT_NAME DeadAgain-Setup)
  target_compile_definitions(DeadAgainSetup PRIVATE PFD_RECOMP_LIB)
  target_include_directories(DeadAgainSetup PRIVATE ${CMAKE_SOURCE_DIR}/third_party ${CAPSTONE_INCLUDE})
  target_link_libraries(DeadAgainSetup PRIVATE SDL2::SDL2main SDL2::SDL2 ${CAPSTONE_LIB})
  if(WIN32)
    target_link_libraries(DeadAgainSetup PRIVATE comdlg32 ole32 shell32 uuid)
  else()
    target_link_libraries(DeadAgainSetup PRIVATE m)
  endif()
endif()
