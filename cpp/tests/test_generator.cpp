// ===========================================================================
// Integrated tests for the code generator.
// Verifies (1) the parser maps every supported TypeScript construct to the
// right C++ type, (2) it reports what it can't represent instead of guessing,
// and (3) both emitters produce what every generated header must carry.
// The generated headers are compiled and exercised for real by
// test_models.cpp, test_json.cpp, test_features.cpp and the RN bridging check.
// ===========================================================================
#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "generator/bridging_emitter.hpp"
#include "generator/emitter.hpp"
#include "generator/module_emitter.hpp"
#include "generator/parser.hpp"
#include "generator/platform_emitters.hpp"
#include "generator/source_stamp.hpp"
#include "generator/type_utils.hpp"

namespace fs = std::filesystem;
using namespace ts_codegen;

#ifndef TS_CODEGEN_REPO_ROOT
#define TS_CODEGEN_REPO_ROOT "."
#endif

namespace
{

    const fs::path kRoot = TS_CODEGEN_REPO_ROOT;

    std::string slurp(const fs::path &p)
    {
        std::ifstream in(p, std::ios::binary);
        std::ostringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }

    std::string readModel(const std::string &file)
    {
        return slurp(kRoot / "ts" / "src" / "models" / file);
    }

    const ModelSchema *findModel(const std::vector<ModelSchema> &v, const std::string &name)
    {
        for (const ModelSchema &m : v)
            if (m.name == name)
                return &m;
        return nullptr;
    }

    const FieldSchema *findField(const ModelSchema &m, const std::string &name)
    {
        for (const FieldSchema &f : m.fields)
            if (f.name == name)
                return &f;
        return nullptr;
    }

    // C++ type of `model.field`, or a marker naming what's missing.
    std::string cppOf(const std::vector<ModelSchema> &schemas, const std::string &model, const std::string &field)
    {
        const ModelSchema *m = findModel(schemas, model);
        if (m == nullptr)
            return "<no model " + model + ">";
        const FieldSchema *f = findField(*m, field);
        if (f == nullptr)
            return "<no field " + field + ">";
        return fieldToCpp(*f);
    }

    std::vector<std::string> memberWires(const ModelSchema &e)
    {
        std::vector<std::string> out;
        for (const FieldSchema &m : e.fields)
            out.push_back(m.cppName + "=" + m.wireValue);
        return out;
    }

    bool hasError(const ParseResult &r, const std::string &needle)
    {
        for (const std::string &e : r.errors)
            if (e.find(needle) != std::string::npos)
                return true;
        return false;
    }

    std::string errorsOf(const ParseResult &r)
    {
        std::string out;
        for (const std::string &e : r.errors)
            out += "\n  " + e;
        return out;
    }

    // Parses `source` and fails the test on any diagnostic.
    std::vector<ModelSchema> parseClean(const std::string &source)
    {
        const ParseResult r = parseModelsChecked(source);
        EXPECT_TRUE(r.errors.empty()) << errorsOf(r);
        return r.schemas;
    }

    bool has(const std::string &out, const std::string &needle)
    {
        return out.find(needle) != std::string::npos;
    }

} // namespace

// --- The gold models --------------------------------------------------------

TEST(Parser, ExtractsUserProfileContract)
{
    const std::vector<ModelSchema> schemas = parseModels(readModel("user-profile.ts"));

    const ModelSchema *tier = findModel(schemas, "AccountTier");
    ASSERT_NE(tier, nullptr);
    EXPECT_EQ(tier->cppKind, CppKind::EnumClass);
    ASSERT_EQ(tier->fields.size(), 3u);
    EXPECT_EQ(tier->fields[0].name, "Free");
    EXPECT_EQ(tier->fields[2].name, "Enterprise");

    const ModelSchema *up = findModel(schemas, "UserProfile");
    ASSERT_NE(up, nullptr);
    EXPECT_EQ(up->cppKind, CppKind::Struct);
    EXPECT_EQ(cppOf(schemas, "UserProfile", "age"), "double");
    EXPECT_EQ(cppOf(schemas, "UserProfile", "tier"), "AccountTier");
    EXPECT_EQ(cppOf(schemas, "UserProfile", "roles"), "std::vector<std::string>");
    EXPECT_EQ(cppOf(schemas, "UserProfile", "addresses"), "std::vector<Address>");
    EXPECT_EQ(cppOf(schemas, "UserProfile", "email"), "std::optional<std::string>");
    EXPECT_TRUE(findField(*up, "email")->optional);
}

TEST(Parser, ExtractsApiResponseContract)
{
    const std::vector<ModelSchema> schemas = parseModels(readModel("api-response.ts"));
    EXPECT_EQ(cppOf(schemas, "ApiResponse", "items"), "std::vector<ApiItem>");
    EXPECT_EQ(cppOf(schemas, "ApiResponse", "error"), "std::optional<ApiError>");
}

TEST(Parser, OrdersEnumsFirstThenStructsAfterTheirDependencies)
{
    const std::vector<ModelSchema> schemas = parseModels(R"(
        interface Order { lines: Line[]; total: Money; }
        interface Money { amount: number; }
        interface Line { price: Money; }
        enum Kind { A }
    )");
    std::vector<std::string> names;
    for (const ModelSchema &s : schemas)
        names.push_back(s.name);
    EXPECT_EQ(names, (std::vector<std::string>{"Kind", "Money", "Order", "Line"}));
}

TEST(Parser, RealModelsAndCheckoutFixtureValidateCleanly)
{
    for (const fs::path &file : {kRoot / "ts/src/models/user-profile.ts", kRoot / "ts/src/models/api-response.ts",
                                 kRoot / "ts/src/models/app-config.ts", kRoot / "ts/src/models/catalog.ts",
                                 kRoot / "cpp/tests/fixtures/parser-only/checkout-order.ts"})
    {
        SCOPED_TRACE(file.string());
        const ParseResult r = parseModelsChecked(slurp(file));
        EXPECT_FALSE(r.schemas.empty());
        EXPECT_TRUE(r.errors.empty()) << errorsOf(r);
    }
}

// --- Primitives, containers, optionality -------------------------------------

TEST(TypeMapping, MapsPrimitivesContainersAndOptionals)
{
    const auto s = parseClean(R"(
        interface T {
          s: string; n: number; b: boolean;
          list: string[]; generic: Array<number>; ro: readonly string[]; roGeneric: ReadonlyArray<boolean>;
          grid: number[][]; cube: Array<number[][]>;
          maybe?: string;
          nullable: string | null;
          undef: number | undefined;
          both?: boolean | null;
          tuple: [string, number];
          named: [x: number, y: number];
          pairs: [string, number][];
          dict: Record<string, number[]>;
          byNumber: Record<number, string>;
          index: { [key: string]: boolean };
          nested: Record<string, Record<string, number>>[];
          anything: unknown; loose: any; obj: object;
        }
    )");
    EXPECT_EQ(cppOf(s, "T", "s"), "std::string");
    EXPECT_EQ(cppOf(s, "T", "n"), "double");
    EXPECT_EQ(cppOf(s, "T", "b"), "bool");
    EXPECT_EQ(cppOf(s, "T", "list"), "std::vector<std::string>");
    EXPECT_EQ(cppOf(s, "T", "generic"), "std::vector<double>");
    EXPECT_EQ(cppOf(s, "T", "ro"), "std::vector<std::string>");
    EXPECT_EQ(cppOf(s, "T", "roGeneric"), "std::vector<bool>");
    EXPECT_EQ(cppOf(s, "T", "grid"), "std::vector<std::vector<double>>");
    EXPECT_EQ(cppOf(s, "T", "cube"), "std::vector<std::vector<std::vector<double>>>");
    EXPECT_EQ(cppOf(s, "T", "maybe"), "std::optional<std::string>");
    EXPECT_EQ(cppOf(s, "T", "nullable"), "std::optional<std::string>");
    EXPECT_EQ(cppOf(s, "T", "undef"), "std::optional<double>");
    EXPECT_EQ(cppOf(s, "T", "both"), "std::optional<bool>");
    EXPECT_EQ(cppOf(s, "T", "tuple"), "support::Tuple<std::string, double>");
    EXPECT_EQ(cppOf(s, "T", "named"), "support::Tuple<double, double>");
    EXPECT_EQ(cppOf(s, "T", "pairs"), "std::vector<support::Tuple<std::string, double>>");
    EXPECT_EQ(cppOf(s, "T", "dict"), "std::unordered_map<std::string, std::vector<double>>");
    EXPECT_EQ(cppOf(s, "T", "byNumber"), "std::unordered_map<double, std::string>");
    EXPECT_EQ(cppOf(s, "T", "index"), "std::unordered_map<std::string, bool>");
    EXPECT_EQ(cppOf(s, "T", "nested"),
              "std::vector<std::unordered_map<std::string, std::unordered_map<std::string, double>>>");
    EXPECT_EQ(cppOf(s, "T", "anything"), "nlohmann::json");
    EXPECT_EQ(cppOf(s, "T", "loose"), "nlohmann::json");
    EXPECT_EQ(cppOf(s, "T", "obj"), "nlohmann::json");

    const ModelSchema *t = findModel(s, "T");
    ASSERT_NE(t, nullptr);
    // `x: T | null` must be sent (as null); `x?: T` and `x: T | undefined` may be left out.
    EXPECT_FALSE(findField(*t, "nullable")->optional);
    EXPECT_TRUE(findField(*t, "undef")->optional);
    EXPECT_TRUE(findField(*t, "maybe")->optional);
}

TEST(TypeMapping, SanitizesFieldNamesButKeepsTheWireKey)
{
    const auto s = parseClean(R"(interface H { "content-type": string; class: string; 2fa: boolean; })");
    const ModelSchema *h = findModel(s, "H");
    ASSERT_NE(h, nullptr);
    ASSERT_EQ(h->fields.size(), 3u);
    EXPECT_EQ(h->fields[0].name, "content-type");
    EXPECT_EQ(h->fields[0].cppName, "content_type");
    EXPECT_EQ(h->fields[1].cppName, "class_");
}

// --- Enums and literal types ---------------------------------------------------

TEST(Parser, NumericEnumWireValuesFollowTsAutoIncrement)
{
    const ParseResult r = parseModelsChecked("enum P { A, B = 5, C, D = \"d\" }");
    EXPECT_TRUE(r.errors.empty()) << errorsOf(r);
    ASSERT_EQ(r.schemas.size(), 1u);
    const std::vector<FieldSchema> &m = r.schemas[0].fields;
    ASSERT_EQ(m.size(), 4u);
    EXPECT_EQ(m[0].wireValue, "0");
    EXPECT_TRUE(m[0].wireIsNumber);
    EXPECT_EQ(m[1].wireValue, "5");
    EXPECT_EQ(m[2].wireValue, "6");
    EXPECT_EQ(m[3].wireValue, "d");
    EXPECT_FALSE(m[3].wireIsNumber);
}

TEST(Parser, EvaluatesComputedEnumMembers)
{
    const auto s = parseClean(R"(
        export const enum Flags { None = 0, Read = 1 << 0, Write = 1 << 1, All = Read | Write, Neg = -1, Hex = 0xff, Mask = ~0 & 0xf }
        enum Url { Home = "https://example.com/" + "home", Quoted = 'it\'s' }
        enum Odd { "kebab-case" = 1, default = 2 }
    )");
    EXPECT_EQ(memberWires(*findModel(s, "Flags")),
              (std::vector<std::string>{"None=0", "Read=1", "Write=2", "All=3", "Neg=-1", "Hex=255", "Mask=15"}));
    // `//` inside a string is not a comment
    EXPECT_EQ(memberWires(*findModel(s, "Url")), (std::vector<std::string>{"Home=https://example.com/home", "Quoted=it's"}));
    EXPECT_EQ(memberWires(*findModel(s, "Odd")), (std::vector<std::string>{"kebab_case=1", "default_=2"}));
}

TEST(Parser, BareMemberAfterStringMemberIsAnError)
{
    // TS itself rejects this: there is no number to auto-increment from.
    EXPECT_TRUE(hasError(parseModelsChecked("enum E { A = \"a\", B }"), "has no initializer"));
}

TEST(Parser, LiteralUnionsBecomeEnums)
{
    const auto s = parseClean(R"(
        export type Status = "in-progress" | "DONE" | "";
        export type Level = 1 | 2.5 | -3;
        interface Task { status: Status; mode: "fast" | "slow"; level: Level; }
    )");
    const ModelSchema *status = findModel(s, "Status");
    ASSERT_NE(status, nullptr);
    EXPECT_EQ(status->cppKind, CppKind::EnumClass);
    EXPECT_EQ(memberWires(*status), (std::vector<std::string>{"InProgress=in-progress", "Done=DONE", "Empty="}));
    EXPECT_EQ(memberWires(*findModel(s, "Level")), (std::vector<std::string>{"V1=1", "V2_5=2.5", "VMinus3=-3"}));
    // an inline literal union is named after its field
    EXPECT_EQ(cppOf(s, "Task", "mode"), "TaskMode");
    EXPECT_EQ(memberWires(*findModel(s, "TaskMode")), (std::vector<std::string>{"Fast=fast", "Slow=slow"}));
}

TEST(Parser, ConstObjectsArraysAndTemplateLiteralsBecomeEnums)
{
    const auto s = parseClean(R"(
        export const ROLES = ["admin", "viewer"] as const;
        export type Role = (typeof ROLES)[number];
        export const Colors = { Red: "red", Green: "green" } as const;
        export type Color = (typeof Colors)[keyof typeof Colors];
        export type ColorName = keyof typeof Colors;
        export type Size = `${"s" | "m"}-${"x" | "y"}`;
        export type Px = `${number}px`;
        export type Visible = Exclude<Color, "green">;
        export type Loud = Uppercase<Color>;
        interface Box { size: Size; px: Px; }
    )");
    EXPECT_EQ(memberWires(*findModel(s, "Role")), (std::vector<std::string>{"Admin=admin", "Viewer=viewer"}));
    EXPECT_EQ(memberWires(*findModel(s, "Color")), (std::vector<std::string>{"Red=red", "Green=green"}));
    EXPECT_EQ(memberWires(*findModel(s, "ColorName")), (std::vector<std::string>{"Red=Red", "Green=Green"}));
    EXPECT_EQ(memberWires(*findModel(s, "Size")), (std::vector<std::string>{"SX=s-x", "SY=s-y", "MX=m-x", "MY=m-y"}));
    EXPECT_EQ(memberWires(*findModel(s, "Visible")), (std::vector<std::string>{"Red=red"}));
    EXPECT_EQ(memberWires(*findModel(s, "Loud")), (std::vector<std::string>{"Red=RED", "Green=GREEN"}));
    EXPECT_EQ(cppOf(s, "Box", "px"), "Px");
    EXPECT_EQ(findModel(s, "Px")->cppKind, CppKind::Alias); // open template literal: any string
}

TEST(Parser, SingleLiteralFieldsAreConstants)
{
    const auto s = parseClean(R"(
        enum Kind { Circle = "circle" }
        interface C { kind: Kind.Circle; version: 2; strict: true; r: number; tag?: "x"; }
    )");
    const ModelSchema *c = findModel(s, "C");
    ASSERT_NE(c, nullptr);
    ASSERT_TRUE(findField(*c, "kind")->constant.has_value());
    EXPECT_EQ(findField(*c, "kind")->constant->text, "circle");
    EXPECT_EQ(findField(*c, "version")->constant->kind, Literal::Kind::Number);
    EXPECT_EQ(findField(*c, "strict")->constant->kind, Literal::Kind::Boolean);
    EXPECT_FALSE(findField(*c, "r")->constant.has_value());
    EXPECT_EQ(cppOf(s, "C", "tag"), "std::optional<CTag>"); // optional: may be absent, so not a constant
}

// --- Utility types, extends, intersections -------------------------------------

TEST(Parser, EvaluatesUtilityTypes)
{
    const auto s = parseClean(R"(
        interface User { id: string; name: string; email?: string; age: number; }
        export type Patch = Partial<Omit<User, "id">>;
        export type Card = Pick<User, "id" | "name">;
        export type Full = Required<User>;
        export type Frozen = Readonly<User>;
        export type Counts = Record<"a" | "b", number>;
        export type Flags = { [K in "x" | "y"]?: boolean };
        export type Mirror = { [K in keyof Card]: Card[K] };
        export type NameType = User["name"];
        export type Key = keyof Card;
    )");
    const ModelSchema *patch = findModel(s, "Patch");
    ASSERT_NE(patch, nullptr);
    EXPECT_EQ(patch->cppKind, CppKind::Struct);
    EXPECT_EQ(patch->fields.size(), 3u);
    EXPECT_EQ(cppOf(s, "Patch", "name"), "std::optional<std::string>");
    EXPECT_EQ(findField(*patch, "id"), nullptr);
    EXPECT_EQ(findModel(s, "Card")->fields.size(), 2u);
    EXPECT_EQ(cppOf(s, "Full", "email"), "std::string");
    EXPECT_EQ(findModel(s, "Frozen")->cppKind, CppKind::Alias); // Readonly is TS-only: using Frozen = User
    EXPECT_EQ(typeToCpp(findModel(s, "Counts")->aliasOf), "std::map<CountsKey, double>");
    EXPECT_EQ(cppOf(s, "Flags", "x"), "std::optional<bool>");
    EXPECT_EQ(cppOf(s, "Mirror", "name"), "std::string");
    EXPECT_EQ(typeToCpp(findModel(s, "NameType")->aliasOf), "std::string");
    EXPECT_EQ(memberWires(*findModel(s, "Key")), (std::vector<std::string>{"Id=id", "Name=name"}));
}

TEST(Parser, FlattensExtendsAndIntersections)
{
    const auto s = parseClean(R"(
        interface Base { id: string; }
        interface Timestamps { createdAt: number; }
        interface Post extends Base, Timestamps { title: string; }
        export type Tagged = Post & { tags: string[] };
        type WithAt<T> = T & { at: number };
        export type Note = WithAt<{ text: string }>;
        export type UserId = string & { readonly __brand: "UserId" };
    )");
    std::vector<std::string> postFields;
    for (const FieldSchema &f : findModel(s, "Post")->fields)
        postFields.push_back(f.name);
    EXPECT_EQ(postFields, (std::vector<std::string>{"id", "createdAt", "title"}));
    EXPECT_EQ(findModel(s, "Tagged")->fields.size(), 4u);
    EXPECT_EQ(cppOf(s, "Note", "at"), "double");
    EXPECT_EQ(typeToCpp(findModel(s, "UserId")->aliasOf), "std::string"); // branded string
}

// --- Unions --------------------------------------------------------------------

TEST(Parser, UnionsBecomeVariants)
{
    const auto s = parseClean(R"(
        export type Shape = { kind: "circle"; r: number } | { kind: "square"; side: number };
        interface A { type: 1; a: string }
        interface B { type: 2; b: string }
        interface U {
          id: string | number;
          width: number | "auto";
          shape: Shape | null;
          ab: A | B;
          many: (string | string[])[];
          wide: string | "absorbed";
        }
    )");
    const ModelSchema *shape = findModel(s, "Shape");
    ASSERT_NE(shape, nullptr);
    EXPECT_EQ(typeToCpp(shape->aliasOf), "std::variant<ShapeCircle, ShapeSquare>");
    EXPECT_EQ(shape->aliasOf.name, "kind"); // discriminant
    EXPECT_EQ(findField(*findModel(s, "ShapeCircle"), "kind")->constant->text, "circle");
    EXPECT_EQ(cppOf(s, "U", "id"), "std::variant<std::string, double>");
    EXPECT_EQ(cppOf(s, "U", "width"), "std::variant<double, UWidthLiteral>");
    EXPECT_EQ(cppOf(s, "U", "shape"), "std::optional<Shape>");
    EXPECT_EQ(cppOf(s, "U", "ab"), "std::variant<A, B>");
    EXPECT_EQ(cppOf(s, "U", "many"), "std::vector<std::variant<std::string, std::vector<std::string>>>");
    EXPECT_EQ(cppOf(s, "U", "wide"), "std::string");
}

// --- Generics, recursion, imports ------------------------------------------------

TEST(Parser, GenericInterfacesBecomeTemplates)
{
    const auto s = parseClean(R"(
        interface Page<T> { items: T[]; total: number; next?: T | null; }
        interface Pair<A, B = string> { first: A; second: B; }
        type Maybe<T> = T | null;
        type List<T> = readonly T[];
        interface Feed { posts: Page<string>; pair: Pair<number>; note: Maybe<string>; tags: List<string>; }
    )");
    const ModelSchema *page = findModel(s, "Page");
    ASSERT_NE(page, nullptr);
    EXPECT_EQ(page->typeParams, (std::vector<std::string>{"T"}));
    EXPECT_EQ(cppOf(s, "Page", "items"), "std::vector<T>");
    EXPECT_EQ(cppOf(s, "Page", "next"), "std::optional<T>");
    ASSERT_EQ(findModel(s, "Pair")->typeParamDefaults.size(), 2u);
    EXPECT_EQ(typeToCpp(*findModel(s, "Pair")->typeParamDefaults[1]), "std::string");
    EXPECT_EQ(cppOf(s, "Feed", "posts"), "Page<std::string>");
    EXPECT_EQ(cppOf(s, "Feed", "pair"), "Pair<double>");
    EXPECT_EQ(cppOf(s, "Feed", "note"), "std::optional<std::string>"); // generic aliases expand
    EXPECT_EQ(cppOf(s, "Feed", "tags"), "std::vector<std::string>");
}

TEST(Parser, RecursiveMembersAreBoxed)
{
    const auto s = parseClean(R"(
        interface Tree { children: Tree[]; parent?: Tree; }
        interface A { b: B; }
        interface B { a?: A; }
    )");
    EXPECT_EQ(cppOf(s, "Tree", "children"), "std::vector<Tree>"); // a vector may hold an incomplete type
    EXPECT_EQ(cppOf(s, "Tree", "parent"), "std::optional<support::Box<Tree>>");
    EXPECT_EQ(cppOf(s, "A", "b"), "support::Box<B>");
    EXPECT_EQ(cppOf(s, "B", "a"), "std::optional<support::Box<A>>");
}

TEST(Parser, ResolvesImportsAcrossFiles)
{
    const std::map<std::string, std::string> files = {
        {"app/order.ts", R"(
            import { Money as Cash } from "./money";
            import type { Currency } from "./money";
            import * as Ids from "../shared";
            export interface Order { total: Cash; currency: Currency; id: Ids.OrderId; discount: Partial<Cash>; }
        )"},
        {"app/money.ts", R"(
            export enum Currency { USD = "usd" }
            export interface Money { amount: number; currency: Currency; }
        )"},
        {"shared/index.ts", R"(export * from "./ids";)"},
        {"shared/ids.ts", R"(export type OrderId = string;)"},
    };
    const std::vector<ProgramFile> program = parseProgram({"app/order.ts"}, [&](const std::string &p) -> std::optional<std::string>
                                                          {
                                                              const auto it = files.find(p);
                                                              if (it == files.end())
                                                                  return std::nullopt;
                                                              return it->second; });
    ASSERT_EQ(program.size(), 4u);
    const ProgramFile &order = program[0];
    EXPECT_TRUE(order.result.errors.empty()) << errorsOf(order.result);
    EXPECT_EQ(cppOf(order.result.schemas, "Order", "total"), "Money");
    EXPECT_EQ(cppOf(order.result.schemas, "Order", "currency"), "Currency");
    EXPECT_EQ(cppOf(order.result.schemas, "Order", "id"), "OrderId");
    EXPECT_EQ(cppOf(order.result.schemas, "Order", "discount"), "OrderDiscount");
    EXPECT_EQ(order.result.includes, (std::vector<std::string>{"app/money.ts", "shared/ids.ts"}));
    // imports: every resolved import, including the re-exporting index.ts the
    // header never includes (the source checksums follow these)
    std::vector<std::string> imports = order.result.imports;
    std::sort(imports.begin(), imports.end());
    EXPECT_EQ(imports, (std::vector<std::string>{"app/money.ts", "shared/index.ts"}));
    for (const ProgramFile &f : program)
        if (f.path == "shared/index.ts")
            EXPECT_EQ(f.result.imports, (std::vector<std::string>{"shared/ids.ts"}));
}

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

TEST(Parser, FeatureFixturesValidateCleanly)
{
    const std::vector<ProgramFile> program = parseProgram(
        {(kRoot / "cpp/tests/fixtures/ts-features.ts").string(), (kRoot / "cpp/tests/fixtures/bridging-edge-cases.ts").string()},
        [](const std::string &p) -> std::optional<std::string>
        {
            if (!fs::exists(p))
                return std::nullopt;
            return slurp(p);
        });
    for (const ProgramFile &f : program)
    {
        SCOPED_TRACE(f.path);
        EXPECT_FALSE(f.result.schemas.empty());
        EXPECT_TRUE(f.result.errors.empty()) << errorsOf(f.result);
    }
}

// --- What it refuses -----------------------------------------------------------

TEST(Parser, ReportsEverythingItCannotRepresent)
{
    const ParseResult r = parseModelsChecked(R"(
        import { Thing } from "some-package";
        export enum S1 { A = "a" }
        export enum S2 { B = "b" }
        export type Json = string | Json[];
        export class Klass { x = 1; }
        export type Cond<T> = T extends string ? "s" : "n";
        export interface Mixed { [key: string]: number; named: string; }
        export interface Beast {
          createdAt: Date;
          lookup: Map<string, number>;
          set: Set<string>;
          later: Promise<string>;
          callback: () => void;
          method(): void;
          big: bigint;
          either: S1 | S2;
          shapes: { a: string } | { b: string };
          ghost: Missing;
          pkg: Thing;
          opt: [string, number?];
          cond: Cond<string>;
          remap: { [K in "a" as `x${K}`]: string };
        }
    )");
    EXPECT_TRUE(hasError(r, "Json: recursive type alias 'Json'"));
    EXPECT_TRUE(hasError(r, "Klass: classes aren't supported"));
    EXPECT_TRUE(hasError(r, "Mixed: mixing named properties with an index signature"));
    EXPECT_TRUE(hasError(r, "Beast.createdAt: Date: a Date isn't a JSON/JSI value"));
    EXPECT_TRUE(hasError(r, "Beast.lookup: Map: a JS Map doesn't survive JSON or JSI"));
    EXPECT_TRUE(hasError(r, "Beast.set: Set:"));
    EXPECT_TRUE(hasError(r, "Beast.later: Promise:"));
    EXPECT_TRUE(hasError(r, "Beast.callback: functions can't be serialized"));
    EXPECT_TRUE(hasError(r, "method 'method()'"));
    EXPECT_TRUE(hasError(r, "Beast.big: bigint"));
    EXPECT_TRUE(hasError(r, "Beast.either: union members 'S1' and 'S2' are both strings"));
    EXPECT_TRUE(hasError(r, "Beast.shapes: a union of object types needs a property that tells them apart"));
    EXPECT_TRUE(hasError(r, "Beast.ghost: unknown type 'Missing'"));
    EXPECT_TRUE(hasError(r, "Beast.pkg: 'Thing' comes from package 'some-package'"));
    EXPECT_TRUE(hasError(r, "Beast.opt: optional and rest tuple elements aren't supported"));
    EXPECT_TRUE(hasError(r, "Beast.cond: conditional types aren't supported"));
    EXPECT_TRUE(hasError(r, "Beast.remap: key remapping ('as')"));
}

TEST(Parser, ReportsSyntaxErrorsWithTheirLine)
{
    const ParseResult r = parseModelsChecked("interface Ok { a: string }\n\ninterface Broken { a: }\n");
    EXPECT_TRUE(hasError(r, "line 3:")) << errorsOf(r);
    EXPECT_NE(findModel(r.schemas, "Ok"), nullptr);
}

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

// --- Bridging emitter (Phase D) ---------------------------------------------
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

// --- TurboModule specs (Phase F) ---------------------------------------------------
// The generated C++ bases are compiled against RN's real codegen output by
// rn-spike/compile-check and run on device by the spike app.

namespace
{
    // Parses a typed spec named NativeTest.ts (+ a models file it imports).
    ProgramFile parseSpec(const std::string &spec)
    {
        const std::map<std::string, std::string> files = {
            {"specs/NativeTest.ts", spec},
            {"models/conf.ts", R"(
                export type Env = "prod" | "dev";
                export interface Options { id: string; env: Env; retries?: number; }
                export interface Event { at: number; }
                export type Mixed = string | number;
            )"},
        };
        return parseProgram({"specs/NativeTest.ts"}, [&](const std::string &p) -> std::optional<std::string>
                            {
                                const auto it = files.find(p);
                                if (it == files.end())
                                    return std::nullopt;
                                return it->second; })
            .front();
    }

    const char *kSpec = R"(
        import type {TurboModule} from 'react-native';
        import type {Options, Event, Env} from '../models/conf';
        export interface Spec extends TurboModule {
          start(options: Options, onEvent: (event: Event) => void, onDone: () => void, onUrl?: (url: string) => void): void;
          fetch(id: string): Promise<Options>;
          current(): Options | null;
          env(): Env;
          count(values: number[], strict: boolean | null): number;
        }
    )";
} // namespace

TEST(Modules, LowersTypedSpecMethods)
{
    const ProgramFile f = parseSpec(kSpec);
    ASSERT_TRUE(f.result.errors.empty()) << errorsOf(f.result);
    ASSERT_EQ(f.result.modules.size(), 1u);
    const ModuleSchema &m = f.result.modules[0];
    EXPECT_EQ(m.name, "NativeTest");
    ASSERT_EQ(m.methods.size(), 5u);
    const MethodSchema &start = m.methods[0];
    ASSERT_EQ(start.params.size(), 4u);
    EXPECT_EQ(typeToCpp(start.params[0].type), "Options");
    EXPECT_TRUE(start.params[1].callback);
    EXPECT_EQ(typeToCpp(start.params[1].callbackArgs[0]), "Event");
    EXPECT_TRUE(start.params[2].callback);
    EXPECT_TRUE(start.params[3].optional);
    EXPECT_FALSE(start.returns.has_value());
    EXPECT_TRUE(m.methods[1].promise);
    EXPECT_EQ(typeToCpp(*m.methods[2].returns), "std::optional<Options>");
    EXPECT_TRUE(m.methods[4].params[1].optional); // boolean | null
    EXPECT_EQ(f.result.includes, (std::vector<std::string>{"models/conf.ts"}));
}

TEST(Modules, GeneratesLooseSpecTypedWrapperAndCppBase)
{
    const ProgramFile f = parseSpec(kSpec);
    ASSERT_TRUE(f.result.errors.empty()) << errorsOf(f.result);
    const ModuleSchema &m = f.result.modules[0];
    // the lookup has to see the imported model types (as the CLI's does)
    SchemaLookup lookup = [&](const std::string &name) -> const ModelSchema *
    {
        static const std::vector<ModelSchema> models = parseModels(R"(
            export type Env = "prod" | "dev";
            export interface Options { id: string; env: Env; retries?: number; }
            export interface Event { at: number; }
        )");
        for (const ModelSchema &s : models)
            if (s.name == name)
                return &s;
        return nullptr;
    };

    const std::string loose = generateLooseSpecTs(m, lookup, "specs/NativeTest.ts");
    EXPECT_TRUE(has(loose, "start(options: Object, onEvent: (event: Object) => void, onDone: () => void, onUrl?: ((url: string) => void) | null): void;"));
    EXPECT_TRUE(has(loose, "fetch(id: string): Promise<Object>;"));
    EXPECT_TRUE(has(loose, "current(): Object | null;"));
    EXPECT_TRUE(has(loose, "env(): string;")); // a string-literal enum travels as a string
    EXPECT_TRUE(has(loose, "count(values: Object[], strict?: boolean | null): number;"));
    EXPECT_TRUE(has(loose, "TurboModuleRegistry.getEnforcing<Spec>('NativeTest')"));

    const std::string wrapper = generateTypedWrapperTs(m, "../specs/NativeTest", "../typed/NativeTest", "x");
    EXPECT_TRUE(has(wrapper, "import type {Spec} from '../typed/NativeTest';"));
    EXPECT_TRUE(has(wrapper, "const Test = NativeTest as unknown as Spec;"));

    const std::string base = generateTypedModuleBase(m, "AppSpecsJSI.h", {"conf.bridging.hpp"}, "x");
    EXPECT_TRUE(has(base, "class NativeTestTyped : public NativeTestCxxSpec<NativeTestTyped>"));
    EXPECT_TRUE(has(base, "virtual void start(jsi::Runtime &rt, models::Options options, AsyncCallback<models::Event> onEvent, "
                          "AsyncCallback<> onDone, std::optional<AsyncCallback<std::string>> onUrl) = 0;"));
    EXPECT_TRUE(has(base, "virtual AsyncPromise<models::Options> fetch(jsi::Runtime &rt, std::string id) = 0;"));
    EXPECT_TRUE(has(base, "virtual std::optional<models::Options> current(jsi::Runtime &rt) = 0;"));
    EXPECT_TRUE(has(base, "virtual double count(jsi::Runtime &rt, std::vector<double> values, std::optional<bool> strict) = 0;"));

    EXPECT_TRUE(has(generateModuleProviderMm(m), "return std::make_shared<facebook::react::TestModule>(params.jsInvoker);"));
    EXPECT_TRUE(has(generateModuleRegistry({m}), "if (name == NativeTestTyped::kModuleName)"));
}

TEST(Modules, RejectsWhatRnSpecsCantCarry)
{
    const ProgramFile f = parseSpec(R"(
        import type {TurboModule} from 'react-native';
        import type {Mixed, Options} from '../models/conf';
        export interface Spec extends TurboModule {
          mixed(value: Mixed): void;
          answer(cb: (x: number) => number): void;
          maybe?(): void;
          generic<T>(x: T): void;
          rest(...xs: number[]): void;
          nothing(): Promise<void>;
          notAMethod: string;
        }
    )");
    EXPECT_TRUE(hasError(f.result, "NativeTest.mixed: parameter 'value'")) << errorsOf(f.result);
    EXPECT_TRUE(hasError(f.result, "can be more than one kind of JS value"));
    EXPECT_TRUE(hasError(f.result, "NativeTest.answer: callback 'cb' must return void"));
    EXPECT_TRUE(hasError(f.result, "NativeTest.maybe: optional methods aren't supported"));
    EXPECT_TRUE(hasError(f.result, "NativeTest.generic: generic methods aren't supported"));
    EXPECT_TRUE(hasError(f.result, "NativeTest.rest: rest parameters aren't supported"));
    EXPECT_TRUE(hasError(f.result, "NativeTest.nothing: Promise<void> isn't supported"));
    EXPECT_TRUE(hasError(f.result, "NativeTest.notAMethod: a TurboModule spec may only contain methods"));
}

TEST(Modules, SpecFileNameMustStartWithNative)
{
    const ParseResult r = parseModelsChecked(R"(
        import type {TurboModule} from 'react-native';
        export interface Spec extends TurboModule { ping(): string; }
    )");
    EXPECT_TRUE(hasError(r, "must start with 'Native'"));
}

// --- Kotlin / Swift (platform TurboModules) ------------------------------------
// Compiled and run for real: Swift by the SwiftParity test, Kotlin by the RN
// spike's JVM tests, both on fixtures/payloads/cases.json.

namespace
{
    SchemaLookup lookupIn(const std::vector<ModelSchema> &schemas)
    {
        return [&schemas](const std::string &n) -> const ModelSchema *
        { return findModel(schemas, n); };
    }
} // namespace

TEST(Platform, KotlinModels)
{
    const auto s = parseClean(R"(
        export type Status = "on" | "off";
        export type Shape = { kind: "circle"; r: number } | { kind: "square"; side: number };
        interface Box { size: number; status: Status; label?: string; note: string | null; keys: string[] }
    )");
    const std::string kt = generateKotlinModels(s, lookupIn(s), {"com.example"}, "x.ts");
    EXPECT_TRUE(has(kt, "package com.example"));
    EXPECT_TRUE(has(kt, "sealed class Status(val wire: String) {"));
    EXPECT_TRUE(has(kt, "data object On : Status(\"on\")"));
    EXPECT_TRUE(has(kt, "data class Unknown(val raw: String) : Status(raw)")); // OTA-safe fallback
    EXPECT_TRUE(has(kt, "data class Box(\n    val size: Double,\n    val status: Status,\n    val label: String? = null,\n    val note: String?,"));
    EXPECT_TRUE(has(kt, "put(\"size\", this@Box.size)")); // not the buildMap receiver's `size`
    EXPECT_TRUE(has(kt, "sealed interface Shape {"));
    EXPECT_TRUE(has(kt, "data class Circle(val value: com.example.ShapeCircle) : Shape"));
    EXPECT_TRUE(has(kt, "val kind: String get() = \"circle\""));
}

TEST(Platform, SwiftModels)
{
    const auto s = parseClean(R"(
        export type Status = "on" | "off";
        export type Toggle = { enabled: true; level: number } | { enabled: false };
        interface Node { label: string; parent?: Node; children: Node[] }
    )");
    const std::string sw = generateSwiftModels(s, lookupIn(s), {"App"}, "x.ts");
    EXPECT_TRUE(has(sw, "public enum AppStatus: Hashable {"));
    EXPECT_TRUE(has(sw, "case unknown(String)"));
    EXPECT_TRUE(has(sw, "case `true`(AppToggleTrue)")); // keyword case names are escaped
    EXPECT_TRUE(has(sw, "public var parent: AppBox<AppNode>?")); // a struct can't contain itself
    EXPECT_TRUE(has(sw, "public var children: [AppNode]"));
}

TEST(Platform, ModuleAdapters)
{
    const ProgramFile f = parseSpec(R"(
        import type {TurboModule} from 'react-native';
        import type {Options, Event} from '../models/conf';
        export interface Spec extends TurboModule {
          start(options: Options, onEvent: (event: Event) => void): void;
          fetch(id: string): Promise<Options>;
          version(): string;
          /** @passthrough */
          legacy(options: Options, done: () => void): void;
        }
    )");
    ASSERT_TRUE(f.result.errors.empty()) << errorsOf(f.result);
    const auto models = parseModels(R"(
        export type Env = "prod" | "dev";
        export interface Options { id: string; env: Env; retries?: number; }
        export interface Event { at: number; }
    )");
    const ModuleSchema &m = f.result.modules[0];
    const std::string kt = generateKotlinModule(m, lookupIn(models), {"com.example"}, "x");
    EXPECT_TRUE(has(kt, "fun start(options: Options, onEvent: (Event) -> Unit)"));
    EXPECT_TRUE(has(kt, "fun fetch(id: String, promise: TypedPromise<Options>)"));
    EXPECT_TRUE(has(kt, "fun versionTyped(): String")); // same JVM signature as RN's version(): renamed
    EXPECT_TRUE(has(kt, "fun NativeTestTyped.startFromJs(options: ReadableMap?, onEvent: Callback?)"));
    EXPECT_FALSE(has(kt, "fun legacy("));
    const std::string sw = generateSwiftModule(m, lookupIn(models), {""}, "x");
    EXPECT_TRUE(has(sw, "func start(_ options: Options, onEvent: @escaping (Event) -> Void)"));
    EXPECT_TRUE(has(sw, "@objc public func start(_ options: NSDictionary?, onEvent: @escaping ([Any]) -> Void)"));
    EXPECT_FALSE(has(sw, "func legacy("));

    // @passthrough: React Native's own types, declared in the loose spec
    const std::string loose = generateLooseSpecTs(m, lookupIn(models), "x");
    EXPECT_TRUE(has(loose, "export type Env = 'prod' | 'dev';"));
    EXPECT_TRUE(has(loose, "export type Options = {\n  id: string;\n  env: Env;\n  retries?: number;\n};"));
    EXPECT_TRUE(has(loose, "legacy(options: Options, done: () => void): void;"));
    EXPECT_TRUE(has(loose, "start(options: Object, onEvent: (event: Object) => void): void;"));
}

TEST(Platform, PassthroughRejectsWhatRnCantExpress)
{
    const ProgramFile f = parseSpec(R"(
        import type {TurboModule} from 'react-native';
        export interface Spec extends TurboModule {
          /** @passthrough */
          bad(byKey: Record<string, number>, pair: [number, number]): void;
        }
    )");
    EXPECT_TRUE(hasError(f.result, "NativeTest.bad: @passthrough parameter 'byKey' uses Record / index signature")) << errorsOf(f.result);
    EXPECT_TRUE(hasError(f.result, "@passthrough parameter 'pair' uses a tuple"));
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
