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
  cpp/src/generator/emitter.cpp)
target_include_directories(codegen_lib PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/cpp/include")
target_compile_features(codegen_lib PUBLIC cxx_std_17)
# Absolute repo root so the CLI and tests can locate ts/src/models and the
# canonical cpp/include/models headers regardless of the working directory.
target_compile_definitions(codegen_lib PUBLIC
  CODEGEN_REPO_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")

add_executable(codegen_cli cpp/src/main.cpp)
target_link_libraries(codegen_cli PRIVATE codegen_lib)
set_target_properties(codegen_cli PROPERTIES OUTPUT_NAME codegen_cli)

# --- Tests ------------------------------------------------------------------
enable_testing()
add_subdirectory(cpp/tests)
