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
#include <cstddef>
#include <set>
#include <utility>

#include "generator/platform_emitters.hpp"
#include "platform_common.hpp"

namespace codegen_cli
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
                    return t.name == "string" ? "String" : t.name == "number" ? "Double" : "Boolean";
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
                case TypeRef::Kind::Box:
                    return type(t.args[0]);
                case TypeRef::Kind::Json:
                    return "Any?";
                }
                return "Any?";
            }

            // Kotlin expression decoding the plain value `v` (at path expression `p`).
            std::string decode(const TypeRef &t, const std::string &v, const std::string &p, int depth = 0) const
            {
                const std::string e = "e" + std::to_string(depth);
                const std::string pv = "p" + std::to_string(depth);
                switch (t.kind)
                {
                case TypeRef::Kind::Primitive:
                    return "TypedNative." + std::string(t.name == "string" ? "string" : t.name == "number" ? "number" : "boolean") +
                           "(" + v + ", " + p + ")";
                case TypeRef::Kind::Named:
                {
                    if (const ModelSchema *a = aliasTarget(t, lookup_); a && !isUnionAlias(*a))
                        return decode(a->aliasOf, v, p, depth);
                    std::string out = q(t.name) + ".fromJs(" + v + ", " + p;
                    const ModelSchema *s = lookup_(t.name);
                    const std::vector<TypeRef> args = filledArgs(t, lookup_);
                    for (std::size_t i = 0; s && i < args.size() && i < s->typeParams.size(); ++i)
                        out += ", decode" + s->typeParams[i] + " = { " + e + ", " + pv + " -> " + decode(args[i], e, pv, depth + 1) + " }";
                    return out + ")";
                }
                case TypeRef::Kind::TypeParam:
                    return "decode" + t.name + "(" + v + ", " + p + ")";
                case TypeRef::Kind::Array:
                    return "TypedNative.list(" + v + ", " + p + ") { " + e + ", " + pv + " -> " + decode(t.args[0], e, pv, depth + 1) + " }";
                case TypeRef::Kind::Map:
                {
                    const TypeRef &key = t.args[0];
                    const std::string value = "{ " + e + ", " + pv + " -> " + decode(t.args[1], e, pv, depth + 1) + " }";
                    if (key.kind == TypeRef::Kind::Primitive && key.name == "string")
                        return "TypedNative.stringMap(" + v + ", " + p + ") " + value;
                    if (key.kind == TypeRef::Kind::Primitive)
                        return "TypedNative.numberMap(" + v + ", " + p + ") " + value;
                    return "TypedNative.enumMap(" + v + ", " + p + ", { k, kp -> " + q(key.name) + ".fromKey(k, kp) }) " + value;
                }
                case TypeRef::Kind::Optional:
                    return "TypedNative.optional(" + v + ") { " + e + " -> " + decode(t.args[0], e, p, depth + 1) + " }";
                case TypeRef::Kind::Variant:
                    return q(variantName(t)) + ".fromJs(" + v + ", " + p + ")";
                case TypeRef::Kind::Tuple:
                {
                    std::string out = "TypedNative.tuple(" + v + ", " + p + ", " + std::to_string(t.args.size()) + ") { " + e +
                                      " -> " + q("Tuple") + std::to_string(t.args.size()) + "(";
                    for (std::size_t i = 0; i < t.args.size(); ++i)
                        out += (i ? ", " : "") + decode(t.args[i], e + "[" + std::to_string(i) + "]",
                                                        "TypedNative.at(" + p + ", " + std::to_string(i) + ")", depth + 1);
                    return out + ") }";
                }
                case TypeRef::Kind::Box:
                    return decode(t.args[0], v, p, depth);
                case TypeRef::Kind::Json:
                    return v;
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
                                                : key.name == "number"       ? "TypedNative.numberKey(" + k + ")"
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
                    std::string out = "listOf(";
                    for (std::size_t i = 0; i < t.args.size(); ++i)
                        out += (i ? ", " : "") + encode(t.args[i], x + "." + tupleField(i), depth + 1);
                    return out + ")";
                }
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
                       (kind == "string" ? "wire" : kind == "number" ? "TypedNative.numberKey(wire)" : "TypedNative.anyKey(wire)") + "\n\n";
                out += I1 + "companion object {\n";
                out += I2 + "val known: List<" + e.name + "> by lazy { listOf(";
                for (std::size_t i = 0; i < members.size(); ++i)
                    out += (i ? ", " : "") + members[i].first;
                out += ") }\n\n";
                out += I2 + "fun fromWire(value: " + wireType + "): " + e.name + " = known.firstOrNull { " +
                       (kind == "mixed" ? "TypedNative.sameValue(it.wire, value)" : "it.wire == value") + " } ?: " + unknown + "(value)\n\n";
                out += I2 + "fun fromJs(value: Any?, path: String): " + e.name + " = fromWire(" +
                       (kind == "string" ? "TypedNative.string(value, path)" : kind == "number" ? "TypedNative.number(value, path)"
                                                                                                 : "TypedNative.stringOrNumber(value, path)") +
                       ")\n\n";
                out += I2 + "fun fromKey(key: String, path: String): " + e.name + " = " +
                       (kind == "string" ? "fromWire(key)" : kind == "number" ? "fromWire(TypedNative.keyNumber(key, path))"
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
                out += I3 + "val m = TypedNative.obj(value, path)\n";
                for (const FieldSchema &f : s.fields)
                    if (f.constant)
                        out += I3 + "TypedNative.constant(m, " + str(f.name) + ", " + literal(*f.constant) + ", path)\n";
                if (data.empty())
                    out += I3 + "return " + self + "()\n";
                else
                {
                    out += I3 + "return " + s.name + "(\n";
                    for (const FieldSchema *f : data)
                    {
                        const std::string key = str(f->name);
                        const std::string at = "TypedNative.at(path, " + key + ")";
                        // `x: T | null` may also arrive without the key: React Native on iOS
                        // drops null-valued keys from NSDictionary, so both platforms accept it
                        const bool nullable = f->optional || f->type.kind == TypeRef::Kind::Optional;
                        const std::string value = nullable ? "m[" + key + "]" : "TypedNative.required(m, " + key + ", path)";
                        out += I4 + field(f->name) + " = " + decode(f->type, value, at) + ",\n";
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
                        out += I3 + test + " -> " + c.name + "(" + decode(*c.type, "value", "path") + ")\n";
                }
                if (objects.size() == 1)
                    out += I3 + "value is kotlin.collections.Map<*, *> -> " + objects[0]->name + "(" +
                           decode(*objects[0]->type, "value", "path") + ")\n";
                else if (objects.size() > 1)
                {
                    const std::string key = str(v.name);
                    for (const VariantCase *c : objects)
                        if (c->tag)
                            out += I3 + "value is kotlin.collections.Map<*, *> && TypedNative.sameValue(TypedNative.obj(value, path)[" + key + "], " +
                                   literal(*c->tag) + ") -> " + c->name + "(" + decode(*c->type, "value", "path") + ")\n";
                    out += I3 + "value is kotlin.collections.Map<*, *> -> throw TypedNativeException(TypedNative.at(path, " + key +
                           "), \"unknown " + v.name + " \" + TypedNative.describe(TypedNative.obj(value, path)[" + key + "]))\n";
                }
                out += I3 + "else -> throw TypedNativeException(path, \"unexpected \" + TypedNative.describe(value))\n" + I2 +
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

        std::string header(const std::string &package, const std::string &source)
        {
            return "// AUTO-GENERATED from " + source + " by codegen_cli - do not edit by hand.\n"
                   "@file:Suppress(\"unused\", \"RedundantVisibilityModifier\")\n\n"
                   "package " + package + "\n\n";
        }

    } // namespace

    std::string platformFileStem(const std::string &path)
    {
        std::string name = path.substr(path.find_last_of('/') + 1);
        for (const char *ext : {".d.ts", ".tsx", ".ts"})
        {
            const std::string e = ext;
            if (name.size() > e.size() && name.compare(name.size() - e.size(), e.size(), e) == 0)
            {
                name.resize(name.size() - e.size());
                break;
            }
        }
        return pascalCase(name);
    }

    std::string generateKotlinModels(const std::vector<ModelSchema> &schemas, const SchemaLookup &lookup,
                                     const KotlinOptions &options, const std::string &source)
    {
        Emitter k(lookup, options.package);
        std::string out = header(options.package, source);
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
            if (m.promise)
                params += (params.empty() ? "" : ", ") + std::string("promise: TypedPromise<") + k.type(*m.returns) + ">";
            else if (m.returns)
                ret = k.type(*m.returns);
            iface += I1 + "fun " + typedName + "(" + params + ")" + (ret == "Unit" ? "" : ": " + ret) + "\n\n";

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
                        encoded += (i ? ", " : "") + std::string("TypedNativeRN.toRn(") + k.encode(p.callbackArgs[i], a, 1) + ")";
                    }
                    const std::string wrap = "TypedNativeRN.once(cb, " + str(m.name) + ", " + str(p.name) + ").let { send -> { " +
                                             lambdaParams + (lambdaParams.empty() ? "" : " ->") + " send(arrayOf(" + encoded + ")) } }";
                    args += I3 + (p.optional ? name + "?.let { cb -> " + wrap + " }" : "(" + name + ").let { cb -> " + wrap + " }") + ",\n";
                    continue;
                }
                const std::string loose = looseSpecType(p.type, lookup);
                rnParams += (rnParams.empty() ? "" : ", ") + name + ": " + rnParamType(loose, p.optional);
                const TypeRef valueType = p.optional ? makeWrapper(TypeRef::Kind::Optional, p.type) : p.type;
                args += I3 + k.decode(valueType, "TypedNativeRN.plain(" + name + ")", str(p.name)) + ",\n";
            }
            if (m.promise)
            {
                rnParams += (rnParams.empty() ? "" : ", ") + std::string("promise: Promise");
                args += I3 + "TypedPromise(promise) { v: " + k.type(*m.returns) + " -> " + k.encode(*m.returns, "v", 1) + " },\n";
            }
            const std::string call = args.empty() ? typedName + "()" : typedName + "(\n" + args + I2 + ")";
            if (m.promise)
                helpers += "fun " + typed + "." + m.name + "FromJs(" + rnParams + ") {\n" + I1 + "try {\n" + I2 + call + "\n" + I1 +
                           "} catch (e: TypedNativeException) {\n" + I2 + "promise.reject(\"E_TYPED_NATIVE\", e.message, e)\n" + I1 + "}\n}\n\n";
            else if (m.returns)
            {
                const std::string loose = looseSpecType(nonOptional(*m.returns), lookup);
                const std::string rt = rnReturnType(loose);
                const bool cast = loose == "Object" || loose == "Object[]";
                helpers += "/** Synchronous: a payload that doesn't match the TS type throws, so JS gets the error. */\nfun " + typed +
                           "." + m.name + "FromJs(" + rnParams + "): " + rt + " =\n" + I1 + "TypedNativeRN.toRn(" +
                           k.encode(*m.returns, call) + ")" + (cast || loose == "string" ? " as " + rt : " as " + rt) + "\n\n";
            }
            else
                helpers += "fun " + typed + "." + m.name + "FromJs(" + rnParams + ") {\n" + I1 + "try {\n" + I2 + call + "\n" + I1 +
                           "} catch (e: TypedNativeException) {\n" + I2 + "onTypedNativeError(" + str(m.name) + ", e)\n" + I1 + "}\n}\n\n";
        }
        iface += I1 + "/**\n" + I1 + " * Called when JS sent a value that doesn't match the TS type, for methods\n" + I1 +
                 " * returning void (an exception there would crash the app). Logs by default.\n" + I1 + " */\n" + I1 +
                 "fun onTypedNativeError(method: String, error: TypedNativeException) {\n" + I2 +
                 "Log.e(TypedNativeRN.TAG, \"" + module.name + ".$method: ${error.message}\")\n" + I1 + "}\n}\n\n";
        return header(options.package, source) +
               "import android.util.Log\nimport com.facebook.react.bridge.Callback\nimport com.facebook.react.bridge.Promise\n"
               "import com.facebook.react.bridge.ReadableArray\nimport com.facebook.react.bridge.ReadableMap\n"
               "import com.facebook.react.bridge.WritableArray\nimport com.facebook.react.bridge.WritableMap\n\n" +
               iface + helpers;
    }

    std::string generateKotlinRnRuntime(const KotlinOptions &options)
    {
        return header(options.package, "the codegen_cli runtime") + R"KT(import android.util.Log
import com.facebook.react.bridge.Arguments
import com.facebook.react.bridge.Callback
import com.facebook.react.bridge.Promise
import com.facebook.react.bridge.ReadableArray
import com.facebook.react.bridge.ReadableMap
import java.util.concurrent.atomic.AtomicBoolean

/** The React Native side of the generated adapters. */
object TypedNativeRN {
    const val TAG = "TypedNative"

    /** ReadableMap / ReadableArray -> the plain values the generated models read. */
    fun plain(value: Any?): Any? = when (value) {
        is ReadableMap -> value.toHashMap()
        is ReadableArray -> value.toArrayList()
        else -> value
    }

    /** Plain values -> what React Native sends to JS (WritableMap / WritableArray). */
    @Suppress("UNCHECKED_CAST")
    fun toRn(value: Any?): Any? = when (value) {
        is Map<*, *> -> Arguments.makeNativeMap(value as Map<String, Any?>)
        is List<*> -> Arguments.makeNativeArray(value)
        else -> value
    }

    /**
     * React Native callbacks fire once; a second call is logged instead of
     * crashing (a repeated notification should be an event).
     */
    fun once(callback: Callback?, method: String, name: String): (Array<Any?>) -> Unit {
        val cb = callback ?: throw TypedNativeException(name, "required callback is missing")
        val used = AtomicBoolean(false)
        return { args ->
            if (used.compareAndSet(false, true)) cb.invoke(*args)
            else Log.w(TAG, "$method: callback '$name' called more than once; use an event for repeated notifications")
        }
    }
}

/** A Promise resolved with a typed value. */
class TypedPromise<T>(private val promise: Promise, private val encode: (T) -> Any?) {
    fun resolve(value: T) = promise.resolve(TypedNativeRN.toRn(encode(value)))
    fun reject(code: String, message: String, error: Throwable? = null) = promise.reject(code, message, error)
}
)KT";
    }

    std::string generateKotlinRuntime(const KotlinOptions &options)
    {
        return header(options.package, "the codegen_cli runtime") + R"KT(/** A JS value that doesn't match the TypeScript type; `path` names where ("Order.lines[2].sku"). */
class TypedNativeException(val path: String, val reason: String) : IllegalArgumentException("$path: $reason")

data class Tuple2<A, B>(val first: A, val second: B)
data class Tuple3<A, B, C>(val first: A, val second: B, val third: C)
data class Tuple4<A, B, C, D>(val first: A, val second: B, val third: C, val fourth: D)
data class Tuple5<A, B, C, D, E>(val first: A, val second: B, val third: C, val fourth: D, val fifth: E)
data class Tuple6<A, B, C, D, E, F>(val first: A, val second: B, val third: C, val fourth: D, val fifth: E, val sixth: F)

/**
 * Reads the plain values ReadableMap.toHashMap() / ReadableArray.toArrayList()
 * produce (Map, List, String, Double, Boolean, null). Plain Kotlin: no React Native.
 */
object TypedNative {
    fun at(path: String, key: String) = "$path.$key"
    fun at(path: String, index: Int) = "$path[$index]"

    fun describe(value: Any?): String = when (value) {
        null -> "null"
        is String -> "a string (\"$value\")"
        is Boolean -> "a boolean ($value)"
        is Number -> "a number ($value)"
        is List<*> -> "an array"
        is Map<*, *> -> "an object"
        else -> value::class.java.simpleName
    }

    @Suppress("UNCHECKED_CAST")
    fun obj(value: Any?, path: String): Map<String, Any?> =
        value as? Map<String, Any?> ?: throw TypedNativeException(path, "expected an object, got ${describe(value)}")

    fun string(value: Any?, path: String): String =
        value as? String ?: throw TypedNativeException(path, "expected a string, got ${describe(value)}")

    fun number(value: Any?, path: String): Double =
        (value as? Number)?.toDouble() ?: throw TypedNativeException(path, "expected a number, got ${describe(value)}")

    fun boolean(value: Any?, path: String): Boolean =
        value as? Boolean ?: throw TypedNativeException(path, "expected a boolean, got ${describe(value)}")

    fun stringOrNumber(value: Any?, path: String): Any = when (value) {
        is String -> value
        is Number -> value.toDouble()
        else -> throw TypedNativeException(path, "expected a string or a number, got ${describe(value)}")
    }

    /** A required key must be present (its value may still be null for `T | null`). */
    fun required(map: Map<String, Any?>, key: String, path: String): Any? =
        if (map.containsKey(key)) map[key] else throw TypedNativeException(at(path, key), "required field is missing")

    /** Absent and null both mean "no value". */
    inline fun <T> optional(value: Any?, decode: (Any) -> T): T? = if (value == null) null else decode(value)

    inline fun <T> list(value: Any?, path: String, decode: (Any?, String) -> T): List<T> {
        val list = value as? List<*> ?: throw TypedNativeException(path, "expected an array, got ${describe(value)}")
        return list.mapIndexed { i, e -> decode(e, at(path, i)) }
    }

    fun tuple(value: Any?, path: String, size: Int): List<Any?> {
        val list = value as? List<*> ?: throw TypedNativeException(path, "expected an array of $size (tuple), got ${describe(value)}")
        if (list.size != size) throw TypedNativeException(path, "expected an array of $size elements (tuple), got ${list.size}")
        return list
    }

    inline fun <T> tuple(value: Any?, path: String, size: Int, build: (List<Any?>) -> T): T = build(tuple(value, path, size))

    inline fun <V> stringMap(value: Any?, path: String, decode: (Any?, String) -> V): Map<String, V> =
        obj(value, path).entries.associate { (k, e) -> k to decode(e, at(path, k)) }

    inline fun <V> numberMap(value: Any?, path: String, decode: (Any?, String) -> V): Map<Double, V> =
        obj(value, path).entries.associate { (k, e) -> keyNumber(k, at(path, k)) to decode(e, at(path, k)) }

    inline fun <K, V> enumMap(value: Any?, path: String, key: (String, String) -> K, decode: (Any?, String) -> V): Map<K, V> =
        obj(value, path).entries.associate { (k, e) -> key(k, at(path, k)) to decode(e, at(path, k)) }

    /** JS turns a number key into its shortest text ("1", "1.5"). */
    fun numberKey(key: Double): String =
        if (key == Math.floor(key) && !key.isInfinite() && Math.abs(key) < 1e15) key.toLong().toString() else key.toString()

    fun anyKey(key: Any): String = if (key is Double) numberKey(key) else key.toString()

    fun keyNumber(key: String, path: String): Double =
        key.toDoubleOrNull() ?: throw TypedNativeException(path, "Record key \"$key\" is not a number")

    /** Numbers compare by value (JSON gives Int, React Native gives Double). */
    fun sameValue(a: Any?, b: Any?): Boolean =
        if (a is Number && b is Number) a.toDouble() == b.toDouble() else a == b

    fun constant(map: Map<String, Any?>, key: String, expected: Any, path: String) {
        val actual = required(map, key, path)
        if (!sameValue(actual, expected)) throw TypedNativeException(at(path, key), "expected $expected, got ${describe(actual)}")
    }
}
)KT";
    }

} // namespace codegen_cli
