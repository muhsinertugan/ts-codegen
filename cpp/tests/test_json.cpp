// ===========================================================================
// Phase 4 — integrated tests for JSON serialization.
// Verifies (1) enum wire values match the TS string-enum literals, (2) every
// gold-standard model's generated to_json/from_json round-trips a literal
// JSON payload (the "TS -> C++ -> TS" contract) without loss of precision or
// structure, and (3) malformed/mismatched JSON fails the way nlohmann::json
// documents (parse_error / type_error / out_of_range).
// ===========================================================================
#include <gtest/gtest.h>

#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>

#include <nlohmann/json.hpp>

#include "generated/models/api_response.hpp"
#include "generated/models/app_config.hpp"
#include "generated/models/catalog.hpp"
#include "generated/models/user_profile.hpp"

using nlohmann::json;
using namespace models;

// --- enums: wire values must match the TS string-enum literals -------------

TEST(JsonEnums, WireValuesMatchTypeScriptLiterals)
{
    EXPECT_EQ(json(AccountTier::Free), "free");
    EXPECT_EQ(json(AccountTier::Pro), "pro");
    EXPECT_EQ(json(AccountTier::Enterprise), "enterprise");
    EXPECT_EQ(json(AddressKind::Billing), "billing");
    EXPECT_EQ(json(ResponseStatus::Error), "error");

    EXPECT_EQ(json("pro").get<AccountTier>(), AccountTier::Pro);
    EXPECT_EQ(json("ok").get<ResponseStatus>(), ResponseStatus::Ok);
}

TEST(JsonEnums, UnknownWireValueThrowsInsteadOfGuessing)
{
    // A value this build doesn't know (version skew, bad payload) must fail
    // loudly, never silently become some other member.
    EXPECT_THROW((void)json("platinum").get<AccountTier>(), std::invalid_argument);
    EXPECT_THROW((void)json(1).get<AccountTier>(), std::invalid_argument); // right meaning, wrong JSON type
}

// --- TS -> C++ -> TS round-trip: UserProfile --------------------------------

TEST(JsonRoundTrip, UserProfileFromLiteralPayloadWithoutEmail)
{
    const auto payload = json::parse(R"({
        "id": "u1",
        "displayName": "Muhsin",
        "age": 30,
        "verified": true,
        "tier": "pro",
        "roles": ["admin", "dev"],
        "addresses": [
            {"kind": "work", "street": "1 Main", "city": "Istanbul", "postalCode": "34000", "country": "TR"}
        ],
        "createdAtEpoch": 1735689600
    })");

    UserProfile profile = payload.get<UserProfile>();
    EXPECT_EQ(profile.tier, AccountTier::Pro);
    EXPECT_FALSE(profile.email.has_value());
    EXPECT_EQ(profile.addresses[0].kind, AddressKind::Work);

    const json roundTripped = profile;
    EXPECT_FALSE(roundTripped.contains("email")); // absent optional -> key omitted, not null
    EXPECT_EQ(roundTripped, payload);             // TS -> C++ -> TS: identical structure

    EXPECT_EQ(roundTripped.get<UserProfile>(), profile);
}

TEST(JsonRoundTrip, UserProfileWithOptionalEmailAndExplicitNull)
{
    const auto withEmail = json::parse(R"({
        "id": "u2", "displayName": "A", "age": 1, "verified": false, "tier": "free",
        "roles": [], "addresses": [], "email": "a@example.com", "createdAtEpoch": 0
    })");
    UserProfile profile = withEmail.get<UserProfile>();
    ASSERT_TRUE(profile.email.has_value());
    EXPECT_EQ(*profile.email, "a@example.com");
    EXPECT_EQ(json(profile), withEmail);

    // A server sending `"email": null` instead of omitting the key must also
    // parse as std::nullopt — round-tripping the *meaning*, not just the text.
    auto explicitNull = withEmail;
    explicitNull["email"] = nullptr;
    UserProfile fromNull = explicitNull.get<UserProfile>();
    EXPECT_FALSE(fromNull.email.has_value());
}

// --- TS -> C++ -> TS round-trip: ApiResponse --------------------------------

TEST(JsonRoundTrip, ApiResponseWithNestedOptionalError)
{
    const auto payload = json::parse(R"({
        "status": "error",
        "requestId": "req-2",
        "items": [{"id": "a", "score": 1.5, "pinned": true}, {"id": "b", "score": -2, "pinned": false}],
        "total": 2,
        "elapsedMs": 12.25,
        "error": {"code": 500, "message": "boom"}
    })");

    ApiResponse response = payload.get<ApiResponse>();
    EXPECT_EQ(response.status, ResponseStatus::Error);
    ASSERT_TRUE(response.error.has_value());
    EXPECT_EQ(response.error->message, "boom");

    EXPECT_EQ(json(response), payload);
}

TEST(JsonRoundTrip, ApiResponseWithoutErrorOmitsKey)
{
    ApiResponse response;
    response.status = ResponseStatus::Ok;
    response.requestId = "req-1";
    response.total = 0;
    response.elapsedMs = 3;

    const json j = response;
    EXPECT_FALSE(j.contains("error"));
    EXPECT_EQ(j.get<ApiResponse>(), response);
}

// --- TS -> C++ -> TS round-trip: AppConfig ----------------------------------

TEST(JsonRoundTrip, AppConfigWithAndWithoutTuning)
{
    const auto withoutTuning = json::parse(R"({
        "appName": "Acme", "buildNumber": 2026, "defaultLocale": "tr-TR",
        "flags": {"darkMode": true, "betaSearch": false},
        "supportedLocales": ["tr-TR", "en-US"], "telemetryEnabled": true
    })");
    AppConfig config = withoutTuning.get<AppConfig>();
    EXPECT_FALSE(config.cacheTtlSeconds.has_value());
    EXPECT_EQ(json(config), withoutTuning);

    config.cacheTtlSeconds = 60;
    const json withTuning = config;
    ASSERT_TRUE(withTuning.contains("cacheTtlSeconds"));
    EXPECT_EQ(withTuning.at("cacheTtlSeconds").get<double>(), 60);
    EXPECT_EQ(withTuning.get<AppConfig>(), config);
}

// --- precision: nlohmann must not mangle a value on the way through ---------

TEST(JsonRoundTrip, DoubleFieldsSurviveWithoutPrecisionLoss)
{
    ApiResponse response;
    response.status = ResponseStatus::Ok;
    response.requestId = "req-precision";
    response.total = 1;
    response.elapsedMs = 0.1 + 0.2; // a value that is famously awkward in base-10 text

    const std::string text = json(response).dump();
    ApiResponse restored = json::parse(text).get<ApiResponse>();
    EXPECT_EQ(restored.elapsedMs, response.elapsedMs); // bit-for-bit, not just "close enough"
}

// --- Catalog: 3-level nesting, array-of-enum, Record<string,V> and
// Record<EnumType,V>, optional array, optional field on a non-top-level
// struct -------------------------------------------------------------------

namespace
{

    Catalog sampleCatalog()
    {
        Catalog c;
        c.catalogId = "cat-1";
        c.products = {
            {"sku-1", "Widget", {10, 20, 30}, {StockZone::Front, StockZone::Back}, ShelfLevel::Top, 15.5},
            {"sku-2", "Gadget", {5, 5, 5}, {StockZone::Overflow}, ShelfLevel::Floor, std::nullopt},
        };
        c.stockBySku = {{"sku-1", 100}, {"sku-2", 5}};
        c.zoneCapacity = {
            {StockZone::Front, 50}, {StockZone::Back, 30}, {StockZone::Overflow, 1000}};
        return c;
    }

} // namespace

TEST(JsonRoundTrip, CatalogEnumKeyedRecordSerializesAsAnObjectNotAnArray)
{
    Catalog c = sampleCatalog();
    const json j = c;

    // This is the bug this model exists to pin down: nlohmann's own
    // to_json for a non-string-keyed map silently produces an array of
    // [key, value] pairs, not an object. json/json_support.hpp overrides that.
    ASSERT_TRUE(j.at("zoneCapacity").is_object());
    EXPECT_EQ(j.at("zoneCapacity").at("front").get<double>(), 50);
    EXPECT_EQ(j.at("zoneCapacity").at("overflow").get<double>(), 1000);

    EXPECT_TRUE(j.at("stockBySku").is_object());
    EXPECT_EQ(j.get<Catalog>(), c);
}

TEST(JsonRoundTrip, CatalogNestedStructsAndEnumArraysRoundTrip)
{
    Catalog c = sampleCatalog();
    const json j = c;

    EXPECT_EQ(j.at("products")[0].at("zones"), json::array({"front", "back"}));
    EXPECT_EQ(j.at("products")[0].at("dimensions").at("widthCm").get<double>(), 10);
    EXPECT_FALSE(j.at("products")[1].contains("discountPct"));

    Catalog restored = j.get<Catalog>();
    EXPECT_EQ(restored, c);
    EXPECT_TRUE(restored.products[0].discountPct.has_value());
    EXPECT_FALSE(restored.products[1].discountPct.has_value());
}

TEST(JsonRoundTrip, CatalogOptionalArrayPresentAndAbsent)
{
    Catalog c = sampleCatalog();
    EXPECT_FALSE(json(c).contains("featuredSkus"));

    c.featuredSkus = {"sku-1"};
    const json j = c;
    ASSERT_TRUE(j.contains("featuredSkus"));
    EXPECT_EQ(j.get<Catalog>(), c);
}

TEST(JsonRoundTrip, NumericEnumsUseTheirTsNumbersOnTheWire)
{
    const json j = sampleCatalog();
    EXPECT_EQ(j.at("products")[0].at("shelf"), 2); // ShelfLevel::Top, not "Top"
    EXPECT_EQ(j.at("products")[1].at("shelf"), 0);

    json payload = j;
    payload["products"][0]["shelf"] = 1;
    EXPECT_EQ(payload.get<Catalog>().products[0].shelf, ShelfLevel::Middle);

    payload["products"][0]["shelf"] = "Middle"; // the member name is not the wire value
    EXPECT_THROW((void)payload.get<Catalog>(), std::invalid_argument);
}

TEST(JsonRoundTrip, OptionalNumericEnumKeyedRecordIsAnObject)
{
    Catalog c = sampleCatalog();
    c.capacityByShelf = std::map<ShelfLevel, double>{{ShelfLevel::Floor, 40}, {ShelfLevel::Top, 10}};

    const json j = c;
    // Previously an optional non-string-keyed Record bypassed the Record helpers and
    // serialized as [[0, 40], [2, 10]]; numeric keys must become "0" / "2".
    ASSERT_TRUE(j.at("capacityByShelf").is_object());
    EXPECT_EQ(j.at("capacityByShelf").at("0"), 40);
    EXPECT_EQ(j.at("capacityByShelf").at("2"), 10);
    EXPECT_EQ(j.get<Catalog>(), c);
}

// --- error handling: malformed / mismatched JSON at the boundary -----------

TEST(JsonErrors, MalformedTextThrowsParseError)
{
    EXPECT_THROW((void)json::parse("{"), json::parse_error);
    EXPECT_THROW((void)json::parse("{\"a\": }"), json::parse_error);
}

TEST(JsonErrors, MissingRequiredFieldThrowsOutOfRange)
{
    const auto incomplete = json::parse(R"({"id": "u1"})");
    EXPECT_THROW(incomplete.get<UserProfile>(), json::out_of_range);
}

TEST(JsonErrors, WrongFieldTypeThrowsTypeError)
{
    auto payload = json::parse(R"({
        "id": "u1", "displayName": "A", "age": "not-a-number", "verified": false,
        "tier": "free", "roles": [], "addresses": [], "createdAtEpoch": 0
    })");
    EXPECT_THROW(payload.get<UserProfile>(), json::type_error);
}

// --- Record<number, V> keys: a JS object key is always a string, so number
// keys are printed the way JS prints them and parsed back strictly.
TEST(JsonSupport, NumberKeysArePrintedTheWayJsPrintsThem)
{
    using json_support::numberKeyToWire;
    EXPECT_EQ(numberKeyToWire(1), "1");
    EXPECT_EQ(numberKeyToWire(-42), "-42");
    EXPECT_EQ(numberKeyToWire(-0.0), "0");
    EXPECT_EQ(numberKeyToWire(1.5), "1.5");
    EXPECT_EQ(numberKeyToWire(1e16), "10000000000000000");
    // Values a long long can't hold: the cast would be undefined behaviour.
    EXPECT_EQ(numberKeyToWire(1e300), "1e+300");
    EXPECT_EQ(numberKeyToWire(-1e300), "-1e+300");
    EXPECT_EQ(numberKeyToWire(std::numeric_limits<double>::quiet_NaN()), "NaN");
    EXPECT_EQ(numberKeyToWire(std::numeric_limits<double>::infinity()), "Infinity");
    EXPECT_EQ(numberKeyToWire(-std::numeric_limits<double>::infinity()), "-Infinity");
}

TEST(JsonSupport, NumberKeyedRecordRoundTripsAndRejectsNonNumberKeys)
{
    using NumberMap = std::unordered_map<double, std::string>;
    const NumberMap original = {{1, "one"}, {2.5, "two and a half"}, {-3, "minus three"}};
    const json j = original;
    EXPECT_EQ(j, json::parse(R"({"1": "one", "2.5": "two and a half", "-3": "minus three"})"));
    EXPECT_EQ(j.get<NumberMap>(), original);

    // "12abc" used to be read as 12; the whole key has to be a number.
    EXPECT_THROW(json::parse(R"({"12abc": "x"})").get<NumberMap>(), std::invalid_argument);
    EXPECT_THROW(json::parse(R"({"": "x"})").get<NumberMap>(), std::invalid_argument);
    EXPECT_THROW(json::parse(R"({"abc": "x"})").get<NumberMap>(), std::invalid_argument);
}
