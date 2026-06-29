#pragma once
// ===========================================================================
// Canonical C++17 counterpart of ts/src/models/api-response.ts.
// ===========================================================================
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

    struct ApiError
    {
        double code{0};
        std::string message;
    };

    struct ApiItem
    {
        std::string id;
        double score{0};
        bool pinned{false};
    };

    struct ApiResponse
    {
        ResponseStatus status{ResponseStatus::Ok};
        std::string requestId;
        std::vector<ApiItem> items;
        double total{0};
        double elapsedMs{0};
        std::optional<ApiError> error;
    };

} // namespace models
