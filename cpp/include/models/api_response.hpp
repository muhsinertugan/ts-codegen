#pragma once
// ===========================================================================
// Canonical C++17 counterpart of ts/src/models/api-response.ts.
// This is the GOLD-STANDARD output the Phase 3 generator must reproduce,
// including the Phase 4 nlohmann::json to_json/from_json helpers below.
// ===========================================================================
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <vector>

namespace models
{

    enum class ResponseStatus
    {
        Ok,
        Error
    };

    NLOHMANN_JSON_SERIALIZE_ENUM(ResponseStatus, {
        {ResponseStatus::Ok, "ok"},
        {ResponseStatus::Error, "error"},
    })

    struct ApiError
    {
        double code{0};
        std::string message;
    };

    inline void to_json(nlohmann::json &j, const ApiError &v)
    {
        j = nlohmann::json::object();
        j["code"] = v.code;
        j["message"] = v.message;
    }

    inline void from_json(const nlohmann::json &j, ApiError &v)
    {
        j.at("code").get_to(v.code);
        j.at("message").get_to(v.message);
    }

    struct ApiItem
    {
        std::string id;
        double score{0};
        bool pinned{false};
    };

    inline void to_json(nlohmann::json &j, const ApiItem &v)
    {
        j = nlohmann::json::object();
        j["id"] = v.id;
        j["score"] = v.score;
        j["pinned"] = v.pinned;
    }

    inline void from_json(const nlohmann::json &j, ApiItem &v)
    {
        j.at("id").get_to(v.id);
        j.at("score").get_to(v.score);
        j.at("pinned").get_to(v.pinned);
    }

    struct ApiResponse
    {
        ResponseStatus status{ResponseStatus::Ok};
        std::string requestId;
        std::vector<ApiItem> items;
        double total{0};
        double elapsedMs{0};
        std::optional<ApiError> error;
    };

    inline void to_json(nlohmann::json &j, const ApiResponse &v)
    {
        j = nlohmann::json::object();
        j["status"] = v.status;
        j["requestId"] = v.requestId;
        j["items"] = v.items;
        j["total"] = v.total;
        j["elapsedMs"] = v.elapsedMs;
        if (v.error.has_value())
            j["error"] = *v.error;
    }

    inline void from_json(const nlohmann::json &j, ApiResponse &v)
    {
        j.at("status").get_to(v.status);
        j.at("requestId").get_to(v.requestId);
        j.at("items").get_to(v.items);
        j.at("total").get_to(v.total);
        j.at("elapsedMs").get_to(v.elapsedMs);
        if (j.contains("error") && !j.at("error").is_null())
            v.error = j.at("error").get<ApiError>();
        else
            v.error = std::nullopt;
    }

} // namespace models
