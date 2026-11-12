#include <gtest/gtest.h>

#include <optional>
#include <type_traits>

#include "generated/models/api_response.hpp"
#include "generated/models/app_config.hpp"
#include "generated/models/user_profile.hpp"

// Static checks: the TS subset maps to the exact C++ types in the contract.
static_assert(std::is_same_v<decltype(models::UserProfile::age), double>,
              "TS number must map to C++ double");
static_assert(std::is_same_v<decltype(models::UserProfile::verified), bool>,
              "TS boolean must map to C++ bool");
static_assert(std::is_same_v<decltype(models::UserProfile::roles),
                             std::vector<std::string>>,
              "TS string[] must map to std::vector<std::string>");
static_assert(std::is_same_v<decltype(models::UserProfile::email),
                             std::optional<std::string>>,
              "TS optional string must map to std::optional<std::string>");

TEST(Models, UserProfileMirrorsTs)
{
    models::UserProfile u;
    u.id = "u1";
    u.displayName = "Muhsin";
    u.age = 30;
    u.verified = true;
    u.tier = models::AccountTier::Pro;
    u.roles = {"admin", "dev"};
    u.addresses = {{models::AddressKind::Work, "1 Main", "Istanbul", "34000", "TR"}};
    EXPECT_FALSE(u.email.has_value());
    EXPECT_EQ(u.roles.size(), 2u);
    EXPECT_EQ(u.addresses[0].country, "TR");
}

TEST(Models, ApiResponseOptionalError)
{
    models::ApiResponse r;
    r.status = models::ResponseStatus::Ok;
    r.items = {{"a", 1.5, true}};
    r.total = 1;
    EXPECT_FALSE(r.error.has_value());
    EXPECT_TRUE(r.items[0].pinned);
}

TEST(Models, AppConfigOptionalTuning)
{
    models::AppConfig c;
    c.appName = "Acme";
    c.buildNumber = 2026;
    c.flags.darkMode = true;
    c.supportedLocales = {"tr-TR", "en-US"};
    EXPECT_FALSE(c.cacheTtlSeconds.has_value());
    c.cacheTtlSeconds = 60;
    EXPECT_EQ(c.cacheTtlSeconds.value_or(0), 60);
}
