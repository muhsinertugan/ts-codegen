#pragma once
// ===========================================================================
// Phase 3 — schema types shared by the parser and the emitter.
// Mirrors the TypeScript `ModelSchema` contract (ts/src/models/…) so the two
// sides describe the same data the exact same way.
// ===========================================================================
#include <string>
#include <vector>

namespace codegen_cli
{

    // How a single field is stored once extracted from TypeScript.
    enum class FieldCategory
    {
        Primitive, // string | number | boolean
        Enum,      // reference to an enum defined in the same source
        Model,     // reference to another interface/struct
        Array,     // T[] / Array<T> — element type kept in `tsType`
        Map        // Record<K, V> — key in `keyType`, value in `tsType`
    };

    // The kind of C++ symbol a model becomes.
    enum class CppKind
    {
        Struct,
        EnumClass
    };

    struct FieldSchema
    {
        std::string name;
        std::string tsType; // element/value type name (never the [] / optional wrapper)
        FieldCategory category = FieldCategory::Primitive;
        bool optional = false; // x?: T  -> std::optional<T>
        bool isArray = false;  // T[]    -> std::vector<T>
        std::string keyType{}; // Record<K, V>: the K type (empty otherwise)

        // Only meaningful when this FieldSchema is an *enum member* (i.e. one of
        // an enum ModelSchema's `fields`): the member's original TS string-enum
        // literal (`Free = "free"` -> "free"), used as the JSON wire value so
        // serialization matches what the TS side actually sends. Falls back to
        // the member name when the source enum has no explicit string value.
        std::string wireValue{};
    };

    struct ModelSchema
    {
        std::string name;
        CppKind cppKind = CppKind::Struct;
        std::vector<FieldSchema> fields; // for enums: fields are the members
    };

} // namespace codegen_cli
