#pragma once
// ===========================================================================
// Canonical C++17 counterpart of ts/src/models/catalog.ts.
// This is the GOLD-STANDARD output the Phase 3 generator must reproduce,
// including the Phase 4 nlohmann::json to_json/from_json helpers below.
// A deliberately more complex model than the original three: three levels of
// struct nesting (Catalog -> Product -> Dimensions), an array of enum
// values, an optional field on a non-top-level struct, an optional array,
// and both forms of Record<K, V> (string-keyed and enum-keyed — the latter
// needs cpp/include/json/record_support.hpp).
// ===========================================================================
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "json/record_support.hpp"

namespace models
{

    enum class StockZone
    {
        Front,
        Back,
        Overflow
    };

    NLOHMANN_JSON_SERIALIZE_ENUM(StockZone, {
        {StockZone::Front, "front"},
        {StockZone::Back, "back"},
        {StockZone::Overflow, "overflow"},
    })

    struct Dimensions
    {
        double widthCm{0};
        double heightCm{0};
        double depthCm{0};
    };

    inline void to_json(nlohmann::json &j, const Dimensions &v)
    {
        j = nlohmann::json::object();
        j["widthCm"] = v.widthCm;
        j["heightCm"] = v.heightCm;
        j["depthCm"] = v.depthCm;
    }

    inline void from_json(const nlohmann::json &j, Dimensions &v)
    {
        j.at("widthCm").get_to(v.widthCm);
        j.at("heightCm").get_to(v.heightCm);
        j.at("depthCm").get_to(v.depthCm);
    }

    struct Product
    {
        std::string sku;
        std::string name;
        Dimensions dimensions;
        std::vector<StockZone> zones;
        std::optional<double> discountPct;
    };

    inline void to_json(nlohmann::json &j, const Product &v)
    {
        j = nlohmann::json::object();
        j["sku"] = v.sku;
        j["name"] = v.name;
        j["dimensions"] = v.dimensions;
        j["zones"] = v.zones;
        if (v.discountPct.has_value())
            j["discountPct"] = *v.discountPct;
    }

    inline void from_json(const nlohmann::json &j, Product &v)
    {
        j.at("sku").get_to(v.sku);
        j.at("name").get_to(v.name);
        j.at("dimensions").get_to(v.dimensions);
        j.at("zones").get_to(v.zones);
        if (j.contains("discountPct") && !j.at("discountPct").is_null())
            v.discountPct = j.at("discountPct").get<double>();
        else
            v.discountPct = std::nullopt;
    }

    struct Catalog
    {
        std::string catalogId;
        std::vector<Product> products;
        std::unordered_map<std::string, double> stockBySku;
        std::map<StockZone, double> zoneCapacity;
        std::optional<std::vector<std::string>> featuredSkus;
    };

    inline void to_json(nlohmann::json &j, const Catalog &v)
    {
        j = nlohmann::json::object();
        j["catalogId"] = v.catalogId;
        j["products"] = v.products;
        j["stockBySku"] = v.stockBySku;
        j["zoneCapacity"] = record_support::toJsonObject(v.zoneCapacity);
        if (v.featuredSkus.has_value())
            j["featuredSkus"] = *v.featuredSkus;
    }

    inline void from_json(const nlohmann::json &j, Catalog &v)
    {
        j.at("catalogId").get_to(v.catalogId);
        j.at("products").get_to(v.products);
        j.at("stockBySku").get_to(v.stockBySku);
        v.zoneCapacity = record_support::enumKeyedFromJson<StockZone, double>(j.at("zoneCapacity"));
        if (j.contains("featuredSkus") && !j.at("featuredSkus").is_null())
            v.featuredSkus = j.at("featuredSkus").get<std::vector<std::string>>();
        else
            v.featuredSkus = std::nullopt;
    }

} // namespace models
