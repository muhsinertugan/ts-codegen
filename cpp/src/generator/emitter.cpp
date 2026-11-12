// ===========================================================================
// Model-header emitter implementation.
// Formatting: Allman braces, 4-space indent, values default-initialised so a
// freshly constructed struct is always in a valid state.
//
// Layout of a generated header (each part only needs what precedes it):
//   1. enums + their JSON helpers
//   2. forward declarations + JSON/equality prototypes for every struct
//   3. type aliases            (using X = ...)
//   4. struct definitions      (each after the structs it holds by value)
//   5. std::variant serializers (namespace nlohmann; need complete types)
//   6. struct JSON helpers + operator==
// Container conversions (optional, enum/number-keyed maps, Box, Tuple) come
// from json/json_support.hpp, so a struct's helpers are uniformly
// `j[key] = v.x` / `j.at(key).get_to(v.x)` at any nesting depth.
// ===========================================================================
#include "generator/emitter.hpp"

#include <cstddef>
#include <functional>
#include <map>
#include <set>

namespace codegen_cli
{
    namespace
    {

        const std::string IND1 = "    ";
        const std::string IND2 = "        ";
        const std::string IND3 = "            ";

        std::string literalExpr(const Literal &l)
        {
            if (l.kind == Literal::Kind::String)
                return cppStringLiteral(l.text);
            if (l.kind == Literal::Kind::Number)
                return cppNumberLiteral(l.text);
            return l.text;
        }

        std::string memberLiteral(const FieldSchema &m)
        {
            return m.wireIsNumber ? cppNumberLiteral(m.wireValue) : cppStringLiteral(m.wireValue);
        }

        // `{...}` brace-initialiser so structs never hold indeterminate values.
        std::string defaultInit(const TypeRef &t, const SchemaLookup &lookup, const std::string &prefix)
        {
            switch (t.kind)
            {
            case TypeRef::Kind::Primitive:
                if (t.name == "number")
                    return "{0}";
                if (t.name == "boolean")
                    return "{false}";
                return "";
            case TypeRef::Kind::Named:
                if (const ModelSchema *s = lookup(t.name))
                {
                    if (s->cppKind == CppKind::EnumClass && !s->fields.empty())
                        return "{" + prefix + s->name + "::" + s->fields.front().cppName + "}";
                    if (s->cppKind == CppKind::Alias)
                        return defaultInit(s->aliasOf, lookup, prefix);
                }
                return "";
            case TypeRef::Kind::TypeParam:
                return "{}";
            default:
                return "";
            }
        }

        bool hasData(const ModelSchema &s)
        {
            for (const FieldSchema &f : s.fields)
                if (!f.constant)
                    return true;
            return false;
        }

        // A member named like a type it uses (`Status Status;`) would hide that
        // type for later members, so such a struct spells types models::X.
        std::string typePrefixFor(const ModelSchema &s)
        {
            std::set<std::string> typeNames;
            for (const FieldSchema &f : s.fields)
                forEachType(f.type, [&](const TypeRef &r)
                            { if (r.kind == TypeRef::Kind::Named) typeNames.insert(r.name); });
            for (const FieldSchema &f : s.fields)
                if (typeNames.count(f.cppName) != 0)
                    return "models::";
            return "";
        }

        std::string emitEnum(const ModelSchema &e)
        {
            std::string out;
            if (!e.origin.empty())
                out += IND1 + "// from " + e.origin + "\n";
            out += IND1 + "enum class " + e.name + "\n" + IND1 + "{\n";
            for (std::size_t i = 0; i < e.fields.size(); ++i)
                out += IND2 + e.fields[i].cppName + (i + 1 < e.fields.size() ? ",\n" : "\n");
            return out + IND1 + "};";
        }

        // to_json/from_json for an enum, keyed on the TS wire values — not the
        // C++ member names. An unknown wire value throws instead of silently
        // becoming the first member.
        std::string emitEnumSerialization(const ModelSchema &e)
        {
            const bool empty = e.fields.empty();
            std::string toJ = IND1 + "inline void to_json(nlohmann::json &" + (empty ? "" : "j") + ", const " + e.name +
                              " &v)\n" + IND1 + "{\n" + IND2 + "switch (v)\n" + IND2 + "{\n";
            std::string fromJ = IND1 + "inline void from_json(const nlohmann::json &j, " + e.name + (empty ? " &" : " &v") +
                                ")\n" + IND1 + "{\n";
            for (const FieldSchema &m : e.fields)
            {
                const std::string member = e.name + "::" + m.cppName;
                toJ += IND2 + "case " + member + ":\n" + IND3 + "j = " + memberLiteral(m) + ";\n" + IND3 + "return;\n";
                fromJ += IND2 + "if (j == " + memberLiteral(m) + ")\n" + IND2 + "{\n" + IND3 + "v = " + member + ";\n" +
                         IND3 + "return;\n" + IND2 + "}\n";
            }
            toJ += IND2 + "}\n" + IND2 + "throw std::invalid_argument(\"" + e.name + ": value has no wire mapping\");\n" + IND1 + "}";
            fromJ += IND2 + "throw std::invalid_argument(\"" + e.name + ": unknown wire value \" + j.dump());\n" + IND1 + "}";
            return toJ + "\n\n" + fromJ;
        }

        std::string structType(const ModelSchema &s)
        {
            return s.name + templateArgs(s);
        }

        std::string emitPrototypes(const ModelSchema &s)
        {
            const std::string head = s.typeParams.empty() ? IND1 : IND1 + templateHead(s, false) + "\n" + IND1;
            const std::string t = structType(s);
            return head + "inline void to_json(nlohmann::json &j, const " + t + " &v);\n" +
                   head + "inline void from_json(const nlohmann::json &j, " + t + " &v);\n" +
                   head + "inline bool operator==(const " + t + " &a, const " + t + " &b);\n" +
                   head + "inline bool operator!=(const " + t + " &a, const " + t + " &b);";
        }

        std::string emitStruct(const ModelSchema &s, const SchemaLookup &lookup)
        {
            const std::string prefix = typePrefixFor(s);
            std::string out;
            if (!s.origin.empty())
                out += IND1 + "// from " + s.origin + "\n";
            if (!s.typeParams.empty())
                out += IND1 + templateHead(s, false) + "\n";
            out += IND1 + "struct " + s.name + "\n" + IND1 + "{\n";
            for (const FieldSchema &f : s.fields)
            {
                if (f.constant)
                {
                    const char *type = f.constant->kind == Literal::Kind::String   ? "const char *"
                                       : f.constant->kind == Literal::Kind::Number ? "double "
                                                                                   : "bool ";
                    out += IND2 + "static constexpr " + type + f.cppName + " = " + literalExpr(*f.constant) +
                           "; // always this value on the wire\n";
                    continue;
                }
                out += IND2 + typeToCpp(f.type, prefix) + " " + f.cppName + defaultInit(f.type, lookup, prefix) + ";\n";
            }
            return out + IND1 + "};";
        }

        std::string emitAlias(const ModelSchema &a)
        {
            return IND1 + "using " + a.name + " = " + typeToCpp(a.aliasOf) + ";";
        }

        std::string emitStructHelpers(const ModelSchema &s)
        {
            const std::string head = s.typeParams.empty() ? IND1 : IND1 + templateHead(s, false) + "\n" + IND1;
            const std::string t = structType(s);
            const bool data = hasData(s);
            const bool any = !s.fields.empty();

            std::string toJ = head + "inline void to_json(nlohmann::json &j, const " + t + (data ? " &v" : " &") + ")\n" +
                              IND1 + "{\n" + IND2 + "j = nlohmann::json::object();\n";
            std::string fromJ = head + "inline void from_json(const nlohmann::json &" + (any ? "j" : "") + ", " + t +
                                (data ? " &v" : " &") + ")\n" + IND1 + "{\n";
            for (const FieldSchema &f : s.fields)
            {
                const std::string key = cppStringLiteral(f.name);
                const std::string member = "v." + f.cppName;
                if (f.constant)
                {
                    const std::string lit = literalExpr(*f.constant);
                    const std::string shown =
                        f.constant->kind == Literal::Kind::String ? cppStringLiteral(f.constant->text) : f.constant->text;
                    toJ += IND2 + "j[" + key + "] = " + lit + ";\n";
                    fromJ += IND2 + "if (j.at(" + key + ") != " + lit + ")\n" + IND3 + "throw std::invalid_argument(" +
                             cppStringLiteral(s.name + "." + f.name + ": expected " + shown + ", got ") + " + j.at(" + key +
                             ").dump());\n";
                }
                else if (f.optional)
                {
                    toJ += IND2 + "if (" + member + ")\n" + IND3 + "j[" + key + "] = *" + member + ";\n";
                    // A present-but-null key means the same as an absent one.
                    fromJ += IND2 + "if (j.contains(" + key + ") && !j.at(" + key + ").is_null())\n" + IND3 + member +
                             " = j.at(" + key + ").get<" + typeToCpp(f.type.args[0]) + ">();\n" + IND2 + "else\n" + IND3 +
                             member + " = std::nullopt;\n";
                }
                else
                {
                    toJ += IND2 + "j[" + key + "] = " + member + ";\n";
                    fromJ += IND2 + "j.at(" + key + ").get_to(" + member + ");\n";
                }
            }
            toJ += IND1 + "}";
            fromJ += IND1 + "}";

            std::string eq = head + "inline bool operator==(const " + t + (data ? " &a, const " : " &, const ") + t +
                             (data ? " &b)\n" : " &)\n") + IND1 + "{\n" + IND2 + "return ";
            bool first = true;
            for (const FieldSchema &f : s.fields)
            {
                if (f.constant)
                    continue;
                eq += (first ? "" : " &&\n" + IND2 + "       ") + std::string("a.") + f.cppName + " == b." + f.cppName;
                first = false;
            }
            eq += std::string(first ? "true" : "") + ";\n" + IND1 + "}\n";
            eq += head + "inline bool operator!=(const " + t + " &a, const " + t + " &b) { return !(a == b); }";
            return toJ + "\n\n" + fromJ + "\n\n" + eq;
        }

        std::string variantLabel(const TypeRef &v)
        {
            return v.label.empty() ? "union" : v.label;
        }

        // nlohmann serializer for one std::variant: to JSON via the active
        // alternative; from JSON by the value's kind (string / number /
        // boolean / array / object) and, for several object alternatives, a
        // literal discriminant property.
        std::string emitVariantSerializer(const TypeRef &v, const SchemaLookup &lookup)
        {
            const std::string type = typeToCpp(v, "models::");
            const std::string guard = "MODELS_JSON_VARIANT_" + stableHash(type);
            const std::string label = variantLabel(v);
            std::string out = "#ifndef " + guard + "\n#define " + guard + "\nnamespace nlohmann\n{\n" + IND1 +
                              "template <>\n" + IND1 + "struct adl_serializer<" + type + ">\n" + IND1 + "{\n";
            out += IND2 + "static void to_json(json &j, const " + type + " &v)\n" + IND2 + "{\n" + IND3 +
                   "std::visit([&j](const auto &alt) { j = alt; }, v);\n" + IND2 + "}\n\n";
            out += IND2 + "static void from_json(const json &j, " + type + " &v)\n" + IND2 + "{\n";

            std::vector<const TypeRef *> objects;
            for (const TypeRef &alt : v.args)
            {
                const WireKinds k = wireKinds(alt, lookup);
                if (k.object)
                {
                    objects.push_back(&alt);
                    continue;
                }
                std::string test;
                auto add = [&](const char *check)
                { test += (test.empty() ? "" : " || ") + std::string(check); };
                if (k.string)
                    add("j.is_string()");
                if (k.number)
                    add("j.is_number()");
                if (k.boolean)
                    add("j.is_boolean()");
                if (k.array)
                    add("j.is_array()");
                if (test.empty())
                    continue;
                out += IND3 + "if (" + test + ")\n" + IND3 + "{\n" + IND3 + IND1 + "v = j.get<" +
                       typeToCpp(alt, "models::") + ">();\n" + IND3 + IND1 + "return;\n" + IND3 + "}\n";
            }
            if (objects.size() == 1)
                out += IND3 + "if (j.is_object())\n" + IND3 + "{\n" + IND3 + IND1 + "v = j.get<" +
                       typeToCpp(*objects[0], "models::") + ">();\n" + IND3 + IND1 + "return;\n" + IND3 + "}\n";
            else if (objects.size() > 1)
            {
                const std::string key = cppStringLiteral(v.name);
                out += IND3 + "if (j.is_object())\n" + IND3 + "{\n" + IND3 + IND1 + "const json &tag = j.at(" + key + ");\n";
                for (const TypeRef *alt : objects)
                {
                    const ModelSchema *s = alt->kind == TypeRef::Kind::Named ? lookup(alt->name) : nullptr;
                    const Literal *lit = s ? constantOf(*s, v.name) : nullptr;
                    if (lit == nullptr)
                        continue;
                    out += IND3 + IND1 + "if (tag == " + literalExpr(*lit) + ")\n" + IND3 + IND1 + "{\n" + IND3 + IND2 +
                           "v = j.get<" + typeToCpp(*alt, "models::") + ">();\n" + IND3 + IND2 + "return;\n" + IND3 + IND1 + "}\n";
                }
                out += IND3 + IND1 + "throw std::invalid_argument(" + cppStringLiteral(label + ": unknown " + v.name + " ") +
                       " + tag.dump());\n" + IND3 + "}\n";
            }
            out += IND3 + "throw std::invalid_argument(" + cppStringLiteral(label + ": unexpected JSON ") +
                   " + std::string(j.type_name()));\n" + IND2 + "}\n" + IND1 + "};\n} // namespace nlohmann\n#endif";
            return out;
        }

    } // namespace

    std::string fieldToCpp(const FieldSchema &field, const std::string &typePrefix)
    {
        return typeToCpp(field.type, typePrefix);
    }

    std::string templateHead(const ModelSchema &s, bool withDefaults)
    {
        std::string out = "template <";
        for (std::size_t i = 0; i < s.typeParams.size(); ++i)
        {
            out += (i == 0 ? "typename " : ", typename ") + s.typeParams[i];
            if (withDefaults && i < s.typeParamDefaults.size() && s.typeParamDefaults[i])
                out += " = " + typeToCpp(*s.typeParamDefaults[i]);
        }
        return out + ">";
    }

    std::string templateArgs(const ModelSchema &s)
    {
        if (s.typeParams.empty())
            return "";
        std::string out = "<";
        for (std::size_t i = 0; i < s.typeParams.size(); ++i)
            out += (i == 0 ? "" : ", ") + s.typeParams[i];
        return out + ">";
    }

    SchemaLookup combinedLookup(const std::vector<ModelSchema> &schemas, const SchemaLookup &fallback)
    {
        return [&schemas, fallback](const std::string &name) -> const ModelSchema *
        {
            for (const ModelSchema &s : schemas)
                if (s.name == name)
                    return &s;
            return fallback ? fallback(name) : nullptr;
        };
    }

    std::vector<TypeRef> variantsInOrder(const std::vector<ModelSchema> &schemas, const SchemaLookup &lookup)
    {
        std::map<std::string, TypeRef> found;
        std::vector<std::string> order;
        std::set<std::string> aliasesSeen;
        // Post-order: a variant is listed after every variant inside it
        // (looking through aliases), so its serializer can use theirs.
        std::function<void(const TypeRef &)> visit = [&](const TypeRef &t)
        {
            for (const TypeRef &a : t.args)
                visit(a);
            if (t.kind == TypeRef::Kind::Named && aliasesSeen.insert(t.name).second)
                if (const ModelSchema *s = lookup(t.name); s && s->cppKind == CppKind::Alias)
                    visit(s->aliasOf);
            if (t.kind == TypeRef::Kind::Variant)
            {
                const std::string key = typeToCpp(t, "models::");
                if (found.emplace(key, t).second)
                    order.push_back(key);
            }
        };
        for (const ModelSchema &s : schemas)
        {
            for (const FieldSchema &f : s.fields)
                visit(f.type);
            if (s.cppKind == CppKind::Alias)
                visit(s.aliasOf);
        }
        std::vector<TypeRef> out;
        for (const std::string &key : order)
            out.push_back(found.at(key));
        return out;
    }

    std::string generateHeader(const std::vector<ModelSchema> &schemas, const std::string &source,
                               const HeaderContext &context)
    {
        const SchemaLookup lookup = combinedLookup(schemas, context.lookup);

        std::string enums;
        std::string forward;
        std::string prototypes;
        std::string aliases;
        std::string structs;
        std::string helpers;
        auto append = [](std::string &to, const std::string &part)
        { to += (to.empty() ? "" : "\n\n") + part; };

        for (const ModelSchema &s : schemas)
        {
            switch (s.cppKind)
            {
            case CppKind::EnumClass:
                append(enums, emitEnum(s) + "\n\n" + emitEnumSerialization(s));
                break;
            case CppKind::Alias:
                aliases += (aliases.empty() ? "" : "\n") + emitAlias(s);
                break;
            case CppKind::Struct:
                forward += IND1 + (s.typeParams.empty() ? "" : templateHead(s, true) + " ") + "struct " + s.name + ";\n";
                append(prototypes, emitPrototypes(s));
                append(structs, emitStruct(s, lookup));
                append(helpers, emitStructHelpers(s));
                break;
            }
        }

        std::string variants;
        for (const TypeRef &v : variantsInOrder(schemas, lookup))
            append(variants, emitVariantSerializer(v, lookup));

        std::string out = "#pragma once\n"
                          "// ===========================================================================\n"
                          "// AUTO-GENERATED from " +
                          source +
                          " - do not edit by hand; regenerate instead.\n"
                          "//   string -> std::string   number -> double   boolean -> bool   T[] -> std::vector<T>\n"
                          "//   enum / \"a\" | \"b\" -> enum class   x?: T, T | null -> std::optional<T>\n"
                          "//   A | B -> std::variant<A, B>   [A, B] -> support::Tuple<A, B>   unknown -> nlohmann::json\n"
                          "// Every enum/struct comes with nlohmann::json to_json/from_json (TS wire format).\n"
                          "// ===========================================================================\n"
                          "#include <map>\n#include <optional>\n#include <stdexcept>\n#include <string>\n#include <tuple>\n"
                          "#include <unordered_map>\n#include <variant>\n#include <vector>\n\n"
                          "#include <nlohmann/json.hpp>\n\n"
                          "#include \"json/json_support.hpp\"\n"
                          "#include \"support/value_types.hpp\"\n";
        for (const std::string &inc : context.includes)
            out += "#include \"" + inc + "\"\n";
        out += "\nnamespace models\n{\n";
        std::string body;
        append(body, enums);
        if (!forward.empty())
            append(body, forward.substr(0, forward.size() - 1));
        append(body, prototypes);
        append(body, aliases);
        append(body, structs);
        out += (body.empty() ? "" : "\n" + body + "\n") + "\n} // namespace models\n";
        if (!variants.empty())
            out += "\n" + variants + "\n";
        if (!helpers.empty())
            out += "\nnamespace models\n{\n\n" + helpers + "\n\n} // namespace models\n";
        return out;
    }

} // namespace codegen_cli
