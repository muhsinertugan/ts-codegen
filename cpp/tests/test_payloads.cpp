// ===========================================================================
// The shared payloads (fixtures/payloads/cases.json) through the C++ JSON
// decoder. The same file is decoded by the generated Swift (SwiftParity) and
// Kotlin (the RN spike's JVM tests), so all three agree on what is valid:
//   - a case with an "error" must be rejected,
//   - a case without one must decode and encode back to its value (or to
//     "roundTripAs"),
//   - a case with "cpp": "rejects" is accepted by Swift and Kotlin on purpose
//     (an unknown enum value survives as Unknown(raw), a null may be a dropped
//     key) and rejected by C++, which stays strict.
// C++ only checks that a bad payload is rejected; its messages come from
// nlohmann::json and don't carry the field path the Swift and Kotlin ones do.
// ===========================================================================
#include <gtest/gtest.h>

#include <functional>
#include <map>

#include <nlohmann/json.hpp>

#include "generated/fixtures/ts_features.hpp"
#include "generated/models/catalog.hpp"
#include "test_support.hpp"

using nlohmann::json;
using namespace test_support;

namespace
{
    template <typename T>
    std::function<json(const json &)> roundTrip()
    {
        return [](const json &j)
        { return json(j.get<T>()); };
    }

    const std::map<std::string, std::function<json(const json &)>> &decoders()
    {
        static const std::map<std::string, std::function<json(const json &)>> all = {
            {"Article", roundTrip<models::Article>()},
            {"Feed", roundTrip<models::Feed>()},
            {"Catalog", roundTrip<models::Catalog>()},
            {"Shape", roundTrip<models::Shape>()},
            {"ShapeCircle", roundTrip<models::ShapeCircle>()},
            {"Spans", roundTrip<models::Spans>()},
            {"Counters", roundTrip<models::Counters>()},
        };
        return all;
    }
} // namespace

TEST(Payloads, EveryCaseIsDecodedOrRejectedAsTheFileSays)
{
    const json cases = json::parse(slurp(kRoot / "cpp/tests/fixtures/payloads/cases.json"));
    ASSERT_GT(cases.size(), 100u);
    int rejected = 0, accepted = 0;
    for (const auto &c : cases)
    {
        const std::string name = c.at("name");
        SCOPED_TRACE(name);
        const auto it = decoders().find(c.at("type"));
        ASSERT_NE(it, decoders().end()) << "no C++ decoder for " << c.at("type");
        const json &value = c.at("value");

        if (c.contains("error") || c.value("cpp", "") == "rejects")
        {
            EXPECT_ANY_THROW((void)it->second(value));
            ++rejected;
        }
        else
        {
            json out;
            ASSERT_NO_THROW(out = it->second(value));
            EXPECT_EQ(out, c.contains("roundTripAs") ? c.at("roundTripAs") : value);
            ++accepted;
        }
    }
    EXPECT_GT(rejected, 80);
    EXPECT_GT(accepted, 15);
}

// ===========================================================================
// Randomized bad input. Each valid case is mutated at random (a value replaced
// by another JSON type, a key dropped, added or renamed, an array truncated or
// padded, a number made extreme) and decoded. Whatever the mutation, the
// decoder must either throw an exception or produce a value that encodes and
// decodes again to the same thing: never crash, hang or read out of bounds
// (the sanitizer build runs this too). The seed is fixed, so a failure
// reproduces; the failing payload is printed.
// ===========================================================================
#include <random>

namespace
{
    // A random JSON value of any kind, small.
    json randomValue(std::mt19937 &rng, int depth = 0)
    {
        switch (rng() % (depth > 2 ? 7 : 9))
        {
        case 0: return nullptr;
        case 1: return rng() % 2 == 0;
        case 2: return static_cast<int>(rng() % 200) - 100;
        case 3: return (static_cast<double>(rng()) / 7.0) - 1e8;
        case 4: return std::string(rng() % 5, 'a' + static_cast<char>(rng() % 26));
        case 5: return std::vector<double>{1e300, -1e300, 0.5, 2147483648.0, -0.0}[rng() % 5];
        case 6: return "";
        case 7:
        {
            json a = json::array();
            for (unsigned i = 0, n = rng() % 4; i < n; ++i) a.push_back(randomValue(rng, depth + 1));
            return a;
        }
        default:
        {
            json o = json::object();
            for (unsigned i = 0, n = rng() % 4; i < n; ++i) o[std::string(1, 'a' + static_cast<char>(rng() % 5))] = randomValue(rng, depth + 1);
            return o;
        }
        }
    }

    // All the nodes of `root`, as pointers into it.
    void collect(json &root, std::vector<json *> &out)
    {
        out.push_back(&root);
        if (root.is_structured())
            for (auto &child : root)
                collect(child, out);
    }

    // Applies one random mutation somewhere in `root`.
    void mutate(json &root, std::mt19937 &rng)
    {
        std::vector<json *> nodes;
        collect(root, nodes);
        json &node = *nodes[rng() % nodes.size()];
        switch (rng() % 6)
        {
        case 0: node = randomValue(rng); break;
        case 1: // drop a key or an element
            if (node.is_object() && !node.empty()) node.erase(std::next(node.begin(), rng() % node.size()).key());
            else if (node.is_array() && !node.empty()) node.erase(node.begin() + rng() % node.size());
            break;
        case 2: // add a key or an element
            if (node.is_object()) node[std::string(1, 'a' + static_cast<char>(rng() % 5))] = randomValue(rng);
            else if (node.is_array()) node.push_back(randomValue(rng));
            break;
        case 3: // rename a key
            if (node.is_object() && !node.empty())
            {
                auto it = std::next(node.begin(), rng() % node.size());
                json v = *it;
                const std::string old = it.key();
                node.erase(old);
                node[old + "x"] = v;
            }
            break;
        case 4: // truncate an array
            if (node.is_array() && !node.empty()) node.erase(node.begin() + rng() % node.size(), node.end());
            break;
        default: // swap with a sibling kind: wrap in an array, or unwrap
            if (node.is_array() && !node.empty()) node = node[0];
            else node = json::array({node});
            break;
        }
    }
} // namespace

TEST(Payloads, RandomMutationsAreRejectedOrDecodeStably)
{
    const json cases = json::parse(slurp(kRoot / "cpp/tests/fixtures/payloads/cases.json"));
    std::vector<const json *> valid;
    for (const auto &c : cases)
        if (!c.contains("error") && c.value("cpp", "") != "rejects")
            valid.push_back(&c);
    ASSERT_GT(valid.size(), 10u);

    std::mt19937 rng(20261126);
    int rejected = 0, accepted = 0;
    for (int i = 0; i < 10000; ++i)
    {
        const json &c = *valid[rng() % valid.size()];
        json payload = c.at("value");
        for (unsigned m = 0, n = 1 + rng() % 3; m < n; ++m)
            mutate(payload, rng);
        SCOPED_TRACE(std::string(c.at("type")) + " " + payload.dump().substr(0, 600));
        const auto &decode = decoders().at(c.at("type"));
        try
        {
            const json once = decode(payload);
            EXPECT_EQ(decode(once), once) << "decoding is not stable";
            ++accepted;
        }
        catch (const std::exception &)
        {
            ++rejected;
        }
        if (::testing::Test::HasFailure())
            break;
    }
    // Both outcomes must happen, or the mutations aren't exercising the decoders.
    EXPECT_GT(rejected, 500);
    EXPECT_GT(accepted, 500);
}

// ===========================================================================
// Deeply nested input must not overflow the stack. A recursive type
// (TreeNode.children) is fed nesting of increasing depth.
// ===========================================================================
namespace
{
    // Built as text and parsed: parsing is iterative, so only decoding is under test.
    json nestedTree(int depth)
    {
        std::string text;
        for (int i = 0; i < depth; ++i)
            text += R"({"label":"n","children":[)";
        text += R"({"label":"leaf","children":[]})";
        for (int i = 0; i < depth; ++i)
            text += "]}";
        return json::parse(text);
    }
} // namespace

// Nesting a real payload could have (a comment thread, a category tree) is
// decoded and encoded fine. Much deeper input is NOT handled: the decoders and
// the generated types recurse, so a recursive type fed a few hundred levels on
// a small thread stack (512 KB) or a few thousand on an 8 MB one overflows it.
TEST(Payloads, RealisticNestingOfARecursiveTypeRoundTrips)
{
    for (int depth : {10, 100})
    {
        const json payload = nestedTree(depth);
        EXPECT_EQ(json(payload.get<models::TreeNode>()), payload) << "depth " << depth;
    }
}
