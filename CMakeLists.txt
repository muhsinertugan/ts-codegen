# ---------------------------------------------------------------------------
# Typed Native Data Models Framework (C++)
# Phase 1 — C++ Learning & Environment Setup (The Foundation)
#
# A single, isolated CMake project that mimics the C++17 surface used by the
# React Native New Architecture (TurboModules / JSI) so model code compiles
# the same way on host, Android NDK and iOS.
# ---------------------------------------------------------------------------
cmake_minimum_required(VERSION 3.20)

project(typed_native_models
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

# --- Code generator (Phase 3): TypeScript models -> C++17 headers -----------
# Regex-based parser + type-mapping emitter, built as a small static library so
# both the CLI and the tests can link it. Named codegen_lib because CMake
# reserves the bare target name "codegen" (policy CMP0171).
add_library(codegen_lib STATIC
  cpp/src/generator/parser.cpp
  cpp/src/generator/ts_parser.cpp
  cpp/src/generator/lowering.cpp
  cpp/src/generator/type_utils.cpp
  cpp/src/generator/emitter.cpp
  cpp/src/generator/bridging_emitter.cpp
  cpp/src/generator/module_emitter.cpp
  cpp/src/generator/kotlin_emitter.cpp
  cpp/src/generator/swift_emitter.cpp
  cpp/src/generator/source_stamp.cpp)
target_include_directories(codegen_lib PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/cpp/include")
target_compile_features(codegen_lib PUBLIC cxx_std_17)
# Absolute repo root, so the tests and (by default) the CLI find ts/src/models
# from any working directory. The CLI only uses it while that checkout still
# exists; see findRepoRoot in cpp/src/main.cpp.
target_compile_definitions(codegen_lib PUBLIC
  CODEGEN_REPO_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")

add_executable(codegen_cli cpp/src/main.cpp)
target_link_libraries(codegen_cli PRIVATE codegen_lib)
set_target_properties(codegen_cli PROPERTIES OUTPUT_NAME codegen_cli)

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
  COMMAND codegen_cli --out "${GENERATED_MODELS_DIR}"
  COMMAND ${CMAKE_COMMAND} -E touch "${GENERATED_MODELS_STAMP}"
  DEPENDS codegen_cli ${MODEL_TS_SOURCES}
  COMMENT "Generating C++ model headers from ts/src/models"
  VERBATIM)
add_custom_target(generate_models DEPENDS "${GENERATED_MODELS_STAMP}")

target_include_directories(foundation INTERFACE "${CMAKE_BINARY_DIR}")
add_dependencies(foundation generate_models)

# --- Tests ------------------------------------------------------------------
enable_testing()
add_subdirectory(cpp/tests)
