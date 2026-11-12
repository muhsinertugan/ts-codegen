# ---------------------------------------------------------------------------
# Typed Native Data Models Framework (C++)
# Phase 1 — C++ Learning & Environment Setup (The Foundation)
#
# A single, isolated CMake project that mimics the C++17 surface used by the
# React Native New Architecture (TurboModules / JSI) so model code compiles
# the same way on host, Android NDK and iOS.
# ---------------------------------------------------------------------------
cmake_minimum_required(VERSION 3.20)

project(ts_codegen
        VERSION 0.1.0
        DESCRIPTION "TypeScript -> C++17 data-model foundation"
        LANGUAGES CXX)

# --- Modern C++ baseline (matches React Native NDK/iOS expectations) --------
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Export compile_commands.json so editors/IntelliSense use the exact C++17 flags.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Helpful default if the user does not pass one.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE "Debug" CACHE STRING "Build type" FORCE)
endif()

# Warnings-as-discipline: catch beginner mistakes early.
if(MSVC)
  add_compile_options(/W4)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# Memory safety: `cmake -DMODELS_SANITIZERS=address,undefined` builds
# everything (generator, generated headers, tests) with those sanitizers.
# Note: Apple clang 17 on macOS 26.5 hangs at startup in ASan's own init (even
# for an empty main), so on that setup use `undefined` locally and run
# `address` on Linux.
set(MODELS_SANITIZERS "" CACHE STRING "Comma-separated -fsanitize= list, e.g. address,undefined")
if(MODELS_SANITIZERS AND NOT MSVC)
  add_compile_options(-fsanitize=${MODELS_SANITIZERS} -fno-omit-frame-pointer -fno-sanitize-recover=all)
  add_link_options(-fsanitize=${MODELS_SANITIZERS})
endif()

# TS_CODEGEN_ONLY: build just the generator (ts_codegen_lib + ts_codegen). A cross
# build uses it to make a host ts_codegen; see "The ts_codegen the build runs".
option(TS_CODEGEN_ONLY "Build only the code generator" OFF)

if(NOT TS_CODEGEN_ONLY)
# --- Foundation library (the C++17 learning surface) ------------------------
add_library(foundation INTERFACE)
target_include_directories(foundation INTERFACE
  "${CMAKE_CURRENT_SOURCE_DIR}/cpp/include")
target_compile_features(foundation INTERFACE cxx_std_17)

# --- JSON library (Phase 4): nlohmann::json does the parsing/serialization --
# Header-only; fetched at configure time like googletest, so the project
# still builds in isolation. Every model header uses it via #include
# <nlohmann/json.hpp>, so it hangs off `foundation` itself.
include(FetchContent)
FetchContent_Declare(
  nlohmann_json
  GIT_REPOSITORY https://github.com/nlohmann/json.git
  GIT_TAG v3.11.3
)
FetchContent_MakeAvailable(nlohmann_json)
target_link_libraries(foundation INTERFACE nlohmann_json::nlohmann_json)
endif()

# --- Code generator: TypeScript models -> C++ / Kotlin / Swift --------------
# TS parser, lowering pass and emitters, built as a static library that both
# the CLI (target ts_codegen, binary ts-codegen) and the tests link.
add_library(ts_codegen_lib STATIC
  cpp/src/generator/parser.cpp
  cpp/src/generator/ts_lexer.cpp
  cpp/src/generator/ts_parser.cpp
  cpp/src/generator/ts_parser_statements.cpp
  cpp/src/generator/ts_parser_types.cpp
  cpp/src/generator/lowering.cpp
  cpp/src/generator/lowering_resolve.cpp
  cpp/src/generator/lowering_literals.cpp
  cpp/src/generator/lowering_shapes.cpp
  cpp/src/generator/lowering_types.cpp
  cpp/src/generator/lowering_modules.cpp
  cpp/src/generator/lowering_decls.cpp
  cpp/src/generator/lowering_order.cpp
  cpp/src/generator/type_utils.cpp
  cpp/src/generator/emitter.cpp
  cpp/src/generator/bridging_emitter.cpp
  cpp/src/generator/module_emitter.cpp
  cpp/src/generator/kotlin_emitter.cpp
  cpp/src/generator/kotlin_runtime.cpp
  cpp/src/generator/swift_emitter.cpp
  cpp/src/generator/swift_runtime.cpp
  cpp/src/generator/source_stamp.cpp)
target_include_directories(ts_codegen_lib PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/cpp/include")
target_compile_features(ts_codegen_lib PUBLIC cxx_std_17)
# Absolute repo root, so the tests and (by default) the CLI find ts/src/models
# from any working directory. The CLI only uses it while that checkout still
# exists; see findRepoRoot in cpp/src/main.cpp.
target_compile_definitions(ts_codegen_lib PUBLIC
  TS_CODEGEN_REPO_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")

add_executable(ts_codegen cpp/src/main.cpp)
target_link_libraries(ts_codegen PRIVATE ts_codegen_lib)
set_target_properties(ts_codegen PROPERTIES OUTPUT_NAME ts-codegen)

if(TS_CODEGEN_ONLY)
  return()
endif()

# --- The ts_codegen the build runs ------------------------------------------
# The build runs ts_codegen to generate the model headers. A cross build
# (Android NDK, iOS) can't run the one it builds for the target, so it runs a
# host one: TS_CODEGEN_HOST_CLI if given, else one this build makes for the host
# (a nested TS_CODEGEN_ONLY build in <build>/host-codegen).
# TS_CODEGEN_COMMAND is the binary to run; TS_CODEGEN_DEPENDS what to wait for.
if(CMAKE_CROSSCOMPILING)
  set(TS_CODEGEN_HOST_CLI "" CACHE FILEPATH
    "A ts_codegen built for the host, for cross builds (built automatically if empty)")
  if(TS_CODEGEN_HOST_CLI)
    set(TS_CODEGEN_COMMAND "${TS_CODEGEN_HOST_CLI}")
    set(TS_CODEGEN_DEPENDS "${TS_CODEGEN_HOST_CLI}")
  else()
    include(ExternalProject)
    set(_host_dir "${CMAKE_BINARY_DIR}/host-codegen")
    # Built with plain Makefiles, and with the target platform's variables
    # removed from the environment: Xcode exports SDKROOT and
    # IPHONEOS_DEPLOYMENT_TARGET to build scripts, and clang would honour them
    # and build an iOS binary the Mac can't run.
    set(_host_env ${CMAKE_COMMAND} -E env --unset=SDKROOT --unset=IPHONEOS_DEPLOYMENT_TARGET
      --unset=TVOS_DEPLOYMENT_TARGET --unset=WATCHOS_DEPLOYMENT_TARGET --unset=XROS_DEPLOYMENT_TARGET)
    set(_host_args -DTS_CODEGEN_ONLY=ON -DCMAKE_BUILD_TYPE=Release)
    if(CMAKE_HOST_APPLE)
      list(APPEND _host_args -DCMAKE_OSX_SYSROOT=macosx)
    endif()
    ExternalProject_Add(ts_codegen_host
      SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}"
      BINARY_DIR "${_host_dir}"
      CONFIGURE_COMMAND ${_host_env} ${CMAKE_COMMAND} -G "Unix Makefiles" -S <SOURCE_DIR> -B <BINARY_DIR> ${_host_args}
      BUILD_COMMAND ${_host_env} ${CMAKE_COMMAND} --build <BINARY_DIR> --target ts_codegen
      INSTALL_COMMAND ""
      BUILD_ALWAYS ON
      BUILD_BYPRODUCTS "${_host_dir}/ts-codegen")
    set(TS_CODEGEN_COMMAND "${_host_dir}/ts-codegen")
    set(TS_CODEGEN_DEPENDS ts_codegen_host)
  endif()
else()
  set(TS_CODEGEN_COMMAND "$<TARGET_FILE:ts_codegen>")
  set(TS_CODEGEN_DEPENDS ts_codegen)
endif()

# --- Generated model headers (the only copy; nothing hand-written) ----------
# Regenerated whenever a model .ts file or the generator itself changes, so a
# header can never be stale relative to its TS source. Consumers include them
# as "generated/models/<name>.hpp". The directory is wiped first so a deleted
# .ts file can't leave an orphaned header behind.
file(GLOB MODEL_TS_SOURCES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/ts/src/models/*.ts")
set(GENERATED_MODELS_DIR "${CMAKE_BINARY_DIR}/generated/models")
set(GENERATED_MODELS_STAMP "${CMAKE_BINARY_DIR}/generated/models.stamp")
add_custom_command(
  OUTPUT "${GENERATED_MODELS_STAMP}"
  COMMAND ${CMAKE_COMMAND} -E rm -rf "${GENERATED_MODELS_DIR}"
  COMMAND "${TS_CODEGEN_COMMAND}" --out "${GENERATED_MODELS_DIR}"
  COMMAND ${CMAKE_COMMAND} -E touch "${GENERATED_MODELS_STAMP}"
  DEPENDS ${TS_CODEGEN_DEPENDS} ${MODEL_TS_SOURCES}
  COMMENT "Generating C++ model headers from ts/src/models"
  VERBATIM)
add_custom_target(generate_models DEPENDS "${GENERATED_MODELS_STAMP}")

target_include_directories(foundation INTERFACE "${CMAKE_BINARY_DIR}")
add_dependencies(foundation generate_models)

# --- Tests ------------------------------------------------------------------
enable_testing()
add_subdirectory(cpp/tests)
