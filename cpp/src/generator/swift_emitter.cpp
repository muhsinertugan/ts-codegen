// ===========================================================================
// Swift emitter. See platform_emitters.hpp.
//
//   enum / literal union  -> enum X: Hashable { case a, b; case unknown(raw) }
//   object / interface    -> struct X: Equatable { static fromJs(_:_:) throws; toJs() }
//   A | B                 -> enum X: Equatable { case a(A), b(B) }
//   generic interface     -> struct X<T>, decoders/encoders passed as closures
//   T[] / Record / tuple  -> [T] / [K: V] / TupleN;  x?: T, T | null -> T?
//   recursive member      -> Box<T> (a struct can't contain itself);  unknown -> JSONValue
// Decoding reads Foundation values directly (NSDictionary, NSArray,
// NSArray, NSString, NSNumber, NSNull); every failure names its path.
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

            std::string tn() const { return p_ + "TsCodegen"; }
            std::string name(const std::string &n) const { return p_ + n; }

            std::string type(const TypeRef &t) const
            {
                switch (t.kind)
                {
                case TypeRef::Kind::Primitive:
                    return t.name == "string" ? "String" : t.name == "number" ? "Double" : t.name == "int32" ? "Swift.Int32" : t.name == "int64" ? "Swift.Int64" : "Bool"; // qualified: models often name an alias Int32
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
                case TypeRef::Kind::OptionalElement:
                {
                    const std::string inner = type(t.args[0]);
                    return inner.back() == '?' ? inner : inner + "?";
                }
                case TypeRef::Kind::RestElement:
                    return "[" + type(t.args[0]) + "]";
                case TypeRef::Kind::Box:
                    return name("Box") + "<" + type(t.args[0]) + ">";
                case TypeRef::Kind::Json:
                    return name("JSONValue");
                }
                return "Any";
            }

            // Swift expression decoding `v` at path `p`. Leaves (primitives, enums)
            // get the path in parts and only join it on an error; everything else
            // gets the joined path (see PathExpr).
            std::string decode(const TypeRef &t, const std::string &v, const PathExpr &p, int depth = 0) const
            {
                const std::string e = "e" + std::to_string(depth);
                const std::string q = "p" + std::to_string(depth);
                const std::string k = "k" + std::to_string(depth);
                const std::string full = p.full(tn());
                switch (t.kind)
                {
                case TypeRef::Kind::Primitive:
                    return "try " + tn() + "." + (t.name == "boolean" ? std::string("bool") : t.name) + "(" + v + ", " + p.args() + ")";
                case TypeRef::Kind::Named:
                {
                    if (const ModelSchema *a = aliasTarget(t, lookup_); a && !isUnionAlias(*a))
                        return decode(a->aliasOf, v, p, depth);
                    if (isEnumType(t, lookup_))
                        return "try " + name(t.name) + ".fromJs(" + v + ", " + p.args() + ")";
                    std::string out = "try " + name(t.name) + ".fromJs(" + v + ", " + full;
                    const ModelSchema *s = lookup_(t.name);
                    const std::vector<TypeRef> args = filledArgs(t, lookup_);
                    for (std::size_t i = 0; s && i < args.size() && i < s->typeParams.size(); ++i)
                        out += ", decode" + s->typeParams[i] + ": { " + e + ", " + q + " in " + decode(args[i], e, PathExpr(q), depth + 1) + " }";
                    return out + ")";
                }
                case TypeRef::Kind::TypeParam:
                    return "try decode" + t.name + "(" + v + ", " + full + ")";
                case TypeRef::Kind::Array:
                    return "try " + tn() + ".list(" + v + ", " + full + ") { " + e + ", " + q + ", " + k + " in " +
                           decode(t.args[0], e, PathExpr(q, k), depth + 1) + " }";
                case TypeRef::Kind::Map:
                {
                    const TypeRef &key = t.args[0];
                    const std::string value = "{ " + e + ", " + q + ", " + k + " in " + decode(t.args[1], e, PathExpr(q, k), depth + 1) + " }";
                    if (key.kind == TypeRef::Kind::Primitive && key.name == "string")
                        return "try " + tn() + ".stringMap(" + v + ", " + full + ") " + value;
                    if (key.kind == TypeRef::Kind::Primitive)
                        return "try " + tn() + ".numberMap(" + v + ", " + full + ") " + value;
                    return "try " + tn() + ".enumMap(" + v + ", " + full + ", { k, kp in try " + name(key.name) + ".fromKey(k, kp) }) " + value;
                }
                case TypeRef::Kind::Optional:
                    return "try " + tn() + ".optional(" + v + ") { " + e + " in " + decode(t.args[0], e, p, depth + 1) + " }";
                case TypeRef::Kind::Variant:
                    return "try " + name(variantName(t)) + ".fromJs(" + v + ", " + full + ")";
                case TypeRef::Kind::Tuple:
                {
                    const TupleBounds b = tupleBounds(t);
                    const std::string bounds = b.fixed() ? std::to_string(b.size)
                                                         : std::to_string(b.required) + ", " + (b.rest ? "-1" : std::to_string(b.size));
                    std::string out = "try " + tn() + ".tuple(" + v + ", " + full + ", " + bounds + ") { " + e + ", " + q + " in " +
                                      name("Tuple") + std::to_string(t.args.size()) + "(";
                    for (std::size_t i = 0; i < t.args.size(); ++i)
                    {
                        const std::string index = std::to_string(i);
                        const TypeRef &el = t.args[i];
                        const std::string x = "x" + std::to_string(depth);
                        if (el.kind == TypeRef::Kind::OptionalElement)
                            out += (i ? ", " : "") + std::string("try ") + tn() + ".optional(" + e + ".count > " + index + " ? " + e + "[" + index +
                                   "] : nil) { " + x + " in " + decode(el.args[0], x, PathExpr(q, index), depth + 1) + " }";
                        else if (el.kind == TypeRef::Kind::RestElement)
                            out += (i ? ", " : "") + std::string("try ") + tn() + ".rest(" + e + ", " + index + ", " + q + ") { " + x + ", " + q +
                                   "r, " + x + "i in " + decode(el.args[0], x, PathExpr(q + "r", x + "i"), depth + 1) + " }";
                        else
                            out += (i ? ", " : "") + decode(el, e + "[" + index + "]", PathExpr(q, index), depth + 1);
                    }
                    return out + ") }";
                }
                case TypeRef::Kind::OptionalElement:
                case TypeRef::Kind::RestElement:
                    return v; // only inside a tuple, handled there
                case TypeRef::Kind::Box:
                    return name("Box") + "(" + decode(t.args[0], v, p, depth) + ")";
                case TypeRef::Kind::Json:
                    return "try " + name("JSONValue") + ".fromJs(" + v + ", " + full + ")";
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
                    return tn() + ".array(" + x + ") { " + e + " -> Any in " + encode(t.args[0], e, depth + 1) + " }";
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
                    const TupleBounds b = tupleBounds(t);
                    if (b.fixed())
                    {
                        std::string out = "[";
                        for (std::size_t i = 0; i < t.args.size(); ++i)
                            out += (i ? ", " : "") + encode(t.args[i], x + "." + tupleField(i), depth + 1);
                        return out + "] as NSArray";
                    }
                    // trailing empty optional elements are left off; a rest continues the array
                    std::string items, rest = "nil";
                    for (std::size_t i = 0; i < t.args.size(); ++i)
                    {
                        const TypeRef &el = t.args[i];
                        const std::string field = x + "." + tupleField(i);
                        if (el.kind == TypeRef::Kind::RestElement)
                            rest = field + ".map { " + e + " -> Any in " + encode(el.args[0], e, depth + 1) + " }";
                        else
                            items += (items.empty() ? "" : ", ") +
                                     (el.kind == TypeRef::Kind::OptionalElement
                                          ? field + ".map { " + e + " -> Any in " + encode(el.args[0], e, depth + 1) + " }"
                                          : "Optional<Any>(" + encode(el, field, depth + 1) + ")");
                    }
                    return tn() + ".tupleOut([" + items + "], " + std::to_string(b.required) + ", " + rest + ")";
                }
                case TypeRef::Kind::OptionalElement:
                case TypeRef::Kind::RestElement:
                    return x; // only inside a tuple, handled there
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
                const std::string read = tn() + "." + (kind == "string" ? "string" : kind == "number" ? "number" : "stringOrNumber");
                out += I1 + "public static func fromJs(_ value: Any?, _ path: String) throws -> " + self + " {\n" + I2 + self +
                       "(wire: try " + read + "(value, path))\n" + I1 + "}\n\n";
                out += I1 + "public static func fromJs(_ value: Any?, _ parent: String, _ key: String) throws -> " + self + " {\n" + I2 + self +
                       "(wire: try " + read + "(value, parent, key))\n" + I1 + "}\n\n";
                out += I1 + "public static func fromJs(_ value: Any?, _ parent: String, _ index: Int) throws -> " + self + " {\n" + I2 + self +
                       "(wire: try " + read + "(value, parent, index))\n" + I1 + "}\n\n";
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
                // The wire keys as NSStrings, created once: a Swift String key is
                // converted to NSString on every NSDictionary lookup or insert.
                // (Its own enum: generic types can't have static stored properties.)
                const std::string keys = self + "WireKeys";
                auto keyOf = [&](const FieldSchema &f)
                {
                    return keys + ".k" + std::to_string(&f - s.fields.data());
                };
                if (!s.fields.empty())
                {
                    out += "private enum " + keys + " {\n";
                    for (const FieldSchema &f : s.fields)
                        out += I1 + "static let k" + std::to_string(&f - s.fields.data()) + ": NSString = " + str(f.name) + "\n";
                    out += "}\n\n";
                }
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
                        out += I2 + "try " + tn() + ".constant(m, " + keyOf(f) + ", " + literal(*f.constant) + ", path)\n";
                out += I2 + "return " + selfType + "(";
                bool first = true;
                for (const FieldSchema &f : s.fields)
                {
                    if (f.constant)
                        continue;
                    const std::string key = str(f.name);
                    // `x: T | null` may also arrive without the key: React Native on iOS
                    // drops null-valued keys from NSDictionary
                    const bool nullable = f.optional || f.type.kind == TypeRef::Kind::Optional;
                    const std::string value = nullable ? "m.object(forKey: " + keyOf(f) + ")" : "try " + tn() + ".required(m, " + keyOf(f) + ", path)";
                    out += std::string(first ? "\n" : ",\n") + I3 + bare(field(f.name)) + ": " + decode(f.type, value, PathExpr("path", key));
                    first = false;
                }
                out += (first ? "" : "\n" + I2) + ")\n" + I1 + "}\n\n";

                // toJs
                if (s.fields.empty())
                {
                    out += I1 + "public func toJs(" + encoders + ") -> NSDictionary { NSDictionary() }\n}\n";
                    return out;
                }
                // built as Foundation objects: React Native reads them without converting
                out += I1 + "public func toJs(" + encoders + ") -> NSDictionary {\n" + I2 + "let out = NSMutableDictionary(capacity: " +
                       std::to_string(s.fields.size()) + ")\n";
                for (const FieldSchema &f : s.fields)
                {
                    const std::string key = keyOf(f);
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
                        add("value is NSArray");
                    if (!test.empty())
                        out += I2 + "if " + test + " { return ." + caseName(c) + "(" + decode(*c.type, "value", PathExpr("path")) + ") }\n";
                }
                if (objects.size() == 1)
                    out += I2 + "if value is NSDictionary { return ." + caseName(*objects[0]) + "(" +
                           decode(*objects[0]->type, "value", PathExpr("path")) + ") }\n";
                else if (objects.size() > 1)
                {
                    const std::string key = str(v.name);
                    out += I2 + "if let m = value as? NSDictionary {\n";
                    for (const VariantCase *c : objects)
                        if (c->tag)
                            out += I3 + "if " + tn() + ".sameValue(m[" + key + "], " + literal(*c->tag) + ") { return ." + caseName(*c) +
                                   "(" + decode(*c->type, "value", PathExpr("path")) + ") }\n";
                    out += I3 + "throw " + name("TsCodegenError") + "(path: " + tn() + ".at(path, " + key + "), reason: \"unknown " +
                           v.name + " \\(" + tn() + ".describe(m[" + key + "]))\")\n" + I2 + "}\n";
                }
                out += I2 + "throw " + name("TsCodegenError") + "(path: path, reason: \"unexpected \\(" + tn() +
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
        std::string out = swiftFileHeader(source);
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
        std::string defaults; // protocol extension: optional methods' default bodies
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
            const std::string resolved = m.returns ? s.type(*m.returns) : "Void"; // Promise<void>: TypedPromise<Void>
            if (m.promise)
                params += (params.empty() ? "" : ", ") + std::string("promise: ") + P + "TypedPromise<" + resolved + ">";
            else if (m.returns)
                ret = " -> " + s.type(*m.returns);
            proto += I1 + "func " + m.name + "(" + params + ")" + ret + "\n";
            if (m.optional)
            {
                // a default the module may keep; a value can't be made up, so JS gets an error
                const std::string missing = module.name + "." + m.name + " is not implemented";
                defaults += I1 + "func " + m.name + "(" + params + ")" + ret + " {\n" +
                            (m.promise ? I2 + "promise.reject(\"E_NOT_IMPLEMENTED\", \"" + missing + "\")\n"
                             : m.returns ? I2 + "NSException(name: .internalInconsistencyException, reason: \"" + missing + "\").raise()\n" + I2 +
                                               "fatalError(\"" + missing + "\")\n"
                                         : std::string()) +
                            I1 + "}\n\n";
            }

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
                args += (args.empty() ? "" : ", ") + label + s.decode(valueType, n, PathExpr(str(p.name)));
            }
            if (m.promise)
            {
                objcParams += (objcParams.empty() ? "" : ", ") +
                              std::string("resolve: @escaping (Any?) -> Void, reject: @escaping (String?, String?, Error?) -> Void");
                args += (args.empty() ? "" : ", ") + std::string("promise: ") + P + "TypedPromise(resolve: resolve, reject: reject) { (v: " +
                        resolved + ") -> Any in " + (m.returns ? s.encode(*m.returns, "v", 1) : std::string("NSNull()")) + " }";
            }
            const bool throws = args.find("try ") != std::string::npos;
            // The protocol's methods don't throw; only the argument decoders do, and each
            // carries its own `try` (an outer one is a compiler warning).
            const std::string call = "impl." + m.name + "(" + args + ")";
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
                methods += head + " {\n" + body(I2 + call + "\n", I3 + "reject(\"E_TS_CODEGEN\", \"\\(error)\", error)\n") + I1 + "}\n\n";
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
                    convert = "(" + s.encode(*m.returns, "result") + " as Any) as? " + rt.substr(0, rt.size() - 1);
                methods += I1 + "/// Synchronous: a payload that doesn't match the TS type raises, so JS gets the error.\n" + head +
                           " -> " + rt + " {\n" +
                           body(I2 + "let result = " + call + "\n" + I2 + "return " + convert + "\n",
                                I3 + "NSException(name: .invalidArgumentException, reason: \"" + module.name + "." + m.name +
                                    ": \\(error)\").raise()\n" + I3 + "return nil\n") +
                           I1 + "}\n\n";
            }
            else
                methods += head + " {\n" +
                           body(I2 + call + "\n", I3 + "impl.onTsCodegenError(" + str(m.name) + ", error as? " + P +
                                                      "TsCodegenError ?? " + P + "TsCodegenError(path: \"" + m.name +
                                                      "\", reason: \"\\(error)\"))\n") +
                           I1 + "}\n\n";
        }
        proto += I1 + "/// Called when JS sent a value that doesn't match the TS type, for methods\n" + I1 +
                 "/// returning void (nothing to reject or throw to). Logs by default.\n" + I1 + "func onTsCodegenError(_ method: String, _ error: " +
                 P + "TsCodegenError)\n}\n\n";
        // --- events: the Objective-C++ module (a <Module>SpecBase subclass) declares it
        // conforms to <Module>EventEmitting, which React Native's base class already implements
        const std::string emitting = P + module.name + "EventEmitting";
        const std::string eventsClass = P + module.name + "Events";
        std::string events;
        if (!module.events.empty())
        {
            proto.insert(proto.rfind("    /// Called when JS sent"), I1 + "/// Sends this module's events; set by " + bridge + "(impl:events:).\n" + I1 + "var events: " +
                                                                       eventsClass + "! { get set }\n\n");
            std::string sinkMethods, sendMethods;
            for (const EventSchema &e : module.events)
            {
                const std::string emit = "emit" + std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(e.name[0])))) + e.name.substr(1);
                if (!e.payload)
                {
                    sinkMethods += I1 + "@objc func " + emit + "()\n";
                    sendMethods += I1 + "public func " + e.name + "() { emitter?." + emit + "() }\n";
                    continue;
                }
                const std::string loose = looseSpecType(*e.payload, lookup);
                const std::string objcType = loose == "string" ? "String" : loose == "number" ? "NSNumber" : loose == "boolean" ? "Bool"
                                             : loose == "Object[]"                                      ? "NSArray"
                                                                                                        : "NSDictionary";
                const std::string value = "(" + s.encode(*e.payload, "value", 1) + " as Any)";
                const std::string convert = loose == "string" ? value + " as? String ?? \"\""
                                            : loose == "number" ? value + " as? NSNumber ?? 0"
                                            : loose == "boolean" ? value + " as? Bool ?? false"
                                            : loose == "Object[]" ? value + " as? NSArray ?? []"
                                                                  : value + " as? NSDictionary ?? [:]";
                sinkMethods += I1 + "@objc(" + emit + ":) func " + emit + "(_ value: " + objcType + ")\n";
                sendMethods += I1 + "public func " + e.name + "(_ value: " + s.type(*e.payload) + ") { emitter?." + emit + "(" + convert + ") }\n";
            }
            events = "/// " + module.name + "'s events as React Native's Objective-C base class (" + module.name +
                     "SpecBase) sends them.\n/// The Objective-C++ module declares it conforms; the base class already implements it.\n@objc public protocol " +
                     emitting + ": AnyObject {\n" + sinkMethods + "}\n\n/// Sends " + module.name +
                     "'s events with their TypeScript types (to every JS listener).\npublic final class " + eventsClass + " {\n" + I1 +
                     "private weak var emitter: " + emitting + "?\n\n" + I1 + "init(_ emitter: " + emitting + ") { self.emitter = emitter }\n\n" +
                     sendMethods + "}\n\n";
        }
        proto += "public extension " + typed + " {\n" + I1 + "func onTsCodegenError(_ method: String, _ error: " + P +
                 "TsCodegenError) {\n" + I2 + "NSLog(\"TsCodegen " + module.name + ".%@: %@\", method, error.description)\n" + I1 +
                 "}\n" + (defaults.empty() ? "" : "\n" + defaults.substr(0, defaults.size() - 1)) + "}\n\n";
        const std::string init = module.events.empty()
                                     ? I1 + "@objc public init(impl: AnyObject) {\n"
                                     : I1 + "@objc public init(impl: AnyObject, events emitter: " + emitting + ") {\n";
        std::string bridgeClass = "/// What the Objective-C++ module calls: React Native's values in, typed values out.\n@objc(" + bridge +
                                  ")\npublic final class " + bridge + ": NSObject {\n" + I1 + "private let impl: " + typed + "\n\n" + init +
                                  I2 + "guard let typed = impl as? " + typed + " else {\n" + I3 +
                                  "fatalError(\"\\(type(of: impl)) must conform to " + typed + "\")\n" + I2 + "}\n" + I2 +
                                  "self.impl = typed\n" + (module.events.empty() ? "" : I2 + "typed.events = " + eventsClass + "(emitter)\n") +
                                  I1 + "}\n\n" + methods;
        while (bridgeClass.size() > 1 && bridgeClass.compare(bridgeClass.size() - 2, 2, "\n\n") == 0)
            bridgeClass.pop_back();
        return swiftFileHeader(source) + events + proto + bridgeClass + "}\n";
    }

} // namespace ts_codegen
