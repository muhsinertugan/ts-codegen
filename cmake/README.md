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
