#pragma once
// ===========================================================================
// Value equality for the gold-standard models.
// Deliberately kept out of cpp/include/models/*.hpp: those headers are the
// Phase 3 generator's oracle (cpp/tests/test_generator.cpp diffs generated
// output against them structurally), and the generator does not emit
// operator==. Needed by Phase 4's round-trip tests to assert
// `parseX(toJson(original)) == original`.
// ===========================================================================
#include "models/api_response.hpp"
#include "models/app_config.hpp"
#include "models/catalog.hpp"
#include "models/user_profile.hpp"

namespace models
{

    inline bool operator==(const Address &a, const Address &b)
    {
        return a.kind == b.kind && a.street == b.street && a.city == b.city &&
               a.postalCode == b.postalCode && a.country == b.country;
    }
    inline bool operator!=(const Address &a, const Address &b) { return !(a == b); }

    inline bool operator==(const UserProfile &a, const UserProfile &b)
    {
        return a.id == b.id && a.displayName == b.displayName && a.age == b.age &&
               a.verified == b.verified && a.tier == b.tier && a.roles == b.roles &&
               a.addresses == b.addresses && a.email == b.email &&
               a.createdAtEpoch == b.createdAtEpoch;
    }
    inline bool operator!=(const UserProfile &a, const UserProfile &b) { return !(a == b); }

    inline bool operator==(const ApiError &a, const ApiError &b)
    {
        return a.code == b.code && a.message == b.message;
    }
    inline bool operator!=(const ApiError &a, const ApiError &b) { return !(a == b); }

    inline bool operator==(const ApiItem &a, const ApiItem &b)
    {
        return a.id == b.id && a.score == b.score && a.pinned == b.pinned;
    }
    inline bool operator!=(const ApiItem &a, const ApiItem &b) { return !(a == b); }

    inline bool operator==(const ApiResponse &a, const ApiResponse &b)
    {
        return a.status == b.status && a.requestId == b.requestId && a.items == b.items &&
               a.total == b.total && a.elapsedMs == b.elapsedMs && a.error == b.error;
    }
    inline bool operator!=(const ApiResponse &a, const ApiResponse &b) { return !(a == b); }

    inline bool operator==(const FeatureFlags &a, const FeatureFlags &b)
    {
        return a.darkMode == b.darkMode && a.betaSearch == b.betaSearch;
    }
    inline bool operator!=(const FeatureFlags &a, const FeatureFlags &b) { return !(a == b); }

    inline bool operator==(const AppConfig &a, const AppConfig &b)
    {
        return a.appName == b.appName && a.buildNumber == b.buildNumber &&
               a.defaultLocale == b.defaultLocale && a.flags == b.flags &&
               a.supportedLocales == b.supportedLocales &&
               a.cacheTtlSeconds == b.cacheTtlSeconds &&
               a.telemetryEnabled == b.telemetryEnabled;
    }
    inline bool operator!=(const AppConfig &a, const AppConfig &b) { return !(a == b); }

    inline bool operator==(const Dimensions &a, const Dimensions &b)
    {
        return a.widthCm == b.widthCm && a.heightCm == b.heightCm && a.depthCm == b.depthCm;
    }
    inline bool operator!=(const Dimensions &a, const Dimensions &b) { return !(a == b); }

    inline bool operator==(const Product &a, const Product &b)
    {
        return a.sku == b.sku && a.name == b.name && a.dimensions == b.dimensions &&
               a.zones == b.zones && a.discountPct == b.discountPct;
    }
    inline bool operator!=(const Product &a, const Product &b) { return !(a == b); }

    inline bool operator==(const Catalog &a, const Catalog &b)
    {
        return a.catalogId == b.catalogId && a.products == b.products &&
               a.stockBySku == b.stockBySku && a.zoneCapacity == b.zoneCapacity &&
               a.featuredSkus == b.featuredSkus;
    }
    inline bool operator!=(const Catalog &a, const Catalog &b) { return !(a == b); }

} // namespace models
