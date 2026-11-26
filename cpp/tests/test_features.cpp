// ===========================================================================
// The wide TypeScript surface, end to end through JSON.
// cpp/tests/fixtures/ts-features.ts is generated at build time like the real
// models; each test parses a TS-shaped JSON payload into the generated C++
// types, checks the typed values, and writes it back unchanged (TS -> C++ ->
// TS). The same headers' JSI bridging is compiled by the bridging check.
// ===========================================================================
#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <type_traits>

#include <nlohmann/json.hpp>

#include "generated/fixtures/ts_features.hpp"

using nlohmann::json;

namespace
{

    // A complete Article as TS would send it.
    json articleJson()
    {
        return json::parse(R"({
          "id": "a1", "createdAt": 1700000000, "version": 3,
          "title": "Hello", "status": "published", "priority": 2, "role": "editor",
          "color": "green", "size": "m-wide",
          "author": { "name": "Ada" },
          "tags": ["x", "y"], "grid": [[1, 2], [3]], "position": [10, 20.5],
          "scores": { "math": [1, 2] },
          "statusCounts": { "draft": 4 },
          "counts": { "draft": 1, "published": 2, "archived": 0 },
          "meta": { "pages": 12, "lang": "en", "draft": false },
          "extra": { "anything": [1, "two", null, { "deep": true }] },
          "price": { "amount": 9.99, "currency": "eur" },
          "currency": "usd",
          "related": ["a2", "a3"],
          "flags": 3, "direction": "DOWN",
          "note": null, "summary": "short",
          "width": "auto", "length": "12px",
          "content-type": "text/plain", "class": "news"
        })");
    }

} // namespace

TEST(Features, ArticleRoundTripsWithTypedValues)
{
    const json in = articleJson();
    const models::Article a = in.get<models::Article>();

    EXPECT_EQ(a.status, models::Status::Published);
    EXPECT_EQ(a.priority, models::Priority::V2);
    EXPECT_EQ(a.role, models::Role::Editor);
    EXPECT_EQ(a.color, models::Color::Green);
    EXPECT_EQ(a.size, models::Size::MWide);
    EXPECT_EQ(a.flags, models::Flags::ReadWrite);
    EXPECT_EQ(a.direction, models::Direction::Down);
    EXPECT_EQ(a.author.name, "Ada");
    EXPECT_FALSE(a.author.email.has_value());
    EXPECT_EQ(a.grid.size(), 2u);
    EXPECT_DOUBLE_EQ(std::get<1>(a.position), 20.5);
    EXPECT_EQ(a.statusCounts.draft, 4);
    EXPECT_FALSE(a.statusCounts.published.has_value());
    EXPECT_EQ(a.counts.at(models::Status::Published), 2);
    EXPECT_EQ(std::get<double>(a.meta.at("pages")), 12);
    EXPECT_EQ(std::get<std::string>(a.meta.at("lang")), "en");
    EXPECT_EQ(std::get<bool>(a.meta.at("draft")), false);
    EXPECT_EQ(a.extra["anything"][3]["deep"], true);
    EXPECT_EQ(a.price.currency, models::Currency::EUR);
    EXPECT_EQ(a.related[1], "a3");
    EXPECT_FALSE(a.note.has_value());
    EXPECT_EQ(a.summary, "short");
    EXPECT_FALSE(a.subtitle.has_value());
    EXPECT_FALSE(a.legacy.has_value());
    EXPECT_EQ(std::get<models::ArticleWidthLiteral>(a.width), models::ArticleWidthLiteral::Auto);
    EXPECT_EQ(a.content_type, "text/plain");
    EXPECT_EQ(a.class_, "news");

    const json out = a;
    EXPECT_EQ(out, in);
    EXPECT_TRUE(out.contains("note") && out["note"].is_null()); // T | null: sent as null
    EXPECT_FALSE(out.contains("legacy"));                         // T | undefined: left out
    EXPECT_EQ(out.get<models::Article>(), a);
}

TEST(Features, VariantWidthAcceptsANumberToo)
{
    json in = articleJson();
    in["width"] = 320;
    const models::Article a = in.get<models::Article>();
    EXPECT_EQ(std::get<double>(a.width), 320);
    EXPECT_EQ(json(a)["width"], 320);
}

TEST(Features, DiscriminatedUnionsPickTheirAlternative)
{
    const json shapes = json::parse(R"([
      { "kind": "circle", "radius": 2 },
      { "kind": "rect", "width": 3, "height": 4 }
    ])");
    const auto parsed = shapes.get<std::vector<models::Shape>>();
    ASSERT_EQ(parsed.size(), 2u);
    EXPECT_DOUBLE_EQ(std::get<models::ShapeCircle>(parsed[0]).radius, 2);
    EXPECT_DOUBLE_EQ(std::get<models::ShapeRect>(parsed[1]).height, 4);
    EXPECT_EQ(json(parsed), shapes);

    const json marks = json::parse(R"([{ "type": 1, "at": [0, 0] }, { "type": 2, "from": [0, 0], "to": [1, 1] }])");
    const auto m = marks.get<std::vector<models::Mark>>();
    EXPECT_TRUE(std::holds_alternative<models::Dot>(m[0]));
    EXPECT_TRUE(std::holds_alternative<models::Line>(m[1]));
    EXPECT_EQ(json(m), marks);
}

TEST(Features, UnionsRejectWhatTheyCantTellApart)
{
    EXPECT_THROW((void)json::parse(R"({ "kind": "hexagon", "side": 1 })").get<models::Shape>(), std::invalid_argument);
    // the constant is checked even when the struct is read directly
    EXPECT_THROW((void)json::parse(R"({ "kind": "rect", "radius": 1 })").get<models::ShapeCircle>(), std::invalid_argument);
    EXPECT_THROW((void)json::parse("null").get<models::Shape>(), std::invalid_argument);
}

TEST(Features, KindDispatchedUnionsCoverEveryJsonKind)
{
    const json values = json::parse(R"(["text", 42, true, ["a", "b"], { "items": [1, 2], "total": 2 }])");
    const auto v = values.get<std::vector<models::Value>>();
    ASSERT_EQ(v.size(), 5u);
    EXPECT_EQ(std::get<std::string>(v[0]), "text");
    EXPECT_EQ(std::get<double>(v[1]), 42);
    EXPECT_EQ(std::get<bool>(v[2]), true);
    EXPECT_EQ(std::get<std::vector<std::string>>(v[3]).size(), 2u);
    EXPECT_EQ(std::get<models::Page<double>>(v[4]).total, 2);
    EXPECT_EQ(json(v), values);
}

TEST(Features, RecursiveTypesRoundTrip)
{
    const json tree = json::parse(R"({
      "label": "root",
      "children": [{ "label": "leaf", "children": [] }],
      "parent": { "label": "above", "children": [] }
    })");
    const auto t = tree.get<models::TreeNode>();
    EXPECT_EQ(t.children[0].label, "leaf");
    ASSERT_TRUE(t.parent.has_value());
    EXPECT_EQ((*t.parent)->label, "above");
    EXPECT_EQ(json(t), tree);

    const json thread = json::parse(R"({ "body": "3", "replyTo": { "body": "2", "replyTo": { "body": "1", "replyTo": null } } })");
    const auto r = thread.get<models::Reply>();
    EXPECT_EQ((*(*r.replyTo)->replyTo)->body, "1");
    EXPECT_EQ(json(r), thread);
    models::Reply copy = r; // Box copies deeply
    EXPECT_EQ(copy, r);
}

TEST(Features, EverythingTogetherRoundTrips)
{
    json article = articleJson();
    const json feed = {
        {"page", {{"items", json::array({article})}, {"total", 1}}},
        {"pairs", json::parse(R"([{ "first": 1, "second": "one" }])")},
        {"summaries", json::parse(R"({ "items": [{ "id": "a1", "title": "Hello", "status": "draft" }], "total": 1 })")},
        {"shapes", json::parse(R"([{ "kind": "circle", "radius": 1 }])")},
        {"marks", json::array()},
        {"values", json::parse(R"(["x", 1])")},
        {"current", nullptr},
        {"tree", json::parse(R"({ "label": "t", "children": [] })")},
        {"thread", json::parse(R"({ "body": "b", "replyTo": null })")},
        {"owner", "u-1"},
        {"stamped", json::parse(R"({ "text": "hi", "at": 5 })")},
        {"patch", json::parse(R"({ "title": "New", "flags": 1, "width": 10 })")},
        {"flagged", json::parse(R"({ "a": true })")},
        {"strict", json::parse(R"({ "a": "s", "b": 1 })")},
        {"visible", json::parse(R"(["draft", "published"])")},
        {"loud", "ARCHIVED"},
        {"colorNames", json::parse(R"(["Red"])")},
        {"keys", json::parse(R"(["id", "status"])")},
        {"title", "T"},
    };
    const auto f = feed.get<models::Feed>();
    EXPECT_EQ(f.page.items[0].title, "Hello");
    EXPECT_EQ(f.pairs[0].second, "one"); // Pair<number>: B defaults to string
    EXPECT_EQ(f.patch.flags, models::Flags::Read);
    EXPECT_FALSE(f.patch.status.has_value());
    EXPECT_EQ(f.loud, models::Loud::Archived);
    EXPECT_EQ(f.keys[1], models::ArticleKey::Status);
    EXPECT_EQ(json(f), feed);
}

TEST(Features, UnknownEnumValuesAndMissingFieldsThrow)
{
    json bad = articleJson();
    bad["status"] = "deleted";
    EXPECT_THROW((void)bad.get<models::Article>(), std::invalid_argument);
    json missing = articleJson();
    missing.erase("title");
    EXPECT_THROW((void)missing.get<models::Article>(), json::out_of_range);
    json shortTuple = articleJson();
    shortTuple["position"] = json::array({1});
    EXPECT_THROW((void)shortTuple.get<models::Article>(), std::invalid_argument);
}

TEST(Features, TupleOptionalAndRestElements)
{
    // optional present, rest present: unchanged both ways
    const json full = json::parse(R"({"short": ["a", 1], "long": ["b", 1, 2, 3], "both": ["c", true, 4, 5]})");
    const auto s = full.get<models::Spans>();
    EXPECT_EQ(std::get<1>(s.short_), 1.0);
    EXPECT_EQ(std::get<1>(s.long_), (std::vector<double>{1, 2, 3}));
    EXPECT_EQ(std::get<1>(s.both), true);
    EXPECT_EQ(json(s), full);

    // a missing or null optional element is empty, and is left off again
    const auto empty = json::parse(R"({"short": ["a", null], "long": ["b"], "both": ["c"]})").get<models::Spans>();
    EXPECT_FALSE(std::get<1>(empty.short_).has_value());
    EXPECT_TRUE(std::get<1>(empty.long_).empty());
    EXPECT_EQ(json(empty), json::parse(R"({"short": ["a"], "long": ["b"], "both": ["c"]})"));

    // an empty optional before a non-empty rest stays in place, as null
    const json gap = json::parse(R"({"short": ["a"], "long": ["b"], "both": ["c", null, 7]})");
    EXPECT_EQ(json(gap.get<models::Spans>()), gap);
    EXPECT_EQ(gap.get<models::Spans>(), gap.get<models::Spans>()); // Opt / Rest compare like optional / vector

    auto error = [](const char *payload)
    {
        try
        {
            (void)json::parse(payload).get<models::Spans>();
        }
        catch (const std::exception &e)
        {
            return std::string(e.what());
        }
        return std::string("no error");
    };
    EXPECT_EQ(error(R"({"short": ["a", 1, 2], "long": ["b"], "both": ["c"]})"), "expected an array of 1 to 2 elements (tuple)");
    EXPECT_EQ(error(R"({"short": ["a"], "long": [], "both": ["c"]})"), "expected an array of at least 1 elements (tuple)");
}

TEST(Features, MappedTypeKeyRemapping)
{
    const json payload = json::parse(R"({"getShort": ["a", 1], "getBoth": ["c"]})");
    const auto g = payload.get<models::SpanGetters>();
    EXPECT_TRUE(g.getShort.has_value());
    EXPECT_FALSE(g.getLong.has_value());
    EXPECT_EQ(json(g), payload);
}

TEST(Features, IntegerBrandsAreCheckedOnTheWire)
{
    const json ok = json::parse(R"({"count": -2147483648, "total": 9007199254740991, "history": [0, 1, 2147483647], "limit": 10})");
    const auto c = ok.get<models::Counters>();
    static_assert(std::is_same_v<decltype(c.count), models::support::Int32>);
    static_assert(std::is_same_v<decltype(c.total), models::support::Int64>);
    EXPECT_EQ(c.count, std::numeric_limits<std::int32_t>::min());
    std::int64_t total = c.total; // converts like the integer it holds
    EXPECT_EQ(total, 9007199254740991LL);
    EXPECT_EQ(c.history.at(2) + 0, 2147483647);
    EXPECT_EQ(json(c), ok);

    auto error = [](const char *payload)
    {
        try
        {
            (void)json::parse(payload).get<models::Counters>();
        }
        catch (const std::exception &e)
        {
            return std::string(e.what());
        }
        return std::string("no error");
    };
    EXPECT_EQ(error(R"({"count": 1.5, "total": 0, "history": []})"), "expected an integer between -2147483648 and 2147483647, got 1.5");
    EXPECT_EQ(error(R"({"count": 0, "total": 9007199254740992, "history": []})"),
              "expected an integer between -9007199254740991 and 9007199254740991, got 9007199254740992");
    EXPECT_EQ(error(R"({"count": "3", "total": 0, "history": []})"), "expected an integer, got string");

    models::support::Int32 n = 41;
    ++n;
    n += 8;
    EXPECT_EQ(n, 50);
}
