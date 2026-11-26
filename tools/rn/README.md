# ts-codegen for React Native (0.80+)

You write your types and TurboModule specs once, in TypeScript. Native code
then receives and returns real types generated from them: C++ structs for C++
TurboModules, and Kotlin data classes and Swift structs for TurboModules
written in Kotlin and Swift. There is no `ReadableMap`, `NSDictionary` or
parse step to write by hand.

```
src/native-models/*.ts      your data models (interfaces, unions, enums, generics, ...)
typed-specs/Native<X>.ts    your TurboModule specs, typed with those models
native/modules/<X>Module.*  your C++ module: class <X>Module : public Native<X>Typed
```

Everything else is generated, on every Android and iOS build:

| Generated | Used by |
|---|---|
| `native/generated/models/<model>.hpp`, `.bridging.hpp` | C++: structs, enums, JSON, and `Bridging<T>` |
| `native/generated/modules/Native<X>.typed.h` | C++: the module's base class, with typed pure virtual methods |
| `native/generated/modules/ts_codegen_register.cpp` | Registers the C++ modules with React Native (both platforms) |
| `<codegenConfig.jsSrcsDir>/Native<X>.ts` | React Native's own codegen (a loose spec) |
| `src/turbo/<X>.ts` | App code: `import X from './src/turbo/X'` gives the typed module |
| `native/generated/{kotlin,swift}/` | Kotlin and Swift models and adapters, when turned on |

## Contents
- [Setup](#setup-once-per-app)
- [Typed specs and C++ modules](#typed-specs-and-c-modules)
- [Kotlin and Swift modules](#kotlin-and-swift-modules)
- [Watching and sync checks](#watching-and-sync-checks)
- [Libraries and CI](#libraries-and-ci)
- [Pitfalls](#pitfalls)
- [Files](#files)

## Setup (once per app)

```sh
npm install --save-dev file:<path to the ts-codegen repo>
npx ts-codegen init
cd ios && pod install
```

That's all. `init` adds `codegenConfig` and a `tsCodegen` section to
`package.json`, creates `src/native-models/` and `typed-specs/` with a working
example (a model, a typed spec and its C++ module), generates once, and prints
anything left to do. It only adds what's missing, so it's safe to run again.

There is nothing to add to `Podfile`, `build.gradle`, a jni `CMakeLists.txt`
or `OnLoad.cpp`: ts-codegen is a React Native library, and React Native's
autolinking (which includes devDependencies) wires it in.

- **Android:** autolinking adds ts-codegen's Android library, which runs the
  generator before React Native's codegen and the native build, and compiles
  the generated Kotlin. The app's C++ modules (`native/modules`) are compiled
  into the app through autolinking's C++ module support, so React Native's
  default `OnLoad.cpp` and `CMakeLists.txt` are enough.
- **iOS:** at `pod install`, ts-codegen adds the app's modules, the generated
  code and an Xcode build phase that regenerates on every build to the app
  target. The build phase finds the generator through node, so the committed
  `project.pbxproj` holds no machine-specific path.
- **C++ modules register themselves:** the generated
  `ts_codegen_register.cpp` adds each one to React Native's global C++ module
  map when the app loads. React Native 0.80+ looks modules up there on both
  platforms, so no module provider or `OnLoad.cpp` entry is needed.

Models and specs regenerate on every build. As with any React Native spec, a
new method or a changed method signature needs `pod install`; a changed model
doesn't. If you forget, the iOS build stops with
`error: a TurboModule spec changed since the last pod install ... Run: cd ios && pod install`.

`npm install` links the ts-codegen folder rather than copying it, so changes
to the generator apply on the next build. The first run builds the C++
generator with CMake (3.20+) into the repository's `build/` folder.

### `package.json`

`codegenConfig` as for any React Native spec (`init` adds one). The
`tsCodegen` section is optional; every key has a default:

```jsonc
"tsCodegen": {
  "models": "src/native-models",     // TS model files
  "specs": "typed-specs",            // typed TurboModule specs
  "wrappers": "src/turbo",           // typed TS modules for app code
  "native": "native/generated",      // generated C++ / Objective-C++ (your modules: native/modules)
  "copy": [{ "from": "../shared/models", "files": ["catalog.ts"], "to": "src/native-models/external" }],
  "kotlin": { "package": "com.example.app.models" },   // Kotlin output (see below)
  "swift": { "prefix": "" },                           // Swift output (see below)
  "platformModules": { "NativeLobby": "LobbyModule" }  // specs implemented in Kotlin/Swift
}
```

`copy` brings model files kept outside the app (in a shared package, say)
into it before generating.

### When something is wrong

Every check says what is wrong and how to fix it, before anything is built:
a missing `codegenConfig` (or its `name` / `jsSrcsDir`), `jsSrcsDir` pointing
at the typed specs (they'd be overwritten), a models folder that doesn't
exist, an unknown `tsCodegen` key, a C++ module spec without its
`native/modules/<X>Module.h`, a `platformModules` entry without a spec, an
older React Native, a missing CMake, and a forgotten `pod install`.

### Upgrading from the manual setup

Earlier versions were set up by hand. With autolinking those lines do the
work twice, or no longer compile (`ts_codegen_modules.h` isn't generated any
more). Every generate run, and `init`, lists the ones it finds, with the file
and line: the `ts_codegen` lines in the `Podfile`, the `apply from` line in
`android/app/build.gradle`, and the `TsCodegen.cmake` and
`tsCodegenModuleProvider` lines in `android/app/src/main/jni` (if that's all
the jni folder has, delete the folder). Gradle caches autolinking until the
lock files change, so after upgrading, delete
`android/build/generated/autolinking` once.

## Typed specs and C++ modules

A typed spec is a normal TurboModule spec that uses your model types:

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

It generates this base class, and your module derives from it. The compiler
reports a missing method or a wrong type:

```cpp
// native/generated/modules/NativeTypeConf.typed.h (excerpt)
class NativeTypeConfTyped : public NativeTypeConfCxxSpec<NativeTypeConfTyped> {
  virtual void startWithConf(jsi::Runtime &rt, models::TypeConfOptions options,
      AsyncCallback<models::LoginEvent> onLogin, AsyncCallback<> onLogout,
      std::optional<AsyncCallback<std::string>> onAuthenticatedUrl) = 0;
  virtual AsyncPromise<models::Session> fetchSession(jsi::Runtime &rt, std::string userId) = 0;
  virtual std::optional<models::TypeConfOptions> currentConfig(jsi::Runtime &rt) = 0;
};

// native/modules/TypeConfModule.h (yours)
class TypeConfModule : public NativeTypeConfTyped {
public:
  using NativeTypeConfTyped::NativeTypeConfTyped;
  // the three methods, on models:: types
};
```

What a method in a typed spec can use:

- **Parameters and results:** any model type, as long as its values are always
  the same kind of JS value (string, number, boolean, or object/array). React
  Native's spec can't carry a union like `string | number`, so wrap it in an
  object.
- **Callbacks:** `(a: A, ...) => void` becomes `AsyncCallback<A, ...>`, which
  can be called from any thread.
- **Promises:** `Promise<T>` becomes `AsyncPromise<T>`. `Promise<void>`
  becomes `AsyncPromise<std::nullptr_t>`: call `resolve(nullptr)` (React Native
  0.80's `AsyncPromise` needs a value type), and JS receives `null`.
- **Optional values:** `x?: T` and `T | null` become `std::optional`.
- **Optional methods:** `name?(...)` (or `name?: (...) => R`). The module may
  leave one out: the typed base has a default, which does nothing for a void
  method, rejects a promise with "not implemented", and throws that error to
  JS for a method that returns a value.

### Events

A spec can declare events, which native code sends to every JS listener:

```ts
import type {CodegenTypes, TurboModule} from 'react-native';

export interface Spec extends TurboModule {
  saveSession(session: Session): Promise<void>;
  readonly onSessionSaved: CodegenTypes.EventEmitter<Session>;
  readonly onSignedOut: CodegenTypes.EventEmitter<void>;
}
```

JS subscribes through the typed module: `const sub = TypeConf.onSessionSaved(s => ...)`,
then `sub.remove()`. The value follows the same rule as a parameter (one kind of
JS value), and can't be `null` (React Native's rule).

- **C++:** the typed base has `emitOnSessionSaved(models::Session value)`, which the
  compiler checks, and React Native's `emitOnSignedOut()`. Both can be called
  from any thread.
- **Kotlin:** `emitOnSessionSavedTyped(session)` sends a typed value. The module
  implements one hook per event with React Native's protected emitter:
  `override fun emitOnSessionSavedRaw(value: ReadableMap) = emitOnSessionSaved(value)`.
  An event without a value is sent with React Native's `emitOnSignedOut()`.
- **Swift:** the implementation gets `events` (declare `public var events: NativeXEvents!`)
  and calls `events.onSessionSaved(session)`. The Objective-C++ module derives from
  React Native's `NativeXSpecBase`, declares `NativeXEventEmitting` (the base class
  already implements it), and creates the bridge with `initWithImpl:events:self`.

From the same spec, the generator writes the loose spec React Native's codegen
reads (`specs/NativeTypeConf.ts`, typed with `Object` where yours has a model)
and the typed module app code imports (`src/turbo/TypeConf.ts`, typed with
your models).

### Keeping an existing method as it is: `@passthrough`

When you migrate a module, some existing methods may need to keep React
Native's own native signature (`ReadableMap`, or `JS::NativeX::Foo &` on iOS)
along with the code that uses it. Tag them:

```ts
/** @passthrough */
start(options: StartOptions, onDone: (summary: string) => void): void;
```

The method and the types it uses are copied into the loose spec as React
Native types, so React Native generates what it would have from a
hand-written spec, and you implement it on React Native's types as before.
Only types React Native's codegen accepts can be used there; anything else
(`Record`, tuples, `Omit`, a mixed union, ...) is reported at generation time,
with the parameter's name.

## Kotlin and Swift modules

Some modules are written in Kotlin and Swift rather than C++, for example a
module that extends React Native's `Native<X>Spec` and also implements other
interfaces. List those specs under `platformModules`, and turn on the Kotlin
and Swift output:

```jsonc
"tsCodegen": {
  "kotlin": { "package": "com.example.app.models" },   // out: "native/generated/kotlin"
  "swift": {},                                         // prefix: "", out: "native/generated/swift"
  "platformModules": { "NativeLobby": "LobbyModule" }  // spec -> the module class registered for it
}
```

The spec is written exactly like one for a C++ module. In place of a C++ base
class, each platform module gets:

| Generated | What it is |
|---|---|
| `<kotlin.out>/<Model>.kt`, `<swift.out>/<Model>.swift` | The models, for every model file |
| `<kotlin.out>/NativeXTyped.kt` | `interface NativeXTyped` with the typed methods, and one `<method>FromJs` helper per method |
| `<swift.out>/NativeXTyped.swift` | `protocol NativeXTyped`, and `@objc class NativeXTypedBridge`, which converts React Native's values |
| `TsCodegen.kt`, `TsCodegenRN.kt`, `TsCodegen.swift` | A small runtime: readers, `Tuple2`…, `Box`, `JSONValue`, `TypedPromise`, `TsCodegenException` / `TsCodegenError` |

Gradle adds the Kotlin folder to the app's sources and CocoaPods adds the
Swift files to the app target. React Native's own codegen still generates
`NativeXSpec` from the loose spec, and `ts-codegen` registers the module class
under `codegenConfig.ios.modulesProvider`.

### Android: one line per method

The module keeps extending React Native's spec and also implements the
generated interface. Each React Native override forwards to its helper, and
your code works on typed values:

```kotlin
class LobbyModule(ctx: ReactApplicationContext) : NativeLobbySpec(ctx), NativeLobbyTyped {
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

A typed method with only primitive parameters (or none) and no promise would
have the same JVM signature as React Native's override, so its typed version
is named `<method>Typed` (`currentPreferencesTyped` above).

### iOS: a Swift class behind a one-line Objective-C++ forward

React Native's iOS protocol is Objective-C, so the module class stays
Objective-C++ (`.mm`). Each method forwards to the generated Swift bridge, and
your implementation is a Swift class that conforms to the generated protocol:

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

### How TypeScript maps to Kotlin and Swift

| TypeScript | Kotlin | Swift |
|---|---|---|
| `string`, `number`, `boolean` | `String`, `Double`, `Boolean` | `String`, `Double`, `Bool` |
| `number & { __brand: "int32" }` / `"int64"` | `Int` / `Long`, checked on the wire | `Int32` / `Int64`, checked on the wire |
| interface or object type (including `Partial`, `Pick`, `Omit`, `&`, mapped types) | `data class` | `struct` (Equatable) |
| `x?: T` / `T \| null` | `T? = null` / `T?` | `T? = nil` / `T?` |
| string-literal union, `enum`, `keyof T` | `sealed class` with a `data object` per value, plus `Unknown(raw)` | `enum` with a case per value, plus `.unknown(raw)` |
| `{ kind: "a"; ... } \| { kind: "b"; ... }`, `string \| number`, ... | `sealed interface` with one case per member | `enum` with associated values |
| `T[]`, `Record<K, V>`, `[A, B]` | `List<T>`, `Map<K, V>`, `Tuple2<A, B>` | `[T]`, `[K: V]`, `Tuple2<A, B>` |
| `[A, B?]`, `[A, ...B[]]` | `Tuple2<A, B?>`, `Tuple2<A, List<B>>` | `Tuple2<A, B?>`, `Tuple2<A, [B]>` |
| generic `Page<T>` | `Page<T>` | `Page<T>` |
| a type that contains itself | as written | `Box<T>` on the recursive field |
| template literal | `String` | `String` |
| `unknown` | `Any?` | `JSONValue` |
| callback `(a: A) => void` | `(A) -> Unit`, callable from any thread, at most once | `@escaping (A) -> Void`, the same |
| `Promise<T>` | `TypedPromise<T>` | `TypedPromise<T>` |
| `Promise<void>` | `TypedPromise<Unit>`, `promise.resolve()` | `TypedPromise<Void>`, `promise.resolve()` |
| optional method `m?(...)` | a default in the interface (no-op, rejected promise, or an exception) | a default in a protocol extension (the same) |

Set `swift.prefix` (for example `"App"`) when generated Swift names could
clash with the app's or a library's own types.

**Unknown enum values.** An over-the-air JS update can send a value this
native build has never seen. Kotlin and Swift decode it as `Unknown(raw)` /
`.unknown(raw)` instead of rejecting it, so `when` and `switch` make you
handle it. C++ stays strict.

**When JS sends the wrong shape** (a missing field, a wrong type), the error
names the path, as in `patch.sortBy: expected a string`. Where it goes depends
on the method:

| Method returns | The error |
|---|---|
| `Promise<T>` | rejects the promise with code `E_TS_CODEGEN` |
| a value (a sync method) | is thrown, and JS receives it as an exception |
| `void` | goes to `onTsCodegenError(method, error)`, which logs by default; override it to report |

## Watching and sync checks

Builds regenerate on their own. Between builds:

```sh
npx ts-codegen . --watch    # regenerate on every save
npx ts-codegen . --verify   # is anything out of sync? (exit 1 if so)
npx ts-codegen . --check    # full check: regenerate into a copy and compare
```

- **`--watch`** (chokidar) watches the models, the typed specs, the files
  `copy` brings in, `package.json`, and the generator's own sources. On a
  change it regenerates and logs which file changed and how long it took
  (about 0.2 s from save to updated header). A TypeScript error is printed
  and the watcher keeps running. On start it regenerates only if something is
  out of sync.
- **Source checksums.** Every file generated from TypeScript carries a line
  under its banner:

  ```cpp
  // AUTO-GENERATED from src/native-models/lobby.ts - do not edit by hand; regenerate instead.
  // ts-codegen-sources: fnv1a64=9e93fbc13bb25b8d src/native-models/lobby.ts
  ```

  The hash (FNV-1a 64: a change detector, not a security check) covers the
  file's TypeScript source and everything it imports, transitively.
- **`--verify`** re-hashes those sources and lists every generated file whose
  TypeScript changed or was deleted since it was generated. It only reads
  files (no CMake, no generator) and takes well under a second, so it suits a
  pre-commit hook.
- **`--check`** regenerates everything into a temporary copy and compares. It
  also catches what `--verify` can't: a model that was never generated, and a
  generated file edited by hand.

## Libraries and CI

A library ships its generated files, so apps that use it don't need the
generator. Commit `native/generated`, the Kotlin and Swift output, the loose
specs and `src/turbo`, and in CI run:

```sh
npx ts-codegen <library root> --check
```

It exits 1 and lists the files when a generated file is missing, out of date,
edited by hand, or no longer generated.

## Pitfalls

- **iOS drops `null` values.** React Native leaves a key out of the
  `NSDictionary` when its value is `null`, so the Kotlin and Swift readers read
  a missing `T | null` field as `null`. A missing required field is still an
  error.
- **Numbers are `Double`.** JS has no integer type, so `number` is a `Double`
  everywhere.
- **Callbacks run at most once.** This is React Native's rule. A second call is
  ignored and logged; use an event emitter for repeated events.
- **Your own Swift types.** Generated names live in the app's module; if one
  clashes with your code, set `swift.prefix`.
- **A new method or a changed signature needs `pod install`**, as with any
  React Native spec. A changed model doesn't.
- **CocoaPods and the locale.** With recent Ruby, `pod install` fails with an
  encoding error unless the shell's locale is UTF-8 (`export LANG=en_US.UTF-8`).

## Files

| File | What |
|---|---|
| `react-native.config.js`, `ts-codegen.podspec`, `android/` (repository root) | What React Native's autolinking reads: the Android library (generate task, generated Kotlin, `cpp/CMakeLists.txt` for the app's C++ modules) and the iOS pod (configures the app target at pod install) |
| `generate.js` | The `ts-codegen` npm command: `init`, generate, `--watch`, `--verify`, `--check`. Builds the C++ generator when needed (`TS_CODEGEN_BUILD_DIR` points it at an existing build). |
| `app-config.js` | Reads and checks the app's setup; every misstep's error message |
| `init.js` | `ts-codegen init` |
| `autolink.js` | Generation when React Native's CLI loads `react-native.config.js` (at `pod install`), before React Native's codegen reads the specs |
| `watch.js` | The watcher behind `--watch` |
| `ts_codegen.rb` | iOS: configures the app target (called by the pod's CocoaPods hook) |
| `ios/TsCodegen.m` | The pod's one (empty) source file |
| `test/generate.test.js` | Tests against a throwaway app (`npm test` at the repo root, or ctest `ToolsRn`) |
