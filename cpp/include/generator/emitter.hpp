#pragma once
// ===========================================================================
// Phase 3 — C++17 emitter (the type-mapping engine made concrete).
// Turns `ModelSchema[]` into a beginner-friendly header that reproduces the
// hand-written gold standard in cpp/include/models/.
//
// Phase 4 extends the same emitter: every enum gets a
// NLOHMANN_JSON_SERIALIZE_ENUM wire-value table and every struct gets a
// `to_json`/`from_json` pair (nlohmann::json's ADL customization points), so
// a generated header is JSON-serializable the moment it's produced — no
// separate hand-maintained serialization layer.
// ===========================================================================
#include <string>
#include <vector>

#include "generator/schema.hpp"

namespace codegen_cli
{

    // Full C++ type for a field, applying optional/array containers.
    //   string -> std::string   number -> double   boolean -> bool
    //   T[] -> std::vector<T>    x? -> std::optional<T>
    std::string fieldToCpp(const FieldSchema &field);

    // Render a complete .hpp for the given schemas (enums first, then structs).
    // Each enum/struct is followed immediately by its nlohmann::json helpers.
    std::string generateHeader(const std::vector<ModelSchema> &schemas,
                               const std::string &source = "TypeScript models");

} // namespace codegen_cli
