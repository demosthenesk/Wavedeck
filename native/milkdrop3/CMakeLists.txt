# Wavedeck MilkDrop 3 engine (libmilkdrop3)
#
# A native C++17 / OpenGL 3.3 core port of the BSD-licensed MilkDrop 3 sources
# (vis_milk2, Copyright 2005-2013 Nullsoft, Inc. and 2018 Maxim Volskiy and contributors),
# using the upstream WDL ns-eel2 expression compiler (zlib licence).
cmake_minimum_required(VERSION 3.16)
project(milkdrop3 VERSION 0.5.0 LANGUAGES C CXX ASM_NASM)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# ---------------------------------------------------------------- ns-eel2 (WDL)
set(EEL ${CMAKE_CURRENT_SOURCE_DIR}/third_party/WDL/eel2)
add_library(eel2 STATIC
  ${EEL}/nseel-caltab.c ${EEL}/nseel-cfunc.c ${EEL}/nseel-compiler.c ${EEL}/nseel-eval.c
  ${EEL}/nseel-lextab.c ${EEL}/nseel-ram.c ${EEL}/nseel-yylex.c
  ${EEL}/asm-nseel-x64-sse.asm)
target_include_directories(eel2 PUBLIC ${EEL})
# a runaway loop() / while() in a preset must not freeze the player (while() has its own, lower cap)
set(MD3_WHILE_MAXLEN 1048576 CACHE STRING "iteration cap of ns-eel2 while() loops")
target_compile_definitions(eel2 PUBLIC NSEEL_LOOPFUNC_SUPPORT_MAXLEN=1048576 NSEEL_WHILE_SUPPORT_MAXLEN=${MD3_WHILE_MAXLEN} NSEEL_EEL1_COMPAT_MODE)
target_compile_options(eel2 PRIVATE $<$<COMPILE_LANGUAGE:C>:-O2 -w -fno-strict-aliasing>)
set_source_files_properties(${EEL}/asm-nseel-x64-sse.asm PROPERTIES COMPILE_OPTIONS "-DAMD64ABI")
set(CMAKE_ASM_NASM_OBJECT_FORMAT elf64)

# ---------------------------------------------------------------- glslang + SPIRV-Cross (static)
# Built by deps/build-deps.sh into deps/prefix (or point MD3_DEPS_PREFIX at another prefix).
set(MD3_DEPS_PREFIX "${CMAKE_CURRENT_SOURCE_DIR}/deps/prefix" CACHE PATH "prefix with static glslang and SPIRV-Cross")
list(PREPEND CMAKE_PREFIX_PATH "${MD3_DEPS_PREFIX}")
find_package(glslang CONFIG REQUIRED)
find_package(spirv_cross_core CONFIG REQUIRED)
find_package(spirv_cross_glsl CONFIG REQUIRED)
add_library(md3_shaderxlate STATIC src/hlsl.cpp)
target_include_directories(md3_shaderxlate PUBLIC "${MD3_DEPS_PREFIX}/include")
target_link_libraries(md3_shaderxlate PUBLIC glslang::glslang glslang::SPIRV glslang::glslang-default-resource-limits
                      spirv-cross-glsl spirv-cross-core)
target_compile_options(md3_shaderxlate PRIVATE -O2 -Wall -Wno-unused-parameter -fvisibility=hidden)

# ---------------------------------------------------------------- engine
add_library(milkdrop3 SHARED
  src/api.cpp src/engine.cpp src/state.cpp src/render.cpp src/gl.cpp src/fft.cpp src/sound.cpp
  src/shaders.cpp src/textures.cpp
  src/patterns.cpp src/jobs.cpp src/effects.cpp src/sprites.cpp src/beat.cpp src/buffers.cpp src/draw3d.cpp)
target_include_directories(milkdrop3 PRIVATE include src third_party/stb)
target_link_libraries(milkdrop3 PRIVATE md3_shaderxlate eel2 dl m pthread)
target_compile_options(milkdrop3 PRIVATE -O2 -Wall -Wno-unused-parameter -fvisibility=hidden)
target_link_options(milkdrop3 PRIVATE -Wl,--no-undefined -Wl,-z,noexecstack)
set_target_properties(milkdrop3 PROPERTIES OUTPUT_NAME milkdrop3 SOVERSION 0 VERSION ${PROJECT_VERSION})

# ---------------------------------------------------------------- tests
add_executable(eel_test tests/eel_test.cpp)
target_link_libraries(eel_test PRIVATE eel2 m)

add_executable(md3_hlsl_test tests/hlsl_test.cpp)
target_link_libraries(md3_hlsl_test PRIVATE md3_shaderxlate pthread)

add_executable(md3_beat_test tests/beat_test.cpp src/beat.cpp)
target_include_directories(md3_beat_test PRIVATE src)
target_compile_options(md3_beat_test PRIVATE -O2)

add_executable(md3_render_test tests/render_test.cpp)
target_include_directories(md3_render_test PRIVATE include)
target_link_libraries(md3_render_test PRIVATE milkdrop3 dl)

install(TARGETS milkdrop3 LIBRARY DESTINATION lib)
