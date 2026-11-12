# Typed Native Data Models Framework (C++)

2026 performance project — current scaffold covers all four phases.

## Phase 1 — C++ Learning & Setup (May 6 – Jun 7)
Isolated CMake/C++17 project mirroring the React Native NDK/iOS surface.
- `cmake/README.md` — host / Android NDK / iOS build commands
- `cpp/tests/` — GoogleTest suite

```sh
cmake -S . -B build && cmake --build build && ctest --test-dir build
```

## Phase 2 — TypeScript Model Extraction (Jun 10 – Jun 28)
The "contract": supported TS subset + gold-standard reference models. The TS
files are the only source of truth; their C++ counterparts are generated.
- `ts/src/models/{user-profile,api-response,app-config,catalog}.ts` — gold standard
- The supported subset and its TS→C++ mapping: the table in *Phase E* below.
  (Phase 2 kept a hand-written TS copy of the mapping and of each model's
  schema; it was removed once the generator itself became the contract,
  since nothing kept the copy in sync with it.)

```sh
cd ts && npm install && npm run typecheck && npm test
```

## Phase 3 — Code Generation Tool (Jul 1 – Aug 16)
The generator that turns the TypeScript models into the C++ headers — written
**in C++** (hand-written, no TypeScript Compiler API), so it doubles as the
project's core Modern C++ exercise. It started as a regex extractor for a flat
subset; Phase E replaced that with a real parser (see below).
- `cpp/include/generator/` + `cpp/src/generator/` — schema, TS parser +
  lowering, and the emitters (built as the `codegen_lib` static library)
- `cpp/src/main.cpp` — the `codegen_cli` CLI; with no arguments it generates
  every model in `ts/src/models/` (except the re-exporting `index.ts`)
- `cpp/tests/test_generator.cpp` — parser, type-mapping, and emitter tests
- **Generated at build time, never hand-written**: the build runs
  `codegen_cli` into `build/generated/models/` whenever a model `.ts` file or
  the generator changes, so a header can't go stale. Code includes them as
  `"generated/models/<name>.hpp"`. There is no hand-maintained copy to drift.

```sh
cmake -S . -B build && cmake --build build && ctest --test-dir build
./build/codegen_cli        # manual run, writes to cpp/generated/models/ (git-ignored)
./build/codegen_cli --help # all options; a moved binary takes --root / $CODEGEN_REPO_ROOT
```

## Phase 4 — JSON Serialization & Round-trip Validation
`nlohmann::json` does the parsing/dumping heavy lifting; the Phase 3 emitter
generates `to_json`/`from_json` for every struct it produces, so a generated
header is JSON-serializable the moment the codegen tool runs — closing the
loop: TS model -> (Phase 3) C++ struct -> (Phase 4) JSON -> C++ struct -> TS.
- **Library integration**: `nlohmann::json` is fetched via CMake
  `FetchContent` (like GoogleTest) and hangs off the `foundation` target, so
  any translation unit that includes a model header gets it for free.
- **Helper generation**: `cpp/src/generator/emitter.cpp` now emits, right
  after each enum, a `NLOHMANN_JSON_SERIALIZE_ENUM` wire-value table (using
  the TS string-enum literal the parser captured — `"free"`, not `"Free"` —
  via `FieldSchema::wireValue` in `cpp/include/generator/schema.hpp`); and
  right after each struct, `to_json`/`from_json` free functions. Required
  fields delegate entirely to nlohmann (`j["x"] = v.x;` /
  `j.at("x").get_to(v.x);`); optional fields (`x?: T`) are hand-rolled since
  nlohmann has no built-in `std::optional` support — an absent value omits
  the key on write, and an absent *or* explicit-`null` key both parse back
  to `std::nullopt` on read.
- Every struct also gets a generated memberwise `operator==`/`!=`, so tests can
  assert `j.get<T>() == original` for any model.
- **Enums use TS's real wire values and reject unknown ones**: string members
  send their literal (`"pro"`), numeric members their number, including TS
  auto-increment (`enum P { A, B }` sends `0`/`1`, never `"A"`/`"B"`). An
  unrecognized wire value throws `std::invalid_argument` instead of silently
  becoming the first member.
- **`readonly`** fields and `readonly T[]` / `ReadonlyArray<T>` are supported
  (TS-side immutability only; the C++ field is an ordinary value).
- **Fails loudly**: anything the parser can't represent faithfully
  (functions, `Date`, `Map`/`Set`, unions it can't tell apart, ... — see
  Phase E) is reported as `file: error: ...`, no header is written for that
  file, and `codegen_cli` exits non-zero — which fails the build — instead of
  emitting C++ that's wrong or doesn't compile.
- `cpp/tests/test_json.cpp` — enum wire-value tests, TS -> C++ -> TS
  round-trips from literal JSON payloads for all four models (including
  optional-present/absent/explicit-null and nested-struct cases), a
  double-precision round-trip check, and error-handling tests
  (`parse_error` / `type_error` / `out_of_range`).
- **Stress test — `ts/src/models/catalog.ts`**:
  a fourth, deliberately harder gold-standard model (three levels of struct
  nesting, an array of enum values, an optional field on a non-top-level
  struct, an optional array, and both a string-keyed and an **enum-keyed**
  `Record<K, V>`). It caught a real bug: nlohmann's own `to_json` only
  treats a map as a JSON *object* when its key type converts to
  `std::string` — for a `number`- or enum-keyed `Record<K, V>` it silently
  falls back to serializing an array of `[key, value]` pairs, which isn't
  what a TS/JS `Record<K, V>` looks like on the wire. Fixed by
  `cpp/include/json/json_support.hpp` (generic serializers building/reading
  the real object) plus an emitter branch that calls them for any
  non-string-keyed `Record` field instead of delegating straight to
  nlohmann.

```sh
cmake -S . -B build && cmake --build build && ctest --test-dir build
```

## Phase 5 — TurboModule bridging (React Native 0.80+)
Goal: native code uses the generated types directly; no `ReadableMap` /
`NSDictionary` / hand-written parsing. Next to every `<model>.hpp`, the codegen
now also writes **`<model>.bridging.hpp`**: a `facebook::react::Bridging<T>`
specialization per enum and struct. A C++ TurboModule method can then declare
the model as a parameter or return type, and React Native's own generated spec
converts it (`bridging::callFromJs` → `Bridging<models::X>::fromJs`):

```cpp
// spec (TS) stays loose:   echoCatalog(catalog: Object): Object
models::Catalog echoCatalog(jsi::Runtime &rt, models::Catalog catalog);
```

- `cpp/src/generator/bridging_emitter.cpp` — the emitter; same wire rules as
  the JSON helpers (TS enum wire values, unknown values rejected, required
  fields must be present, optional fields omitted/`null` → `std::nullopt`,
  number/enum-keyed `Record`s as plain JS objects).
- `cpp/include/bridging/bridging_support.hpp` — the runtime helpers it calls.
  Errors are JS exceptions that name the path:
  `Catalog.products: Product.sku: required field is missing`.
- Kept out of `<model>.hpp`, which stays React-Native-free; the bridging
  header needs C++20 and RN's `jsi` + `react/bridging` headers (no folly).
- **Compile check**: the build fetches `react-native` (default `0.80.3;0.88.0`,
  via `npm pack`) and compiles every generated bridging header, plus the
  edge-case fixture `cpp/tests/fixtures/bridging-edge-cases.ts`, against each
  version with `-Werror`. Set `-DRN_BRIDGING_CHECK_VERSIONS=...` to change the
  list, or `""` to skip it.
- **Runtime check**: `../rn-spike` (outside this repo) is an RN 0.80.3 app
  whose C++ TurboModule uses the generated `catalog.bridging.hpp` on iOS and
  Android; its screen runs round-trip and error-path checks.
- **Memory safety**: bridging converts into owning value types (`std::string`,
  `std::vector`, ...), so nothing in a model refers back to JS memory once a
  call returns. `-DMODELS_SANITIZERS=address,undefined` builds and tests
  everything under ASan + UBSan. (Apple clang 17 on macOS 26.5 hangs inside
  ASan's own startup, even for an empty program; there, use `undefined`
  locally and run `address` on Linux.)

```sh
cmake -S . -B build-san -DMODELS_SANITIZERS=address,undefined -DRN_BRIDGING_CHECK_VERSIONS=""
cmake --build build-san && ctest --test-dir build-san
```

## Phase E — The full TypeScript type surface
TS is the single source of truth, so the generator now understands what real
RN codebases write, not just a flat subset — the things React Native's own
codegen can't express. The regex extractor was replaced by a tokenizer +
recursive-descent parser for TS type syntax (`cpp/src/generator/ts_parser.cpp`)
and a lowering pass that *evaluates* the types (`cpp/src/generator/lowering.cpp`).

| TypeScript | C++ |
|---|---|
| `string` / `number` / `boolean` | `std::string` / `double` / `bool` |
| `enum`, `const enum` (incl. `1 << 2`, `A \| B`, string concat) | `enum class` with the TS wire values |
| `"a" \| "b"`, `1 \| 2`, `` `${A}-${B}` ``, `keyof T`, `(typeof X)[keyof typeof X]`, `(typeof ARR)[number]`, `Exclude`/`Extract`/`Uppercase`... | `enum class` |
| `kind: "circle"` (single literal) | `static constexpr` constant, written and checked on the wire |
| `T[]`, `Array<T>`, `readonly T[]`, `T[][]` | `std::vector<...>` (nested to any depth) |
| `[A, B]`, `[x: A, y: B]` | `support::Tuple<A, B>` |
| `Record<K, V>`, `{ [k: string]: V }` (K string / number / enum / literals) | `std::unordered_map` / `std::map` |
| `x?: T`, `T \| undefined` | `std::optional<T>`, omitted when empty |
| `T \| null` | `std::optional<T>`, sent as `null` |
| `A \| B` (objects with a literal discriminant, or different JSON kinds) | `std::variant<A, B>` |
| inline `{ ... }`, `A & B`, `extends`, `Partial`/`Required`/`Readonly`/`Pick`/`Omit`, mapped types, `T["k"]` | a (synthesized) `struct` |
| `interface Page<T>`, `type Pair<A, B = string> = {...}` | class templates (`Page<Product>`) |
| `type Maybe<T> = T \| null` and other generic aliases | expanded where used |
| `type ID = string`, `string & { __brand: "Id" }` | `using ID = std::string;` |
| recursive types (`parent?: Node`) | `support::Box<T>` where needed |
| `unknown` / `any` / `object` | `nlohmann::json` |
| `import { A as B } from "./x"`, `import * as M`, re-exports | `#include "x.hpp"` (imported files are generated too) |

Field names that aren't C++ identifiers (`"content-type"`, `class`) become
`content_type` / `class_`; the wire key stays the TS name.

**Still refused, with a reason and a fix** (the file fails, nothing is
written): functions/methods (callbacks belong in the TurboModule spec),
`Date`, `Map`/`Set`, `Promise`, `bigint`, classes, conditional types, mapped
types with `as`, optional/rest tuple elements, unions whose members look the
same on the wire (`string[] | number[]`, two string enums), object unions
without a literal discriminant, recursive *aliases* (`type J = string | J[]`;
use an interface or `unknown`), and types imported from packages.

- `cpp/include/support/value_types.hpp` — `Box<T>` and `Tuple<...>`.
- `cpp/include/json/json_support.hpp` — nlohmann serializers for optionals,
  enum/number-keyed maps, `Box`, `Tuple` at any nesting depth; each
  `std::variant` gets a generated serializer.
- `cpp/include/bridging/bridging_support.hpp` — the same for JSI, plus
  `nlohmann::json` <-> `jsi::Value` for `unknown`.
- `cpp/tests/fixtures/ts-features.ts` — every construct above; generated at
  build time, round-tripped through JSON by `cpp/tests/test_features.cpp`,
  its bridging compiled against RN 0.80.3 / 0.88.0, and round-tripped through
  JSI on iOS and Android by the `../rn-spike` app.

## Phase F — App integration: typed TurboModules end to end
You write the TS types once, and native code uses them directly. In an app:
- **Typed specs.** You write `typed-specs/Native<X>.ts` with the real model
  types in method signatures. From it, `codegen_cli` generates:
  - the loose spec React Native's codegen reads
  - the typed module app code imports (`src/turbo/<X>.ts`)
  - a C++ base class, `Native<X>Typed`, whose pure virtual methods take and
    return `models::X`, `AsyncCallback<...>` (callbacks, callable from any
    thread) and `AsyncPromise<...>` (promises), so the compiler checks the
    native module against the TypeScript
  - the iOS provider and the Android registry
  Code: `cpp/src/generator/module_emitter.cpp`.
- **Build hooks** (`tools/rn/`, see its README):
  - `generate.js` runs the generator. It writes only the files that changed,
    so incremental builds stay incremental.
  - Gradle runs it before RN's codegen and `preBuild`, and CMake compiles the
    modules.
  - CocoaPods runs it before RN's codegen. It also wires the modules into the
    Xcode target and adds a regenerate build phase.
- **Pilot** (`../rn-spike/app`): `startWithConf(options: TypeConfOptions, onLogin,
  onLogout, onAuthenticatedUrl?)`. The rich options type (unions, enums,
  template literals, `Partial<Record<...>>`, a boolean-discriminated union)
  arrives as `models::TypeConfOptions`. Callbacks fire from a native thread, and
  `fetchSession(): Promise<Session>` resolves from native. 22/22 runtime checks
  pass on iOS and Android.
- **Benchmark** (release builds, iPhone 17 simulator / arm64 emulator). This is
  the same typed round trip, JS → `models::Catalog` → JS, through the generated
  JSI bridging versus JSON text (`JSON.stringify` → nlohmann → `JSON.parse`),
  in µs per call:

  | products | iOS JSI | iOS JSON | Android JSI | Android JSON |
  |---:|---:|---:|---:|---:|
  | 1 | 10 | 78 | 6 | 83 |
  | 10 | 21 | 123 | 20 | 125 |
  | 100 | 184 | 557 | 176 | 549 |
  | 1000 | 1884 | 6097 | 1804 | 5364 |

  JSI is 3–13× faster: the gap is largest for small payloads, where JSON's
  fixed cost dominates, and about 3× at 1,000 products.

### Kotlin and Swift (platform TurboModules)
Modules written in Kotlin and Swift (extending React Native's `Native<X>Spec`)
get the same typed system without C++. The same TS types also generate:
- **Models:** Kotlin data classes and sealed types, and Swift structs and enums.
  They support the full Phase E surface: `Partial`/`Pick`/`Omit`, `Record`,
  tuples, `keyof`, template literals, generics, recursive types, discriminated
  and mixed unions.
- **Per module:**
  - Kotlin: an `interface Native<X>Typed` plus a `<method>FromJs` helper for
    each method, so each React Native override is one line.
  - Swift: a protocol plus an `@objc` bridge that the Objective-C++ module
    forwards to.
- **Defaults:**
  - Unknown enum values decode as `Unknown(raw)`, which keeps OTA updates safe.
  - A payload of the wrong shape is reported with its path: a promise rejects,
    a sync method throws, and a void method calls `onTypedNativeError`.
- **`@passthrough` tag:** a method tagged with it keeps React Native's own
  native signature, which allows a gradual migration.
- **`generate.js --check` (CI):** fails when committed generated files
  drift. This is for libraries, which ship their generated code.

Code: `cpp/src/generator/{kotlin,swift}_emitter.cpp`. The guide is in
`tools/rn/README.md`. Parity is checked in two places:
- C++, Swift (ctest `SwiftParity`) and Kotlin (the spike's JVM tests) decode
  and re-encode the same `cpp/tests/fixtures/payloads/cases.json`.
- The spike's `NativeLobby` module passes 33/33 runtime checks on iOS and
  Android.

## Phase 6 — Model Watcher & Sync Utility (Nov 4 – Nov 22)
- **CLI watcher**: `npx typed-native <app> --watch` (`tools/rn/watch.js`,
  chokidar) regenerates whenever a model, typed spec, copied-in model file or
  the generator itself changes. It logs what changed and how long it took.
  Measured in the spike app, save → regenerated header takes **~175 ms**
  (5 runs, 171–177 ms) against the plan's 10 s target. TS errors are
  reported and the watcher keeps running.
- **Mismatch warnings (checksums)**: every file generated from TypeScript
  carries `typed-native-sources: fnv1a64=<hash> <source>|<imports>...`, a
  hash of its TS source and everything it imports
  (`cpp/include/generator/source_stamp.hpp`).
  `npx typed-native <app> --verify` re-hashes the TS and lists every
  generated file that is out of sync, without building or running the
  generator (~0.4 s). Tests: `SourceStamp.*` and
  `Parser.ResolvesImportsAcrossFiles` in `cpp/tests/test_generator.cpp`.
- In this repo itself the CMake build regenerates `build/generated/` on
  every change, so it needs neither; both are for apps and libraries.
- Setup and details: `tools/rn/README.md` → *Watching and sync checks*.

## CI
`.github/workflows/ci.yml` runs on every push to `main` and on pull requests:
- **build-and-test** (Linux and macOS, clang): the build, the GoogleTest
  suite, the RN bridging compile check, the `tools/rn` tests (ctest
  `ToolsRn`, also `npm test` at the repo root) and, on macOS, Swift parity.
- **sanitizers** (Linux): everything again under ASan + UBSan.
- **android-cross-build** (Linux, the runner's NDK): everything compiles for
  arm64 Android, with the generator built and run on the host.
- **typescript**: `ts/` typecheck and Jest.
