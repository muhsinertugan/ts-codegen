// ===========================================================================
// Kotlin emitter. See platform_emitters.hpp.
//
//   enum / literal union  -> sealed class X(val wire) { data object A; data class Unknown(raw) }
//   object / interface    -> data class X(...) { toJs(); companion fromJs(value, path) }
//   A | B                 -> sealed interface X { data class <Case>(val value: A) : X; ... }
//   generic interface     -> data class X<T>(...), decoders/encoders passed as lambdas
//   T[] / Record / tuple  -> List / Map / TupleN;  x?: T, T | null -> T?;  unknown -> Any?
// Decoding reads the plain values ReadableMap.toHashMap() produces (Map, List,
// String, Double, Boolean, null); every failure names its path.
// ===========================================================================
#include <cctype>
#include <cstddef>
#include <set>
#include <utility>

#include "generator/platform_emitters.hpp"
#include "platform_common.hpp"

namespace ts_codegen
{
    namespace
    {
        using namespace platform;

        const std::string I1 = "    ";
        const std::string I2 = "        ";
        const std::string I3 = "            ";
        const std::string I4 = "                ";

        const std::set<std::string> kKeywords = {
            "as", "break", "class", "continue", "do", "else", "false", "for", "fun", "if", "in", "interface", "is",
            "null", "object", "package", "return", "super", "this", "throw", "true", "try", "typealias", "typeof",
            "val", "var", "when", "while"};

        std::string field(const std::string &tsName) { return memberName(tsName, kKeywords, "`", false); }
        std::string member(const std::string &tsName) { return memberName(tsName, kKeywords, "`", true); }

        std::string str(const std::string &s) // Kotlin string literal
        {
            std::string out = "\"";
            for (const char c : s)
            {
                if (c == '"' || c == '\\' || c == '$')
                    out += '\\';
                if (c == '\n')
                    out += "\\n";
                else
                    out += c;
            }
            return out + "\"";
        }

        std::string num(const std::string &text) // Kotlin Double literal
        {
            std::string t = cppNumberLiteral(text);
            if (t.find_first_of(".eE") == std::string::npos)
                t += ".0";
            return t;
        }

        std::string literal(const Literal &l)
        {
            if (l.kind == Literal::Kind::String)
                return str(l.text);
            if (l.kind == Literal::Kind::Number)
                return num(l.text);
            return l.text;
        }

        std::string tupleField(std::size_t i)
        {
            static const char *names[] = {"first", "second", "third", "fourth", "fifth", "sixth", "seventh", "eighth"};
            return i < 8 ? names[i] : "item" + std::to_string(i);
        }

        class Emitter
        {
        public:
            Emitter(const SchemaLookup &lookup, std::string package) : lookup_(lookup), package_(std::move(package)) {}

            // Inside a sealed interface a case may share a model's name
            // (`Mark.Dot` wraps `Dot`), so model types are package-qualified there.
            void qualify(bool on) { qualify_ = on; }

            std::string type(const TypeRef &t) const
            {
                switch (t.kind)
                {
                case TypeRef::Kind::Primitive:
                    return t.name == "string" ? "String" : t.name == "number" ? "Double" : t.name == "int32" ? "kotlin.Int" : t.name == "int64" ? "kotlin.Long" : "Boolean"; // qualified: models often name an alias Int
                case TypeRef::Kind::Named:
                {
                    const std::vector<TypeRef> args = filledArgs(t, lookup_);
                    std::string out = q(t.name);
                    if (!args.empty())
                    {
                        out += "<";
                        for (std::size_t i = 0; i < args.size(); ++i)
                            out += (i ? ", " : "") + type(args[i]);
                        out += ">";
                    }
                    return out;
                }
                case TypeRef::Kind::TypeParam:
                    return t.name;
                case TypeRef::Kind::Array:
                    return "List<" + type(t.args[0]) + ">";
                case TypeRef::Kind::Map:
                    return "Map<" + type(t.args[0]) + ", " + type(t.args[1]) + ">";
                case TypeRef::Kind::Optional:
                {
                    const std::string inner = type(t.args[0]);
                    return inner.back() == '?' ? inner : inner + "?";
                }
                case TypeRef::Kind::Variant:
                    return q(variantName(t));
                case TypeRef::Kind::Tuple:
                {
                    std::string out = q("Tuple") + std::to_string(t.args.size()) + "<";
                    for (std::size_t i = 0; i < t.args.size(); ++i)
                        out += (i ? ", " : "") + type(t.args[i]);
                    return out + ">";
                }
                case TypeRef::Kind::OptionalElement:
                {
                    const std::string inner = type(t.args[0]);
                    return inner.back() == '?' ? inner : inner + "?";
                }
                case TypeRef::Kind::RestElement:
                    return "List<" + type(t.args[0]) + ">";
                case TypeRef::Kind::Box:
                    return type(t.args[0]);
                case TypeRef::Kind::Json:
                    return "Any?";
                }
                return "Any?";
            }

            // Kotlin expression decoding the plain value `v` at path `p`. Leaves
            // (primitives, enums) get the path in parts and only join it on an
            // error; everything else gets the joined path (see PathExpr).
            std::string decode(const TypeRef &t, const std::string &v, const PathExpr &p, int depth = 0) const
            {
                const std::string e = "e" + std::to_string(depth);
                const std::string pv = "p" + std::to_string(depth);
                const std::string kv = "k" + std::to_string(depth);
                const std::string full = p.full("TsCodegen");
                switch (t.kind)
                {
                case TypeRef::Kind::Primitive:
                    return "TsCodegen." + (t.name == "string" || t.name == "number" || t.name == "int32" || t.name == "int64" ? t.name : "boolean") +
                           "(" + v + ", " + p.args() + ")";
                case TypeRef::Kind::Named:
                {
                    if (const ModelSchema *a = aliasTarget(t, lookup_); a && !isUnionAlias(*a))
                        return decode(a->aliasOf, v, p, depth);
                    if (isEnumType(t, lookup_))
                        return q(t.name) + ".fromJs(" + v + ", " + p.args() + ")";
                    std::string out = q(t.name) + ".fromJs(" + v + ", " + full;
                    const ModelSchema *s = lookup_(t.name);
                    const std::vector<TypeRef> args = filledArgs(t, lookup_);
                    for (std::size_t i = 0; s && i < args.size() && i < s->typeParams.size(); ++i)
                        out += ", decode" + s->typeParams[i] + " = { " + e + ", " + pv + " -> " + decode(args[i], e, PathExpr(pv), depth + 1) + " }";
                    return out + ")";
                }
                case TypeRef::Kind::TypeParam:
                    return "decode" + t.name + "(" + v + ", " + full + ")";
                case TypeRef::Kind::Array:
                    return "TsCodegen.list(" + v + ", " + full + ") { " + e + ", " + pv + ", " + kv + " -> " +
                           decode(t.args[0], e, PathExpr(pv, kv), depth + 1) + " }";
                case TypeRef::Kind::Map:
                {
                    const TypeRef &key = t.args[0];
                    const std::string value = "{ " + e + ", " + pv + ", " + kv + " -> " + decode(t.args[1], e, PathExpr(pv, kv), depth + 1) + " }";
                    if (key.kind == TypeRef::Kind::Primitive && key.name == "string")
                        return "TsCodegen.stringMap(" + v + ", " + full + ") " + value;
                    if (key.kind == TypeRef::Kind::Primitive)
                        return "TsCodegen.numberMap(" + v + ", " + full + ") " + value;
                    return "TsCodegen.enumMap(" + v + ", " + full + ", { k, kp -> " + q(key.name) + ".fromKey(k, kp) }) " + value;
                }
                case TypeRef::Kind::Optional:
                    return "TsCodegen.optional(" + v + ") { " + e + " -> " + decode(t.args[0], e, p, depth + 1) + " }";
                case TypeRef::Kind::Variant:
                    return q(variantName(t)) + ".fromJs(" + v + ", " + full + ")";
                case TypeRef::Kind::Tuple:
                {
                    const TupleBounds b = tupleBounds(t);
                    const std::string bounds = b.fixed() ? std::to_string(b.size)
                                                         : std::to_string(b.required) + ", " + (b.rest ? "-1" : std::to_string(b.size));
                    std::string out = "TsCodegen.tuple(" + v + ", " + full + ", " + bounds + ") { " + e + ", " + pv + " -> " +
                                      q("Tuple") + std::to_string(t.args.size()) + "(";
                    for (std::size_t i = 0; i < t.args.size(); ++i)
                    {
                        const std::string index = std::to_string(i);
                        const TypeRef &el = t.args[i];
                        const std::string x = "x" + std::to_string(depth);
                        if (el.kind == TypeRef::Kind::OptionalElement)
                            out += (i ? ", " : "") + std::string("TsCodegen.optional(") + e + ".getOrNull(" + index + ")) { " + x + " -> " +
                                   decode(el.args[0], x, PathExpr(pv, index), depth + 1) + " }";
                        else if (el.kind == TypeRef::Kind::RestElement)
                            out += (i ? ", " : "") + std::string("TsCodegen.rest(") + e + ", " + index + ", " + pv + ") { " + x + ", " +
                                   pv + "r, " + x + "i -> " + decode(el.args[0], x, PathExpr(pv + "r", x + "i"), depth + 1) + " }";
                        else
                            out += (i ? ", " : "") + decode(el, e + "[" + index + "]", PathExpr(pv, index), depth + 1);
                    }
                    return out + ") }";
                }
                case TypeRef::Kind::OptionalElement:
                case TypeRef::Kind::RestElement:
                    return v; // only inside a tuple, handled there
                case TypeRef::Kind::Box:
                    return decode(t.args[0], v, p, depth);
                case TypeRef::Kind::Json:
                    return "TsCodegen.json(" + v + ")";
                }
                return v;
            }

            // Kotlin expression encoding `x` (of type `t`) to a plain value.
            std::string encode(const TypeRef &t, const std::string &x, int depth = 0) const
            {
                const std::string e = "e" + std::to_string(depth);
                switch (t.kind)
                {
                case TypeRef::Kind::Primitive:
                    // React Native's makeNativeArray takes Int and Double, not Long
                    return t.name == "int64" ? x + ".toDouble()" : x;
                case TypeRef::Kind::Json:
                    return x;
                case TypeRef::Kind::Named:
                {
                    if (const ModelSchema *a = aliasTarget(t, lookup_); a && !isUnionAlias(*a))
                        return encode(a->aliasOf, x, depth);
                    const ModelSchema *s = lookup_(t.name);
                    const std::vector<TypeRef> args = filledArgs(t, lookup_);
                    std::string out = x + ".toJs(";
                    for (std::size_t i = 0; s && i < args.size() && i < s->typeParams.size(); ++i)
                        out += (i ? ", " : "") + std::string("encode") + s->typeParams[i] + " = { " + e + " -> " +
                               encode(args[i], e, depth + 1) + " }";
                    return out + ")";
                }
                case TypeRef::Kind::TypeParam:
                    return "encode" + t.name + "(" + x + ")";
                case TypeRef::Kind::Array:
                    return x + ".map { " + e + " -> " + encode(t.args[0], e, depth + 1) + " }";
                case TypeRef::Kind::Map:
                {
                    const TypeRef &key = t.args[0];
                    const std::string k = "k" + std::to_string(depth);
                    const std::string keyText = key.kind == TypeRef::Kind::Named ? k + ".toKey()"
                                                : key.name == "number"       ? "TsCodegen.numberKey(" + k + ")"
                                                                             : k;
                    return x + ".entries.associate { (" + k + ", " + e + ") -> " + keyText + " to " +
                           encode(t.args[1], e, depth + 1) + " }";
                }
                case TypeRef::Kind::Optional:
                    return x + "?.let { " + e + " -> " + encode(t.args[0], e, depth + 1) + " }";
                case TypeRef::Kind::Variant:
                    return x + ".toJs()";
                case TypeRef::Kind::Tuple:
                {
                    const TupleBounds b = tupleBounds(t);
                    if (b.fixed())
                    {
                        std::string out = "listOf(";
                        for (std::size_t i = 0; i < t.args.size(); ++i)
                            out += (i ? ", " : "") + encode(t.args[i], x + "." + tupleField(i), depth + 1);
                        return out + ")";
                    }
                    // trailing empty optional elements are left off; a rest continues the array
                    std::string items, rest = "null";
                    for (std::size_t i = 0; i < t.args.size(); ++i)
                    {
                        const TypeRef &el = t.args[i];
                        const std::string field = x + "." + tupleField(i);
                        if (el.kind == TypeRef::Kind::RestElement)
                            rest = field + ".map { " + e + " -> " + encode(el.args[0], e, depth + 1) + " }";
                        else
                            items += (items.empty() ? "" : ", ") +
                                     (el.kind == TypeRef::Kind::OptionalElement ? field + "?.let { " + e + " -> " + encode(el.args[0], e, depth + 1) + " }"
                                                                                : encode(el, field, depth + 1));
                    }
                    return "TsCodegen.tupleOut(listOf(" + items + "), " + std::to_string(b.required) + ", " + rest + ")";
                }
                case TypeRef::Kind::OptionalElement:
                case TypeRef::Kind::RestElement:
                    return x; // only inside a tuple, handled there
                case TypeRef::Kind::Box:
                    return encode(t.args[0], x, depth);
                }
                return x;
            }

            std::string emitEnum(const ModelSchema &e) const
            {
                const std::string kind = kindOfEnum(e);
                const std::string wireType = kind == "string" ? "String" : kind == "number" ? "Double" : "Any";
                std::set<std::string> names;
                std::vector<std::pair<std::string, std::string>> members; // name, wire literal
                for (const FieldSchema &m : e.fields)
                {
                    std::string n = member(m.name);
                    while (!names.insert(n).second)
                        n += "_";
                    members.push_back({n, m.wireIsNumber ? num(m.wireValue) : str(m.wireValue)});
                }
                const std::string unknown = names.count("Unknown") ? "UnknownValue" : "Unknown";
                std::string out;
                if (!e.origin.empty())
                    out += "/** from " + e.origin + " */\n";
                out += "sealed class " + e.name + "(val wire: " + wireType + ") {\n";
                for (const auto &[n, w] : members)
                    out += I1 + "data object " + n + " : " + e.name + "(" + w + ")\n";
                out += I1 + "/** A value this build doesn't know (e.g. sent by a newer JS bundle). */\n" + I1 + "data class " +
                       unknown + "(val raw: " + wireType + ") : " + e.name + "(raw)\n\n";
                out += I1 + "fun toJs(): Any = wire\n\n";
                out += I1 + "fun toKey(): String = " +
                       (kind == "string" ? "wire" : kind == "number" ? "TsCodegen.numberKey(wire)" : "TsCodegen.anyKey(wire)") + "\n\n";
                out += I1 + "companion object {\n";
                out += I2 + "val known: List<" + e.name + "> by lazy { listOf(";
                for (std::size_t i = 0; i < members.size(); ++i)
                    out += (i ? ", " : "") + members[i].first;
                out += ") }\n\n";
                if (kind == "mixed")
                    out += I2 + "fun fromWire(value: " + wireType + "): " + e.name +
                           " = known.firstOrNull { TsCodegen.sameValue(it.wire, value) } ?: " + unknown + "(value)\n\n";
                else
                {
                    // a hash lookup; `+ 0.0` turns -0.0 into 0.0, which `==` treated as equal
                    out += I2 + "private val byWire: Map<" + wireType + ", " + e.name + "> by lazy { known.associateBy { it.wire } }\n\n";
                    out += I2 + "fun fromWire(value: " + wireType + "): " + e.name + " = byWire[" +
                           (kind == "number" ? "value + 0.0" : "value") + "] ?: " + unknown + "(value)\n\n";
                }
                const std::string read = kind == "string" ? "TsCodegen.string" : kind == "number" ? "TsCodegen.number" : "TsCodegen.stringOrNumber";
                out += I2 + "fun fromJs(value: Any?, path: String): " + e.name + " = fromWire(" + read + "(value, path))\n";
                out += I2 + "fun fromJs(value: Any?, parent: String, key: String): " + e.name + " = fromWire(" + read + "(value, parent, key))\n";
                out += I2 + "fun fromJs(value: Any?, parent: String, index: Int): " + e.name + " = fromWire(" + read + "(value, parent, index))\n\n";
                out += I2 + "fun fromKey(key: String, path: String): " + e.name + " = " +
                       (kind == "string" ? "fromWire(key)" : kind == "number" ? "fromWire(TsCodegen.keyNumber(key, path))"
                                                                              : "known.firstOrNull { it.toKey() == key } ?: " + unknown + "(key)") +
                       "\n";
                return out + I1 + "}\n}\n";
            }

            std::string generics(const ModelSchema &s) const
            {
                if (s.typeParams.empty())
                    return "";
                std::string out = "<";
                for (std::size_t i = 0; i < s.typeParams.size(); ++i)
                    out += (i ? ", " : "") + s.typeParams[i];
                return out + ">";
            }

            std::string emitStruct(const ModelSchema &s) const
            {
                const std::string g = generics(s);
                const std::string self = s.name + g;
                std::vector<const FieldSchema *> data;
                for (const FieldSchema &f : s.fields)
                    if (!f.constant)
                        data.push_back(&f);

                std::string out;
                if (!s.origin.empty())
                    out += "/** from " + s.origin + " */\n";
                if (data.empty())
                    out += "class " + self + " {\n";
                else
                {
                    out += "data class " + self + "(\n";
                    for (const FieldSchema *f : data)
                        out += I1 + "val " + field(f->name) + ": " + type(f->type) + (f->optional ? " = null" : "") + ",\n";
                    out += ") {\n";
                }
                for (const FieldSchema &f : s.fields)
                    if (f.constant)
                        out += I1 + "/** always " + literal(*f.constant) + " on the wire */\n" + I1 + "val " + field(f.name) + ": " +
                               (f.constant->kind == Literal::Kind::String   ? "String"
                                : f.constant->kind == Literal::Kind::Number ? "Double"
                                                                            : "Boolean") +
                               " get() = " + literal(*f.constant) + "\n\n";

                // toJs
                std::string encoders;
                for (std::size_t i = 0; i < s.typeParams.size(); ++i)
                    encoders += (i ? ", " : "") + std::string("encode") + s.typeParams[i] + ": (" + s.typeParams[i] + ") -> Any?";
                // fields are qualified: inside buildMap, `size`, `keys`, `values`
                // would otherwise mean the map being built
                out += I1 + "fun toJs(" + encoders + "): Map<String, Any?> = buildMap {\n";
                for (const FieldSchema &f : s.fields)
                {
                    const std::string key = str(f.name);
                    const std::string self = "this@" + s.name + "." + field(f.name);
                    if (f.constant)
                        out += I2 + "put(" + key + ", " + literal(*f.constant) + ")\n";
                    else if (f.optional)
                        out += I2 + self + "?.let { put(" + key + ", " + encode(f.type.args[0], "it", 1) + ") }\n";
                    else
                        out += I2 + "put(" + key + ", " + encode(f.type, self) + ")\n";
                }
                out += I1 + "}\n\n";

                // fromJs
                std::string decoders;
                for (const std::string &p : s.typeParams)
                    decoders += ", decode" + p + ": (Any?, String) -> " + p;
                out += I1 + "companion object {\n" + I2 + "fun " + (g.empty() ? "" : g + " ") + "fromJs(value: Any?, path: String = " +
                       str(s.name) + decoders + "): " + self + " {\n";
                out += I3 + "val m = TsCodegen.obj(value, path)\n";
                for (const FieldSchema &f : s.fields)
                    if (f.constant)
                        out += I3 + "TsCodegen.constant(m, " + str(f.name) + ", " + literal(*f.constant) + ", path)\n";
                if (data.empty())
                    out += I3 + "return " + self + "()\n";
                else
                {
                    out += I3 + "return " + s.name + "(\n";
                    for (const FieldSchema *f : data)
                    {
                        const std::string key = str(f->name);
                        // `x: T | null` may also arrive without the key: React Native on iOS
                        // drops null-valued keys from NSDictionary, so both platforms accept it
                        const bool nullable = f->optional || f->type.kind == TypeRef::Kind::Optional;
                        const std::string value = nullable ? "m[" + key + "]" : "TsCodegen.required(m, " + key + ", path)";
                        out += I4 + field(f->name) + " = " + decode(f->type, value, PathExpr("path", key)) + ",\n";
                    }
                    out += I3 + ")\n";
                }
                out += I2 + "}\n" + I1 + "}\n";
                if (data.empty())
                    out += "\n" + I1 + "override fun equals(other: Any?) = other is " + s.name + (g.empty() ? "" : "<*>") + "\n" +
                           I1 + "override fun hashCode() = " + str(s.name) + ".hashCode()\n" + I1 + "override fun toString() = " +
                           str(s.name) + "\n";
                return out + "}\n";
            }

            std::string emitVariant(const TypeRef &v)
            {
                qualify(true);
                const std::string name = variantName(v);
                const std::vector<VariantCase> cases = variantCases(v, lookup_);
                std::string out = "sealed interface " + name + " {\n" + I1 + "fun toJs(): Any?\n\n";
                for (const VariantCase &c : cases)
                    out += I1 + "data class " + c.name + "(val value: " + type(*c.type) + ") : " + name + " {\n" + I2 +
                           "override fun toJs(): Any? = " + encode(*c.type, "value") + "\n" + I1 + "}\n\n";
                out += I1 + "companion object {\n" + I2 + "fun fromJs(value: Any?, path: String): " + name + " = when {\n";
                std::vector<const VariantCase *> objects;
                for (const VariantCase &c : cases)
                {
                    if (c.kinds.object)
                    {
                        objects.push_back(&c);
                        continue;
                    }
                    std::string test;
                    auto add = [&](const std::string &check)
                    { test += (test.empty() ? "" : " || ") + check; };
                    if (c.kinds.string)
                        add("value is kotlin.String");
                    if (c.kinds.number)
                        add("value is kotlin.Number");
                    if (c.kinds.boolean)
                        add("value is kotlin.Boolean");
                    if (c.kinds.array)
                        add("value is kotlin.collections.List<*>");
                    if (!test.empty())
                        out += I3 + test + " -> " + c.name + "(" + decode(*c.type, "value", PathExpr("path")) + ")\n";
                }
                if (objects.size() == 1)
                    out += I3 + "value is kotlin.collections.Map<*, *> -> " + objects[0]->name + "(" +
                           decode(*objects[0]->type, "value", PathExpr("path")) + ")\n";
                else if (objects.size() > 1)
                {
                    const std::string key = str(v.name);
                    for (const VariantCase *c : objects)
                        if (c->tag)
                            out += I3 + "value is kotlin.collections.Map<*, *> && TsCodegen.sameValue(TsCodegen.obj(value, path)[" + key + "], " +
                                   literal(*c->tag) + ") -> " + c->name + "(" + decode(*c->type, "value", PathExpr("path")) + ")\n";
                    out += I3 + "value is kotlin.collections.Map<*, *> -> throw TsCodegenException(TsCodegen.at(path, " + key +
                           "), \"unknown " + v.name + " \" + TsCodegen.describe(TsCodegen.obj(value, path)[" + key + "]))\n";
                }
                out += I3 + "else -> throw TsCodegenException(path, \"unexpected \" + TsCodegen.describe(value))\n" + I2 +
                       "}\n" + I1 + "}\n}\n";
                qualify(false);
                return out;
            }

            std::string emitAlias(const ModelSchema &a) const
            {
                return "typealias " + a.name + " = " + type(a.aliasOf) + "\n";
            }

        private:
            const SchemaLookup &lookup_;
            std::string package_;
            bool qualify_ = false;

            std::string q(const std::string &name) const { return qualify_ ? package_ + "." + name : name; }
        };

    } // namespace

    std::string platformFileStem(const std::string &path)
    {
        return pascalCase(stripTsExtension(path.substr(path.find_last_of('/') + 1)));
    }

    std::string generateKotlinModels(const std::vector<ModelSchema> &schemas, const SchemaLookup &lookup,
                                     const KotlinOptions &options, const std::string &source)
    {
        Emitter k(lookup, options.package);
        std::string out = kotlinFileHeader(options.package, source);
        for (const ModelSchema &s : schemas)
        {
            if (s.cppKind == CppKind::EnumClass)
                out += k.emitEnum(s) + "\n";
            else if (s.cppKind == CppKind::Struct)
                out += k.emitStruct(s) + "\n";
            else if (!isUnionAlias(s))
                out += k.emitAlias(s) + "\n";
        }
        for (const TypeRef &v : variantsOf(schemas))
            out += k.emitVariant(v) + "\n";
        return out;
    }

    namespace
    {
        // The Kotlin type React Native's generated Java spec passes for a value
        // of the loose kind `loose` ("string", "number", "boolean", "Object", "Object[]").
        std::string rnParamType(const std::string &loose, bool optional)
        {
            if (loose == "string")
                return "String?";
            if (loose == "number")
                return optional ? "Double?" : "Double";
            if (loose == "boolean")
                return optional ? "Boolean?" : "Boolean";
            if (loose == "Object[]")
                return "ReadableArray?";
            return "ReadableMap?";
        }

        std::string rnReturnType(const std::string &loose)
        {
            if (loose == "string")
                return "String?";
            if (loose == "number")
                return "Double";
            if (loose == "boolean")
                return "Boolean";
            if (loose == "Object[]")
                return "WritableArray?";
            return "WritableMap?";
        }

        const TypeRef &nonOptional(const TypeRef &t)
        {
            return t.kind == TypeRef::Kind::Optional ? t.args[0] : t;
        }
    } // namespace

    std::string generateKotlinModule(const ModuleSchema &module, const SchemaLookup &lookup, const KotlinOptions &options,
                                     const std::string &source)
    {
        Emitter k(lookup, options.package);
        const std::string typed = module.name + "Typed";
        std::string iface = "/**\n * Typed methods of the " + module.name + " TurboModule, generated from " + source +
                            ".\n * Implement this next to React Native's " + module.name +
                            "Spec and forward each RN override with\n * its generated `<method>FromJs` helper.\n */\ninterface " +
                            typed + " {\n";
        std::string helpers;
        for (const MethodSchema &m : module.methods)
        {
            if (m.passthrough)
            {
                iface += I1 + "// " + m.name + ": @passthrough - implemented on React Native's types directly\n\n";
                continue;
            }
            // A method taking only string/number/boolean values has the same JVM
            // signature as React Native's override in the same class, so its
            // typed form is named <method>Typed.
            bool clash = !m.promise;
            for (const ParamSchema &p : m.params)
                clash = clash && !p.callback && p.type.kind == TypeRef::Kind::Primitive;
            const std::string typedName = clash ? m.name + "Typed" : m.name;

            // --- interface method
            std::string params;
            for (const ParamSchema &p : m.params)
            {
                std::string t;
                if (p.callback)
                {
                    t = "(";
                    for (std::size_t i = 0; i < p.callbackArgs.size(); ++i)
                        t += (i ? ", " : "") + k.type(p.callbackArgs[i]);
                    t += ") -> Unit";
                    if (p.optional)
                        t = "(" + t + ")?";
                }
                else
                {
                    t = k.type(p.type);
                    if (p.optional && t.back() != '?')
                        t += "?";
                }
                params += (params.empty() ? "" : ", ") + field(p.name) + ": " + t;
            }
            std::string ret = "Unit";
            const std::string resolved = m.returns ? k.type(*m.returns) : "Unit"; // Promise<void>: TypedPromise<Unit>
            if (m.promise)
                params += (params.empty() ? "" : ", ") + std::string("promise: TypedPromise<") + resolved + ">";
            else if (m.returns)
                ret = k.type(*m.returns);
            std::string body; // optional methods: a default the module may keep
            if (m.optional)
            {
                const std::string missing = str(module.name + "." + m.name + " is not implemented");
                body = m.promise ? " = promise.reject(\"E_NOT_IMPLEMENTED\", " + missing + ")"
                       : m.returns ? " = throw UnsupportedOperationException(" + missing + ")"
                                   : " {}";
            }
            iface += I1 + "fun " + typedName + "(" + params + ")" + (ret == "Unit" ? "" : ": " + ret) + body + "\n\n";

            // --- RN-facing helper
            std::string rnParams;
            std::string args;
            for (const ParamSchema &p : m.params)
            {
                const std::string name = field(p.name);
                if (p.callback)
                {
                    rnParams += (rnParams.empty() ? "" : ", ") + name + ": Callback?";
                    std::string lambdaParams, encoded;
                    for (std::size_t i = 0; i < p.callbackArgs.size(); ++i)
                    {
                        const std::string a = "a" + std::to_string(i);
                        lambdaParams += (i ? ", " : "") + a + ": " + k.type(p.callbackArgs[i]);
                        encoded += (i ? ", " : "") + std::string("TsCodegenRN.toRn(") + k.encode(p.callbackArgs[i], a, 1) + ")";
                    }
                    const std::string wrap = "TsCodegenRN.once(cb, " + str(m.name) + ", " + str(p.name) + ").let { send -> { " +
                                             lambdaParams + (lambdaParams.empty() ? "" : " ->") + " send(arrayOf(" + encoded + ")) } }";
                    args += I3 + (p.optional ? name + "?.let { cb -> " + wrap + " }" : "(" + name + ").let { cb -> " + wrap + " }") + ",\n";
                    continue;
                }
                const std::string loose = looseSpecType(p.type, lookup);
                rnParams += (rnParams.empty() ? "" : ", ") + name + ": " + rnParamType(loose, p.optional);
                const TypeRef valueType = p.optional ? makeWrapper(TypeRef::Kind::Optional, p.type) : p.type;
                args += I3 + k.decode(valueType, "TsCodegenRN.plain(" + name + ")", PathExpr(str(p.name))) + ",\n";
            }
            if (m.promise)
            {
                rnParams += (rnParams.empty() ? "" : ", ") + std::string("promise: Promise");
                args += I3 + (m.returns ? "TypedPromise(promise) { v: " + k.type(*m.returns) + " -> " + k.encode(*m.returns, "v", 1) + " },\n"
                                         : std::string("TypedPromise(promise) { _: Unit -> null },\n"));
            }
            const std::string call = args.empty() ? typedName + "()" : typedName + "(\n" + args + I2 + ")";
            if (m.promise)
                helpers += "fun " + typed + "." + m.name + "FromJs(" + rnParams + ") {\n" + I1 + "try {\n" + I2 + call + "\n" + I1 +
                           "} catch (e: TsCodegenException) {\n" + I2 + "promise.reject(\"E_TS_CODEGEN\", e.message, e)\n" + I1 + "}\n}\n\n";
            else if (m.returns)
            {
                const std::string loose = looseSpecType(nonOptional(*m.returns), lookup);
                const std::string rt = rnReturnType(loose);
                const bool cast = loose == "Object" || loose == "Object[]";
                helpers += "/** Synchronous: a payload that doesn't match the TS type throws, so JS gets the error. */\nfun " + typed +
                           "." + m.name + "FromJs(" + rnParams + "): " + rt + " =\n" + I1 + "TsCodegenRN.toRn(" +
                           k.encode(*m.returns, call) + ")" + (cast || loose == "string" ? " as " + rt : " as " + rt) + "\n\n";
            }
            else
                helpers += "fun " + typed + "." + m.name + "FromJs(" + rnParams + ") {\n" + I1 + "try {\n" + I2 + call + "\n" + I1 +
                           "} catch (e: TsCodegenException) {\n" + I2 + "onTsCodegenError(" + str(m.name) + ", e)\n" + I1 + "}\n}\n\n";
        }
        if (!module.events.empty())
            iface += I1 + "// --- events. Send one with emit<Event>Typed(value); implement each hook with one\n" + I1 +
                     "// line forwarding to React Native's protected emitter, e.g.\n" + I1 +
                     "//   override fun emitOnScoreRaw(value: ReadableMap) = emitOnScore(value)\n" + I1 +
                     "// (an event without a value is sent with React Native's emit<Event>() directly).\n\n";
        for (const EventSchema &e : module.events)
        {
            if (!e.payload)
                continue;
            const std::string emit = "emit" + std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(e.name[0])))) + e.name.substr(1);
            const std::string loose = looseSpecType(*e.payload, lookup);
            const std::string javaType = loose == "string" ? "String" : loose == "number" ? "Double" : loose == "boolean" ? "Boolean"
                                         : loose == "Object[]"                                       ? "ReadableArray"
                                                                                                     : "ReadableMap";
            const std::string value = "TsCodegenRN.toRn(" + k.encode(*e.payload, "value", 1) + ")";
            const std::string convert = loose == "number" ? "(" + value + " as Number).toDouble()" : value + " as " + javaType;
            iface += I1 + "fun " + emit + "Raw(value: " + javaType + ")\n" + I1 + "fun " + emit + "Typed(value: " + k.type(*e.payload) +
                     ") = " + emit + "Raw(" + convert + ")\n\n";
        }
        iface += I1 + "/**\n" + I1 + " * Called when JS sent a value that doesn't match the TS type, for methods\n" + I1 +
                 " * returning void (an exception there would crash the app). Logs by default.\n" + I1 + " */\n" + I1 +
                 "fun onTsCodegenError(method: String, error: TsCodegenException) {\n" + I2 +
                 "Log.e(TsCodegenRN.TAG, \"" + module.name + ".$method: ${error.message}\")\n" + I1 + "}\n}\n\n";
        return kotlinFileHeader(options.package, source) +
               "import android.util.Log\nimport com.facebook.react.bridge.Callback\nimport com.facebook.react.bridge.Promise\n"
               "import com.facebook.react.bridge.ReadableArray\nimport com.facebook.react.bridge.ReadableMap\n"
               "import com.facebook.react.bridge.WritableArray\nimport com.facebook.react.bridge.WritableMap\n\n" +
               iface + helpers;
    }

} // namespace ts_codegen
