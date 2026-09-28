// ===========================================================================
// Phase 3 — emitter implementation.
// Formatting: Allman braces, 4-space indent, values default-initialised so a
// freshly constructed struct is always in a valid state.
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
        // its own block. Blocks are then joined by a blank line.
        std::vector<std::string> parts;
        std::string enumsJoined;
        bool haveEnum = false;
        for (const ModelSchema &s : schemas)
        {
            if (s.cppKind != CppKind::EnumClass)
                continue;
            if (haveEnum)
                enumsJoined += "\n";
            enumsJoined += emitEnum(s);
            haveEnum = true;
        }
        if (haveEnum)
            parts.push_back(enumsJoined);
        for (const ModelSchema &s : schemas)
            if (s.cppKind == CppKind::Struct)
                parts.push_back(emitStruct(s, enumFirst));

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
            "// ===========================================================================\n";

        // Extra STL headers only when a Record<K, V> field needs them.
        bool needUnorderedMap = false;
        bool needMap = false;
        for (const ModelSchema &s : schemas)
            for (const FieldSchema &f : s.fields)
                if (f.category == FieldCategory::Map)
                {
                    if (f.keyType == "string" || f.keyType == "number")
                        needUnorderedMap = true;
                    else
                        needMap = true;
                }

        std::string includes = "#include <optional>\n#include <string>\n#include <vector>\n";
        if (needMap)
            includes += "#include <map>\n";
        if (needUnorderedMap)
            includes += "#include <unordered_map>\n";

        return "#pragma once\n" + banner + includes + "\n" +
               "namespace models\n{\n\n" +
               body + "\n\n} // namespace models\n";
    }

} // namespace codegen_cli
