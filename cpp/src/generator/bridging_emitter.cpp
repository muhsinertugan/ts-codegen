// ===========================================================================
// Phase D/E — JSI bridging emitter implementation.
// Mirrors emitter.cpp's to_json/from_json, retargeted from nlohmann::json to
// jsi::Value, with the same wire rules:
//   - enums send their TS wire value; an unknown one is a JS error
//   - a required field must be present; an optional one (x?: T) is omitted
//     when empty and accepts absent/undefined/null on the way in
//   - a literal-typed field (kind: "circle") is written and checked
//   - unions dispatch on the JS kind of the value, then a discriminant
// Every struct field conversion is wrapped in bridging_support::field, so an
// error names its path ("Catalog.products: Product.sku: ...").
//
// Layout: enum specializations; struct specializations (declared only);
// generic-struct partial specializations; std::variant specializations;
// then the struct members' definitions — so structs may use each other in
// any order, recursion included.
// ===========================================================================
#include "generator/bridging_emitter.hpp"

#include "generator/emitter.hpp"
#include "generator/type_utils.hpp"

namespace codegen_cli
{
    namespace
    {

        const std::string IND1 = "    ";
        const std::string IND2 = "        ";
        const std::string IND3 = "            ";
        const std::string IND4 = "                ";

        const std::string NS = "models::";

        std::string literalJs(const Literal &l)
        {
            if (l.kind == Literal::Kind::String)
                return "jsi::String::createFromUtf8(rt, " + cppStringLiteral(l.text) + ")";
            if (l.kind == Literal::Kind::Number)
                return "jsi::Value(" + cppNumberLiteral(l.text) + ")";
            return "jsi::Value(" + l.text + ")";
        }

        // --- enums ---------------------------------------------------------

        std::string emitEnumBridging(const ModelSchema &e)
        {
            const std::string type = NS + e.name;
            std::vector<const FieldSchema *> strings;
            std::vector<const FieldSchema *> numbers;
            for (const FieldSchema &m : e.fields)
                (m.wireIsNumber ? numbers : strings).push_back(&m);
            const std::string expected = strings.empty()   ? "a number"
                                         : numbers.empty() ? "a string"
                                                           : "a string or number";

            std::string out = IND1 + "template <>\n" + IND1 + "struct Bridging<" + type + ">\n" + IND1 + "{\n";

            // fromJs: wire value -> member
            out += IND2 + "static " + type + " fromJs(jsi::Runtime &rt, const jsi::Value &value)\n" + IND2 + "{\n";
            if (!strings.empty())
            {
                out += IND3 + "if (value.isString())\n" + IND3 + "{\n" +
                       IND4 + "const std::string s = value.getString(rt).utf8(rt);\n";
                for (const FieldSchema *m : strings)
                    out += IND4 + "if (s == " + cppStringLiteral(m->wireValue) + ")\n" +
                           IND4 + IND1 + "return " + type + "::" + m->cppName + ";\n";
                out += IND4 + "throw jsi::JSError(rt, \"" + e.name + ": unknown wire value \\\"\" + s + \"\\\"\");\n" +
                       IND3 + "}\n";
            }
            if (!numbers.empty())
            {
                out += IND3 + "if (value.isNumber())\n" + IND3 + "{\n" +
                       IND4 + "const double n = value.getNumber();\n";
                for (const FieldSchema *m : numbers)
                    out += IND4 + "if (n == " + cppNumberLiteral(m->wireValue) + ")\n" +
                           IND4 + IND1 + "return " + type + "::" + m->cppName + ";\n";
                out += IND4 + "throw jsi::JSError(rt, \"" + e.name +
                       ": unknown wire value \" + value.toString(rt).utf8(rt));\n" + IND3 + "}\n";
            }
            out += IND3 + "throw jsi::JSError(rt, \"" + e.name + ": expected " + expected +
                   ", got \" + value.toString(rt).utf8(rt));\n" + IND2 + "}\n\n";

            // toJs: member -> wire value
            out += IND2 + "static jsi::Value toJs(jsi::Runtime &rt, " + type + " value)\n" + IND2 + "{\n" +
                   IND3 + "switch (value)\n" + IND3 + "{\n";
            for (const FieldSchema &m : e.fields)
                out += IND3 + "case " + type + "::" + m.cppName + ":\n" + IND4 + "return " +
                       literalJs({m.wireIsNumber ? Literal::Kind::Number : Literal::Kind::String, m.wireValue}) + ";\n";
            out += IND3 + "}\n" + IND3 + "throw jsi::JSError(rt, \"" + e.name + ": value has no wire mapping\");\n" +
                   IND2 + "}\n\n";

            // fromKey: a Record<E, V> property name (always a string in JS) -> member
            out += IND2 + "// A Record<" + e.name + ", V> property name -> member (JS keys are always strings).\n" +
                   IND2 + "static " + type + " fromKey(jsi::Runtime &rt, const std::string &key)\n" + IND2 + "{\n";
            for (const FieldSchema *m : strings)
                out += IND3 + "if (key == " + cppStringLiteral(m->wireValue) + ")\n" +
                       IND4 + "return " + type + "::" + m->cppName + ";\n";
            if (!numbers.empty())
            {
                out += IND3 + "if (const auto n = models::bridging_support::keyAsNumber(key))\n" + IND3 + "{\n";
                for (const FieldSchema *m : numbers)
                    out += IND4 + "if (*n == " + cppNumberLiteral(m->wireValue) + ")\n" +
                           IND4 + IND1 + "return " + type + "::" + m->cppName + ";\n";
                out += IND3 + "}\n";
            }
            out += IND3 + "throw jsi::JSError(rt, \"" + e.name + ": unknown wire value " +
                   (strings.empty() ? "\" + key" : "\\\"\" + key + \"\\\"\"") + ");\n" + IND2 + "}\n";

            return out + IND1 + "};";
        }

        // --- structs -------------------------------------------------------

        bool hasData(const ModelSchema &s)
        {
            for (const FieldSchema &f : s.fields)
                if (!f.constant)
                    return true;
            return false;
        }

        std::string fromJsSignature(const ModelSchema &s, const std::string &type, const std::string &owner)
        {
            const bool any = !s.fields.empty();
            const bool data = hasData(s);
            return type + " " + owner + "fromJs(jsi::Runtime &" + (any ? "rt" : "") + ", const jsi::Object &" +
                   (any ? "value" : "") + ", const std::shared_ptr<CallInvoker> &" + (data ? "jsInvoker" : "") + ")";
        }

        std::string toJsSignature(const ModelSchema &s, const std::string &type, const std::string &owner)
        {
            const bool data = hasData(s);
            return "jsi::Object " + owner + "toJs(jsi::Runtime &rt, const " + type + " &" + (data ? "value" : "") +
                   ", const std::shared_ptr<CallInvoker> &" + (data ? "jsInvoker" : "") + ")";
        }

        std::string fromJsBody(const ModelSchema &s, const std::string &type, const std::string &indent)
        {
            const std::string i1 = indent + IND1;
            const std::string i2 = indent + IND2;
            if (s.fields.empty())
                return indent + "{\n" + i1 + "return " + type + "{};\n" + indent + "}\n";
            std::string out = indent + "{\n" + i1 + "using namespace models::bridging_support;\n" + i1 + type + " result{};\n";
            const std::string model = cppStringLiteral(s.name);
            for (const FieldSchema &f : s.fields)
            {
                const std::string key = cppStringLiteral(f.name);
                if (f.constant)
                {
                    const char *check = f.constant->kind == Literal::Kind::String   ? "expectString"
                                        : f.constant->kind == Literal::Kind::Number ? "expectNumber"
                                                                                    : "expectBool";
                    const std::string expected = f.constant->kind == Literal::Kind::String ? cppStringLiteral(f.constant->text)
                                                 : f.constant->kind == Literal::Kind::Number
                                                     ? cppNumberLiteral(f.constant->text)
                                                     : f.constant->text;
                    out += i1 + "field(rt, " + model + ", " + key + ", [&]\n" + i1 + "{ " + check + "(rt, required(rt, value, " +
                           key + "), " + expected + "); });\n";
                    continue;
                }
                if (f.optional)
                {
                    const std::string inner = typeToCpp(f.type.args[0], NS);
                    out += i1 + "result." + f.cppName + " = field(rt, " + model + ", " + key + ", [&]() -> " +
                           typeToCpp(f.type, NS) + "\n" + i1 + "{\n" + i2 + "auto v = present(rt, value, " + key + ");\n" +
                           i2 + "if (!v)\n" + i2 + IND1 + "return std::nullopt;\n" + i2 + "return bridging::fromJs<" + inner +
                           ">(rt, std::move(*v), jsInvoker);\n" + i1 + "});\n";
                }
                else
                    out += i1 + "result." + f.cppName + " = field(rt, " + model + ", " + key + ", [&]\n" + i1 +
                           "{ return bridging::fromJs<" + typeToCpp(f.type, NS) + ">(rt, required(rt, value, " + key +
                           "), jsInvoker); });\n";
            }
            return out + i1 + "return result;\n" + indent + "}\n";
        }

        std::string toJsBody(const ModelSchema &s, const std::string &indent)
        {
            const std::string i1 = indent + IND1;
            std::string out = indent + "{\n" + i1 + "jsi::Object result(rt);\n";
            for (const FieldSchema &f : s.fields)
            {
                const std::string key = cppStringLiteral(f.name);
                if (f.constant)
                    out += i1 + "result.setProperty(rt, " + key + ", " + literalJs(*f.constant) + ");\n";
                else if (f.optional)
                    out += i1 + "if (value." + f.cppName + ")\n" + i1 + IND1 + "result.setProperty(rt, " + key +
                           ", bridging::toJs(rt, *value." + f.cppName + ", jsInvoker));\n";
                else
                    out += i1 + "result.setProperty(rt, " + key + ", bridging::toJs(rt, value." + f.cppName + ", jsInvoker));\n";
            }
            return out + i1 + "return result;\n" + indent + "}\n";
        }

        std::string emitStructDeclaration(const ModelSchema &s)
        {
            const std::string type = NS + s.name;
            return IND1 + "template <>\n" + IND1 + "struct Bridging<" + type + ">\n" + IND1 + "{\n" +
                   IND2 + "static " + fromJsSignature(s, type, "") + ";\n" +
                   IND2 + "static " + toJsSignature(s, type, "") + ";\n" + IND1 + "};";
        }

        std::string emitStructDefinitions(const ModelSchema &s)
        {
            const std::string type = NS + s.name;
            const std::string owner = "Bridging<" + type + ">::";
            return IND1 + "inline " + fromJsSignature(s, type, owner) + "\n" + fromJsBody(s, type, IND1) + "\n" +
                   IND1 + "inline " + toJsSignature(s, type, owner) + "\n" + toJsBody(s, IND1);
        }

        std::string emitTemplateStruct(const ModelSchema &s)
        {
            const std::string type = NS + s.name + templateArgs(s);
            return IND1 + templateHead(s, false) + "\n" + IND1 + "struct Bridging<" + type + ">\n" + IND1 + "{\n" +
                   IND2 + "static " + fromJsSignature(s, type, "") + "\n" + fromJsBody(s, type, IND2) + "\n" +
                   IND2 + "static " + toJsSignature(s, type, "") + "\n" + toJsBody(s, IND2) + IND1 + "};";
        }

        // --- unions --------------------------------------------------------

        std::string emitVariantBridging(const TypeRef &v, const SchemaLookup &lookup)
        {
            const std::string type = typeToCpp(v, NS);
            const std::string guard = "MODELS_BRIDGING_VARIANT_" + stableHash(type);
            const std::string label = v.label.empty() ? "union" : v.label;
            std::string out = "#ifndef " + guard + "\n#define " + guard + "\n" + IND1 + "template <>\n" + IND1 +
                              "struct Bridging<" + type + ">\n" + IND1 + "{\n";
            out += IND2 + "static " + type +
                   " fromJs(jsi::Runtime &rt, const jsi::Value &value, const std::shared_ptr<CallInvoker> &jsInvoker)\n" +
                   IND2 + "{\n";

            const TypeRef *array = nullptr;
            std::vector<const TypeRef *> objects;
            for (const TypeRef &alt : v.args)
            {
                const WireKinds k = wireKinds(alt, lookup);
                if (k.object)
                {
                    objects.push_back(&alt);
                    continue;
                }
                if (k.array)
                {
                    array = &alt;
                    continue;
                }
                std::string test;
                auto add = [&](const char *check)
                { test += (test.empty() ? "" : " || ") + std::string(check); };
                if (k.string)
                    add("value.isString()");
                if (k.number)
                    add("value.isNumber()");
                if (k.boolean)
                    add("value.isBool()");
                if (test.empty())
                    continue;
                out += IND3 + "if (" + test + ")\n" + IND4 + "return bridging::fromJs<" + typeToCpp(alt, NS) +
                       ">(rt, value, jsInvoker);\n";
            }
            if (array || !objects.empty())
            {
                out += IND3 + "if (value.isObject())\n" + IND3 + "{\n";
                if (array || objects.size() > 1)
                    out += IND4 + "const jsi::Object object = value.getObject(rt);\n";
                if (array)
                    out += IND4 + "if (object.isArray(rt))\n" + IND4 + IND1 + "return bridging::fromJs<" +
                           typeToCpp(*array, NS) + ">(rt, value, jsInvoker);\n";
                if (objects.size() == 1)
                    out += IND4 + "return bridging::fromJs<" + typeToCpp(*objects[0], NS) + ">(rt, value, jsInvoker);\n";
                else if (objects.size() > 1)
                {
                    out += IND4 + "const jsi::Value tag = object.getProperty(rt, " + cppStringLiteral(v.name) + ");\n";
                    std::string strings, numbers, bools;
                    for (const TypeRef *alt : objects)
                    {
                        const ModelSchema *s = alt->kind == TypeRef::Kind::Named ? lookup(alt->name) : nullptr;
                        const Literal *lit = s ? constantOf(*s, v.name) : nullptr;
                        if (lit == nullptr)
                            continue;
                        const std::string ret = IND4 + IND2 + "return bridging::fromJs<" + typeToCpp(*alt, NS) + ">(rt, value, jsInvoker);\n";
                        if (lit->kind == Literal::Kind::String)
                            strings += IND4 + IND1 + "if (name == " + cppStringLiteral(lit->text) + ")\n" + ret;
                        else if (lit->kind == Literal::Kind::Number)
                            numbers += IND4 + IND1 + "if (tag.getNumber() == " + cppNumberLiteral(lit->text) + ")\n" + ret;
                        else
                            bools += IND4 + IND1 + "if (tag.getBool() == " + lit->text + ")\n" + ret;
                    }
                    if (!strings.empty())
                        out += IND4 + "if (tag.isString())\n" + IND4 + "{\n" + IND4 + IND1 +
                               "const std::string name = tag.getString(rt).utf8(rt);\n" + strings + IND4 + "}\n";
                    if (!numbers.empty())
                        out += IND4 + "if (tag.isNumber())\n" + IND4 + "{\n" + numbers + IND4 + "}\n";
                    if (!bools.empty())
                        out += IND4 + "if (tag.isBool())\n" + IND4 + "{\n" + bools + IND4 + "}\n";
                    // quote a string tag, like the JSON side's dump() does
                    out += IND4 + "throw jsi::JSError(rt, " + cppStringLiteral(label + ": unknown " + v.name + " ") +
                           " + (tag.isString() ? \"\\\"\" + tag.getString(rt).utf8(rt) + \"\\\"\" : tag.toString(rt).utf8(rt)));\n";
                }
                out += IND3 + "}\n";
            }
            out += IND3 + "throw jsi::JSError(rt, " + cppStringLiteral(label + ": unexpected value ") +
                   " + value.toString(rt).utf8(rt));\n" + IND2 + "}\n\n";
            out += IND2 + "static jsi::Value toJs(jsi::Runtime &rt, const " + type +
                   " &value, const std::shared_ptr<CallInvoker> &jsInvoker)\n" + IND2 + "{\n" + IND3 +
                   "return std::visit([&](const auto &alt) -> jsi::Value { return bridging::toJs(rt, alt, jsInvoker); }, value);\n" +
                   IND2 + "}\n" + IND1 + "};\n#endif";
            return out;
        }

        std::string bridgingHeaderName(const std::string &modelHeader)
        {
            const std::string ext = ".hpp";
            if (modelHeader.size() > ext.size() && modelHeader.compare(modelHeader.size() - ext.size(), ext.size(), ext) == 0)
                return modelHeader.substr(0, modelHeader.size() - ext.size()) + ".bridging.hpp";
            return modelHeader + ".bridging.hpp";
        }

    } // namespace

    std::string generateBridgingHeader(const std::vector<ModelSchema> &schemas,
                                       const std::string &modelHeader,
                                       const std::string &source,
                                       const HeaderContext &context)
    {
        const SchemaLookup lookup = combinedLookup(schemas, context.lookup);
        std::string enums, declarations, templates, variants, definitions;
        auto append = [](std::string &to, const std::string &part)
        { to += (to.empty() ? "" : "\n\n") + part; };

        for (const ModelSchema &s : schemas)
        {
            if (s.cppKind == CppKind::EnumClass)
                append(enums, emitEnumBridging(s));
            else if (s.cppKind == CppKind::Struct && !s.typeParams.empty())
                append(templates, emitTemplateStruct(s));
            else if (s.cppKind == CppKind::Struct)
            {
                append(declarations, emitStructDeclaration(s));
                append(definitions, emitStructDefinitions(s));
            }
        }
        for (const TypeRef &v : variantsInOrder(schemas, lookup))
            append(variants, emitVariantBridging(v, lookup));

        std::string body;
        for (const std::string *part : {&enums, &declarations, &templates, &variants, &definitions})
            append(body, *part);

        std::string out = "#pragma once\n"
                          "// ===========================================================================\n"
                          "// AUTO-GENERATED from " +
                          source +
                          " - do not edit by hand; regenerate instead.\n"
                          "// React Native JSI bridging for the models in " +
                          modelHeader +
                          ": with these, a C++ TurboModule\n"
                          "// method can take/return models::X directly. Requires C++20 and RN's\n"
                          "// ReactCommon headers (jsi, react/bridging) on the include path.\n"
                          "// ===========================================================================\n"
                          "#include <react/bridging/AString.h>\n"
                          "#include <react/bridging/Array.h>\n"
                          "#include <react/bridging/Bool.h>\n"
                          "#include <react/bridging/Number.h>\n"
                          "#include <react/bridging/Object.h>\n"
                          "#include <react/bridging/Value.h>\n"
                          "\n"
                          "#include <memory>\n"
                          "#include <string>\n"
                          "#include <variant>\n"
                          "\n"
                          "#include \"bridging/bridging_support.hpp\"\n"
                          "#include \"" +
                          modelHeader + "\"\n";
        for (const std::string &inc : context.includes)
            out += "#include \"" + bridgingHeaderName(inc) + "\"\n";
        out += "\nnamespace facebook::react\n{\n\n" + body + (body.empty() ? "" : "\n\n") + "} // namespace facebook::react\n";
        return out;
    }

} // namespace codegen_cli
