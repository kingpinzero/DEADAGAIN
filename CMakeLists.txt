cmake_minimum_required(VERSION 3.16)
project(pfd-recomp C)

# Path to the PRAY.EXE you own. The C sources are generated from it at build
# time; nothing from the game is stored in this repository.
set(PRAY_EXE "" CACHE FILEPATH "Path to PRAY.EXE from Pray for Death (1996)")
if(NOT PRAY_EXE OR NOT EXISTS "${PRAY_EXE}")
  message(FATAL_ERROR "Set -DPRAY_EXE=/path/to/PRAY.EXE (from your copy of the game)")
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(SDL2 REQUIRED)

option(PFD_DEBUG_TRACE "Call tracing, shadow-stack checks and snapshot support" OFF)

set(GEN_DIR ${CMAKE_BINARY_DIR}/gen)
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
# Generated files are large and warning-heavy by nature; keep the runtime strict.
set_source_files_properties(${GEN_SOURCES} PROPERTIES COMPILE_OPTIONS "-w;-O1")

# tools/pfd-hd (HD sprites from captured sprites) is a shelved experiment, not built.
