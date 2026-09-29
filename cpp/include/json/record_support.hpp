#pragma once
// ===========================================================================
// Phase 4 — Record<K, V> JSON object support for non-string keys.
// nlohmann::json only treats a map as a JSON *object* when its key type
// converts to std::string; for any other key (our `number` -> double, or an
// enum) it silently falls back to serializing an array of [key, value]
// pairs instead — which is not what a TS/JS Record<K, V> looks like on the
// wire (a plain object). The generated to_json/from_json for such a field
// (see cpp/src/generator/emitter.cpp) calls these helpers instead of
// delegating straight to nlohmann. A string-keyed Record doesn't need this:
// nlohmann already produces/reads a real object for it.
// ===========================================================================
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <unordered_map>

namespace record_support
{

    // JS's Number -> property-key coercion renders a whole number without a
    // decimal point ("1", not "1.0"), so a numeric Record key matches what
    // the TS side actually sends.
    inline std::string numberKeyToWire(double key)
    {
        if (key == static_cast<long long>(key))
            return std::to_string(static_cast<long long>(key));
        return nlohmann::json(key).dump();
    }

    template <typename V>
    nlohmann::json toJsonObject(const std::unordered_map<double, V> &m)
    {
        nlohmann::json j = nlohmann::json::object();
        for (const auto &[key, value] : m)
            j[numberKeyToWire(key)] = value;
        return j;
    }

    template <typename V>
    std::unordered_map<double, V> numberKeyedFromJson(const nlohmann::json &j)
    {
        std::unordered_map<double, V> out;
        for (const auto &item : j.items())
            out.emplace(std::stod(item.key()), item.value().template get<V>());
        return out;
    }

    // Enum keys reuse the enum's own to_json (NLOHMANN_JSON_SERIALIZE_ENUM)
    // for the wire string, so the key matches whatever wire value that enum
    // already uses everywhere else.
    template <typename K, typename V>
    nlohmann::json toJsonObject(const std::map<K, V> &m)
    {
        nlohmann::json j = nlohmann::json::object();
        for (const auto &[key, value] : m)
            j[nlohmann::json(key).template get<std::string>()] = value;
        return j;
    }

    template <typename K, typename V>
    std::map<K, V> enumKeyedFromJson(const nlohmann::json &j)
    {
        std::map<K, V> out;
        for (const auto &item : j.items())
            out.emplace(nlohmann::json(item.key()).template get<K>(), item.value().template get<V>());
        return out;
    }

} // namespace record_support
