#pragma once
// ===========================================================================
// Canonical C++17 counterpart of ts/src/models/app-config.ts.
// This is the GOLD-STANDARD output the Phase 3 generator must reproduce,
// including the Phase 4 nlohmann::json to_json/from_json helpers below.
// ===========================================================================
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <vector>

namespace models
{

    struct FeatureFlags
    {
        bool darkMode{false};
        bool betaSearch{false};
    };

    inline void to_json(nlohmann::json &j, const FeatureFlags &v)
    {
        j = nlohmann::json::object();
        j["darkMode"] = v.darkMode;
        j["betaSearch"] = v.betaSearch;
    }

    inline void from_json(const nlohmann::json &j, FeatureFlags &v)
    {
        j.at("darkMode").get_to(v.darkMode);
        j.at("betaSearch").get_to(v.betaSearch);
    }

    struct AppConfig
    {
        std::string appName;
        double buildNumber{0};
        std::string defaultLocale;
        FeatureFlags flags;
        std::vector<std::string> supportedLocales;
        std::optional<double> cacheTtlSeconds;
        bool telemetryEnabled{false};
    };

    inline void to_json(nlohmann::json &j, const AppConfig &v)
    {
        j = nlohmann::json::object();
        j["appName"] = v.appName;
        j["buildNumber"] = v.buildNumber;
        j["defaultLocale"] = v.defaultLocale;
        j["flags"] = v.flags;
        j["supportedLocales"] = v.supportedLocales;
        if (v.cacheTtlSeconds.has_value())
            j["cacheTtlSeconds"] = *v.cacheTtlSeconds;
        j["telemetryEnabled"] = v.telemetryEnabled;
    }

    inline void from_json(const nlohmann::json &j, AppConfig &v)
    {
        j.at("appName").get_to(v.appName);
        j.at("buildNumber").get_to(v.buildNumber);
        j.at("defaultLocale").get_to(v.defaultLocale);
        j.at("flags").get_to(v.flags);
        j.at("supportedLocales").get_to(v.supportedLocales);
        if (j.contains("cacheTtlSeconds") && !j.at("cacheTtlSeconds").is_null())
            v.cacheTtlSeconds = j.at("cacheTtlSeconds").get<double>();
        else
            v.cacheTtlSeconds = std::nullopt;
        j.at("telemetryEnabled").get_to(v.telemetryEnabled);
    }

} // namespace models
