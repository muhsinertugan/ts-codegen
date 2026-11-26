// ===========================================================================
// Generator tests: the model-header and bridging emitters, source checksums, helpers.
// What every generated header must carry.
// The generated code is compiled and exercised for real by test_models.cpp,
// test_json.cpp, test_features.cpp and the RN bridging check.
// ===========================================================================
#include <gtest/gtest.h>

#include "test_support.hpp"

using namespace ts_codegen;
using namespace test_support;

// --- Model-header emitter --------------------------------------------------------

TEST(Generator, EmitsHelpersForEveryStructAndEnum)
{
    for (const char *ts : {"user-profile.ts", "api-response.ts", "app-config.ts", "catalog.ts"})
    {
        SCOPED_TRACE(ts);
        const std::vector<ModelSchema> schemas = parseModels(readModel(ts));
        const std::string out = generateHeader(schemas);
        for (const ModelSchema &s : schemas)
        {
            SCOPED_TRACE(s.name);
            if (s.cppKind == CppKind::EnumClass)
            {
                EXPECT_TRUE(has(out, "inline void from_json(const nlohmann::json &j, " + s.name + " &v)"));
                continue;
            }
            EXPECT_TRUE(has(out, "inline void to_json(nlohmann::json &j, const " + s.name + " &v)"));
            EXPECT_TRUE(has(out, "inline void from_json(const nlohmann::json &j, " + s.name + " &v)"));
            EXPECT_TRUE(has(out, "inline bool operator==(const " + s.name + " &a, const " + s.name + " &b)"));
        }
    }
}

TEST(Generator, EnumsSerializeToTsWireValues)
{
    const std::string out = generateHeader(parseModels(readModel("user-profile.ts")));
    EXPECT_TRUE(has(out, "j = \"pro\";"));
    EXPECT_TRUE(has(out, "if (j == \"billing\")"));
}

TEST(Generator, NumericEnumsSerializeAsNumbers)
{
    const std::string out = generateHeader(parseModels("enum P { Low, High = 10, Huge = 3000000000, Half = 0.5 }"));
    EXPECT_TRUE(has(out, "j = 0;"));
    EXPECT_TRUE(has(out, "if (j == 10)"));
    EXPECT_TRUE(has(out, "j = 3000000000.0;")); // beyond int: a double literal
    EXPECT_TRUE(has(out, "j = 0.5;"));
}

TEST(Generator, EmptyStructHelpersLeaveNoUnusedParameters)
{
    const std::string out = generateHeader(parseModels("interface Empty { }"));
    EXPECT_TRUE(has(out, "inline void to_json(nlohmann::json &j, const Empty &)"));
    EXPECT_TRUE(has(out, "inline void from_json(const nlohmann::json &, Empty &)"));
    EXPECT_TRUE(has(out, "inline bool operator==(const Empty &, const Empty &)"));
}

TEST(Generator, DefaultInitialisesValues)
{
    const std::string out = generateHeader(parseModels(readModel("user-profile.ts")));
    EXPECT_TRUE(has(out, "double age{0};"));
    EXPECT_TRUE(has(out, "bool verified{false};"));
    EXPECT_TRUE(has(out, "AccountTier tier{AccountTier::Free};"));
    EXPECT_TRUE(has(out, "std::string id;"));
    EXPECT_TRUE(has(out, "std::vector<Address> addresses;"));
    EXPECT_TRUE(has(out, "std::optional<std::string> email;"));
}

TEST(Generator, ConstantsAreStaticAndCheckedOnRead)
{
    const std::string out = generateHeader(parseModels("interface C { kind: \"circle\"; r: number }"));
    EXPECT_TRUE(has(out, "static constexpr const char *kind = \"circle\";"));
    EXPECT_TRUE(has(out, "j[\"kind\"] = \"circle\";"));
    EXPECT_TRUE(has(out, "if (j.at(\"kind\") != \"circle\")"));
    EXPECT_TRUE(has(out, "return a.r == b.r;")); // constants aren't compared
}

TEST(Generator, VariantsGetGuardedSerializers)
{
    const std::string out = generateHeader(parseModels(R"(
        export type Shape = { kind: "circle"; r: number } | { kind: "square"; side: number };
        interface U { id: string | number; }
    )"));
    EXPECT_TRUE(has(out, "struct adl_serializer<std::variant<std::string, double>>"));
    EXPECT_TRUE(has(out, "struct adl_serializer<std::variant<models::ShapeCircle, models::ShapeSquare>>"));
    EXPECT_TRUE(has(out, "#ifndef MODELS_JSON_VARIANT_"));
    EXPECT_TRUE(has(out, "const json &tag = j.at(\"kind\");"));
    EXPECT_TRUE(has(out, "if (tag == \"circle\")"));
    EXPECT_TRUE(has(out, "using Shape = std::variant<ShapeCircle, ShapeSquare>;"));
}

TEST(Generator, TemplatesAndRecursionCompileOrderly)
{
    const std::string out = generateHeader(parseModels(R"(
        interface Page<T = string> { items: T[] }
        interface Tree { parent?: Tree }
    )"));
    EXPECT_TRUE(has(out, "template <typename T = std::string> struct Page;"));
    EXPECT_TRUE(has(out, "template <typename T>\n    struct Page"));
    EXPECT_TRUE(has(out, "std::optional<support::Box<Tree>> parent;"));
}

// --- Bridging emitter -------------------------------------------------------
// Compiled for real against React Native's headers by the bridging_check_rn_*
// targets (cpp/tests/CMakeLists.txt); these pin down the wire rules.

TEST(Bridging, SpecializesEveryStructAndEnum)
{
    for (const char *ts : {"user-profile.ts", "api-response.ts", "app-config.ts", "catalog.ts"})
    {
        SCOPED_TRACE(ts);
        const std::vector<ModelSchema> schemas = parseModels(readModel(ts));
        const std::string out = generateBridgingHeader(schemas, "model.hpp");
        EXPECT_TRUE(has(out, "#include \"model.hpp\""));
        EXPECT_TRUE(has(out, "#include \"bridging/bridging_support.hpp\""));
        EXPECT_FALSE(has(out, "Bridging.h")); // the umbrella pulls in folly
        for (const ModelSchema &s : schemas)
        {
            SCOPED_TRACE(s.name);
            EXPECT_TRUE(has(out, "struct Bridging<models::" + s.name + ">"));
        }
    }
}

TEST(Bridging, EnumsUseWireValuesAndRejectUnknownOnes)
{
    const std::string out = generateBridgingHeader(parseModels(readModel("user-profile.ts")), "m.hpp");
    EXPECT_TRUE(has(out, "if (s == \"pro\")\n                    return models::AccountTier::Pro;"));
    EXPECT_TRUE(has(out, "return jsi::String::createFromUtf8(rt, \"pro\");"));
    EXPECT_TRUE(has(out, "AccountTier: unknown wire value"));
    EXPECT_TRUE(has(out, "AccountTier: expected a string, got "));
}

TEST(Bridging, MixedEnumsAcceptBothKindsAsValuesAndKeys)
{
    const std::string out = generateBridgingHeader(parseModels("enum M { A, B = \"b\" }"), "m.hpp");
    EXPECT_TRUE(has(out, "if (value.isString())"));
    EXPECT_TRUE(has(out, "if (value.isNumber())"));
    EXPECT_TRUE(has(out, "return jsi::Value(0);"));
    EXPECT_TRUE(has(out, "M: expected a string or number"));
    EXPECT_TRUE(has(out, "if (key == \"b\")"));
    EXPECT_TRUE(has(out, "keyAsNumber(key)"));
}

TEST(Bridging, RequiredFieldsMustBePresentOptionalOnesMayBeOmitted)
{
    const std::string out = generateBridgingHeader(parseModels("interface S { a: string; b?: number }"), "m.hpp");
    EXPECT_TRUE(has(out, "result.a = field(rt, \"S\", \"a\""));
    EXPECT_TRUE(has(out, "required(rt, value, \"a\")"));
    EXPECT_TRUE(has(out, "auto v = present(rt, value, \"b\");"));
    EXPECT_TRUE(has(out, "if (value.b)\n            result.setProperty(rt, \"b\""));
    EXPECT_FALSE(has(out, "required(rt, value, \"b\")"));
}

TEST(Bridging, ContainersConvertThroughGenericSpecializations)
{
    const std::string out = generateBridgingHeader(
        parseModels("enum K { X = \"x\" }\ninterface S { byEnum: Record<K, number>; byNum?: Record<number, string>; pairs: [string, K][] }"),
        "m.hpp");
    // std::map<Enum, V>, unordered_map<double, V> and Tuple are bridged by bridging_support.hpp
    EXPECT_TRUE(has(out, "bridging::fromJs<std::map<models::K, double>>"));
    EXPECT_TRUE(has(out, "bridging::fromJs<std::unordered_map<double, std::string>>"));
    EXPECT_TRUE(has(out, "bridging::fromJs<std::vector<models::support::Tuple<std::string, models::K>>>"));
}

TEST(Bridging, ConstantsAreWrittenAndChecked)
{
    const std::string out = generateBridgingHeader(parseModels("interface C { kind: \"c\"; n: 2; r: number }"), "m.hpp");
    EXPECT_TRUE(has(out, "expectString(rt, required(rt, value, \"kind\"), \"c\")"));
    EXPECT_TRUE(has(out, "expectNumber(rt, required(rt, value, \"n\"), 2)"));
    EXPECT_TRUE(has(out, "result.setProperty(rt, \"kind\", jsi::String::createFromUtf8(rt, \"c\"));"));
}

TEST(Bridging, VariantsDispatchOnKindThenDiscriminant)
{
    const std::string out = generateBridgingHeader(parseModels(R"(
        type Shape = { kind: "circle"; r: number } | { kind: "square"; side: number };
        interface U { v: string | number[] | Shape; }
    )"),
                                                   "m.hpp");
    EXPECT_TRUE(has(out, "#ifndef MODELS_BRIDGING_VARIANT_"));
    EXPECT_TRUE(has(out, "if (object.isArray(rt))"));
    EXPECT_TRUE(has(out, "const jsi::Value tag = object.getProperty(rt, \"kind\");"));
    EXPECT_TRUE(has(out, "if (name == \"circle\")"));
    EXPECT_TRUE(has(out, "std::visit("));
}

TEST(Bridging, GenericStructsGetPartialSpecializations)
{
    const std::string out = generateBridgingHeader(parseModels("interface Page<T> { items: T[] }"), "m.hpp");
    EXPECT_TRUE(has(out, "template <typename T>\n    struct Bridging<models::Page<T>>"));
}

TEST(Bridging, EmptyStructLeavesNoUnusedParameters)
{
    const std::string out = generateBridgingHeader(parseModels("interface Empty { }"), "m.hpp");
    EXPECT_TRUE(has(out, "fromJs(jsi::Runtime &, const jsi::Object &, const std::shared_ptr<CallInvoker> &)"));
    EXPECT_TRUE(has(out, "toJs(jsi::Runtime &rt, const models::Empty &, const std::shared_ptr<CallInvoker> &)"));
}

// --- Source checksums and shared helpers ------------------------------------

TEST(SourceStamp, HashesMatchTheFnv1a64Reference)
{
    // reference vectors for FNV-1a 64 (tools/rn/generate.js must agree)
    EXPECT_EQ(fnv1a64(""), 0xcbf29ce484222325ULL);
    EXPECT_EQ(fnv1a64("a"), 0xaf63dc4c8601ec8cULL);
    EXPECT_EQ(fnv1a64("foobar"), 0x85944171f73967e8ULL);
    // contents, not paths, are hashed; every source is followed by a 0 byte
    EXPECT_EQ(sourcesHash({{"x.ts", "a"}}), sourcesHash({{"elsewhere/y.ts", "a"}}));
    EXPECT_NE(sourcesHash({{"x.ts", "ab"}}), sourcesHash({{"x.ts", "a"}, {"y.ts", "b"}}));
    // the same two values are asserted in tools/rn/test/generate.test.js
    EXPECT_EQ(sourcesHash({{"a.ts", "a"}}), "089be207b544f1e4");
    EXPECT_EQ(sourcesHash({{"a.ts", "export type A = string;\n"}, {"b.ts", "export type B = number;\n"}}), "08b3ef8e8214054c");
    EXPECT_EQ(stampLine({{"a.ts", "1"}, {"b.ts", "2"}}),
              "ts-codegen-sources: fnv1a64=" + sourcesHash({{"", "1"}, {"", "2"}}) + " a.ts|b.ts");
}

TEST(SourceStamp, GoesRightAfterTheBannerWithItsCommentMarker)
{
    EXPECT_EQ(insertStamp("#pragma once\n// ===\n// AUTO-GENERATED from a.ts - do not edit\n#include <x>\n", "S"),
              "#pragma once\n// ===\n// AUTO-GENERATED from a.ts - do not edit\n// S\n#include <x>\n");
    EXPECT_EQ(insertStamp("# AUTO-GENERATED from a.ts\nrest", "S"), "# AUTO-GENERATED from a.ts\n# S\nrest");
    EXPECT_EQ(insertStamp("no banner here\n", "S"), "no banner here\n");
}

TEST(TypeUtils, StripTsExtensionAndHasData)
{
    EXPECT_EQ(stripTsExtension("dir/user-profile.ts"), "dir/user-profile");
    EXPECT_EQ(stripTsExtension("Native.tsx"), "Native");
    EXPECT_EQ(stripTsExtension("globals.d.ts"), "globals");
    EXPECT_EQ(stripTsExtension("readme.md"), "readme.md");
    EXPECT_EQ(stripTsExtension(".ts"), ".ts"); // nothing would be left

    const std::vector<ModelSchema> s = parseModels(R"(
        export interface Circle { kind: "circle"; r: number; }
        export interface Marker { kind: "marker"; }
    )");
    ASSERT_EQ(s.size(), 2u);
    EXPECT_TRUE(hasData(s[0]));
    EXPECT_FALSE(hasData(s[1])); // only a fixed literal
}
