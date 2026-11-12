# ===========================================================================
# The app's C++ TurboModules, compiled into the app (libappmodules.so) by
# React Native's autolinking (react-native.config.js: cxxModuleCMakeListsPath),
# so the app needs no jni/CMakeLists.txt or OnLoad.cpp edit.
#
# The app's folders come from settings.cmake, which the generator writes
# before the native build (Gradle task tsCodegenGenerate). PROJECT_ROOT_DIR is
# the app's android/ folder (set by React Native's Gradle plugin).
# ===========================================================================
cmake_minimum_required(VERSION 3.13)

set(TS_CODEGEN_SETTINGS "${PROJECT_ROOT_DIR}/build/generated/ts-codegen/settings.cmake")
if(NOT EXISTS "${TS_CODEGEN_SETTINGS}")
  message(FATAL_ERROR "ts-codegen: ${TS_CODEGEN_SETTINGS} is missing, so the generator didn't run before "
                      "the native build. Run `npx ts-codegen` in the app's folder, then build again.")
endif()
include("${TS_CODEGEN_SETTINGS}")

file(GLOB TS_CODEGEN_SOURCES CONFIGURE_DEPENDS
     "${TS_CODEGEN_MODULES_DIR}/*.cpp"
     "${TS_CODEGEN_NATIVE_DIR}/modules/*.cpp")

# OBJECT: every file is linked into the app, so ts_codegen_register.cpp (which
# registers the modules when the library loads) can't be dropped by the linker.
# The anchor keeps it non-empty in an app without C++ modules.
add_library(ts_codegen_modules OBJECT ${TS_CODEGEN_SOURCES} "${CMAKE_CURRENT_LIST_DIR}/ts_codegen_anchor.cpp")
target_include_directories(ts_codegen_modules PRIVATE
  "${TS_CODEGEN_MODULES_DIR}"
  "${TS_CODEGEN_NATIVE_DIR}"
  "${TS_CODEGEN_NATIVE_DIR}/models"
  "${TS_CODEGEN_NATIVE_DIR}/modules"
  "${TS_CODEGEN_THIRD_PARTY_DIR}")
# The plain (keyword-less) form: React Native's own CMake links every
# autolinked target with it (`target_link_libraries(<target> common_flags)`),
# and CMake doesn't allow mixing the two forms on one target.
target_link_libraries(ts_codegen_modules
  ${TS_CODEGEN_SPECS_TARGET}
  ReactAndroid::reactnative
  ReactAndroid::jsi
  fbjni::fbjni)
target_compile_reactnative_options(ts_codegen_modules PRIVATE)
