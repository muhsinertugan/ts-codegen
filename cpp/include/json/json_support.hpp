#pragma once
// ===========================================================================
// nlohmann::json conversions for the container types generated models use
// that nlohmann doesn't handle itself (or handles differently from JS):
//   std::optional<T>          null <-> std::nullopt
//   std::map<Enum, V>         a JSON object keyed by the enum's wire value
//   std::unordered_map<double, V>
//                             a JSON object keyed by the number's JS string
//                             (nlohmann would write either map as an array
//                             of [key, value] pairs — not what JS sends)
//   support::Box<T>           transparent: the T itself
//   support::Tuple<Ts...>     a fixed-length JSON array
// As serializers (not per-field helpers), they work at any nesting depth:
// Record<Enum, V>[], (T | null)[], [number, number][], ...
// (Phase E: replaces record_support.hpp.)
// ===========================================================================
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_map>

#include <nlohmann/json.hpp>

#include "support/value_types.hpp"

namespace models::json_support
{

    // JS's Number -> property-key coercion: whole numbers without ".0".
    inline std::string numberKeyToWire(double key)
    {
        if (std::isnan(key))
            return "NaN";
        if (std::isinf(key))
            return key > 0 ? "Infinity" : "-Infinity";
        // The range check (2^63) is what keeps the cast defined: converting a
        // double that doesn't fit in a long long is undefined behaviour.
        if (std::floor(key) == key && std::fabs(key) < 9223372036854775808.0)
            return std::to_string(static_cast<long long>(key));
        return nlohmann::json(key).dump();
    }

    // The reverse: the whole key must be a number. ("12abc" is a string key
    // that doesn't belong in a Record<number, V>, not the number 12.)
    inline double numberKeyFromWire(const std::string &key)
    {
        char *end = nullptr;
        const double value = std::strtod(key.c_str(), &end);
        if (key.empty() || *end != '\0')
            throw std::invalid_argument("expected a number as the Record key, got \"" + key + "\"");
        return value;
    }

    // An enum key is its wire value: the literal for string members, the
    // number's text for numeric ones ("5").
    template <typename K>
    std::string enumKeyToWire(const K &key)
    {
        const nlohmann::json wire = key;
        return wire.is_string() ? wire.template get<std::string>() : wire.dump();
    }

    // Tries the key as a string member first; a numeric member's key is the
    // number's text, so on no match it is parsed as a number.
    template <typename K>
    K enumKeyFromWire(const std::string &key)
    {
        try
        {
            return nlohmann::json(key).get<K>();
        }
        catch (const std::invalid_argument &)
        {
            const nlohmann::json number = nlohmann::json::parse(key, nullptr, false);
            if (number.is_discarded() || !number.is_number())
                throw;
            return number.get<K>();
        }
    }

} // namespace models::json_support

namespace nlohmann
{

    template <typename T>
    struct adl_serializer<std::optional<T>>
    {
        static void to_json(json &j, const std::optional<T> &v)
        {
            if (v)
                j = *v;
            else
                j = nullptr;
        }

        static void from_json(const json &j, std::optional<T> &v)
        {
            if (j.is_null())
                v = std::nullopt;
            else
                v = j.get<T>();
        }
    };

    template <typename K, typename V>
    struct adl_serializer<std::map<K, V>, std::enable_if_t<std::is_enum_v<K>>>
    {
        static void to_json(json &j, const std::map<K, V> &m)
        {
            j = json::object();
            for (const auto &[key, value] : m)
                j[models::json_support::enumKeyToWire(key)] = value;
        }

        static void from_json(const json &j, std::map<K, V> &m)
        {
            if (!j.is_object())
                throw std::invalid_argument("expected an object (Record), got " + std::string(j.type_name()));
            m.clear();
            for (const auto &item : j.items())
                m.emplace(models::json_support::enumKeyFromWire<K>(item.key()), item.value().template get<V>());
        }
    };

    template <typename V>
    struct adl_serializer<std::unordered_map<double, V>>
    {
        static void to_json(json &j, const std::unordered_map<double, V> &m)
        {
            j = json::object();
            for (const auto &[key, value] : m)
                j[models::json_support::numberKeyToWire(key)] = value;
        }

        static void from_json(const json &j, std::unordered_map<double, V> &m)
        {
            if (!j.is_object())
                throw std::invalid_argument("expected an object (Record), got " + std::string(j.type_name()));
            m.clear();
            for (const auto &item : j.items())
                m.emplace(models::json_support::numberKeyFromWire(item.key()), item.value().template get<V>());
        }
    };

    template <typename T>
    struct adl_serializer<models::support::Box<T>>
    {
        static void to_json(json &j, const models::support::Box<T> &v) { j = *v; }
        static void from_json(const json &j, models::support::Box<T> &v) { v = models::support::Box<T>(j.get<T>()); }
    };

    template <typename... Ts>
    struct adl_serializer<models::support::Tuple<Ts...>>
    {
        static void to_json(json &j, const models::support::Tuple<Ts...> &v)
        {
            j = static_cast<const std::tuple<Ts...> &>(v);
        }

        static void from_json(const json &j, models::support::Tuple<Ts...> &v)
        {
            if (!j.is_array() || j.size() != sizeof...(Ts))
                throw std::invalid_argument("expected an array of " + std::to_string(sizeof...(Ts)) + " elements (tuple)");
            static_cast<std::tuple<Ts...> &>(v) = j.get<std::tuple<Ts...>>();
        }
    };

} // namespace nlohmann
