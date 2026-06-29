#pragma once
// ===========================================================================
// Canonical C++17 counterpart of ts/src/models/app-config.ts.
// ===========================================================================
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

} // namespace models
