package dev.tscodegen

import com.facebook.react.ReactPackage
import com.facebook.react.bridge.NativeModule
import com.facebook.react.bridge.ReactApplicationContext
import com.facebook.react.uimanager.ViewManager

/**
 * React Native's autolinking only links an Android library that has a
 * ReactPackage, so ts-codegen has this empty one. The app's modules are
 * registered as before: C++ modules register themselves
 * (ts_codegen_register.cpp), and Kotlin modules through the app's own package.
 */
class TsCodegenPackage : ReactPackage {
    override fun createNativeModules(reactContext: ReactApplicationContext): List<NativeModule> = emptyList()

    override fun createViewManagers(reactContext: ReactApplicationContext): List<ViewManager<*, *>> = emptyList()
}
