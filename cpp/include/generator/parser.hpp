#pragma once
// ===========================================================================
// Phase 3 — regex-based TypeScript parser (MVP, no Compiler AST).
// Extracts the "Supported Subset" (enums, interfaces, object-literal type
// aliases) from a .ts source string into `ModelSchema[]`.
// ===========================================================================
#include <string>
#include <vector>

#include "generator/schema.hpp"

namespace codegen_cli
{

    // Parse every supported model from a self-contained TypeScript source.
    // Enum-vs-model classification is resolved against enums in the same source.
    std::vector<ModelSchema> parseModels(const std::string &source);

} // namespace codegen_cli
