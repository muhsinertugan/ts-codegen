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
//   support::Tuple<Ts...>     a JSON array (Opt / Rest elements: variable length)
// As serializers (not per-field helpers), they work at any nesting depth:
// Record<Enum, V>[], (T | null)[], [number, number][], ...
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

    // Integer brands: a JSON number that is a whole number in range.
    template <typename I>
    struct adl_serializer<models::support::Int<I>>
    {
        static void to_json(json &j, const models::support::Int<I> &v) { j = v.value(); }
        static void from_json(const json &j, models::support::Int<I> &v)
        {
            if (!j.is_number())
                throw std::invalid_argument(std::string("expected an integer, got ") + j.type_name());
            const double d = j.get<double>();
            if (!models::support::Int<I>::fits(d))
                throw std::invalid_argument("expected an integer between " + models::json_support::numberKeyToWire(models::support::Int<I>::min) +
                                            " and " + models::json_support::numberKeyToWire(models::support::Int<I>::max) + ", got " + j.dump());
            v = models::support::Int<I>(static_cast<I>(d));
        }
    };

    template <typename T>
    struct adl_serializer<models::support::Box<T>>
    {
        static void to_json(json &j, const models::support::Box<T> &v) { j = *v; }
        static void from_json(const json &j, models::support::Box<T> &v) { v = models::support::Box<T>(j.get<T>()); }
    };

    // A tuple is a JSON array. With optional (support::Opt) or rest
    // (support::Rest) elements its length varies: a missing or null optional
    // element is empty, trailing empty ones are left off when writing, and a
    // rest element takes the rest of the array.
    template <typename... Ts>
    struct adl_serializer<models::support::Tuple<Ts...>>
    {
        using Shape = models::support::TupleShape<Ts...>;

        static void to_json(json &j, const models::support::Tuple<Ts...> &v)
        {
            if constexpr (Shape::fixed)
                j = static_cast<const std::tuple<Ts...> &>(v);
            else
            {
                j = json::array();
                std::size_t keep = 0; // length up to the last element that has a value
                std::apply([&](const auto &...e) { (put(j, keep, e), ...); }, static_cast<const std::tuple<Ts...> &>(v));
                j.erase(j.begin() + static_cast<std::ptrdiff_t>(keep), j.end());
            }
        }

        static void from_json(const json &j, models::support::Tuple<Ts...> &v)
        {
            if constexpr (Shape::fixed)
            {
                if (!j.is_array() || j.size() != sizeof...(Ts))
                    throw std::invalid_argument("expected an array of " + std::to_string(sizeof...(Ts)) + " elements (tuple)");
                static_cast<std::tuple<Ts...> &>(v) = j.get<std::tuple<Ts...>>();
            }
            else
            {
                if (!j.is_array() || j.size() < Shape::required || (!Shape::hasRest && j.size() > Shape::size))
                    throw std::invalid_argument("expected an array of " + bounds() + " elements (tuple)");
                std::size_t i = 0;
                std::apply([&](auto &...e) { (take(j, i, e), ...); }, static_cast<std::tuple<Ts...> &>(v));
            }
        }

    private:
        static std::string bounds()
        {
            if (Shape::hasRest)
                return "at least " + std::to_string(Shape::required);
            return std::to_string(Shape::required) + " to " + std::to_string(Shape::size);
        }

        template <typename T>
        static void put(json &j, std::size_t &keep, const T &e)
        {
            j.push_back(e);
            keep = j.size();
        }
        template <typename T>
        static void put(json &j, std::size_t &keep, const models::support::Opt<T> &e)
        {
            j.push_back(e ? json(*e) : json(nullptr));
            if (e)
                keep = j.size();
        }
        template <typename T>
        static void put(json &j, std::size_t &keep, const models::support::Rest<T> &e)
        {
            for (const T &x : e)
                j.push_back(x);
            if (!e.empty())
                keep = j.size();
        }

        template <typename T>
        static void take(const json &j, std::size_t &i, T &e)
        {
            j.at(i++).get_to(e);
        }
        template <typename T>
        static void take(const json &j, std::size_t &i, models::support::Opt<T> &e)
        {
            e.reset();
            if (i < j.size() && !j[i].is_null())
                e.emplace(j[i].template get<T>());
            ++i;
        }
        template <typename T>
        static void take(const json &j, std::size_t &i, models::support::Rest<T> &e)
        {
            e.clear();
            for (; i < j.size(); ++i)
                e.push_back(j[i].template get<T>());
        }
    };

} // namespace nlohmann
