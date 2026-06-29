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

# --- Tests ------------------------------------------------------------------
enable_testing()
add_subdirectory(cpp/tests)
