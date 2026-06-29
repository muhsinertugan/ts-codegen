#pragma once
// ===========================================================================
// Canonical C++17 counterpart of ts/src/models/user-profile.ts.
// This is the GOLD-STANDARD output the Phase 3 generator must reproduce.
//   string  -> std::string   number -> double   boolean -> bool
//   enum    -> enum class     T[]   -> std::vector<T>   x? -> std::optional<T>
// ===========================================================================
#include <cstdint>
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
    enum class AddressKind
    {
        Home,
        Work,
        Billing
    };

    struct Address
    {
        AddressKind kind{AddressKind::Home};
        std::string street;
        std::string city;
        std::string postalCode;
        std::string country;
    };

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

} // namespace models
