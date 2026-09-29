// ===========================================================================
// Phase 3 — emitter implementation.
// Formatting: Allman braces, 4-space indent, values default-initialised so a
// freshly constructed struct is always in a valid state.
//
// Phase 4 addition: right after each enum/struct definition, emit its
// nlohmann::json helpers (NLOHMANN_JSON_SERIALIZE_ENUM for enums,
// to_json/from_json for structs) so the generated header is immediately
// JSON-serializable. nlohmann handles primitives, vectors, and (string-keyed)
// maps natively; the one thing it doesn't know is std::optional, so that's
// the one case emitStructSerialization special-cases: an absent field is
// omitted from the JSON object entirely, matching how an optional TS field
// is normally either left out of the payload or sent as null.
// ===========================================================================
#include "generator/emitter.hpp"

#include <cstddef>
#include <unordered_map>

namespace codegen_cli
{
    namespace
    {

        const std::string IND1 = "    ";
        const std::string IND2 = "        ";

        std::string primitiveToCpp(const std::string &ts)
        {
            if (ts == "string")
                return "std::string";
            if (ts == "number")
                return "double"; // C++ double mirrors JS number
            if (ts == "boolean")
                return "bool";
            return ts; // enum / model name passes through unchanged
        }

        std::unordered_map<std::string, std::string> enumFirstMembers(
            const std::vector<ModelSchema> &schemas)
        {
            std::unordered_map<std::string, std::string> first;
            for (const ModelSchema &s : schemas)
                if (s.cppKind == CppKind::EnumClass && !s.fields.empty())
                    first.emplace(s.name, s.fields.front().name);
            return first;
        }

        // `{...}` brace-initialiser so structs never hold indeterminate values.
        std::string defaultInit(
            const FieldSchema &f,
            const std::unordered_map<std::string, std::string> &enumFirst)
        {
            if (f.optional || f.isArray)
                return ""; // optional / empty vector are already valid
            if (f.category == FieldCategory::Primitive)
            {
                if (f.tsType == "number")
                    return "{0}";
                if (f.tsType == "boolean")
                    return "{false}";
                return ""; // std::string default-constructs empty
            }
            if (f.category == FieldCategory::Enum)
            {
                const auto it = enumFirst.find(f.tsType);
                if (it != enumFirst.end())
                    return "{" + f.tsType + "::" + it->second + "}";
            }
            return ""; // nested struct default-constructs
        }

        std::string emitEnum(const ModelSchema &e)
        {
            std::string out = IND1 + "enum class " + e.name + "\n" + IND1 + "{\n";
            for (std::size_t i = 0; i < e.fields.size(); ++i)
            {
                out += IND2 + e.fields[i].name;
                if (i + 1 < e.fields.size())
                    out += ",";
                out += "\n";
            }
            return out + IND1 + "};";
        }

        std::string emitStruct(
            const ModelSchema &s,
            const std::unordered_map<std::string, std::string> &enumFirst)
        {
            std::string out = IND1 + "struct " + s.name + "\n" + IND1 + "{\n";
            for (const FieldSchema &f : s.fields)
                out += IND2 + fieldToCpp(f) + " " + f.name + defaultInit(f, enumFirst) + ";\n";
            return out + IND1 + "};";
        }

        // The field's C++ type with the std::optional<...> wrapper stripped —
        // what to_json/from_json exchange with nlohmann for an optional field.
        std::string innerCppType(const FieldSchema &f)
        {
            FieldSchema inner = f;
            inner.optional = false;
            return fieldToCpp(inner);
        }

        // NLOHMANN_JSON_SERIALIZE_ENUM(Name, {{Name::A, "wireA"}, ...}) — the
        // wire values are the TS string-enum literals the parser captured
        // (schema.hpp's FieldSchema::wireValue), not the C++ member names.
        std::string emitEnumSerialization(const ModelSchema &e)
        {
            std::string out = IND1 + "NLOHMANN_JSON_SERIALIZE_ENUM(" + e.name + ", {\n";
            for (const FieldSchema &m : e.fields)
            {
                const std::string wire = m.wireValue.empty() ? m.name : m.wireValue;
                out += IND2 + "{" + e.name + "::" + m.name + ", \"" + wire + "\"},\n";
            }
            return out + IND1 + "})";
        }

        // to_json/from_json for one struct. Required fields delegate entirely
        // to nlohmann (`j[name] = v.name;` / `j.at(name).get_to(v.name);`);
        // optional fields add/check the key manually since nlohmann has no
        // built-in std::optional support.
        std::string emitStructSerialization(const ModelSchema &s)
        {
            std::string toJ = IND1 + "inline void to_json(nlohmann::json &j, const " +
                              s.name + " &v)\n" + IND1 + "{\n" + IND2 +
                              "j = nlohmann::json::object();\n";
            std::string fromJ = IND1 + "inline void from_json(const nlohmann::json &j, " +
                                s.name + " &v)\n" + IND1 + "{\n";

            for (const FieldSchema &f : s.fields)
            {
                const std::string key = "\"" + f.name + "\"";
                // A Record<K, V> with a non-string K (`number`, or an enum)
                // isn't a JSON object to nlohmann's own to_json/from_json —
                // it silently falls back to an array of [key, value] pairs.
                // record_support builds/reads the real object instead.
                const bool nonStringKeyedMap =
                    f.category == FieldCategory::Map && f.keyType != "string";

                if (f.optional)
                {
                    toJ += IND2 + "if (v." + f.name + ".has_value())\n" +
                           IND2 + IND1 + "j[" + key + "] = *v." + f.name + ";\n";
                    // A present-but-null key means the same thing as an
                    // absent one: both are "no value", not "value is null".
                    fromJ += IND2 + "if (j.contains(" + key + ") && !j.at(" + key +
                             ").is_null())\n" +
                             IND2 + IND1 + "v." + f.name + " = j.at(" + key + ").get<" +
                             innerCppType(f) + ">();\n" +
                             IND2 + "else\n" +
                             IND2 + IND1 + "v." + f.name + " = std::nullopt;\n";
                }
                else if (nonStringKeyedMap)
                {
                    const std::string valueType = primitiveToCpp(f.tsType);
                    toJ += IND2 + "j[" + key + "] = record_support::toJsonObject(v." +
                           f.name + ");\n";
                    if (f.keyType == "number")
                        fromJ += IND2 + "v." + f.name + " = record_support::numberKeyedFromJson<" +
                                 valueType + ">(j.at(" + key + "));\n";
                    else
                        fromJ += IND2 + "v." + f.name + " = record_support::enumKeyedFromJson<" +
                                 primitiveToCpp(f.keyType) + ", " + valueType + ">(j.at(" + key + "));\n";
                }
                else
                {
                    toJ += IND2 + "j[" + key + "] = v." + f.name + ";\n";
                    fromJ += IND2 + "j.at(" + key + ").get_to(v." + f.name + ");\n";
                }
            }

            toJ += IND1 + "}";
            fromJ += IND1 + "}";
            return toJ + "\n\n" + fromJ;
        }

    } // namespace

    std::string fieldToCpp(const FieldSchema &field)
    {
        std::string t;
        if (field.category == FieldCategory::Map)
        {
            const std::string key = primitiveToCpp(field.keyType);
            const std::string value = primitiveToCpp(field.tsType);
            // string/number keys are hashable -> unordered_map; enums use ordered map.
            const bool hashable = field.keyType == "string" || field.keyType == "number";
            t = (hashable ? "std::unordered_map<" : "std::map<") + key + ", " + value + ">";
        }
        else
        {
            t = primitiveToCpp(field.tsType);
            if (field.isArray)
                t = "std::vector<" + t + ">";
        }
        if (field.optional)
            t = "std::optional<" + t + ">";
        return t;
    }

    std::string generateHeader(const std::vector<ModelSchema> &schemas,
                               const std::string &source)
    {
        const auto enumFirst = enumFirstMembers(schemas);

        // Enums are grouped first with no blank line between them; each struct is
        // its own block. Blocks are then joined by a blank line. An enum/struct's
        // nlohmann::json helpers immediately follow its own definition.
        std::vector<std::string> parts;
        std::string enumsJoined;
        bool haveEnum = false;
        for (const ModelSchema &s : schemas)
        {
            if (s.cppKind != CppKind::EnumClass)
                continue;
            if (haveEnum)
                enumsJoined += "\n\n";
            enumsJoined += emitEnum(s) + "\n\n" + emitEnumSerialization(s);
            haveEnum = true;
        }
        if (haveEnum)
            parts.push_back(enumsJoined);
        for (const ModelSchema &s : schemas)
            if (s.cppKind == CppKind::Struct)
                parts.push_back(emitStruct(s, enumFirst) + "\n\n" + emitStructSerialization(s));

        std::string body;
        for (std::size_t i = 0; i < parts.size(); ++i)
        {
            if (i != 0)
                body += "\n\n";
            body += parts[i];
        }

        const std::string banner =
            "// ===========================================================================\n"
            "// AUTO-GENERATED from " +
            source +
            " - do not edit by hand; regenerate instead.\n"
            "//   string -> std::string   number -> double   boolean -> bool\n"
            "//   enum   -> enum class     T[]   -> std::vector<T>   x? -> std::optional<T>\n"
            "// Every enum/struct is followed by its nlohmann::json to_json/from_json.\n"
            "// ===========================================================================\n";

        // Extra STL headers only when a Record<K, V> field needs them.
        bool needUnorderedMap = false;
        bool needMap = false;
        bool needRecordSupport = false;
        for (const ModelSchema &s : schemas)
            for (const FieldSchema &f : s.fields)
                if (f.category == FieldCategory::Map)
                {
                    if (f.keyType == "string" || f.keyType == "number")
                        needUnorderedMap = true;
                    else
                        needMap = true;
                    if (f.keyType != "string")
                        needRecordSupport = true;
                }

        std::string includes =
            "#include <nlohmann/json.hpp>\n"
            "#include <optional>\n#include <string>\n#include <vector>\n";
        if (needMap)
            includes += "#include <map>\n";
        if (needUnorderedMap)
            includes += "#include <unordered_map>\n";
        if (needRecordSupport)
            includes += "#include \"json/record_support.hpp\"\n";

        return "#pragma once\n" + banner + includes + "\n" +
               "namespace models\n{\n\n" +
               body + "\n\n} // namespace models\n";
    }

} // namespace codegen_cli
