// ===========================================================================
// Phase 3 — integrated tests for the code generator.
// Verifies (1) the regex parser extracts the supported subset, (2) the type
// mapping is correct for every primitive/complex type, and (3) the emitter
// reproduces the hand-written gold-standard headers in cpp/include/models/.
// ===========================================================================
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

#include "generator/emitter.hpp"
#include "generator/parser.hpp"

namespace fs = std::filesystem;
using namespace codegen_cli;

#ifndef CODEGEN_REPO_ROOT
#define CODEGEN_REPO_ROOT "."
#endif

namespace
{

    const fs::path kRoot = CODEGEN_REPO_ROOT;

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

    std::string readCanon(const std::string &file)
    {
        return slurp(kRoot / "cpp" / "include" / "models" / file);
    }

    // Strip comments + preprocessor lines and collapse whitespace so two headers
    // can be compared for structural equality (ignoring banners / includes).
    std::string normalize(const std::string &cpp)
    {
        std::string s = std::regex_replace(cpp, std::regex(R"(/\*[\s\S]*?\*/)"), " ");
        s = std::regex_replace(s, std::regex(R"(//[^\n]*)"), " ");
        s = std::regex_replace(s, std::regex(R"(#[^\n]*)"), " ");
        s = std::regex_replace(s, std::regex(R"(\s+)"), " ");
        const auto b = s.find_first_not_of(' ');
        if (b == std::string::npos)
            return "";
        return s.substr(b, s.find_last_not_of(' ') - b + 1);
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

    FieldSchema prim(const std::string &ts)
    {
        return {"x", ts, FieldCategory::Primitive, false, false};
    }

} // namespace

// --- Regex parser -----------------------------------------------------------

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

    const FieldSchema *age = findField(*up, "age");
    ASSERT_NE(age, nullptr);
    EXPECT_EQ(age->category, FieldCategory::Primitive);
    EXPECT_EQ(age->tsType, "number");

    const FieldSchema *tierRef = findField(*up, "tier");
    ASSERT_NE(tierRef, nullptr);
    EXPECT_EQ(tierRef->category, FieldCategory::Enum);

    const FieldSchema *roles = findField(*up, "roles");
    ASSERT_NE(roles, nullptr);
    EXPECT_EQ(roles->category, FieldCategory::Array);
    EXPECT_EQ(roles->tsType, "string");
    EXPECT_TRUE(roles->isArray);

    const FieldSchema *addresses = findField(*up, "addresses");
    ASSERT_NE(addresses, nullptr);
    EXPECT_EQ(addresses->category, FieldCategory::Array);
    EXPECT_EQ(addresses->tsType, "Address");

    const FieldSchema *email = findField(*up, "email");
    ASSERT_NE(email, nullptr);
    EXPECT_TRUE(email->optional);
}

TEST(Parser, ExtractsApiResponseContract)
{
    const std::vector<ModelSchema> schemas = parseModels(readModel("api-response.ts"));

    const ModelSchema *res = findModel(schemas, "ApiResponse");
    ASSERT_NE(res, nullptr);

    const FieldSchema *items = findField(*res, "items");
    ASSERT_NE(items, nullptr);
    EXPECT_EQ(items->category, FieldCategory::Array);
    EXPECT_EQ(items->tsType, "ApiItem");

    const FieldSchema *error = findField(*res, "error");
    ASSERT_NE(error, nullptr);
    EXPECT_EQ(error->category, FieldCategory::Model);
    EXPECT_TRUE(error->optional);
}

TEST(Parser, PreservesSourceDeclarationOrder)
{
    const std::vector<ModelSchema> schemas = parseModels(readModel("user-profile.ts"));
    ASSERT_EQ(schemas.size(), 4u);
    EXPECT_EQ(schemas[0].name, "AccountTier");
    EXPECT_EQ(schemas[1].name, "AddressKind");
    EXPECT_EQ(schemas[2].name, "Address");
    EXPECT_EQ(schemas[3].name, "UserProfile");
}

TEST(Parser, SupportsArrayGenericAlias)
{
    const std::vector<ModelSchema> schemas = parseModels("interface X { tags: Array<string>; }");
    ASSERT_EQ(schemas.size(), 1u);
    ASSERT_EQ(schemas[0].fields.size(), 1u);
    EXPECT_EQ(schemas[0].fields[0].category, FieldCategory::Array);
    EXPECT_EQ(schemas[0].fields[0].tsType, "string");
    EXPECT_TRUE(schemas[0].fields[0].isArray);
}

TEST(Parser, ParsesRecordAsMap)
{
    const std::vector<ModelSchema> schemas = parseModels(
        "interface Cfg { scores: Record<string, number>; byTier: Record<AccountTier, string>; }");
    ASSERT_EQ(schemas.size(), 1u);
    const ModelSchema &cfg = schemas[0];

    const FieldSchema *scores = findField(cfg, "scores");
    ASSERT_NE(scores, nullptr);
    EXPECT_EQ(scores->category, FieldCategory::Map);
    EXPECT_EQ(scores->keyType, "string");
    EXPECT_EQ(scores->tsType, "number");

    const FieldSchema *byTier = findField(cfg, "byTier");
    ASSERT_NE(byTier, nullptr);
    EXPECT_EQ(byTier->category, FieldCategory::Map);
    EXPECT_EQ(byTier->keyType, "AccountTier");
    EXPECT_EQ(byTier->tsType, "string");
}

// --- Type-mapping engine ----------------------------------------------------

TEST(TypeMapping, MapsSupportedPrimitives)
{
    EXPECT_EQ(fieldToCpp(prim("string")), "std::string");
    EXPECT_EQ(fieldToCpp(prim("number")), "double");
    EXPECT_EQ(fieldToCpp(prim("boolean")), "bool");
}

TEST(TypeMapping, WrapsArraysAndOptionals)
{
    EXPECT_EQ(fieldToCpp({"r", "string", FieldCategory::Array, false, true}),
              "std::vector<std::string>");
    EXPECT_EQ(fieldToCpp({"a", "Address", FieldCategory::Array, false, true}),
              "std::vector<Address>");
    EXPECT_EQ(fieldToCpp({"n", "number", FieldCategory::Primitive, true, false}),
              "std::optional<double>");
    EXPECT_EQ(fieldToCpp({"e", "ApiError", FieldCategory::Model, true, false}),
              "std::optional<ApiError>");
}

TEST(TypeMapping, MapsRecordContainers)
{
    // string/number keys -> unordered_map; enum keys -> ordered map.
    EXPECT_EQ(fieldToCpp({"m", "number", FieldCategory::Map, false, false, "string"}),
              "std::unordered_map<std::string, double>");
    EXPECT_EQ(fieldToCpp({"m", "Money", FieldCategory::Map, false, false, "Currency"}),
              "std::map<Currency, Money>");
    // optional Record wraps the whole map.
    EXPECT_EQ(fieldToCpp({"m", "string", FieldCategory::Map, true, false, "string"}),
              "std::optional<std::unordered_map<std::string, std::string>>");
}

// --- Emitter reproduces the gold standard -----------------------------------

TEST(Generator, ReproducesCanonicalHeaders)
{
    struct Case
    {
        const char *ts;
        const char *hpp;
    };
    const Case cases[] = {
        {"user-profile.ts", "user_profile.hpp"},
        {"api-response.ts", "api_response.hpp"},
        {"app-config.ts", "app_config.hpp"},
        {"catalog.ts", "catalog.hpp"},
    };

    for (const Case &c : cases)
    {
        SCOPED_TRACE(c.hpp);
        const std::string canonical = readCanon(c.hpp);
        ASSERT_FALSE(canonical.empty()) << "missing canonical header " << c.hpp;

        const std::vector<ModelSchema> schemas = parseModels(readModel(c.ts));
        const std::string generated =
            generateHeader(schemas, std::string("ts/src/models/") + c.ts);

        EXPECT_EQ(normalize(generated), normalize(canonical));
    }
}

TEST(Generator, DefaultInitialisesValues)
{
    const std::string out = generateHeader(parseModels(readModel("user-profile.ts")));
    EXPECT_NE(out.find("double age{0};"), std::string::npos);
    EXPECT_NE(out.find("bool verified{false};"), std::string::npos);
    EXPECT_NE(out.find("AccountTier tier{AccountTier::Free};"), std::string::npos);
    EXPECT_NE(out.find("std::string id;"), std::string::npos);
    EXPECT_NE(out.find("std::vector<Address> addresses;"), std::string::npos);
    EXPECT_NE(out.find("std::optional<std::string> email;"), std::string::npos);
}

TEST(Generator, EmitsRecordFieldsWithIncludes)
{
    const std::vector<ModelSchema> schemas =
        parseModels("interface Cfg { labels: Record<string, string>; }");
    const std::string out = generateHeader(schemas);
    EXPECT_NE(out.find("#include <unordered_map>"), std::string::npos);
    EXPECT_NE(out.find("std::unordered_map<std::string, std::string> labels;"), std::string::npos);
}
