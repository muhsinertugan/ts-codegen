// ===========================================================================
// Generator tests: the parser and lowering.
// Every supported TypeScript construct maps to the right C++ type, and
// what can't be represented is reported, never guessed.
// The generated code is compiled and exercised for real by test_models.cpp,
// test_json.cpp, test_features.cpp and the RN bridging check.
// ===========================================================================
#include <gtest/gtest.h>

#include "test_support.hpp"

using namespace ts_codegen;
using namespace test_support;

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

TEST(Parser, MappedTypesCanRemapKeys)
{
    const auto s = parseClean(R"(
        interface User { id: string; name: string; email?: string; }
        export type Getters = { [K in keyof User as `get${Capitalize<string & K>}`]: User[K] };
        export type WithoutId = { [K in keyof User as Exclude<K, "id">]: User[K] };
        export type Events = { [K in "open" | "close" as `${K}Changed` | `${K}Failed`]: boolean };
        export type None = { [K in keyof User as never]: User[K] };
    )");
    // renamed, with the value and `?` of the original key
    EXPECT_EQ(cppOf(s, "Getters", "getId"), "std::string");
    EXPECT_EQ(cppOf(s, "Getters", "getEmail"), "std::optional<std::string>");
    EXPECT_EQ(findModel(s, "Getters")->fields.size(), 3u);
    // `never` drops a key
    EXPECT_EQ(findField(*findModel(s, "WithoutId"), "id"), nullptr);
    EXPECT_EQ(cppOf(s, "WithoutId", "name"), "std::string");
    // several literals split a key
    EXPECT_EQ(findModel(s, "Events")->fields.size(), 4u);
    EXPECT_EQ(cppOf(s, "Events", "closeFailed"), "bool");
    EXPECT_EQ(findModel(s, "None")->fields.size(), 0u);
}

TEST(Parser, TuplesCanHaveOptionalAndRestElements)
{
    const auto s = parseClean(R"(
        export interface Spans {
          short: [string, number?];
          long: [string, ...number[]];
          both: [label: string, flag?: boolean, ...rest: number[]];
          nullable: [string, (number | null)?];
        }
    )");
    EXPECT_EQ(cppOf(s, "Spans", "short"), "support::Tuple<std::string, support::Opt<double>>");
    EXPECT_EQ(cppOf(s, "Spans", "long"), "support::Tuple<std::string, support::Rest<double>>");
    EXPECT_EQ(cppOf(s, "Spans", "both"), "support::Tuple<std::string, support::Opt<bool>, support::Rest<double>>");
    EXPECT_EQ(cppOf(s, "Spans", "nullable"), "support::Tuple<std::string, support::Opt<double>>"); // absent == null here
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
          optThenRequired: [string, number?, boolean];
          restInMiddle: [string, ...number[], boolean];
          restNotArray: [string, ...string];
          cond: Cond<string>;
          remapOpen: { [K in "a" as string]: string };
          remapClash: { [K in "a" | "b" as "same"]: string };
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
    EXPECT_TRUE(hasError(r, "Beast.optThenRequired: a required tuple element can't follow an optional one"));
    EXPECT_TRUE(hasError(r, "Beast.restInMiddle: a rest element ('...') must be the last element of a tuple"));
    EXPECT_TRUE(hasError(r, "Beast.restNotArray: a rest element ('...') must be an array type"));
    EXPECT_TRUE(hasError(r, "Beast.cond: conditional types aren't supported"));
    EXPECT_TRUE(hasError(r, "Beast.remapOpen: the 'as' clause of a mapped type must evaluate to string literals for key 'a'"));
    EXPECT_TRUE(hasError(r, "Beast.remapClash: the 'as' clause maps two keys to 'same'"));
}

TEST(Parser, ReportsSyntaxErrorsWithTheirLine)
{
    const ParseResult r = parseModelsChecked("interface Ok { a: string }\n\ninterface Broken { a: }\n");
    EXPECT_TRUE(hasError(r, "line 3:")) << errorsOf(r);
    EXPECT_NE(findModel(r.schemas, "Ok"), nullptr);
}
