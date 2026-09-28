#pragma once
// ===========================================================================
// Phase 3 — C++17 emitter (the type-mapping engine made concrete).
// Turns `ModelSchema[]` into a beginner-friendly header that reproduces the
// hand-written gold standard in cpp/include/models/.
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
    std::string generateHeader(const std::vector<ModelSchema> &schemas,
                               const std::string &source = "TypeScript models");

} // namespace codegen_cli
