# ===========================================================================
# Phase F — ts-codegen for the Android native build. In the app's
# android/app/src/main/jni/CMakeLists.txt, after including RN's
# ReactNative-application.cmake:
#
#   include(${TS_CODEGEN_DIR}/TsCodegen.cmake)
#   ts_codegen_setup(${CMAKE_PROJECT_NAME} <app root>)
#
# TS_CODEGEN_DIR is passed in by ts-codegen.gradle.
#
# Compiles the app's C++ TurboModules (native/modules/*.cpp) and puts the
# generated headers (native/generated) on the include path. OnLoad.cpp then
# registers them with one call to tsCodegenModuleProvider (ts_codegen_modules.h).
# ===========================================================================
function(ts_codegen_setup target app_root)
  file(GLOB _ts_codegen_sources CONFIGURE_DEPENDS "${app_root}/native/modules/*.cpp")
  target_sources(${target} PRIVATE ${_ts_codegen_sources})
  target_include_directories(${target} PRIVATE
    "${app_root}/native/modules"
    "${app_root}/native/generated"
    "${app_root}/native/generated/models"
    "${app_root}/native/generated/modules"
    "${app_root}/native/third_party")
endfunction()
