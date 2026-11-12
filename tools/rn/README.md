# typed-native: TypeScript-typed TurboModules for a React Native app (0.80+)

You write the types once, in TypeScript. Native code then receives and returns
real types generated from them: C++ structs for C++ TurboModules, and Kotlin
data classes and Swift structs for platform TurboModules
([below](#kotlin-and-swift-platform-turbomodules)). There is no `ReadableMap`,
`NSDictionary` or parse step to write by hand.

```
src/native-models/*.ts      your data models (interfaces, unions, enums, generics, ...)
typed-specs/Native<X>.ts    your TurboModule specs, typed with those models
native/modules/<X>Module.*  your C++ module: class <X>Module : public Native<X>Typed
```

Everything else is generated on every build:

| Generated | Used by |
|---|---|
| `native/generated/models/<model>.hpp`, `.bridging.hpp` | C++: structs, enums, JSON, and `Bridging<T>` |
| `native/generated/modules/Native<X>.typed.h` | C++: the base class, with typed pure virtual methods |
| `native/generated/modules/Native<X>Provider.mm`, `typed_modules.h` | iOS and Android module registration |
| `<codegenConfig.jsSrcsDir>/Native<X>.ts` | React Native's own codegen (a loose spec) |
| `src/turbo/<X>.ts` | app code: `import X from './src/turbo/X'` gives the typed module |

## Typed spec

```ts
// typed-specs/NativeTypeConf.ts
import type {TurboModule} from 'react-native';
import type {LoginEvent, Session, TypeConfOptions} from '../src/native-models/type-conf';

export interface Spec extends TurboModule {
  startWithConf(options: TypeConfOptions, onLogin: (event: LoginEvent) => void,
                onLogout: () => void, onAuthenticatedUrl?: (url: string) => void): void;
  fetchSession(userId: string): Promise<Session>;
  currentConfig(): TypeConfOptions | null;
}
```

This generates the following C++ base class, which the compiler checks against your implementation:

```cpp
class NativeTypeConfTyped : public NativeTypeConfCxxSpec<NativeTypeConfTyped> {
  virtual void startWithConf(jsi::Runtime &rt, models::TypeConfOptions options,
      AsyncCallback<models::LoginEvent> onLogin, AsyncCallback<> onLogout,
      std::optional<AsyncCallback<std::string>> onAuthenticatedUrl) = 0;
  virtual AsyncPromise<models::Session> fetchSession(jsi::Runtime &rt, std::string userId) = 0;
  virtual std::optional<models::TypeConfOptions> currentConfig(jsi::Runtime &rt) = 0;
};
```

What a method in a typed spec can use:

- **Parameters and results:** any model type, as long as its values are always the same kind of JS value (string, number, boolean, or object/array). React Native's spec can't carry a union like `string | number`, so wrap it in an object.
- **Callbacks:** `(a: A, ...) => void` becomes `AsyncCallback<A, ...>`, which can be called from any thread.
- **Promises:** `Promise<T>` becomes `AsyncPromise<T>`.
- **Optional values:** `x?: T` and `T | null` become `std::optional`.

## Setup (once per app)

**Install**: add this repo to the app as a dev dependency. This is the only place its location appears; every hook below finds it through node, the way React Native's own Gradle and Podfile setup finds `react-native`:

```sh
npm install --save-dev file:<path to this repo>    # e.g. file:../performance
npx typed-native .                                 # run the generator by hand
```

`npm install` links the folder, so edits to the generator take effect on the next build. The first run builds `codegen_cli` with CMake into the repo's `build/`.

**`package.json`**: `codegenConfig` as usual. You can optionally add `"typedNative": { models, specs, wrappers, native, copy }`. The defaults are shown above.

**Android**
- In `android/app/build.gradle`, after the `com.android.application` plugin:

  ```groovy
  apply from: new File(["node", "--print",
      "require.resolve('typed-native/tools/rn/typed-native.gradle')"].execute(null, rootDir).text.trim())
  ```
- In `android/app/src/main/jni/CMakeLists.txt`, after RN's application cmake (the Gradle script passes `TYPED_NATIVE_DIR`):

  ```cmake
  include(${TYPED_NATIVE_DIR}/TypedNative.cmake)
  typed_native_setup(${CMAKE_PROJECT_NAME} <app root>)
  ```
- In `OnLoad.cpp`, add `#include "typed_modules.h"`. Then in `cxxModuleProvider`, add `if (auto m = typedNativeModuleProvider(name, jsInvoker)) return m;`.

**iOS**: in the `Podfile`:

```ruby
require Pod::Executable.execute_command('node', ['-p',
  'require.resolve("typed-native/tools/rn/typed_native.rb", {paths: [process.argv[1]]})',
  __dir__]).strip
typed_native_generate!(File.join(__dir__, '..'))     # before use_react_native!
# in post_install, after react_native_post_install:
typed_native_configure!(File.join(__dir__, '..'), '<App target>')
```

The Xcode build phase that `typed_native_configure!` adds also finds the generator through node, so the committed `project.pbxproj` holds no machine-specific path.

After that, models and specs regenerate on every build. You need to rerun `pod install` after adding or changing a spec, which React Native requires for any spec anyway. To run the generator by hand: `npx typed-native <app root>`.

## Watching and sync checks

Builds regenerate on their own. Between builds, two commands keep the
generated code and the TypeScript in step:

```sh
npx typed-native . --watch    # regenerate on every save
npx typed-native . --verify   # is anything out of sync? (exit 1 if so)
```

- **`--watch`** (chokidar) watches the models, the typed specs, the files
  `typedNative.copy` brings in, `package.json`, and the generator's own
  sources. On a change it regenerates and logs which file changed and how
  long it took (about 0.2 s from save to updated header in the spike app).
  A TypeScript error is printed, and the watcher keeps running until the
  next save. On start, it regenerates only if `--verify` finds something
  out of sync.
- **Source checksums.** Every file generated from a TypeScript file carries
  a line under its banner:

  ```cpp
  // AUTO-GENERATED from src/native-models/lobby.ts - do not edit by hand; regenerate instead.
  // typed-native-sources: fnv1a64=9e93fbc13bb25b8d src/native-models/lobby.ts
  ```

  The hash (FNV-1a 64, a change detector, not a security check) covers the
  file's TypeScript source and everything it imports, transitively.
- **`--verify`** re-hashes those sources and lists every generated file
  whose TypeScript changed or was deleted since it was generated. It reads
  files only: no CMake, no `codegen_cli`, well under a second. Use it in a
  pre-commit hook or at the start of a CI job.

`--verify` is fast but narrow. It doesn't notice a new model file that was
never generated, or a generated file edited by hand. `--check` (below)
catches those by regenerating everything into a copy.

## Kotlin and Swift (platform TurboModules)

Some modules are written in Kotlin and Swift rather than C++. For example, a
module may extend React Native's `Native<X>Spec` and also implement other
interfaces. For these modules, list the spec under `platformModules`, and
turn on the Kotlin and Swift outputs:

```jsonc
"typedNative": {
  "kotlin": { "package": "com.example.typed" },   // out: "native/generated/kotlin"
  "swift": {},                                    // prefix: "", out: "native/generated/swift"
  "platformModules": { "NativeLobby": "LobbyModule" }  // spec -> the ObjC class registered for it
}
```

The typed spec is written exactly like one for a C++ module. In place of a C++
base class, each platform module gets:

| Generated | What it is |
|---|---|
| `<kotlin.out>/<Model>.kt`, `<swift.out>/<Model>.swift` | The models, for every model file (not only the ones a module uses) |
| `<kotlin.out>/NativeX` + `Typed.kt` | `interface NativeXTyped` with the typed methods, and one `<method>FromJs` helper per method |
| `<swift.out>/NativeX` + `Typed.swift` | `protocol NativeXTyped`, and `@objc class NativeXTypedBridge` that converts React Native's values |
| `TypedNative.kt`, `TypedNativeRN.kt`, `TypedNative.swift` | A small runtime: readers, `Tuple2`…, `Box`, `JSONValue`, `TypedPromise` |

Gradle adds the Kotlin directory to the app's sources. CocoaPods adds the Swift
files to the app target. React Native's own codegen still generates
`NativeXSpec` from the loose spec, as usual.

### Android: one line per method

The module keeps extending React Native's spec and also implements the
generated interface. Each React Native override forwards to its helper, and
the real code is written against typed values:

```kotlin
class LobbyModule(ctx: ReactApplicationContext) : NativeLobbySpec(ctx), NativeLobbyTyped, OtherListener {
    // React Native's entry points: one generated helper each
    override fun updatePreferences(patch: ReadableMap?, onDone: Callback?) = updatePreferencesFromJs(patch, onDone)
    override fun fetchStakes(sort: String?, promise: Promise) = fetchStakesFromJs(sort, promise)
    override fun currentPreferences(): WritableMap? = currentPreferencesFromJs()

    // typed
    override fun updatePreferences(patch: LobbyPreferencesPatch, onDone: (PreferencesResult) -> Unit) { ... }
    override fun fetchStakes(sort: LobbySort, promise: TypedPromise<StakeRange>) { ... }
    override fun currentPreferencesTyped(): LobbyPreferences? = preferences
}
```

Some typed methods have only primitive parameters (or none) and don't take a
promise. Such a method would have the same JVM signature as React Native's
override, so its typed version is named `<method>Typed` (`currentPreferencesTyped`
above). The compiler reports any method that is missing or mistyped.

### iOS: a Swift class and a one-line Objective-C++ forward

React Native's iOS protocol is Objective-C, so the module class stays
Objective-C++ (`.mm`). Each method forwards to the generated Swift bridge, and
the implementation is a Swift class that conforms to the generated protocol:

```objc
#import <AppSpecs/AppSpecs.h>
// The app's Swift header also declares the template's AppDelegate types,
// so React Native's app-delegate headers have to come first.
#import <React-RCTAppDelegate/RCTDefaultReactNativeFactoryDelegate.h>
#import <React-RCTAppDelegate/RCTReactNativeFactory.h>
#import "MyApp-Swift.h"

@implementation LobbyModule { NativeLobbyTypedBridge *_typed; }
RCT_EXPORT_MODULE(NativeLobby)
- (instancetype)init {
  if (self = [super init]) _typed = [[NativeLobbyTypedBridge alloc] initWithImpl:[LobbyModuleImpl new]];
  return self;
}
- (void)fetchStakes:(NSString *)sort resolve:(RCTPromiseResolveBlock)resolve reject:(RCTPromiseRejectBlock)reject {
  [_typed fetchStakes:sort resolve:resolve reject:reject];
}
// ... getTurboModule: and one forward per method
@end
```

```swift
@objc(LobbyModuleImpl)
public final class LobbyModuleImpl: NSObject, NativeLobbyTyped {
    public func fetchStakes(_ sort: LobbySort, promise: TypedPromise<StakeRange>) {
        switch sort {
        case .popular: promise.resolve(Tuple2(0.5, 50))
        case .newest, .jackpot: promise.resolve(Tuple2(1, 100))
        case .unknown(let raw): promise.reject("E_SORT", "no stakes for sort \"\(raw)\"")
        }
    }
    // ...
}
```

`generate.js` registers the module class (the value in `platformModules`) under
`codegenConfig.ios.modulesProvider`.

### How TypeScript maps

| TypeScript | Kotlin | Swift |
|---|---|---|
| `string`, `number`, `boolean` | `String`, `Double`, `Boolean` | `String`, `Double`, `Bool` |
| interface or object type (including `Partial`, `Pick`, `Omit`, `&`, mapped types) | `data class` | `struct` (Equatable) |
| `x?: T` / `T \| null` | `T? = null` / `T?` | `T? = nil` / `T?` |
| string-literal union, `enum`, `keyof T` | `sealed class` with a `data object` per value, plus `Unknown(raw)` | `enum` with a case per value, plus `.unknown(raw)` |
| `{ kind: "a"; ... } \| { kind: "b"; ... }`, `string \| number`, ... | `sealed interface` with one case per member | `enum` with associated values |
| `T[]`, `Record<K, V>`, `[A, B]` | `List<T>`, `Map<K, V>`, `Tuple2<A, B>` | `[T]`, `[K: V]`, `Tuple2<A, B>` |
| generic `Page<T>` | `Page<T>` | `Page<T>` |
| a type that contains itself | as written | `Box<T>` on the recursive field |
| template literal | `String` | `String` |
| `unknown` | `Any?` | `JSONValue` |
| callback `(a: A) => void` | `(A) -> Unit`, callable from any thread, at most once | `@escaping (A) -> Void`, the same |
| `Promise<T>` | `TypedPromise<T>` | `TypedPromise<T>` |

Set `swift.prefix` (for example `"App"`) when the generated Swift names could
clash with the app's or a library's own types.

**Unknown enum values.** An over-the-air JS update can send a value that this
native build has never seen. Kotlin and Swift then decode it as
`Unknown(raw)` / `.unknown(raw)` and don't reject it, so `when` and `switch`
make you handle it. C++ stays strict.

**When JS sends the wrong shape** (a missing field, or a wrong type), the
error names the path, as in `patch.sortBy: expected a string`. Where it
goes depends on the method:

| Method returns | Where the error goes |
|---|---|
| `Promise<T>` | The promise is rejected with code `E_TYPED_NATIVE` |
| A value (a sync method) | An exception, which JS receives as a thrown error |
| `void` | `onTypedNativeError(method, error)`, which logs by default; override it to report |

### Keeping an existing method as it is: `@passthrough`

When you migrate a module, its existing methods may need to keep React
Native's own native signature (`ReadableMap`, or `JS::NativeX::Foo &` on iOS)
along with the code that uses it. Tag those methods:

```ts
/** @passthrough */
start(options: StartOptions, onDone: (summary: string) => void): void;
```

The generator copies the method and the types it uses into the loose spec as
React Native types, so React Native generates exactly what it would have from
a hand-written spec. Typed adapters skip that method; you implement it on
React Native's types, as before. Only types React Native's codegen accepts
can be used there. Anything else (`Record`, tuples, `Omit`, a mixed union, ...)
is reported at generation time with the parameter's name.

### Libraries and CI

A library ships its generated files, so the apps that use it don't need
`codegen_cli`. Commit `native/generated`, the Kotlin and Swift outputs, the
loose specs and `src/turbo`. In CI, run:

```sh
npx typed-native <library root> --check
```

It exits 1, listing the files concerned, when a generated file is missing,
out of date, edited by hand, or no longer generated.

### Pitfalls

- **iOS drops `null` values.** React Native leaves a key out of the
  `NSDictionary` when its value is `null`. The Kotlin and Swift readers
  therefore read a missing `T | null` field as `null`. A missing required
  field is still an error.
- **Numbers are `Double`.** JS has no integer type, so `number` is `Double`
  everywhere.
- **Callbacks run at most once.** This is React Native's rule. Calling one
  again is ignored and logged. To send repeated events, use an event
  emitter.
- **Your own Swift types.** Generated names live in the app's module. If one
  clashes with your code, set `swift.prefix`.
- **A new method, or a changed signature, needs `pod install`**, as with any
  React Native spec. A change to a model doesn't.
