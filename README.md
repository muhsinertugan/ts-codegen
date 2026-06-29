# Typed Native Data Models Framework (C++)

2026 performance project — current scaffold covers the two completed phases.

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
