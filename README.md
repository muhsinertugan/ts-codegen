# ts-codegen

Write your data types once, in TypeScript, and use them as real native types.
ts-codegen reads TypeScript interfaces, type aliases and enums and generates:

- **C++17 structs and enums** with JSON serialization (`nlohmann::json`).
- **React Native JSI bridging** (`Bridging<T>`), so a C++ TurboModule takes and
  returns the generated types directly.
- **Typed TurboModule bases**: from a TurboModule spec written with your types,
  a C++ base class with typed pure virtual methods, so the compiler checks the
  native module against the TypeScript.
- **Kotlin and Swift** models and typed adapters, for TurboModules written in
  Kotlin and Swift.

The generator is written in C++. The React Native integration (build hooks,
watcher, CI checks) is a small Node.js package in `tools/rn`.

```ts
// app-config.ts
export interface FeatureFlags { darkMode: boolean; betaSearch: boolean; }

export interface AppConfig {
  appName: string;
  buildNumber: number;
  flags: FeatureFlags;
  supportedLocales: string[];
  cacheTtlSeconds?: number;
}
```

```cpp
// app_config.hpp (generated; excerpt)
namespace models {
    struct FeatureFlags { bool darkMode{false}; bool betaSearch{false}; };

    struct AppConfig {
        std::string appName;
        double buildNumber{0};
        FeatureFlags flags;
        std::vector<std::string> supportedLocales;
        std::optional<double> cacheTtlSeconds;
    };
    // + to_json / from_json, operator==, and in app_config.bridging.hpp Bridging<T>
}
```

## Contents
- [Build and test](#build-and-test)
- [The `ts-codegen` command](#the-ts-codegen-command)
- [How TypeScript maps to C++](#how-typescript-maps-to-c)
- [What the generated C++ does](#what-the-generated-c-does)
- [Using it in a React Native app](#using-it-in-a-react-native-app)
- [Repository layout](#repository-layout)
- [Tests and CI](#tests-and-ci)
- [Performance](#performance)

## Build and test

Requirements: CMake 3.20+, a C++17 compiler (clang or gcc), Node.js 18+ with
npm. The configure step downloads GoogleTest and nlohmann/json, and the React
Native compile check downloads React Native's headers with `npm pack`.

```sh
npm install                      # tools/rn dependencies (chokidar)
cmake -S . -B build
cmake --build build
ctest --test-dir build           # the whole suite
(cd ts && npm install && npm run typecheck && npm test)
```

The build generates the C++ for the models in `ts/src/models/` into
`build/generated/models/` whenever a model or the generator changes. Code
includes them as `"generated/models/<name>.hpp"`; there is no hand-written
copy. Build options, sanitizers and Android/iOS cross builds are described in
[`cmake/README.md`](cmake/README.md).

## The `ts-codegen` command

The build produces `build/ts-codegen`:

```sh
./build/ts-codegen                         # every model in ts/src/models -> cpp/generated/models
./build/ts-codegen --out DIR a.ts b.ts     # given files -> DIR
./build/ts-codegen --help                  # every option
```

- Files the inputs import (relative imports) are generated too, so every
  `#include` between generated headers resolves.
- Each input `x.ts` produces `x.hpp` (types and JSON) and `x.bridging.hpp`
  (JSI). With `--kotlin-out` / `--swift-out` it also writes Kotlin and Swift.
- An input declaring `interface Spec extends TurboModule` is a TurboModule
  spec. The `--rn-*` options say where its outputs go. Apps don't call these by
  hand; `tools/rn` does.
- Only files whose content changed are rewritten, so incremental builds stay
  incremental.
- Exit status: 0 on success, 1 if any file failed, 2 on bad usage.

**It fails loudly.** Anything the generator can't represent faithfully is
reported as `file: error: <path>: <reason and fix>`, nothing is written for
that file, and the command exits 1, which fails the build:

```text
order.ts: error: Order.placedAt: Date: a Date isn't a JSON/JSI value (it arrives as a string or an object); use an ISO-8601 string or epoch milliseconds (number)
```

**It finds the repository root** (for the defaults above) from `--root`, then
`$TS_CODEGEN_REPO_ROOT`, then the checkout it was built from, then the working
directory and its parents. With explicit files and `--out` it needs none of
these and runs from anywhere.

## How TypeScript maps to C++

| TypeScript | C++ |
|---|---|
| `string` / `number` / `boolean` | `std::string` / `double` / `bool` |
| `interface`, object type alias, inline `{ ... }`, `A & B`, `extends`, `Partial` / `Required` / `Readonly` / `Pick` / `Omit`, mapped types (with key remapping: `` [K in keyof T as `get${Capitalize<string & K>}`] ``, `as Exclude<K, "id">`), `T["k"]` | `struct` (synthesized where needed) |
| `enum`, `const enum` (including computed members: `1 << 2`, `A \| B`, string concatenation) | `enum class` with the TS wire values |
| `"a" \| "b"`, `1 \| 2`, `` `${A}-${B}` ``, `keyof T`, `(typeof X)[keyof typeof X]`, `(typeof ARR)[number]`, `Exclude` / `Extract` / `Uppercase` ... | `enum class` |
| `kind: "circle"` (a single literal) | `static constexpr` constant, written and checked on the wire |
| `T[]`, `Array<T>`, `readonly T[]`, `ReadonlyArray<T>`, `T[][]` | `std::vector<...>`, nested to any depth |
| `[A, B]`, `[x: A, y: B]` | `support::Tuple<A, B>` |
| `[A, B?]` (may end early; a missing or `null` element is empty), `[A, ...B[]]` | `support::Tuple<A, support::Opt<B>>`, `support::Tuple<A, support::Rest<B>>` |
| `Record<K, V>`, `{ [k: string]: V }` (K string, number, enum or literals) | `std::unordered_map` / `std::map` |
| `x?: T`, `T \| undefined` | `std::optional<T>`, omitted when empty |
| `T \| null` | `std::optional<T>`, sent as `null` |
| `A \| B` (objects with a literal discriminant, or different JSON kinds) | `std::variant<A, B>` |
| `interface Page<T>`, `type Pair<A, B = string> = {...}` | class templates (`Page<Product>`) |
| `type Maybe<T> = T \| null` and other generic aliases | expanded where used |
| `type ID = string`, `string & { __brand: "Id" }` | `using ID = std::string;` |
| `number & { __brand: "int32" }`, `number & { __brand: "int64" }` | `support::Int32` / `support::Int64`: whole numbers, checked on the wire (`1.5` or `2^40` is an error); int64 is limited to ±(2⁵³−1), what a JS number holds exactly |
| a type that contains itself (`parent?: Node`) | `support::Box<T>` where needed |
| `unknown` / `any` / `object` | `nlohmann::json` |
| `import { A as B } from "./x"`, `import * as M`, re-exports | `#include "x.hpp"` |

Field names that aren't C++ identifiers (`"content-type"`, `class`) become
`content_type` / `class_`; the wire key stays the TypeScript name.

**Refused, with a reason and a fix:** functions and methods (callbacks belong
in a TurboModule spec), `Date`, `Map` / `Set`, `Promise`, `bigint`, classes,
conditional types, an `as` clause that doesn't evaluate to string literals, a
rest tuple element that isn't last, unions whose members look the same on the wire (`string[] | number[]`, two
string enums), object unions without a literal discriminant, recursive
aliases (`type J = string | J[]`; use an interface or `unknown`), and types
imported from packages.

**Limit: nesting depth.** The decoders and the generated types recurse, so a
recursive type (`interface TreeNode { children: TreeNode[] }`) fed very deeply
nested input can overflow the stack: in tests, a few thousand levels on an 8 MB
stack and a few hundred on a 512 KB one. Real data (a comment thread, a
category tree) is a handful of levels deep and is fine. If you pass
user-controlled JSON of arbitrary depth to a typed module, limit its depth
before it reaches native code.

## What the generated C++ does

Every generated header starts with where it came from and a checksum of its
sources (see [sync checks](tools/rn/README.md#watching-and-sync-checks)):

```cpp
// AUTO-GENERATED from ts/src/models/app-config.ts - do not edit by hand; regenerate instead.
// ts-codegen-sources: fnv1a64=f856118a7f06a15c ts/src/models/app-config.ts
```

**JSON (`<model>.hpp`)**, with the same wire format TypeScript uses:
- Every struct gets `to_json` / `from_json` and a memberwise `operator==`.
- Enums are sent as their TypeScript values: `"pro"` for a string member, the
  number for a numeric one (including auto-increment: `enum P { A, B }` sends
  `0` / `1`). An unknown value throws `std::invalid_argument`; it never
  silently becomes the first member.
- Required fields must be present. Optional fields are omitted when empty, and
  an absent key and an explicit `null` both read back as `std::nullopt`.
- A `Record` with number or enum keys is a JSON object, as in JavaScript (not
  the array of pairs nlohmann would produce). Number keys are printed the way
  JavaScript prints them, and a key that isn't entirely a number is rejected.
- Runtime helpers: `cpp/include/json/json_support.hpp` and
  `cpp/include/support/value_types.hpp` (`Box`, `Tuple`).

**JSI (`<model>.bridging.hpp`)**: a `facebook::react::Bridging<T>`
specialization per enum and struct, so a C++ TurboModule method can take and
return the models (React Native 0.80+):

```cpp
// the loose spec React Native reads: echoCatalog(catalog: Object): Object
models::Catalog echoCatalog(jsi::Runtime &rt, models::Catalog catalog);
```

- The same wire rules as JSON. Errors are JS exceptions that name the path:
  `Catalog.products: Product.sku: required field is missing`.
- It converts into owning values (`std::string`, `std::vector`, ...), so
  nothing in a model points back into JS memory after the call returns.
- Kept out of `<model>.hpp`, which stays free of React Native. The bridging
  header needs C++20 and React Native's `jsi` and `react/bridging` headers.
  Runtime helpers: `cpp/include/bridging/bridging_support.hpp`.

## Using it in a React Native app

The repository is also an npm package, `ts-codegen`, and a React Native
library: autolinking wires it into the app, so the setup is three commands and
no edits to `Podfile`, `build.gradle`, CMake or `OnLoad.cpp`:

```sh
npm install --save-dev file:<path to this repo>
npx ts-codegen init          # package.json, folders, a working example
cd ios && pod install
```

After that the Android and iOS builds regenerate everything on every build.
While you edit: `npx ts-codegen --watch`; before committing: `npx ts-codegen --verify`.

Setup, typed specs, Kotlin and Swift modules, the watcher and the CI checks
are in [`tools/rn/README.md`](tools/rn/README.md).

## Repository layout

| Path | What |
|---|---|
| `cpp/src/main.cpp` | The `ts-codegen` command |
| `cpp/src/generator/` | `ts_lexer.cpp` and `ts_parser*.cpp` (tokenizer and recursive-descent parser for TS type syntax), `lowering*.cpp` (evaluates the types into the schema; `lowering_internal.hpp` lists which file does what), the emitters (`emitter.cpp` C++ and JSON, `bridging_emitter.cpp` JSI, `module_emitter.cpp` TurboModules, `kotlin_emitter.cpp` and `swift_emitter.cpp`, with their runtimes in `*_runtime.cpp`), `source_stamp.cpp` (checksums) |
| `cpp/include/generator/` | The generator's headers, including `schema.hpp` (the type model every emitter works from) |
| `cpp/include/{json,bridging,support}/` | Runtime headers the generated C++ includes |
| `cpp/tests/` | GoogleTest suite, fixtures, and the Swift parity test |
| `ts/src/models/` | Reference models (user profile, API response, app config, catalog), generated at build time |
| `tools/rn/`, `react-native.config.js`, `ts-codegen.podspec`, `android/` | The React Native integration: the `ts-codegen` npm command (`init`, generate, watch, checks) and what React Native's autolinking links into an app |
| `cmake/README.md` | Build options and cross builds |

## Tests and CI

`ctest --test-dir build` runs:

| Suite | Covers |
|---|---|
| `Parser`, `TypeMapping` (`test_parser.cpp`) | Every TypeScript construct, and the refusals and their messages |
| `Generator`, `Bridging`, `SourceStamp`, `TypeUtils` (`test_emitters.cpp`) | The model-header and bridging emitters' output, source checksums, shared helpers |
| `Modules`, `Platform` (`test_modules.cpp`) | TurboModule specs, and the Kotlin and Swift output |
| `JsonRoundTrip`, `JsonEnums`, `JsonErrors`, `JsonSupport` (`test_json.cpp`) | TS → C++ → TS round trips of the reference models from literal JSON, enum wire values, error cases, `Record` keys |
| `Features` (`test_features.cpp`) | Every construct in `fixtures/ts-features.ts`, generated and round-tripped through JSON |
| `Models` (`test_models.cpp`) | Compile-time checks that the reference models have the expected C++ types |
| `Payloads` (`test_payloads.cpp`) | The shared `cases.json` (valid payloads and 88 bad ones: wrong types, nulls, missing fields, bad tuples, unions, integer brands, record keys) decoded by C++: every bad payload is rejected, every valid one round-trips |
| `SwiftParity.SharedPayloads` (macOS) | The generated Swift decodes and re-encodes `fixtures/payloads/cases.json` like C++ does |
| `RnModules.Compile_<version>` | A fixture app's generated TurboModule base and registration file, with a C++ module implementing every method kind, compiled against React Native's real headers and RN's own codegen output (`tools/rn/test/rn-modules-check.js`) |
| `ToolsRn.GenerateVerifyCheckWatch` | `tools/rn` against a throwaway app: generation, `--verify`, `--check`, `--watch` (also `npm test`) |

The build also compiles every generated bridging header, and the generated
TurboModule bases, against React Native 0.80.3 and 0.88.0 with `-Werror`
(`-DRN_BRIDGING_CHECK_VERSIONS=...` to change the list; the module check
installs React Native and its codegen with npm, once per version).

The same payloads are decoded by the Kotlin output in a React Native app's JVM
tests, with the same expected errors; that needs React Native's Android library, so it lives outside this
repository.

`.github/workflows/ci.yml` runs on pushes to `main` and on pull requests:

| Job | Runs |
|---|---|
| `build-and-test` | Linux and macOS (clang): build, `ctest` (including the React Native compile check, the `tools/rn` tests, and Swift parity on macOS) |
| `sanitizers` | Linux: everything under AddressSanitizer and UndefinedBehaviorSanitizer |
| `android-cross-build` | Linux: everything compiled for arm64 Android with the runner's NDK |
| `typescript` | `ts/`: typecheck and Jest |

## Performance

The same typed round trip, JS → `models::Catalog` → JS, through the generated
JSI bridging and through JSON text (`JSON.stringify` → nlohmann →
`JSON.parse`). Microseconds per call, release builds, measured in a React
Native 0.80.3 test app on an iPhone 17 simulator and an arm64 Android emulator:

| products | iOS JSI | iOS JSON | Android JSI | Android JSON |
|---:|---:|---:|---:|---:|
| 1 | 10 | 78 | 6 | 83 |
| 10 | 21 | 123 | 20 | 125 |
| 100 | 184 | 557 | 176 | 549 |
| 1000 | 1884 | 6097 | 1804 | 5364 |

JSI is 3–13× faster. The gap is largest for small payloads, where JSON's fixed
cost dominates, and about 3× at 1,000 products.

### Kotlin and Swift modules

The generated Kotlin and Swift adapters replace hand-written `ReadableMap` and
`NSDictionary` code, so the comparison is with a plain module that echoes the
same payload without typed models. The typed path pays for validating every
field and building real structs, so it is slower than the untyped one; the
question is by how much.

Swift, iPhone 17 simulator, release build, echo of a game list (microseconds
per call):

| games | typed | plain RN module |
|---:|---:|---:|
| 1 | 12.0 | ~10 |
| 100 | 720 | ~590 |
| 1000 | 7285 | ~5800 |

The typed Swift module is about 1.25× the plain one. Reading `NSDictionary`
directly and caching the wire keys as `NSString` constants took it from about
2.1×.

Kotlin, Galaxy A32 (a low-end device), release build, five alternating runs:
the typed module is about 1.3–1.5× the plain `ReadableMap` module. The
optimisations so far (lazy error paths, read-only views over `ReadableMap`) are
within run-to-run noise on this device; the remaining cost needs profiling.

These are one-off measurements from the commit messages (`82dcf76`,
`dc0ea09`), not a benchmark that runs in this repository.
