#pragma once
// ===========================================================================
// Canonical C++17 counterpart of ts/src/models/user-profile.ts.
// This is the GOLD-STANDARD output the Phase 3 generator must reproduce,
// including the Phase 4 nlohmann::json to_json/from_json helpers below.
//   string  -> std::string   number -> double   boolean -> bool
//   enum    -> enum class     T[]   -> std::vector<T>   x? -> std::optional<T>
// ===========================================================================
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <vector>

namespace models
{

    enum class AccountTier
    {
        Free,
        Pro,
        Enterprise
    };

    NLOHMANN_JSON_SERIALIZE_ENUM(AccountTier, {
        {AccountTier::Free, "free"},
        {AccountTier::Pro, "pro"},
        {AccountTier::Enterprise, "enterprise"},
    })

    enum class AddressKind
    {
        Home,
        Work,
        Billing
    };

    NLOHMANN_JSON_SERIALIZE_ENUM(AddressKind, {
        {AddressKind::Home, "home"},
        {AddressKind::Work, "work"},
        {AddressKind::Billing, "billing"},
    })

    struct Address
    {
        AddressKind kind{AddressKind::Home};
        std::string street;
        std::string city;
        std::string postalCode;
        std::string country;
    };

    inline void to_json(nlohmann::json &j, const Address &v)
    {
        j = nlohmann::json::object();
        j["kind"] = v.kind;
        j["street"] = v.street;
        j["city"] = v.city;
        j["postalCode"] = v.postalCode;
        j["country"] = v.country;
    }

    inline void from_json(const nlohmann::json &j, Address &v)
    {
        j.at("kind").get_to(v.kind);
        j.at("street").get_to(v.street);
        j.at("city").get_to(v.city);
        j.at("postalCode").get_to(v.postalCode);
        j.at("country").get_to(v.country);
    }

    struct UserProfile
    {
        std::string id;
        std::string displayName;
        double age{0};
        bool verified{false};
        AccountTier tier{AccountTier::Free};
        std::vector<std::string> roles;
        std::vector<Address> addresses;
        std::optional<std::string> email;
        double createdAtEpoch{0};
    };

    inline void to_json(nlohmann::json &j, const UserProfile &v)
    {
        j = nlohmann::json::object();
        j["id"] = v.id;
        j["displayName"] = v.displayName;
        j["age"] = v.age;
        j["verified"] = v.verified;
        j["tier"] = v.tier;
        j["roles"] = v.roles;
        j["addresses"] = v.addresses;
        if (v.email.has_value())
            j["email"] = *v.email;
        j["createdAtEpoch"] = v.createdAtEpoch;
    }

    inline void from_json(const nlohmann::json &j, UserProfile &v)
    {
        j.at("id").get_to(v.id);
        j.at("displayName").get_to(v.displayName);
        j.at("age").get_to(v.age);
        j.at("verified").get_to(v.verified);
        j.at("tier").get_to(v.tier);
        j.at("roles").get_to(v.roles);
        j.at("addresses").get_to(v.addresses);
        if (j.contains("email") && !j.at("email").is_null())
            v.email = j.at("email").get<std::string>();
        else
            v.email = std::nullopt;
        j.at("createdAtEpoch").get_to(v.createdAtEpoch);
    }

} // namespace models
