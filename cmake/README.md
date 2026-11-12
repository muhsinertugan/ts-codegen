# Cross-platform isolation toolchains

These mimic the React Native build environments so model code compiles in
isolation before it ever lands in an app.

## Host (default)
```sh
cmake -S . -B build && cmake --build build && ctest --test-dir build
```

## Android NDK
```sh
cmake -S . -B build-android \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-24
cmake --build build-android
```

## iOS (Xcode generator)
```sh
cmake -S . -B build-ios -G Xcode \
  -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0
cmake --build build-ios --config Debug
```

The iOS build needs `-- CODE_SIGNING_ALLOWED=NO` (or a signing team) for its
test executable: `cmake --build build-ios --config Debug -- CODE_SIGNING_ALLOWED=NO`.

## How cross builds generate the model headers
The build runs `codegen_cli` to generate the model headers, and a cross build
can't run the `codegen_cli` it builds for Android or iOS. So it builds a
second, host-only copy of the generator first, in `<build>/host-codegen`
(configure flag `CODEGEN_ONLY=ON`, with the target SDK removed from the
environment). To reuse a generator you already built instead, pass it in:

```sh
cmake -S . -B build-android ... -DCODEGEN_HOST_CLI=$PWD/build/codegen_cli
```

The test binary is built for the target, but test discovery and `ctest` need
a device or emulator, so a cross build only checks that everything compiles.
