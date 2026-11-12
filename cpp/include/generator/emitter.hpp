#pragma once
// ===========================================================================
// C++17 model-header emitter.
// Turns `ModelSchema[]` into a header of enums, aliases and structs, each
// with nlohmann::json to_json/from_json (keyed on the TS wire format) and a
// memberwise operator==, so a generated header is JSON-serializable the
// moment it's produced. Phase E: types are recursive TypeRefs; unions get
// generated std::variant serializers, literal-typed fields become
// `static constexpr` constants, generic interfaces become class templates.
// ===========================================================================
#include <string>
#include <vector>

#include "generator/schema.hpp"
#include "generator/type_utils.hpp"

namespace codegen_cli
{

    // Full C++ type of a field (already includes std::optional for x?: T).
    //   string -> std::string   number -> double   boolean -> bool
    //   T[] -> std::vector<T>    x? -> std::optional<T>   A | B -> std::variant<A, B>
    // `typePrefix` qualifies enum/model names ("models::") for code emitted
    // outside namespace models.
    std::string fieldToCpp(const FieldSchema &field, const std::string &typePrefix = "");

    struct HeaderContext
    {
        // Headers of other model files this one uses ("money.hpp"); included
        // relative to the generated header, so all sit in one directory.
        std::vector<std::string> includes;
        // Resolves types declared in those other files.
        SchemaLookup lookup;
    };

    // Render a complete .hpp for the given schemas (in emission order).
    std::string generateHeader(const std::vector<ModelSchema> &schemas,
                               const std::string &source = "TypeScript models",
                               const HeaderContext &context = {});

    // Shared with the bridging emitter.
    std::string templateHead(const ModelSchema &s, bool withDefaults);
    std::string templateArgs(const ModelSchema &s);
    SchemaLookup combinedLookup(const std::vector<ModelSchema> &schemas, const SchemaLookup &fallback);
    // Every std::variant used by `schemas`, each after the variants nested in it.
    std::vector<TypeRef> variantsInOrder(const std::vector<ModelSchema> &schemas, const SchemaLookup &lookup);

} // namespace codegen_cli
