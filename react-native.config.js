// ts-codegen as an autolinked React Native library. Installed in an app
// (`npm install --save-dev file:<this repo>`), React Native's autolinking adds:
//   Android  android/ (a library: compiles the generated Kotlin, runs the
//            generator before React Native's codegen) and android/cpp
//            (compiles the app's C++ TurboModules into the app)
//   iOS      ts-codegen.podspec (adds the app's modules and the generate build
//            phase to the app target at pod install)
// so the app's Podfile, build.gradle and CMakeLists.txt need no ts-codegen lines.
require('./tools/rn/autolink').ensureGenerated();

module.exports = {
  dependency: {
    platforms: {
      android: {
        sourceDir: './android',
        cxxModuleCMakeListsPath: 'cpp/CMakeLists.txt',
        cxxModuleCMakeListsModuleName: 'ts_codegen_modules',
      },
      ios: {},
    },
  },
};
