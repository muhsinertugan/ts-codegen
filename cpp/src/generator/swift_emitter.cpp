// ===========================================================================
// Swift emitter. See platform_emitters.hpp.
//
//   enum / literal union  -> enum X: Hashable { case a, b; case unknown(raw) }
//   object / interface    -> struct X: Equatable { static fromJs(_:_:) throws; toJs() }
//   A | B                 -> enum X: Equatable { case a(A), b(B) }
//   generic interface     -> struct X<T>, decoders/encoders passed as closures
//   T[] / Record / tuple  -> [T] / [K: V] / TupleN;  x?: T, T | null -> T?
//   recursive member      -> Box<T> (a struct can't contain itself);  unknown -> JSONValue
// Decoding reads Foundation values (NSDictionary bridged to [String: Any],
// NSArray, NSString, NSNumber, NSNull); every failure names its path.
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

        const std::set<std::string> kKeywords = {
            "associatedtype", "class", "deinit", "enum", "extension", "fileprivate", "func", "import", "init", "inout",
            "internal", "let", "open", "operator", "private", "protocol", "public", "rethrows", "static", "struct",
            "subscript", "typealias", "var", "break", "case", "continue", "default", "defer", "do", "else",
            "fallthrough", "for", "guard", "if", "in", "repeat", "return", "switch", "where", "while", "as", "Any",
            "catch", "false", "is", "nil", "super", "self", "Self", "throw", "throws", "true", "try", "Type"};

        std::string field(const std::string &tsName) { return memberName(tsName, kKeywords, "`", false); }
        std::string bare(const std::string &name) // without backticks, for labels in some positions
        {
            return name.size() > 2 && name.front() == '`' ? name.substr(1, name.size() - 2) : name;
        }

        std::string str(const std::string &s)
        {
            std::string out = "\"";
            for (const char c : s)
            {
                if (c == '"' || c == '\\')
                    out += '\\';
                if (c == '\n')
                    out += "\\n";
                else
                    out += c;
            }
            return out + "\"";
        }

        std::string num(const std::string &text)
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
            static const char *names[] = {"first", "second", "third", "fourth", "fifth", "sixth"};
            return i < 6 ? names[i] : "item" + std::to_string(i);
        }

        class Emitter
        {
        public:
            Emitter(const SchemaLookup &lookup, std::string prefix) : lookup_(lookup), p_(std::move(prefix)) {}

            std::string tn() const { return p_ + "TypedNative"; }
            std::string name(const std::string &n) const { return p_ + n; }

            std::string type(const TypeRef &t) const
            {
                switch (t.kind)
                {
                case TypeRef::Kind::Primitive:
                    return t.name == "string" ? "String" : t.name == "number" ? "Double" : "Bool";
                case TypeRef::Kind::Named:
                {
                    const std::vector<TypeRef> args = filledArgs(t, lookup_);
                    std::string out = name(t.name);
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
                    return "[" + type(t.args[0]) + "]";
                case TypeRef::Kind::Map:
                    return "[" + type(t.args[0]) + ": " + type(t.args[1]) + "]";
                case TypeRef::Kind::Optional:
                {
                    const std::string inner = type(t.args[0]);
                    return inner.back() == '?' ? inner : inner + "?";
                }
                case TypeRef::Kind::Variant:
                    return name(variantName(t));
                case TypeRef::Kind::Tuple:
                {
                    std::string out = name("Tuple") + std::to_string(t.args.size()) + "<";
                    for (std::size_t i = 0; i < t.args.size(); ++i)
                        out += (i ? ", " : "") + type(t.args[i]);
                    return out + ">";
                }
                case TypeRef::Kind::Box:
                    return name("Box") + "<" + type(t.args[0]) + ">";
                case TypeRef::Kind::Json:
                    return name("JSONValue");
                }
                return "Any";
            }

            // Swift expression (needs `try`) decoding the Foundation value `v` at path `p`.
            std::string decode(const TypeRef &t, const std::string &v, const std::string &p, int depth = 0) const
            {
                const std::string e = "e" + std::to_string(depth);
                const std::string q = "p" + std::to_string(depth);
                switch (t.kind)
                {
                case TypeRef::Kind::Primitive:
                    return "try " + tn() + "." + (t.name == "string" ? "string" : t.name == "number" ? "number" : "bool") + "(" + v + ", " + p + ")";
                case TypeRef::Kind::Named:
                {
                    if (const ModelSchema *a = aliasTarget(t, lookup_); a && !isUnionAlias(*a))
                        return decode(a->aliasOf, v, p, depth);
                    std::string out = "try " + name(t.name) + ".fromJs(" + v + ", " + p;
                    const ModelSchema *s = lookup_(t.name);
                    const std::vector<TypeRef> args = filledArgs(t, lookup_);
                    for (std::size_t i = 0; s && i < args.size() && i < s->typeParams.size(); ++i)
                        out += ", decode" + s->typeParams[i] + ": { " + e + ", " + q + " in " + decode(args[i], e, q, depth + 1) + " }";
                    return out + ")";
                }
                case TypeRef::Kind::TypeParam:
                    return "try decode" + t.name + "(" + v + ", " + p + ")";
                case TypeRef::Kind::Array:
                    return "try " + tn() + ".list(" + v + ", " + p + ") { " + e + ", " + q + " in " + decode(t.args[0], e, q, depth + 1) + " }";
                case TypeRef::Kind::Map:
                {
                    const TypeRef &key = t.args[0];
                    const std::string value = "{ " + e + ", " + q + " in " + decode(t.args[1], e, q, depth + 1) + " }";
                    if (key.kind == TypeRef::Kind::Primitive && key.name == "string")
                        return "try " + tn() + ".stringMap(" + v + ", " + p + ") " + value;
                    if (key.kind == TypeRef::Kind::Primitive)
                        return "try " + tn() + ".numberMap(" + v + ", " + p + ") " + value;
                    return "try " + tn() + ".enumMap(" + v + ", " + p + ", { k, kp in try " + name(key.name) + ".fromKey(k, kp) }) " + value;
                }
                case TypeRef::Kind::Optional:
                    return "try " + tn() + ".optional(" + v + ") { " + e + " in " + decode(t.args[0], e, p, depth + 1) + " }";
                case TypeRef::Kind::Variant:
                    return "try " + name(variantName(t)) + ".fromJs(" + v + ", " + p + ")";
                case TypeRef::Kind::Tuple:
                {
                    std::string out = "try " + tn() + ".tuple(" + v + ", " + p + ", " + std::to_string(t.args.size()) + ") { " + e +
                                      " in " + name("Tuple") + std::to_string(t.args.size()) + "(";
                    for (std::size_t i = 0; i < t.args.size(); ++i)
                        out += (i ? ", " : "") + decode(t.args[i], e + "[" + std::to_string(i) + "]",
                                                        tn() + ".at(" + p + ", " + std::to_string(i) + ")", depth + 1);
                    return out + ") }";
                }
                case TypeRef::Kind::Box:
                    return name("Box") + "(" + decode(t.args[0], v, p, depth) + ")";
                case TypeRef::Kind::Json:
                    return "try " + name("JSONValue") + ".fromJs(" + v + ", " + p + ")";
                }
                return v;
            }

            // Swift expression encoding `x` to a Foundation-compatible value (Any).
            std::string encode(const TypeRef &t, const std::string &x, int depth = 0) const
            {
                const std::string e = "e" + std::to_string(depth);
                switch (t.kind)
                {
                case TypeRef::Kind::Primitive:
                    return x;
                case TypeRef::Kind::Named:
                {
                    if (const ModelSchema *a = aliasTarget(t, lookup_); a && !isUnionAlias(*a))
                        return encode(a->aliasOf, x, depth);
                    const ModelSchema *s = lookup_(t.name);
                    const std::vector<TypeRef> args = filledArgs(t, lookup_);
                    std::string out = x + ".toJs(";
                    for (std::size_t i = 0; s && i < args.size() && i < s->typeParams.size(); ++i)
                        out += (i ? ", " : "") + std::string("encode") + s->typeParams[i] + ": { " + e + " in " + encode(args[i], e, depth + 1) + " }";
                    return out + ")";
                }
                case TypeRef::Kind::TypeParam:
                    return "encode" + t.name + "(" + x + ")";
                case TypeRef::Kind::Array:
                    return x + ".map { " + e + " -> Any in " + encode(t.args[0], e, depth + 1) + " }";
                case TypeRef::Kind::Map:
                {
                    const TypeRef &key = t.args[0];
                    const std::string k = "k" + std::to_string(depth);
                    const std::string keyText = key.kind == TypeRef::Kind::Named ? k + ".key"
                                                : key.name == "number"       ? tn() + ".numberKey(" + k + ")"
                                                                             : k;
                    return tn() + ".encodeMap(" + x + ", { " + k + " in " + keyText + " }) { " + e + " -> Any in " +
                           encode(t.args[1], e, depth + 1) + " }";
                }
                case TypeRef::Kind::Optional:
                    return tn() + ".orNull(" + x + ".map { " + e + " -> Any in " + encode(t.args[0], e, depth + 1) + " })";
                case TypeRef::Kind::Variant:
                case TypeRef::Kind::Json:
                    return x + ".toJs()";
                case TypeRef::Kind::Tuple:
                {
                    std::string out = "[";
                    for (std::size_t i = 0; i < t.args.size(); ++i)
                        out += (i ? ", " : "") + encode(t.args[i], x + "." + tupleField(i), depth + 1);
                    return out + "] as [Any]";
                }
                case TypeRef::Kind::Box:
                    return encode(t.args[0], x + ".value", depth);
                }
                return x;
            }

            std::string emitEnum(const ModelSchema &e) const
            {
                const std::string kind = kindOfEnum(e);
                const std::string self = name(e.name);
                const std::string wireType = kind == "string" ? "String" : kind == "number" ? "Double" : "Any";
                std::set<std::string> used;
                std::vector<std::pair<std::string, const FieldSchema *>> cases;
                for (const FieldSchema &m : e.fields)
                {
                    std::string c = bare(lowerFirst(memberName(m.name, kKeywords, "", true)));
                    while (!used.insert(c).second)
                        c += "_";
                    cases.push_back({kKeywords.count(c) ? "`" + c + "`" : c, &m});
                }
                const std::string unknown = used.count("unknown") ? "unknownValue" : "unknown";
                std::string out;
                if (!e.origin.empty())
                    out += "/// from " + e.origin + "\n";
                out += "public enum " + self + ": Hashable {\n";
                for (const auto &[c, m] : cases)
                    out += I1 + "case " + c + "\n";
                out += I1 + "/// A value this build doesn't know (e.g. sent by a newer JS bundle).\n" + I1 + "case " + unknown + "(" +
                       (kind == "number" ? "Double" : "String") + ")\n\n";
                // wire
                out += I1 + "public var wire: " + wireType + " {\n" + I2 + "switch self {\n";
                for (const auto &[c, m] : cases)
                    out += I2 + "case ." + c + ": return " + (m->wireIsNumber ? num(m->wireValue) : str(m->wireValue)) + "\n";
                out += I2 + "case ." + unknown + "(let raw): return raw\n" + I2 + "}\n" + I1 + "}\n\n";
                // init(wire:)
                if (kind == "mixed")
                {
                    out += I1 + "public init(wire: Any) {\n";
                    for (const auto &[c, m] : cases)
                        out += I2 + "if " + tn() + ".sameValue(wire, " + (m->wireIsNumber ? num(m->wireValue) : str(m->wireValue)) +
                               ") { self = ." + c + "; return }\n";
                    out += I2 + "self = ." + unknown + "(" + tn() + ".anyKey(wire))\n" + I1 + "}\n\n";
                }
                else
                {
                    out += I1 + "public init(wire: " + wireType + ") {\n" + I2 + "switch wire {\n";
                    for (const auto &[c, m] : cases)
                        out += I2 + "case " + (m->wireIsNumber ? num(m->wireValue) : str(m->wireValue)) + ": self = ." + c + "\n";
                    out += I2 + "default: self = ." + unknown + "(wire)\n" + I2 + "}\n" + I1 + "}\n\n";
                }
                out += I1 + "public static func fromJs(_ value: Any?, _ path: String) throws -> " + self + " {\n" + I2 + self +
                       "(wire: try " + tn() + "." +
                       (kind == "string" ? "string" : kind == "number" ? "number" : "stringOrNumber") + "(value, path))\n" + I1 + "}\n\n";
                out += I1 + "public static func fromKey(_ key: String, _ path: String) throws -> " + self + " {\n" + I2 +
                       (kind == "number" ? self + "(wire: try " + tn() + ".keyNumber(key, path))"
                        : kind == "mixed" ? self + "(wire: " + tn() + ".numberOrString(key))"
                                          : self + "(wire: key)") +
                       "\n" + I1 + "}\n\n";
                out += I1 + "public func toJs() -> Any { wire }\n\n";
                out += I1 + "public var key: String { " +
                       (kind == "string" ? std::string("wire") : tn() + (kind == "number" ? ".numberKey(wire)" : ".anyKey(wire)")) + " }\n";
                return out + "}\n";
            }

            std::string emitStruct(const ModelSchema &s) const
            {
                const std::string self = name(s.name);
                std::string generics, decoders, encoders, initParams, initBody;
                for (std::size_t i = 0; i < s.typeParams.size(); ++i)
                {
                    generics += (i ? ", " : "") + s.typeParams[i];
                    decoders += ", decode" + s.typeParams[i] + ": (Any?, String) throws -> " + s.typeParams[i];
                    encoders += (i ? ", " : "") + std::string("encode") + s.typeParams[i] + ": (" + s.typeParams[i] + ") -> Any";
                }
                const std::string selfType = self + (generics.empty() ? "" : "<" + generics + ">");
                std::string out;
                if (!s.origin.empty())
                    out += "/// from " + s.origin + "\n";
                out += "public struct " + selfType + (generics.empty() ? ": Equatable" : "") + " {\n";
                for (const FieldSchema &f : s.fields)
                {
                    const std::string n = field(f.name);
                    if (f.constant)
                    {
                        out += I1 + "/// always " + literal(*f.constant) + " on the wire\n" + I1 + "public static let " + n + " = " +
                               literal(*f.constant) + "\n";
                        continue;
                    }
                    out += I1 + "public var " + n + ": " + type(f.type) + "\n";
                    initParams += (initParams.empty() ? "" : ", ") + bare(n) + ": " + type(f.type) + (f.optional ? " = nil" : "");
                    initBody += I2 + "self." + bare(n) + " = " + n + "\n";
                }
                out += "\n" + I1 + "public init(" + initParams + ") {\n" + initBody + I1 + "}\n\n";

                // fromJs
                out += I1 + "public static func fromJs(_ value: Any?, _ path: String = " + str(s.name) + decoders + ") throws -> " +
                       selfType + " {\n" + I2 + (s.fields.empty() ? "_ = try " : "let m = try ") + tn() + ".object(value, path)\n";
                for (const FieldSchema &f : s.fields)
                    if (f.constant)
                        out += I2 + "try " + tn() + ".constant(m, " + str(f.name) + ", " + literal(*f.constant) + ", path)\n";
                out += I2 + "return " + selfType + "(";
                bool first = true;
                for (const FieldSchema &f : s.fields)
                {
                    if (f.constant)
                        continue;
                    const std::string key = str(f.name);
                    const std::string at = tn() + ".at(path, " + key + ")";
                    // `x: T | null` may also arrive without the key: React Native on iOS
                    // drops null-valued keys from NSDictionary
                    const bool nullable = f.optional || f.type.kind == TypeRef::Kind::Optional;
                    const std::string value = nullable ? "m[" + key + "]" : "try " + tn() + ".required(m, " + key + ", path)";
                    out += std::string(first ? "\n" : ",\n") + I3 + bare(field(f.name)) + ": " + decode(f.type, value, at);
                    first = false;
                }
                out += (first ? "" : "\n" + I2) + ")\n" + I1 + "}\n\n";

                // toJs
                if (s.fields.empty())
                {
                    out += I1 + "public func toJs(" + encoders + ") -> [String: Any] { [:] }\n}\n";
                    return out;
                }
                out += I1 + "public func toJs(" + encoders + ") -> [String: Any] {\n" + I2 + "var out: [String: Any] = [:]\n";
                for (const FieldSchema &f : s.fields)
                {
                    const std::string key = str(f.name);
                    const std::string n = field(f.name);
                    if (f.constant)
                        out += I2 + "out[" + key + "] = " + literal(*f.constant) + "\n";
                    else if (f.optional)
                        out += I2 + "if let v = " + n + " { out[" + key + "] = " + encode(f.type.args[0], "v", 1) + " }\n";
                    else
                        out += I2 + "out[" + key + "] = " + encode(f.type, n) + "\n";
                }
                out += I2 + "return out\n" + I1 + "}\n}\n";
                if (!generics.empty())
                {
                    std::string where;
                    for (std::size_t i = 0; i < s.typeParams.size(); ++i)
                        where += (i ? ", " : "") + s.typeParams[i] + ": Equatable";
                    out += "\nextension " + self + ": Equatable where " + where + " {}\n";
                }
                return out;
            }

            std::string emitVariant(const TypeRef &v) const
            {
                const std::string self = name(variantName(v));
                const std::vector<VariantCase> cases = variantCases(v, lookup_);
                auto caseName = [](const VariantCase &c)
                {
                    const std::string n = lowerFirst(c.name);
                    return kKeywords.count(n) != 0 ? "`" + n + "`" : n; // e.g. `true` for { enabled: true }
                };
                std::string out = "public enum " + self + ": Equatable {\n";
                for (const VariantCase &c : cases)
                    out += I1 + "case " + caseName(c) + "(" + type(*c.type) + ")\n";
                out += "\n" + I1 + "public func toJs() -> Any {\n" + I2 + "switch self {\n";
                for (const VariantCase &c : cases)
                    out += I2 + "case ." + caseName(c) + "(let value): return " + encode(*c.type, "value") + "\n";
                out += I2 + "}\n" + I1 + "}\n\n";
                out += I1 + "public static func fromJs(_ value: Any?, _ path: String) throws -> " + self + " {\n";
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
                        add("value is String");
                    if (c.kinds.number)
                        add(tn() + ".isNumber(value)");
                    if (c.kinds.boolean)
                        add(tn() + ".isBool(value)");
                    if (c.kinds.array)
                        add("value is [Any]");
                    if (!test.empty())
                        out += I2 + "if " + test + " { return ." + caseName(c) + "(" + decode(*c.type, "value", "path") + ") }\n";
                }
                if (objects.size() == 1)
                    out += I2 + "if value is [String: Any] { return ." + caseName(*objects[0]) + "(" +
                           decode(*objects[0]->type, "value", "path") + ") }\n";
                else if (objects.size() > 1)
                {
                    const std::string key = str(v.name);
                    out += I2 + "if let m = value as? [String: Any] {\n";
                    for (const VariantCase *c : objects)
                        if (c->tag)
                            out += I3 + "if " + tn() + ".sameValue(m[" + key + "], " + literal(*c->tag) + ") { return ." + caseName(*c) +
                                   "(" + decode(*c->type, "value", "path") + ") }\n";
                    out += I3 + "throw " + name("TypedNativeError") + "(path: " + tn() + ".at(path, " + key + "), reason: \"unknown " +
                           v.name + " \\(" + tn() + ".describe(m[" + key + "]))\")\n" + I2 + "}\n";
                }
                out += I2 + "throw " + name("TypedNativeError") + "(path: path, reason: \"unexpected \\(" + tn() +
                       ".describe(value))\")\n" + I1 + "}\n}\n";
                return out;
            }

            std::string emitAlias(const ModelSchema &a) const
            {
                return "public typealias " + name(a.name) + " = " + type(a.aliasOf) + "\n";
            }

        private:
            const SchemaLookup &lookup_;
            std::string p_;
        };

        std::string header(const std::string &source)
        {
            return "// AUTO-GENERATED from " + source + " by codegen_cli - do not edit by hand.\nimport Foundation\n\n";
        }

        // Swift parameter type of React Native's (Objective-C) spec for a loose kind.
        std::string objcParamType(const std::string &loose, bool optional)
        {
            if (loose == "string")
                return "String?";
            if (loose == "number")
                return optional ? "NSNumber?" : "Double";
            if (loose == "boolean")
                return optional ? "NSNumber?" : "Bool";
            if (loose == "Object[]")
                return "NSArray?";
            return "NSDictionary?";
        }

        std::string objcReturnType(const std::string &loose)
        {
            if (loose == "string")
                return "String?";
            if (loose == "number" || loose == "boolean")
                return "NSNumber?";
            if (loose == "Object[]")
                return "NSArray?";
            return "NSDictionary?";
        }

    } // namespace

    std::string generateSwiftModels(const std::vector<ModelSchema> &schemas, const SchemaLookup &lookup,
                                    const SwiftOptions &options, const std::string &source)
    {
        Emitter s(lookup, options.prefix);
        std::string out = header(source);
        for (const ModelSchema &m : schemas)
        {
            if (m.cppKind == CppKind::EnumClass)
                out += s.emitEnum(m) + "\n";
            else if (m.cppKind == CppKind::Struct)
                out += s.emitStruct(m) + "\n";
            else if (!isUnionAlias(m))
                out += s.emitAlias(m) + "\n";
        }
        for (const TypeRef &v : variantsOf(schemas))
            out += s.emitVariant(v) + "\n";
        return out;
    }

    std::string generateSwiftModule(const ModuleSchema &module, const SchemaLookup &lookup, const SwiftOptions &options,
                                    const std::string &source)
    {
        Emitter s(lookup, options.prefix);
        const std::string P = options.prefix;
        const std::string typed = P + module.name + "Typed";
        const std::string bridge = P + module.name + "TypedBridge";
        std::string proto = "/// Typed methods of the " + module.name + " TurboModule, generated from " + source +
                            ".\n/// Implement it on an NSObject subclass; the Objective-C++ module forwards React\n/// Native's calls to " +
                            bridge + "(impl:), which converts and calls it.\npublic protocol " + typed + ": AnyObject {\n";
        std::string methods;
        for (const MethodSchema &m : module.methods)
        {
            if (m.passthrough)
            {
                proto += I1 + "// " + m.name + ": @passthrough - implemented on React Native's types directly\n";
                continue;
            }
            // --- protocol requirement
            std::string params;
            std::size_t index = 0;
            for (const ParamSchema &p : m.params)
            {
                std::string t;
                if (p.callback)
                {
                    t = "(";
                    for (std::size_t i = 0; i < p.callbackArgs.size(); ++i)
                        t += (i ? ", " : "") + s.type(p.callbackArgs[i]);
                    t += ") -> Void";
                    t = p.optional ? "(" + t + ")?" : "@escaping " + t;
                }
                else
                {
                    t = s.type(p.type);
                    if (p.optional && t.back() != '?')
                        t += "?";
                }
                params += (params.empty() ? "" : ", ") + std::string(index++ == 0 ? "_ " : "") + bare(field(p.name)) + ": " + t;
            }
            std::string ret;
            if (m.promise)
                params += (params.empty() ? "" : ", ") + std::string("promise: ") + P + "TypedPromise<" + s.type(*m.returns) + ">";
            else if (m.returns)
                ret = " -> " + s.type(*m.returns);
            proto += I1 + "func " + m.name + "(" + params + ")" + ret + "\n";

            // --- @objc bridge method
            std::string objcParams;
            std::string args;
            std::string prelude; // typed callback wrappers, declared before the call
            index = 0;
            for (const ParamSchema &p : m.params)
            {
                const std::string n = bare(field(p.name));
                const std::string label = index++ == 0 ? "" : n + ": ";
                if (p.callback)
                {
                    objcParams += (objcParams.empty() ? "_ " : ", ") + n + ": " +
                                  (p.optional ? std::string("(([Any]) -> Void)?") : std::string("@escaping ([Any]) -> Void"));
                    std::string closureParams, encoded, argTypes;
                    for (std::size_t i = 0; i < p.callbackArgs.size(); ++i)
                    {
                        const std::string a = "a" + std::to_string(i);
                        closureParams += (i ? ", " : "") + a;
                        argTypes += (i ? ", " : "") + s.type(p.callbackArgs[i]);
                        encoded += (i ? ", " : "") + s.encode(p.callbackArgs[i], a, 1);
                    }
                    const std::string fnType = "(" + argTypes + ") -> Void";
                    const std::string send = "send_" + n;
                    const std::string typedVar = "typed_" + n;
                    const std::string closure = "{ " + (closureParams.empty() ? "" : closureParams + " in ") + send + "([" + encoded + "]) }";
                    const std::string once = s.tn() + ".once(" + str(m.name) + ", " + str(p.name) + ", ";
                    if (p.optional)
                        prelude += I2 + "var " + typedVar + ": (" + fnType + ")? = nil\n" + I2 + "if let cb = " + n + " {\n" + I3 +
                                   "let " + send + " = " + once + "cb)\n" + I3 + typedVar + " = " + closure + "\n" + I2 + "}\n";
                    else
                        prelude += I2 + "let " + send + " = " + once + n + ")\n" + I2 + "let " + typedVar + ": " + fnType + " = " +
                                   closure + "\n";
                    args += (args.empty() ? "" : ", ") + label + typedVar;
                    continue;
                }
                const std::string loose = looseSpecType(p.type, lookup);
                objcParams += (objcParams.empty() ? "_ " : ", ") + n + ": " + objcParamType(loose, p.optional);
                const TypeRef valueType = p.optional ? makeWrapper(TypeRef::Kind::Optional, p.type) : p.type;
                args += (args.empty() ? "" : ", ") + label + s.decode(valueType, n, str(p.name));
            }
            if (m.promise)
            {
                objcParams += (objcParams.empty() ? "" : ", ") +
                              std::string("resolve: @escaping (Any?) -> Void, reject: @escaping (String?, String?, Error?) -> Void");
                args += (args.empty() ? "" : ", ") + std::string("promise: ") + P + "TypedPromise(resolve: resolve, reject: reject) { (v: " +
                        s.type(*m.returns) + ") -> Any in " + s.encode(*m.returns, "v", 1) + " }";
            }
            const bool throws = args.find("try ") != std::string::npos;
            const std::string call = std::string(throws ? "try " : "") + "impl." + m.name + "(" + args + ")";
            const std::string head = I1 + "@objc public func " + m.name + "(" + objcParams + ")";
            auto body = [&](const std::string &tryPart, const std::string &onError)
            {
                if (!throws)
                    return prelude + tryPart;
                std::string indented;
                for (std::size_t pos = 0; pos < (prelude + tryPart).size();)
                {
                    const std::string all = prelude + tryPart;
                    const std::size_t nl = all.find('\n', pos);
                    indented += I1 + all.substr(pos, nl - pos + 1);
                    pos = nl + 1;
                }
                return I2 + "do {\n" + indented + I2 + "} catch {\n" + onError + I2 + "}\n";
            };
            if (m.promise)
                methods += head + " {\n" + body(I2 + call + "\n", I3 + "reject(\"E_TYPED_NATIVE\", \"\\(error)\", error)\n") + I1 + "}\n\n";
            else if (m.returns)
            {
                const bool optional = m.returns->kind == TypeRef::Kind::Optional;
                const TypeRef &inner = optional ? m.returns->args[0] : *m.returns;
                const std::string loose = looseSpecType(inner, lookup);
                const std::string rt = objcReturnType(loose);
                std::string convert;
                if (loose == "string")
                    convert = "result";
                else if (loose == "number" || loose == "boolean")
                    convert = optional ? "result.map { NSNumber(value: $0) }" : "NSNumber(value: result)";
                else
                    convert = s.encode(*m.returns, "result") + " as? " + rt.substr(0, rt.size() - 1);
                methods += I1 + "/// Synchronous: a payload that doesn't match the TS type raises, so JS gets the error.\n" + head +
                           " -> " + rt + " {\n" +
                           body(I2 + "let result = " + call + "\n" + I2 + "return " + convert + "\n",
                                I3 + "NSException(name: .invalidArgumentException, reason: \"" + module.name + "." + m.name +
                                    ": \\(error)\").raise()\n" + I3 + "return nil\n") +
                           I1 + "}\n\n";
            }
            else
                methods += head + " {\n" +
                           body(I2 + call + "\n", I3 + "impl.onTypedNativeError(" + str(m.name) + ", error as? " + P +
                                                      "TypedNativeError ?? " + P + "TypedNativeError(path: \"" + m.name +
                                                      "\", reason: \"\\(error)\"))\n") +
                           I1 + "}\n\n";
        }
        proto += I1 + "/// Called when JS sent a value that doesn't match the TS type, for methods\n" + I1 +
                 "/// returning void (nothing to reject or throw to). Logs by default.\n" + I1 + "func onTypedNativeError(_ method: String, _ error: " +
                 P + "TypedNativeError)\n}\n\n";
        proto += "public extension " + typed + " {\n" + I1 + "func onTypedNativeError(_ method: String, _ error: " + P +
                 "TypedNativeError) {\n" + I2 + "NSLog(\"TypedNative " + module.name + ".%@: %@\", method, error.description)\n" + I1 +
                 "}\n}\n\n";
        std::string bridgeClass = "/// What the Objective-C++ module calls: React Native's values in, typed values out.\n@objc(" + bridge +
                                  ")\npublic final class " + bridge + ": NSObject {\n" + I1 + "private let impl: " + typed + "\n\n" + I1 +
                                  "@objc public init(impl: AnyObject) {\n" + I2 + "guard let typed = impl as? " + typed + " else {\n" + I3 +
                                  "fatalError(\"\\(type(of: impl)) must conform to " + typed + "\")\n" + I2 + "}\n" + I2 +
                                  "self.impl = typed\n" + I1 + "}\n\n" + methods;
        while (bridgeClass.size() > 1 && bridgeClass.compare(bridgeClass.size() - 2, 2, "\n\n") == 0)
            bridgeClass.pop_back();
        return header(source) + proto + bridgeClass + "}\n";
    }

    std::string generateSwiftRuntime(const SwiftOptions &options)
    {
        const std::string P = options.prefix;
        std::string text = R"SW(/// A JS value that doesn't match the TypeScript type; `path` names where ("Order.lines[2].sku").
public struct @@TypedNativeError: Error, CustomStringConvertible {
    public let path: String
    public let reason: String
    public init(path: String, reason: String) { self.path = path; self.reason = reason }
    public var description: String { "\(path): \(reason)" }
}

/// Reads the Foundation values React Native passes (NSDictionary, NSArray,
/// NSString, NSNumber, NSNull). No React Native dependency.
public enum @@TypedNative {
    public static func at(_ path: String, _ key: String) -> String { "\(path).\(key)" }
    public static func at(_ path: String, _ index: Int) -> String { "\(path)[\(index)]" }

    public static func isNull(_ value: Any?) -> Bool { value == nil || value is NSNull }

    /// true/false arrive as NSNumber too; only a CFBoolean is a boolean.
    public static func isBool(_ value: Any?) -> Bool {
        guard let n = value as? NSNumber else { return false }
        return CFGetTypeID(n) == CFBooleanGetTypeID()
    }

    public static func isNumber(_ value: Any?) -> Bool { value is NSNumber && !isBool(value) }

    public static func describe(_ value: Any?) -> String {
        if isNull(value) { return "null" }
        if isBool(value) { return "a boolean (\((value as! NSNumber).boolValue))" }
        if isNumber(value) { return "a number (\(value!))" }
        if let s = value as? String { return "a string (\"\(s)\")" }
        if value is [Any] { return "an array" }
        if value is [String: Any] { return "an object" }
        return "\(type(of: value!))"
    }

    public static func object(_ value: Any?, _ path: String) throws -> [String: Any] {
        guard let m = value as? [String: Any] else {
            throw @@TypedNativeError(path: path, reason: "expected an object, got \(describe(value))")
        }
        return m
    }

    public static func string(_ value: Any?, _ path: String) throws -> String {
        guard let s = value as? String else { throw @@TypedNativeError(path: path, reason: "expected a string, got \(describe(value))") }
        return s
    }

    public static func number(_ value: Any?, _ path: String) throws -> Double {
        guard isNumber(value), let n = value as? NSNumber else {
            throw @@TypedNativeError(path: path, reason: "expected a number, got \(describe(value))")
        }
        return n.doubleValue
    }

    public static func bool(_ value: Any?, _ path: String) throws -> Bool {
        guard isBool(value), let n = value as? NSNumber else {
            throw @@TypedNativeError(path: path, reason: "expected a boolean, got \(describe(value))")
        }
        return n.boolValue
    }

    public static func stringOrNumber(_ value: Any?, _ path: String) throws -> Any {
        if let s = value as? String { return s }
        if isNumber(value), let n = value as? NSNumber { return n.doubleValue }
        throw @@TypedNativeError(path: path, reason: "expected a string or a number, got \(describe(value))")
    }

    public static func numberOrString(_ key: String) -> Any { Double(key) ?? key }

    /// A required key must be present (its value may still be null for `T | null`).
    public static func required(_ map: [String: Any], _ key: String, _ path: String) throws -> Any? {
        guard let v = map[key] else { throw @@TypedNativeError(path: at(path, key), reason: "required field is missing") }
        return v
    }

    /// Absent and null both mean "no value".
    public static func optional<T>(_ value: Any?, _ decode: (Any) throws -> T) rethrows -> T? {
        guard !isNull(value), let v = value else { return nil }
        return try decode(v)
    }

    public static func list<T>(_ value: Any?, _ path: String, _ decode: (Any?, String) throws -> T) throws -> [T] {
        guard let a = value as? [Any] else { throw @@TypedNativeError(path: path, reason: "expected an array, got \(describe(value))") }
        return try a.enumerated().map { i, e in try decode(e, at(path, i)) }
    }

    public static func tuple<T>(_ value: Any?, _ path: String, _ size: Int, _ build: ([Any]) throws -> T) throws -> T {
        guard let a = value as? [Any] else {
            throw @@TypedNativeError(path: path, reason: "expected an array of \(size) (tuple), got \(describe(value))")
        }
        guard a.count == size else {
            throw @@TypedNativeError(path: path, reason: "expected an array of \(size) elements (tuple), got \(a.count)")
        }
        return try build(a)
    }

    public static func stringMap<V>(_ value: Any?, _ path: String, _ decode: (Any?, String) throws -> V) throws -> [String: V] {
        var out: [String: V] = [:]
        for (k, e) in try object(value, path) { out[k] = try decode(e, at(path, k)) }
        return out
    }

    public static func numberMap<V>(_ value: Any?, _ path: String, _ decode: (Any?, String) throws -> V) throws -> [Double: V] {
        var out: [Double: V] = [:]
        for (k, e) in try object(value, path) { out[try keyNumber(k, at(path, k))] = try decode(e, at(path, k)) }
        return out
    }

    public static func enumMap<K: Hashable, V>(_ value: Any?, _ path: String, _ key: (String, String) throws -> K,
                                               _ decode: (Any?, String) throws -> V) throws -> [K: V] {
        var out: [K: V] = [:]
        for (k, e) in try object(value, path) { out[try key(k, at(path, k))] = try decode(e, at(path, k)) }
        return out
    }

    public static func encodeMap<K, V>(_ map: [K: V], _ key: (K) -> String, _ value: (V) -> Any) -> [String: Any] {
        var out: [String: Any] = [:]
        for (k, v) in map { out[key(k)] = value(v) }
        return out
    }

    /// JS turns a number key into its shortest text ("1", "1.5").
    public static func numberKey(_ key: Double) -> String {
        key == key.rounded() && abs(key) < 1e15 ? String(Int64(key)) : String(key)
    }

    public static func anyKey(_ key: Any) -> String {
        if let d = key as? Double { return numberKey(d) }
        return "\(key)"
    }

    public static func keyNumber(_ key: String, _ path: String) throws -> Double {
        guard let d = Double(key) else { throw @@TypedNativeError(path: path, reason: "Record key \"\(key)\" is not a number") }
        return d
    }

    public static func sameValue(_ a: Any?, _ b: Any) -> Bool {
        if isBool(a) || isBool(b) { return isBool(a) && isBool(b) && (a as! NSNumber).boolValue == (b as! NSNumber).boolValue }
        if isNumber(a), isNumber(b) { return (a as! NSNumber).doubleValue == (b as! NSNumber).doubleValue }
        if let x = a as? String, let y = b as? String { return x == y }
        return false
    }

    public static func constant(_ map: [String: Any], _ key: String, _ expected: Any, _ path: String) throws {
        let actual = try required(map, key, path)
        if !sameValue(actual, expected) {
            throw @@TypedNativeError(path: at(path, key), reason: "expected \(expected), got \(describe(actual))")
        }
    }

    public static func orNull(_ value: Any?) -> Any { value ?? NSNull() }

    /// React Native callbacks fire once; a second call is logged instead of crashing.
    public static func once(_ method: String, _ name: String, _ callback: @escaping ([Any]) -> Void) -> ([Any]) -> Void {
        let lock = NSLock()
        var used = false
        return { args in
            lock.lock()
            let first = !used
            used = true
            lock.unlock()
            if first { callback(args) } else {
                NSLog("TypedNative %@: callback '%@' called more than once; use an event for repeated notifications", method, name)
            }
        }
    }
}

/// A heap-allocated value: lets a struct (indirectly) contain itself.
public final class @@Box<T> {
    public let value: T
    public init(_ value: T) { self.value = value }
}

extension @@Box: Equatable where T: Equatable {
    public static func == (a: @@Box<T>, b: @@Box<T>) -> Bool { a.value == b.value }
}

public struct @@Tuple2<A, B> {
    public var first: A, second: B
    public init(_ first: A, _ second: B) { self.first = first; self.second = second }
}
extension @@Tuple2: Equatable where A: Equatable, B: Equatable {}

public struct @@Tuple3<A, B, C> {
    public var first: A, second: B, third: C
    public init(_ first: A, _ second: B, _ third: C) { self.first = first; self.second = second; self.third = third }
}
extension @@Tuple3: Equatable where A: Equatable, B: Equatable, C: Equatable {}

public struct @@Tuple4<A, B, C, D> {
    public var first: A, second: B, third: C, fourth: D
    public init(_ first: A, _ second: B, _ third: C, _ fourth: D) {
        self.first = first; self.second = second; self.third = third; self.fourth = fourth
    }
}
extension @@Tuple4: Equatable where A: Equatable, B: Equatable, C: Equatable, D: Equatable {}

/// `unknown` / `any`: any JSON-shaped value.
public indirect enum @@JSONValue: Equatable {
    case null
    case bool(Bool)
    case number(Double)
    case string(String)
    case array([@@JSONValue])
    case object([String: @@JSONValue])

    public static func fromJs(_ value: Any?, _ path: String) throws -> @@JSONValue {
        if @@TypedNative.isNull(value) { return .null }
        if @@TypedNative.isBool(value) { return .bool((value as! NSNumber).boolValue) }
        if @@TypedNative.isNumber(value) { return .number((value as! NSNumber).doubleValue) }
        if let s = value as? String { return .string(s) }
        if let a = value as? [Any] { return .array(try a.enumerated().map { i, e in try fromJs(e, @@TypedNative.at(path, i)) }) }
        if let m = value as? [String: Any] {
            var out: [String: @@JSONValue] = [:]
            for (k, e) in m { out[k] = try fromJs(e, @@TypedNative.at(path, k)) }
            return .object(out)
        }
        throw @@TypedNativeError(path: path, reason: "not a JSON value: \(@@TypedNative.describe(value))")
    }

    public func toJs() -> Any {
        switch self {
        case .null: return NSNull()
        case .bool(let b): return b
        case .number(let n): return n
        case .string(let s): return s
        case .array(let a): return a.map { $0.toJs() }
        case .object(let m): return m.mapValues { $0.toJs() }
        }
    }
}

/// A Promise resolved with a typed value.
public final class @@TypedPromise<T> {
    private let resolveBlock: (Any?) -> Void
    private let rejectBlock: (String?, String?, Error?) -> Void
    private let encode: (T) -> Any

    public init(resolve: @escaping (Any?) -> Void, reject: @escaping (String?, String?, Error?) -> Void,
                encode: @escaping (T) -> Any) {
        resolveBlock = resolve
        rejectBlock = reject
        self.encode = encode
    }

    public func resolve(_ value: T) { resolveBlock(encode(value)) }
    public func reject(_ code: String, _ message: String, _ error: Error? = nil) { rejectBlock(code, message, error) }
}
)SW";
        std::string out;
        for (std::size_t i = 0; i < text.size(); ++i)
        {
            if (text.compare(i, 2, "@@") == 0)
            {
                out += P;
                ++i;
            }
            else
                out += text[i];
        }
        return header("the codegen_cli runtime") + out;
    }

} // namespace codegen_cli
