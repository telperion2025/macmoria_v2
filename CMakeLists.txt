cmake_minimum_required(VERSION 3.16)
# macOS 10.13 is the oldest that SDL 2.30 and the universal build support
set(CMAKE_OSX_DEPLOYMENT_TARGET "10.13" CACHE STRING "Oldest macOS to run on")
project(macmoria VERSION 0.1.0 LANGUAGES C)

# Umoria 5.6 with the C900 tile front end, as a desktop game (SDL2).
#
#   cmake -S . -B build && cmake --build build
#
# uses the SDL2 installed on the system. For a self-contained program
# (the release builds), -DMACMORIA_BUNDLE_SDL=ON downloads SDL2 and links
# it in statically.
# the HD-2D renderer draws every frame in software: build optimised
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()
option(MACMORIA_BUNDLE_SDL "Build SDL2 from source and link it statically" OFF)

if(MACMORIA_BUNDLE_SDL)
  include(FetchContent)
  set(SDL_SHARED OFF CACHE BOOL "" FORCE)
  set(SDL_STATIC ON CACHE BOOL "" FORCE)
  set(SDL_TEST OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(SDL2
    URL https://github.com/libsdl-org/SDL/releases/download/release-2.30.10/SDL2-2.30.10.tar.gz
    URL_HASH SHA256=f59adf36a0fcf4c94198e7d3d776c1b3824211ab7aeebeb31fe19836661196aa)
  FetchContent_MakeAvailable(SDL2)
else()
  find_package(SDL2 REQUIRED)
endif()

file(GLOB UMORIA_SOURCES ${CMAKE_SOURCE_DIR}/umoria/*.c)
set(DESKTOP_SOURCES
  src/io_desk.c src/gui.c src/gfx_sdl.c src/sys.c src/tiledata.c src/hd2d.c src/hd_sprites.c)

if(APPLE)
  # MacMoria.app: the game, its data files and icon in Contents/Resources
  set(MACOSX_BUNDLE_BUNDLE_NAME MacMoria)
  set(MACOSX_BUNDLE_EXECUTABLE_NAME MacMoria)
  set(MACOSX_BUNDLE_GUI_IDENTIFIER org.macmoria.MacMoria)
  set(MACOSX_BUNDLE_ICON_FILE MacMoria.icns)
  set(MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION})
  set(MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION})
  set(MACOSX_BUNDLE_COPYRIGHT "Umoria (C) 1989-2008 James E. Wilson, Robert A. Koeneke, David J. Grabiner. GPL-3.0-or-later.")
  set(MACMORIA_MIN_MACOS ${CMAKE_OSX_DEPLOYMENT_TARGET})
  file(GLOB DATA_FILES ${CMAKE_SOURCE_DIR}/data/*)
  set(ICON_FILE ${CMAKE_SOURCE_DIR}/macos/MacMoria.icns)
  set_source_files_properties(${DATA_FILES} ${ICON_FILE}
    PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  add_executable(macmoria MACOSX_BUNDLE
    ${UMORIA_SOURCES} ${DESKTOP_SOURCES} ${DATA_FILES} ${ICON_FILE})
  set_target_properties(macmoria PROPERTIES OUTPUT_NAME MacMoria
    MACOSX_BUNDLE_INFO_PLIST ${CMAKE_SOURCE_DIR}/macos/Info.plist.in)
elseif(WIN32)
  add_executable(macmoria WIN32 ${UMORIA_SOURCES} ${DESKTOP_SOURCES})
else()
  add_executable(macmoria ${UMORIA_SOURCES} ${DESKTOP_SOURCES})
endif()

target_include_directories(macmoria PRIVATE umoria src)
target_compile_definitions(macmoria PRIVATE MACMORIA SDL_MAIN_HANDLED)
if(WIN32)
  target_include_directories(macmoria PRIVATE src/win32)
  target_compile_options(macmoria PRIVATE -include ${CMAKE_SOURCE_DIR}/src/win32/win_compat.h)
endif()
# Umoria 5.6 is early-1990s C: K&R definitions, implicit int.
set_target_properties(macmoria PROPERTIES C_STANDARD 90 C_EXTENSIONS ON)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(macmoria PRIVATE -w -fno-strict-aliasing)
  # newer compilers make some of these hard errors; for Umoria they are
  # only the old style (int signal handlers, implicit declarations)
  include(CheckCCompilerFlag)
  foreach(flag incompatible-function-pointer-types return-mismatch
      return-type implicit-function-declaration implicit-int int-conversion
      incompatible-pointer-types)
    string(MAKE_C_IDENTIFIER "HAVE_W_${flag}" var)
    check_c_compiler_flag("-Wno-error=${flag}" ${var})
    if(${var})
      target_compile_options(macmoria PRIVATE "-Wno-error=${flag}")
    endif()
  endforeach()
  if(CMAKE_C_COMPILER_ID STREQUAL "GNU" AND CMAKE_C_COMPILER_VERSION VERSION_GREATER_EQUAL 14)
    target_compile_options(macmoria PRIVATE -fpermissive)
  endif()
endif()
# hd2d.c is modern C, kept fast; it spreads its work over the cores
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
  set_source_files_properties(src/hd2d.c PROPERTIES
    COMPILE_OPTIONS "-std=gnu99;-O2;-ffast-math")
endif()
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)
target_link_libraries(macmoria PRIVATE Threads::Threads)
if(NOT WIN32 AND NOT APPLE)
  target_link_libraries(macmoria PRIVATE m)
endif()
if(MACMORIA_BUNDLE_SDL)
  target_link_libraries(macmoria PRIVATE SDL2::SDL2-static)
  if(MINGW)
    target_link_options(macmoria PRIVATE -static)
  endif()
elseif(TARGET SDL2::SDL2)
  target_link_libraries(macmoria PRIVATE SDL2::SDL2)
else()
  target_include_directories(macmoria PRIVATE ${SDL2_INCLUDE_DIRS})
  target_link_libraries(macmoria PRIVATE ${SDL2_LIBRARIES})
endif()

# Keep the data files beside the program in the build tree.
if(NOT APPLE)
  add_custom_command(TARGET macmoria POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
      ${CMAKE_SOURCE_DIR}/data $<TARGET_FILE_DIR:macmoria>/data)
endif()
