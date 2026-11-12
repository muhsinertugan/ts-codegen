#pragma once
// ===========================================================================
// Helpers over TypeRef shared by the parser and both emitters: rendering a
// C++ type, classifying what a value looks like on the wire (to dispatch a
// std::variant), and naming conventions.
// ===========================================================================
#include <functional>
#include <string>
#include <vector>

#include "generator/schema.hpp"

namespace codegen_cli
{

    // Finds a schema by name (this file's or an imported one); nullptr if unknown.
    using SchemaLookup = std::function<const ModelSchema *(const std::string &)>;

    // C++ spelling of a type. `prefix` qualifies model names ("models::") for
    // code emitted outside namespace models.
    std::string typeToCpp(const TypeRef &type, const std::string &prefix = "");

    // What a value of this type looks like in JSON / JS — the axis a
    // std::variant is dispatched on. A mixed string/number enum is both.
    struct WireKinds
    {
        bool string = false;
        bool number = false;
        bool boolean = false;
        bool array = false;
        bool object = false;
        bool any = false; // Json / type parameter: could be anything
    };
    WireKinds wireKinds(const TypeRef &type, const SchemaLookup &lookup);

    // The type React Native's (loose) spec uses to carry a value of `type`:
    // "string", "number", "boolean", "Object" or "Object[]" (arrays). Empty
    // when the value could be more than one JS kind, which RN's generated
    // spec can't pass through (it calls asString()/asObject() on the value).
    std::string looseSpecType(const TypeRef &type, const SchemaLookup &lookup);

    // React Native codegen TypeScript for `type` (for `@passthrough` methods):
    // the named types it uses are written into `declarations` (in dependency
    // order) as `type X = ...;`, because RN's codegen doesn't follow imports.
    // Returns "" and sets `why` when RN's codegen can't express the type.
    std::string rnCodegenType(const TypeRef &type, const SchemaLookup &lookup,
                              std::vector<std::pair<std::string, std::string>> &declarations, std::string &why);

    // The literal a struct always carries in `property` (its constant field),
    // if it has one.
    const Literal *constantOf(const ModelSchema &s, const std::string &property);

    // "in-progress" -> "InProgress", "IN_PROGRESS" -> "InProgress", "fooBar" -> "FooBar".
    std::string pascalCase(const std::string &text);
    // Makes `name` a valid, non-keyword C++ identifier ("class" -> "class_").
    std::string cppIdentifier(const std::string &name);
    bool isCppKeyword(const std::string &name);

    // A C++ string literal (quoted, escaped) for `value`.
    std::string cppStringLiteral(const std::string &value);
    // A C++ numeric literal for a normalized number text: an int literal when
    // it fits, otherwise a double literal (so jsi::Value(...) isn't ambiguous).
    std::string cppNumberLiteral(const std::string &numberText);
    // Shortest decimal text that round-trips `value` ("5", "0.1", "1e+21").
    std::string numberText(double value);

    // 64-bit FNV-1a, as hex — names include guards for shared specializations.
    std::string stableHash(const std::string &text);

    // Calls `visit` on `type` and every type nested inside it.
    void forEachType(const TypeRef &type, const std::function<void(const TypeRef &)> &visit);

    // Whether a struct has any field that isn't a fixed literal (kind: "circle").
    bool hasData(const ModelSchema &s);

    // "dir/user-profile.ts" -> "dir/user-profile" (also .tsx and .d.ts).
    std::string stripTsExtension(const std::string &path);

} // namespace codegen_cli
