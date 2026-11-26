#pragma once
// Helpers shared by the Kotlin and Swift emitters (internal).
#include <cctype>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "generator/schema.hpp"
#include "generator/type_utils.hpp"

namespace ts_codegen::platform
{

    inline bool isIdentifier(const std::string &s)
    {
        if (s.empty() || !(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_'))
            return false;
        for (const char c : s)
            if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_'))
                return false;
        return true;
    }

    // Where a decoded value sits, for error messages ("list.games[3].name").
    // Decoders only need the path when a value is wrong, so a leaf (string,
    // number, boolean, enum) gets the enclosing path and its key separately
    // and joins them only when it throws; containers get the joined path.
    struct PathExpr
    {
        std::string parent; // expression of the enclosing path (a String)
        std::string key;    // expression of the key (a string literal or an Int); empty: `parent` is the path

        PathExpr(std::string p, std::string k = "") : parent(std::move(p)), key(std::move(k)) {}

        // Arguments for a leaf decoder: (parent, key), or (path).
        std::string args() const { return key.empty() ? parent : parent + ", " + key; }
        // The joined path expression, built by `runtime.at(parent, key)`.
        std::string full(const std::string &runtime) const
        {
            return key.empty() ? parent : runtime + ".at(" + parent + ", " + key + ")";
        }
    };

    // Length bounds of a tuple with optional / rest elements ([A, B?], [A, ...B[]]).
    struct TupleBounds
    {
        std::size_t required = 0;      // leading required elements
        std::size_t size = 0;          // elements, the rest element included
        bool rest = false;             // the last element is a rest
        bool fixed() const { return required == size; }
    };

    inline TupleBounds tupleBounds(const TypeRef &t)
    {
        TupleBounds b;
        b.size = t.args.size();
        for (const TypeRef &e : t.args)
        {
            if (e.kind == TypeRef::Kind::RestElement)
                b.rest = true;
            else if (e.kind != TypeRef::Kind::OptionalElement)
                ++b.required;
        }
        return b;
    }

    // An enum decodes like a leaf (its errors are a string/number check).
    inline bool isEnumType(const TypeRef &t, const SchemaLookup &lookup)
    {
        if (t.kind != TypeRef::Kind::Named)
            return false;
        const ModelSchema *s = lookup(t.name);
        return s && s->cppKind == CppKind::EnumClass;
    }

    inline std::string lowerFirst(std::string s)
    {
        if (!s.empty())
            s[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(s[0])));
        return s;
    }

    // A member / field name in the target language: the TS name when it is a
    // valid identifier (quoted if it's a keyword), otherwise its camelCase form.
    inline std::string memberName(const std::string &tsName, const std::set<std::string> &keywords,
                                  const char *quote, bool pascal)
    {
        std::string name = isIdentifier(tsName) ? tsName : pascalCase(tsName);
        if (!pascal && !isIdentifier(tsName))
            name = lowerFirst(name);
        if (keywords.count(name) != 0)
            return std::string(quote) + name + quote;
        return name;
    }

    inline const ModelSchema *aliasTarget(const TypeRef &t, const SchemaLookup &lookup)
    {
        if (t.kind != TypeRef::Kind::Named)
            return nullptr;
        const ModelSchema *s = lookup(t.name);
        return s && s->cppKind == CppKind::Alias ? s : nullptr;
    }

    // Template arguments with the struct's defaults filled in (Kotlin and
    // Swift generics have no default arguments).
    inline std::vector<TypeRef> filledArgs(const TypeRef &named, const SchemaLookup &lookup)
    {
        std::vector<TypeRef> args = named.args;
        if (const ModelSchema *s = lookup(named.name))
            for (std::size_t i = args.size(); i < s->typeParams.size(); ++i)
                if (i < s->typeParamDefaults.size() && s->typeParamDefaults[i])
                    args.push_back(*s->typeParamDefaults[i]);
        return args;
    }

    // Name of the sealed interface / enum a union becomes: its label (the
    // alias it was declared as, or the field it appeared in).
    inline std::string variantName(const TypeRef &v)
    {
        return v.label.empty() ? "Union" + stableHash(typeToCpp(v)).substr(0, 8) : v.label;
    }

    struct VariantCase
    {
        std::string name; // PascalCase
        const TypeRef *type;
        WireKinds kinds;
        const Literal *tag = nullptr; // discriminant value (object alternatives)
    };

    inline std::vector<VariantCase> variantCases(const TypeRef &v, const SchemaLookup &lookup)
    {
        const std::string label = variantName(v);
        std::vector<VariantCase> out;
        std::set<std::string> used;
        for (const TypeRef &alt : v.args)
        {
            std::string name;
            switch (alt.kind)
            {
            case TypeRef::Kind::Primitive:
                name = alt.name == "string" ? "StringValue" : alt.name == "boolean" ? "BooleanValue" : "NumberValue";
                break;
            case TypeRef::Kind::Array:
                name = "ListValue";
                break;
            case TypeRef::Kind::Map:
                name = "MapValue";
                break;
            case TypeRef::Kind::Tuple:
                name = "TupleValue";
                break;
            case TypeRef::Kind::Named:
                name = alt.name;
                if (name.size() > label.size() && name.compare(0, label.size(), label) == 0)
                    name = name.substr(label.size());
                break;
            default:
                name = "Value";
            }
            const std::string base = name;
            for (int i = 2; !used.insert(name).second; ++i)
                name = base + std::to_string(i);
            VariantCase c{name, &alt, wireKinds(alt, lookup), nullptr};
            if (!v.name.empty() && alt.kind == TypeRef::Kind::Named)
                if (const ModelSchema *s = lookup(alt.name))
                    c.tag = constantOf(*s, v.name);
            out.push_back(c);
        }
        return out;
    }

    // Every union used by `schemas` (fields, alias targets, nested), once.
    inline std::vector<TypeRef> variantsOf(const std::vector<ModelSchema> &schemas)
    {
        std::vector<TypeRef> out;
        std::set<std::string> seen;
        std::function<void(const TypeRef &)> visit = [&](const TypeRef &t)
        {
            for (const TypeRef &a : t.args)
                visit(a);
            if (t.kind == TypeRef::Kind::Variant && seen.insert(variantName(t)).second)
                out.push_back(t);
        };
        for (const ModelSchema &s : schemas)
        {
            for (const FieldSchema &f : s.fields)
                visit(f.type);
            if (s.cppKind == CppKind::Alias)
                visit(s.aliasOf);
        }
        return out;
    }

    // An alias whose target is (an optional of) a union is the union itself.
    inline bool isUnionAlias(const ModelSchema &s)
    {
        return s.cppKind == CppKind::Alias && s.aliasOf.kind == TypeRef::Kind::Variant;
    }

    inline std::string kindOfEnum(const ModelSchema &e)
    {
        bool str = false, num = false;
        for (const FieldSchema &m : e.fields)
            (m.wireIsNumber ? num : str) = true;
        return str && num ? "mixed" : num ? "number" : "string";
    }

    // First lines of every generated Swift / Kotlin file.
    inline std::string swiftFileHeader(const std::string &source)
    {
        return "// AUTO-GENERATED from " + source + " by ts-codegen - do not edit by hand.\nimport Foundation\n\n";
    }

    inline std::string kotlinFileHeader(const std::string &package, const std::string &source)
    {
        return "// AUTO-GENERATED from " + source + " by ts-codegen - do not edit by hand.\n"
               "@file:Suppress(\"unused\", \"RedundantVisibilityModifier\")\n\n"
               "package " + package + "\n\n";
    }

} // namespace ts_codegen::platform
