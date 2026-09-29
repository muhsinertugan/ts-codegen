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
The "contract": supported TS subset + gold-standard reference models, mirrored
by canonical C++ structs.
- `ts/src/models/supported-subset.ts` — allowed types and TS→C++ mapping
- `ts/src/models/model-schemas.ts` — extracted schema for each gold model
- `ts/src/models/{user-profile,api-response,app-config}.ts` — gold standard
- `cpp/include/models/` — canonical C++ counterparts (generator target)

```sh
cd ts && npm install && npm run typecheck && npm test
```

## Phase 3 — Code Generation Tool (Jul 1 – Aug 16)
The generator that turns the TypeScript models into the C++ headers — written
**in C++** (a regex parser, no Compiler AST), so it doubles as the project's
core Modern C++ exercise.
- `cpp/include/generator/` + `cpp/src/generator/` — schema, regex parser, and the
  type-mapping emitter (built as the `codegen` static library)
- `cpp/src/main.cpp` — the `codegen` CLI
- `cpp/tests/test_generator.cpp` — parser, type-mapping, and round-trip tests that
  diff generated output against the canonical `cpp/include/models/` headers
- Output is written to `cpp/generated/models/` (git-ignored); the hand-written
  `cpp/include/models/` stays the gold-standard oracle.

```sh
cmake -S . -B build && cmake --build build && ctest --test-dir build
./build/codegen            # regenerate headers into cpp/generated/models/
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
- `cpp/include/models/*.hpp` are the gold-standard oracle: hand-written to
  contain byte-for-byte (post-whitespace) what the generator produces,
  verified by `Generator.ReproducesCanonicalHeaders`.
- `cpp/include/models/equality.hpp` — `operator==`/`!=` for the gold models,
  needed to assert round-trip fidelity in tests; kept out of the oracle
  headers since the generator doesn't emit it.
- `cpp/tests/test_json.cpp` — enum wire-value tests, TS -> C++ -> TS
  round-trips from literal JSON payloads for all four models (including
  optional-present/absent/explicit-null and nested-struct cases), a
  double-precision round-trip check, and error-handling tests
  (`parse_error` / `type_error` / `out_of_range`).
- **Stress test — `ts/src/models/catalog.ts` / `cpp/include/models/catalog.hpp`**:
  a fourth, deliberately harder gold-standard model (three levels of struct
  nesting, an array of enum values, an optional field on a non-top-level
  struct, an optional array, and both a string-keyed and an **enum-keyed**
  `Record<K, V>`). It caught a real bug: nlohmann's own `to_json` only
  treats a map as a JSON *object* when its key type converts to
  `std::string` — for a `number`- or enum-keyed `Record<K, V>` it silently
  falls back to serializing an array of `[key, value]` pairs, which isn't
  what a TS/JS `Record<K, V>` looks like on the wire. Fixed by
  `cpp/include/json/record_support.hpp` (generic helpers building/reading
  the real object) plus an emitter branch that calls them for any
  non-string-keyed `Record` field instead of delegating straight to
  nlohmann.

```sh
cmake -S . -B build && cmake --build build && ctest --test-dir build
./build/codegen_cli         # regenerate headers, now including to_json/from_json
```

