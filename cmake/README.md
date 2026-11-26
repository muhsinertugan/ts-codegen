# Building ts-codegen

```sh
cmake -S . -B build && cmake --build build && ctest --test-dir build
```

The default build type is `Debug`, with `-Wall -Wextra -Wpedantic` (`/W4` on
MSVC). Configuring downloads GoogleTest and nlohmann/json with `FetchContent`.

## Options

| Option | Default | What it does |
|---|---|---|
| `RN_BRIDGING_CHECK_VERSIONS` | `0.80.3;0.88.0` | React Native versions to compile every generated `.bridging.hpp` against, with `-Werror`; the same versions also run the `RnModules.Compile_*` tests (generated TurboModule bases against RN's headers and codegen output). Each version's headers are downloaded with `npm pack` (any npm registry configuration applies). `""` skips the check; it is also skipped, with a warning, when npm isn't installed. |
| `MODELS_SANITIZERS` | empty | A `-fsanitize=` list, such as `address,undefined`, applied to everything: the generator, the generated code and the tests. |
| `TS_CODEGEN_ONLY` | `OFF` | Build only the generator (`ts_codegen_lib` and `ts-codegen`): no models, no tests, no downloads. Cross builds use it for their host generator. |
| `TS_CODEGEN_HOST_CLI` | empty | Cross builds only: a `ts-codegen` already built for the host, used instead of building one. |

## Sanitizers

```sh
cmake -S . -B build-san -DMODELS_SANITIZERS=address,undefined -DRN_BRIDGING_CHECK_VERSIONS=""
cmake --build build-san && ctest --test-dir build-san
```

On macOS with Apple clang 17, AddressSanitizer hangs during its own start-up,
even for an empty program. Use `-DMODELS_SANITIZERS=undefined` there and run
`address` on Linux (CI does).

## Cross builds: Android NDK and iOS

These compile everything (the models, the generated code and the tests) for
the target, the way it compiles inside a React Native app.

**Android**

```sh
cmake -S . -B build-android \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-24
cmake --build build-android
```

**iOS** (Xcode generator)

```sh
cmake -S . -B build-ios -G Xcode \
  -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0
cmake --build build-ios --config Debug -- CODE_SIGNING_ALLOWED=NO
```

The test executable needs `CODE_SIGNING_ALLOWED=NO`, or a signing team.

**How the model headers get generated.** The build runs `ts-codegen` to
generate the model headers, and a cross build can't run the `ts-codegen` it
builds for Android or iOS. So it first builds a host-only generator in
`<build>/host-codegen` (`TS_CODEGEN_ONLY=ON`) and runs that. That nested build
removes the target platform from its environment (`SDKROOT` and
`*_DEPLOYMENT_TARGET`, which Xcode exports and clang would follow) and, on a
Mac, builds against the macOS SDK. To reuse a generator you already built:

```sh
cmake -S . -B build-android ... -DTS_CODEGEN_HOST_CLI=$PWD/build/ts-codegen
```

**What doesn't run.** Running the tests needs a device or an emulator, so a
cross build skips the steps that execute target binaries: GoogleTest
discovery, the Swift parity test and the `tools/rn` tests. Everything is still
compiled.
