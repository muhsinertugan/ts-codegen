# Typed Native Data Models Framework (C++)

2026 performance project — current scaffold covers the first three phases.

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

