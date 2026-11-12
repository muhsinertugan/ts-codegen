#include "generator/type_utils.hpp"

#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <unordered_set>

namespace ts_codegen
{
    namespace
    {
        std::string join(const std::vector<TypeRef> &types, const std::string &prefix)
        {
            std::string out;
            for (std::size_t i = 0; i < types.size(); ++i)
                out += (i == 0 ? "" : ", ") + typeToCpp(types[i], prefix);
            return out;
        }

        bool isAllUpper(const std::string &word)
        {
            bool sawLetter = false;
            for (const char c : word)
                if (std::isalpha(static_cast<unsigned char>(c)))
                {
                    sawLetter = true;
                    if (std::islower(static_cast<unsigned char>(c)))
                        return false;
                }
            return sawLetter;
        }
    } // namespace

    std::string typeToCpp(const TypeRef &type, const std::string &prefix)
    {
        switch (type.kind)
        {
        case TypeRef::Kind::Primitive:
            if (type.name == "string")
                return "std::string";
            if (type.name == "number")
                return "double"; // C++ double mirrors JS number
            if (type.name == "int32" || type.name == "int64") // integer brands: checked on the wire
                return prefix + (type.name == "int32" ? "support::Int32" : "support::Int64");
            return "bool";
        case TypeRef::Kind::Named:
            return prefix + type.name + (type.args.empty() ? "" : "<" + join(type.args, prefix) + ">");
        case TypeRef::Kind::TypeParam:
            return type.name;
        case TypeRef::Kind::Array:
            return "std::vector<" + typeToCpp(type.args[0], prefix) + ">";
        case TypeRef::Kind::Map:
        {
            const TypeRef &key = type.args[0];
            const std::string value = typeToCpp(type.args[1], prefix);
            if (key.kind == TypeRef::Kind::Primitive)
                return "std::unordered_map<" + typeToCpp(key, prefix) + ", " + value + ">";
            // enum keys: ordered map (enum class has no std::hash before C++14 libs agree)
            return "std::map<" + typeToCpp(key, prefix) + ", " + value + ">";
        }
        case TypeRef::Kind::Optional:
            return "std::optional<" + typeToCpp(type.args[0], prefix) + ">";
        case TypeRef::Kind::Variant:
            return "std::variant<" + join(type.args, prefix) + ">";
        case TypeRef::Kind::Tuple:
            return prefix + "support::Tuple<" + join(type.args, prefix) + ">";
        case TypeRef::Kind::OptionalElement:
            return prefix + "support::Opt<" + typeToCpp(type.args[0], prefix) + ">";
        case TypeRef::Kind::RestElement:
            return prefix + "support::Rest<" + typeToCpp(type.args[0], prefix) + ">";
        case TypeRef::Kind::Box:
            return prefix + "support::Box<" + typeToCpp(type.args[0], prefix) + ">";
        case TypeRef::Kind::Json:
            return "nlohmann::json";
        }
        return "void";
    }

    WireKinds wireKinds(const TypeRef &type, const SchemaLookup &lookup)
    {
        WireKinds k;
        switch (type.kind)
        {
        case TypeRef::Kind::Primitive:
            k.string = type.name == "string";
            k.number = type.name == "number" || type.name == "int32" || type.name == "int64";
            k.boolean = type.name == "boolean";
            break;
        case TypeRef::Kind::Named:
        {
            const ModelSchema *s = lookup ? lookup(type.name) : nullptr;
            if (s == nullptr)
                k.any = true;
            else if (s->cppKind == CppKind::EnumClass)
                for (const FieldSchema &m : s->fields)
                    (m.wireIsNumber ? k.number : k.string) = true;
            else if (s->cppKind == CppKind::Struct)
                k.object = true;
            else
                k = wireKinds(s->aliasOf, lookup);
            break;
        }
        case TypeRef::Kind::Array:
        case TypeRef::Kind::Tuple:
        case TypeRef::Kind::RestElement:
            k.array = true;
            break;
        case TypeRef::Kind::Map:
            k.object = true;
            break;
        case TypeRef::Kind::Optional:
        case TypeRef::Kind::OptionalElement:
        case TypeRef::Kind::Box:
            k = wireKinds(type.args[0], lookup);
            break;
        case TypeRef::Kind::Variant:
            for (const TypeRef &alt : type.args)
            {
                const WireKinds a = wireKinds(alt, lookup);
                k.string |= a.string;
                k.number |= a.number;
                k.boolean |= a.boolean;
                k.array |= a.array;
                k.object |= a.object;
                k.any |= a.any;
            }
            break;
        case TypeRef::Kind::TypeParam:
        case TypeRef::Kind::Json:
            k.any = true;
            break;
        }
        return k;
    }

    std::string looseSpecType(const TypeRef &type, const SchemaLookup &lookup)
    {
        const WireKinds k = wireKinds(type, lookup);
        if (k.any)
            return "";
        const int kinds = int(k.string) + int(k.number) + int(k.boolean) + int(k.array || k.object);
        if (kinds != 1)
            return "";
        if (k.string)
            return "string";
        if (k.number)
            return "number";
        if (k.boolean)
            return "boolean";
        return k.array ? "Object[]" : "Object";
    }

    namespace
    {
        std::string tsQuote(const std::string &s)
        {
            std::string out = "'";
            for (const char c : s)
            {
                if (c == '\'' || c == '\\')
                    out += '\\';
                out += c;
            }
            return out + "'";
        }

        bool tsIdentifier(const std::string &s)
        {
            if (s.empty() || std::isdigit(static_cast<unsigned char>(s[0])))
                return false;
            for (const char c : s)
                if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$'))
                    return false;
            return true;
        }
    } // namespace

    std::string rnCodegenType(const TypeRef &t, const SchemaLookup &lookup,
                              std::vector<std::pair<std::string, std::string>> &decls, std::string &why)
    {
        auto declared = [&](const std::string &name)
        {
            for (const auto &d : decls)
                if (d.first == name)
                    return true;
            return false;
        };
        switch (t.kind)
        {
        case TypeRef::Kind::Primitive:
            return t.name == "int32" || t.name == "int64" ? "number" : t.name; // RN's own types: a JS number
        case TypeRef::Kind::Array:
        {
            const std::string e = rnCodegenType(t.args[0], lookup, decls, why);
            if (e.empty())
                return "";
            return (e.find('|') != std::string::npos ? "(" + e + ")" : e) + "[]";
        }
        case TypeRef::Kind::Optional:
        {
            const std::string inner = rnCodegenType(t.args[0], lookup, decls, why);
            return inner.empty() ? "" : inner + " | null";
        }
        case TypeRef::Kind::Named:
        {
            const ModelSchema *s = lookup(t.name);
            if (s == nullptr)
            {
                why = "'" + t.name + "' is unknown";
                return "";
            }
            if (s->cppKind == CppKind::Alias)
                return rnCodegenType(s->aliasOf, lookup, decls, why);
            if (declared(s->name))
                return s->name;
            if (!s->typeParams.empty())
            {
                why = "generic '" + s->name + "'";
                return "";
            }
            if (s->cppKind == CppKind::EnumClass)
            {
                bool str = false, num = false;
                std::string body;
                for (const FieldSchema &m : s->fields)
                {
                    (m.wireIsNumber ? num : str) = true;
                    body += (body.empty() ? "" : " | ") + (m.wireIsNumber ? m.wireValue : tsQuote(m.wireValue));
                }
                if (str && num)
                {
                    why = "mixed string/number enum '" + s->name + "'";
                    return "";
                }
                decls.push_back({s->name, "type " + s->name + " = " + (body.empty() ? "never" : body) + ";"});
                return s->name;
            }
            decls.push_back({s->name, ""}); // reserve: a recursive reference is rejected below
            std::string body = "{\n";
            for (const FieldSchema &f : s->fields)
            {
                const std::string key = tsIdentifier(f.name) ? f.name : tsQuote(f.name);
                if (f.constant)
                {
                    body += "  " + key + ": " + (f.constant->kind == Literal::Kind::String ? tsQuote(f.constant->text) : f.constant->text) + ";\n";
                    continue;
                }
                const TypeRef &inner = f.optional && f.type.kind == TypeRef::Kind::Optional ? f.type.args[0] : f.type;
                bool recursive = false;
                forEachType(inner, [&](const TypeRef &r)
                            { recursive = recursive || r.kind == TypeRef::Kind::Box || (r.kind == TypeRef::Kind::Named && r.name == s->name); });
                if (recursive)
                {
                    why = "recursive '" + s->name + "'";
                    return "";
                }
                const std::string ft = rnCodegenType(inner, lookup, decls, why);
                if (ft.empty())
                    return "";
                body += "  " + key + (f.optional ? "?: " : ": ") + ft + ";\n";
            }
            for (auto &d : decls)
                if (d.first == s->name)
                    d.second = "type " + s->name + " = " + body + "};";
            // dependencies first: move this declaration to the end
            for (std::size_t i = 0; i < decls.size(); ++i)
                if (decls[i].first == s->name)
                {
                    auto d = decls[i];
                    decls.erase(decls.begin() + static_cast<long>(i));
                    decls.push_back(d);
                    break;
                }
            return s->name;
        }
        case TypeRef::Kind::Map:
            why = "Record / index signature";
            return "";
        case TypeRef::Kind::Variant:
            why = "a union of different types";
            return "";
        case TypeRef::Kind::Tuple:
        case TypeRef::Kind::OptionalElement:
        case TypeRef::Kind::RestElement:
            why = "a tuple";
            return "";
        case TypeRef::Kind::Box:
            why = "a recursive type";
            return "";
        case TypeRef::Kind::Json:
            why = "unknown / any";
            return "";
        case TypeRef::Kind::TypeParam:
            why = "a type parameter";
            return "";
        }
        return "";
    }

    const Literal *constantOf(const ModelSchema &s, const std::string &property)
    {
        for (const FieldSchema &f : s.fields)
            if (f.name == property && f.constant)
                return &*f.constant;
        return nullptr;
    }

    std::string pascalCase(const std::string &text)
    {
        std::vector<std::string> words;
        std::string cur;
        for (const char c : text)
        {
            if (std::isalnum(static_cast<unsigned char>(c)))
                cur.push_back(c);
            else if (!cur.empty())
            {
                words.push_back(cur);
                cur.clear();
            }
        }
        if (!cur.empty())
            words.push_back(cur);

        std::string out;
        for (std::string w : words)
        {
            if (isAllUpper(w))
                for (std::size_t i = 1; i < w.size(); ++i)
                    w[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(w[i])));
            w[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(w[0])));
            out += w;
        }
        if (out.empty())
            return text.empty() ? "Empty" : "Value";
        if (std::isdigit(static_cast<unsigned char>(out[0])))
            out = "V" + out;
        return out;
    }

    bool isCppKeyword(const std::string &name)
    {
        static const std::unordered_set<std::string> keywords = {
            "alignas", "alignof", "and", "and_eq", "asm", "auto", "bitand", "bitor", "bool", "break",
            "case", "catch", "char", "char8_t", "char16_t", "char32_t", "class", "compl", "concept",
            "const", "consteval", "constexpr", "constinit", "const_cast", "continue", "co_await",
            "co_return", "co_yield", "decltype", "default", "delete", "do", "double", "dynamic_cast",
            "else", "enum", "explicit", "export", "extern", "false", "float", "for", "friend", "goto",
            "if", "inline", "int", "long", "mutable", "namespace", "new", "noexcept", "not", "not_eq",
            "nullptr", "operator", "or", "or_eq", "private", "protected", "public", "register",
            "reinterpret_cast", "requires", "return", "short", "signed", "sizeof", "static",
            "static_assert", "static_cast", "struct", "switch", "template", "this", "thread_local",
            "throw", "true", "try", "typedef", "typeid", "typename", "union", "unsigned", "using",
            "virtual", "void", "volatile", "wchar_t", "while", "xor", "xor_eq",
            // names our generated code itself relies on inside namespace models
            "support", "nlohmann", "std"};
        return keywords.count(name) != 0;
    }

    std::string cppIdentifier(const std::string &name)
    {
        std::string out;
        for (const char c : name)
            out.push_back(std::isalnum(static_cast<unsigned char>(c)) || c == '_' ? c : '_');
        if (out.empty() || std::isdigit(static_cast<unsigned char>(out[0])))
            out = "_" + out;
        if (isCppKeyword(out))
            out += "_";
        return out;
    }

    std::string cppStringLiteral(const std::string &value)
    {
        std::string out = "\"";
        for (const char c : value)
        {
            switch (c)
            {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (static_cast<unsigned char>(c) < 0x20)
                {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\%03o", static_cast<unsigned>(static_cast<unsigned char>(c)));
                    out += buf;
                }
                else
                    out.push_back(c); // UTF-8 bytes pass through unchanged
            }
        }
        return out + "\"";
    }

    std::string numberText(double value)
    {
        if (value == 0)
            return "0";
        if (std::floor(value) == value && std::fabs(value) < 1e15)
            return std::to_string(static_cast<long long>(value));
        char buf[40];
        for (int precision = 1; precision <= 17; ++precision)
        {
            std::snprintf(buf, sizeof buf, "%.*g", precision, value);
            if (std::strtod(buf, nullptr) == value)
                break;
        }
        return buf;
    }

    std::string cppNumberLiteral(const std::string &text)
    {
        const double v = std::strtod(text.c_str(), nullptr);
        if (std::floor(v) == v && std::fabs(v) <= 2147483647.0)
            return std::to_string(static_cast<long long>(v));
        if (text.find_first_of(".eE") == std::string::npos)
            return text + ".0";
        return text;
    }

    std::string stableHash(const std::string &text)
    {
        std::uint64_t h = 1469598103934665603ULL;
        for (const char c : text)
        {
            h ^= static_cast<unsigned char>(c);
            h *= 1099511628211ULL;
        }
        char buf[17];
        std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(h));
        return buf;
    }

    void forEachType(const TypeRef &type, const std::function<void(const TypeRef &)> &visit)
    {
        visit(type);
        for (const TypeRef &arg : type.args)
            forEachType(arg, visit);
    }

    bool hasData(const ModelSchema &s)
    {
        for (const FieldSchema &f : s.fields)
            if (!f.constant)
                return true;
        return false;
    }

    std::string stripTsExtension(const std::string &path)
    {
        for (const std::string ext : {".d.ts", ".tsx", ".ts"})
            if (path.size() > ext.size() && path.compare(path.size() - ext.size(), ext.size(), ext) == 0)
                return path.substr(0, path.size() - ext.size());
        return path;
    }

} // namespace ts_codegen
