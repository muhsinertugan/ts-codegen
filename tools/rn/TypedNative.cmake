# ===========================================================================
# Phase F — typed-native for the Android native build. In the app's
# android/app/src/main/jni/CMakeLists.txt, after including RN's
# ReactNative-application.cmake:
#
#   include(${TYPED_NATIVE_DIR}/TypedNative.cmake)
#   typed_native_setup(${CMAKE_PROJECT_NAME} <app root>)
#
# TYPED_NATIVE_DIR is passed in by typed-native.gradle.
#
# Compiles the app's C++ TurboModules (native/modules/*.cpp) and puts the
# generated headers (native/generated) on the include path. OnLoad.cpp then
# registers them with one call to typedNativeModuleProvider (typed_modules.h).
# ===========================================================================
function(typed_native_setup target app_root)
  file(GLOB _typed_native_sources CONFIGURE_DEPENDS "${app_root}/native/modules/*.cpp")
  target_sources(${target} PRIVATE ${_typed_native_sources})
  target_include_directories(${target} PRIVATE
    "${app_root}/native/modules"
    "${app_root}/native/generated"
    "${app_root}/native/generated/models"
    "${app_root}/native/generated/modules"
    "${app_root}/native/third_party")
endfunction()
