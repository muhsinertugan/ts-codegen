#pragma once
// ===========================================================================
// Phase D/E — runtime support for the generated <model>.bridging.hpp files.
// The JSI-side twin of json/json_support.hpp: what to_json/from_json do
// against nlohmann::json, Bridging<T> does against jsi::Value, so a C++
// TurboModule method can take/return models::X directly and RN's own
// bridging::callFromJs converts it (no ReadableMap/NSDictionary, no parsing).
//
// React Native already bridges std::string, double, bool, std::vector,
// std::optional and string-keyed maps. This adds the rest the models use:
//   std::map<Enum, V> / std::unordered_map<double, V>  (Record with enum/number keys)
//   support::Box<T>, support::Tuple<Ts...>, nlohmann::json (any / unknown)
// plus the helpers generated struct conversions call (field paths in errors,
// required/optional fields, literal-typed fields).
//
// Needs only jsi + react/bridging/Base.h (no folly), and C++20 like the rest
// of React Native. Never included by the plain model headers.
// ===========================================================================
#include <jsi/jsi.h>
#include <react/bridging/Base.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>

#include <nlohmann/json.hpp>

#include "support/value_types.hpp"

namespace models::bridging_support
{
    namespace jsi = facebook::jsi;
    using facebook::react::Bridging;
    using facebook::react::CallInvoker;

    // Runs one field's conversion and prefixes any JS error with "Model.field: ",
    // so a bad value deep in a payload reads as a path:
    //   "Catalog.products: Product.sku: required field is missing"
    template <typename F>
    auto field(jsi::Runtime &rt, const char *model, const char *name, F &&convert) -> decltype(convert())
    {
        try
        {
            return convert();
        }
        catch (const jsi::JSError &e)
        {
            throw jsi::JSError(rt, std::string(model) + "." + name + ": " + e.getMessage());
        }
    }

    // A required TS field that is missing (undefined) is an error, not a
    // default-constructed C++ value. `null` is left to the field's own
    // Bridging, which rejects it for every non-nullable type.
    inline jsi::Value required(jsi::Runtime &rt, const jsi::Object &obj, const char *name)
    {
        auto v = obj.getProperty(rt, name);
        if (v.isUndefined())
            throw jsi::JSError(rt, "required field is missing");
        return v;
    }

    // An optional field (x?: T) is "no value" when absent, undefined or null.
    inline std::optional<jsi::Value> present(jsi::Runtime &rt, const jsi::Object &obj, const char *name)
    {
        auto v = obj.getProperty(rt, name);
        if (v.isUndefined() || v.isNull())
            return std::nullopt;
        return v;
    }

    // Literal-typed fields (`kind: "circle"`) must carry exactly that value.
    inline void expectString(jsi::Runtime &rt, const jsi::Value &v, const char *expected)
    {
        if (!v.isString() || v.getString(rt).utf8(rt) != expected)
            throw jsi::JSError(rt, std::string("expected \"") + expected + "\", got " + v.toString(rt).utf8(rt));
    }

    inline void expectNumber(jsi::Runtime &rt, const jsi::Value &v, double expected)
    {
        if (!v.isNumber() || v.getNumber() != expected)
            throw jsi::JSError(rt, "expected " + jsi::Value(expected).toString(rt).utf8(rt) + ", got " + v.toString(rt).utf8(rt));
    }

    inline void expectBool(jsi::Runtime &rt, const jsi::Value &v, bool expected)
    {
        if (!v.isBool() || v.getBool() != expected)
            throw jsi::JSError(rt, std::string("expected ") + (expected ? "true" : "false") + ", got " + v.toString(rt).utf8(rt));
    }

    // --- Record<K, V> property names ---------------------------------------
    // JS property names are always strings; a numeric key is its number's JS
    // string form ("0", "1.5"), produced by the engine itself so it matches.
    inline std::string numberToKey(jsi::Runtime &rt, double d)
    {
        return jsi::Value(d).toString(rt).utf8(rt);
    }

    inline std::optional<double> keyAsNumber(const std::string &key)
    {
        char *end = nullptr;
        const double d = std::strtod(key.c_str(), &end);
        if (key.empty() || *end != '\0')
            return std::nullopt;
        return d;
    }

    // Enum keys use the enum's own wire value, exactly as it appears elsewhere.
    template <typename K>
    std::string enumToKey(jsi::Runtime &rt, K key)
    {
        auto wire = Bridging<K>::toJs(rt, key);
        return wire.isString() ? wire.getString(rt).utf8(rt) : numberToKey(rt, wire.getNumber());
    }

    // Visits every own enumerable property of a plain JS object.
    template <typename F>
    void forEachProperty(jsi::Runtime &rt, const jsi::Object &obj, F &&f)
    {
        auto names = obj.getPropertyNames(rt);
        const size_t n = names.size(rt);
        for (size_t i = 0; i < n; ++i)
        {
            auto name = names.getValueAtIndex(rt, i).getString(rt);
            f(name.utf8(rt), obj.getProperty(rt, name));
        }
    }

} // namespace models::bridging_support

namespace facebook::react
{

    template <typename K, typename V>
    struct Bridging<std::map<K, V>, std::enable_if_t<std::is_enum_v<K>>>
    {
        static std::map<K, V> fromJs(jsi::Runtime &rt, const jsi::Object &value, const std::shared_ptr<CallInvoker> &jsInvoker)
        {
            std::map<K, V> out;
            models::bridging_support::forEachProperty(rt, value, [&](const std::string &key, jsi::Value item)
                                                      { out.emplace(Bridging<K>::fromKey(rt, key),
                                                                    bridging::fromJs<V>(rt, std::move(item), jsInvoker)); });
            return out;
        }

        static jsi::Object toJs(jsi::Runtime &rt, const std::map<K, V> &value, const std::shared_ptr<CallInvoker> &jsInvoker)
        {
            jsi::Object out(rt);
            for (const auto &[key, item] : value)
                out.setProperty(rt, jsi::PropNameID::forUtf8(rt, models::bridging_support::enumToKey(rt, key)),
                                bridging::toJs(rt, item, jsInvoker));
            return out;
        }
    };

    template <typename V>
    struct Bridging<std::unordered_map<double, V>>
    {
        static std::unordered_map<double, V> fromJs(jsi::Runtime &rt, const jsi::Object &value,
                                                    const std::shared_ptr<CallInvoker> &jsInvoker)
        {
            std::unordered_map<double, V> out;
            models::bridging_support::forEachProperty(rt, value, [&](const std::string &key, jsi::Value item)
                                                      {
                                                          const auto number = models::bridging_support::keyAsNumber(key);
                                                          if (!number)
                                                              throw jsi::JSError(rt, "Record key \"" + key + "\" is not a number");
                                                          out.emplace(*number, bridging::fromJs<V>(rt, std::move(item), jsInvoker)); });
            return out;
        }

        static jsi::Object toJs(jsi::Runtime &rt, const std::unordered_map<double, V> &value,
                                const std::shared_ptr<CallInvoker> &jsInvoker)
        {
            jsi::Object out(rt);
            for (const auto &[key, item] : value)
                out.setProperty(rt, jsi::PropNameID::forUtf8(rt, models::bridging_support::numberToKey(rt, key)),
                                bridging::toJs(rt, item, jsInvoker));
            return out;
        }
    };

    template <typename T>
    struct Bridging<models::support::Box<T>>
    {
        static models::support::Box<T> fromJs(jsi::Runtime &rt, const jsi::Value &value,
                                              const std::shared_ptr<CallInvoker> &jsInvoker)
        {
            return models::support::Box<T>(bridging::fromJs<T>(rt, value, jsInvoker));
        }

        static jsi::Value toJs(jsi::Runtime &rt, const models::support::Box<T> &value,
                               const std::shared_ptr<CallInvoker> &jsInvoker)
        {
            return bridging::toJs(rt, *value, jsInvoker);
        }
    };

    template <typename... Ts>
    struct Bridging<models::support::Tuple<Ts...>>
    {
        static models::support::Tuple<Ts...> fromJs(jsi::Runtime &rt, const jsi::Array &value,
                                                    const std::shared_ptr<CallInvoker> &jsInvoker)
        {
            if (value.length(rt) != sizeof...(Ts))
                throw jsi::JSError(rt, "expected an array of " + std::to_string(sizeof...(Ts)) + " elements (tuple)");
            return fromJs(rt, value, jsInvoker, std::index_sequence_for<Ts...>{});
        }

        static jsi::Array toJs(jsi::Runtime &rt, const models::support::Tuple<Ts...> &value,
                               const std::shared_ptr<CallInvoker> &jsInvoker)
        {
            return toJs(rt, value, jsInvoker, std::index_sequence_for<Ts...>{});
        }

    private:
        template <std::size_t... I>
        static models::support::Tuple<Ts...> fromJs(jsi::Runtime &rt, const jsi::Array &value,
                                                    const std::shared_ptr<CallInvoker> &jsInvoker, std::index_sequence<I...>)
        {
            return models::support::Tuple<Ts...>(bridging::fromJs<Ts>(rt, value.getValueAtIndex(rt, I), jsInvoker)...);
        }

        template <std::size_t... I>
        static jsi::Array toJs(jsi::Runtime &rt, const models::support::Tuple<Ts...> &value,
                               const std::shared_ptr<CallInvoker> &jsInvoker, std::index_sequence<I...>)
        {
            return jsi::Array::createWithElements(rt, bridging::toJs(rt, std::get<I>(value), jsInvoker)...);
        }
    };

    // any / unknown / object: an arbitrary JSON-shaped JS value.
    template <>
    struct Bridging<nlohmann::json>
    {
        static nlohmann::json fromJs(jsi::Runtime &rt, const jsi::Value &value)
        {
            if (value.isUndefined() || value.isNull())
                return nullptr;
            if (value.isBool())
                return value.getBool();
            if (value.isNumber())
            {
                const double d = value.getNumber();
                if (std::isfinite(d) && std::floor(d) == d && std::fabs(d) < 9007199254740992.0)
                    return static_cast<std::int64_t>(d);
                return d;
            }
            if (value.isString())
                return value.getString(rt).utf8(rt);
            if (!value.isObject())
                throw jsi::JSError(rt, "value can't be represented as JSON: " + value.toString(rt).utf8(rt));
            const jsi::Object obj = value.getObject(rt);
            if (obj.isFunction(rt))
                throw jsi::JSError(rt, "a function can't be represented as JSON");
            if (obj.isArray(rt))
            {
                const jsi::Array arr = obj.getArray(rt);
                nlohmann::json out = nlohmann::json::array();
                const size_t n = arr.size(rt);
                for (size_t i = 0; i < n; ++i)
                    out.push_back(fromJs(rt, arr.getValueAtIndex(rt, i)));
                return out;
            }
            nlohmann::json out = nlohmann::json::object();
            models::bridging_support::forEachProperty(rt, obj, [&](const std::string &key, jsi::Value item)
                                                      {
                                                          if (!item.isUndefined())
                                                              out[key] = fromJs(rt, item); });
            return out;
        }

        static jsi::Value toJs(jsi::Runtime &rt, const nlohmann::json &value)
        {
            switch (value.type())
            {
            case nlohmann::json::value_t::null:
            case nlohmann::json::value_t::discarded:
                return jsi::Value::null();
            case nlohmann::json::value_t::boolean:
                return jsi::Value(value.get<bool>());
            case nlohmann::json::value_t::number_integer:
            case nlohmann::json::value_t::number_unsigned:
            case nlohmann::json::value_t::number_float:
                return jsi::Value(value.get<double>());
            case nlohmann::json::value_t::string:
                return jsi::String::createFromUtf8(rt, value.get_ref<const std::string &>());
            case nlohmann::json::value_t::array:
            {
                jsi::Array arr(rt, value.size());
                for (size_t i = 0; i < value.size(); ++i)
                    arr.setValueAtIndex(rt, i, toJs(rt, value[i]));
                return arr;
            }
            case nlohmann::json::value_t::object:
            {
                jsi::Object obj(rt);
                for (const auto &item : value.items())
                    obj.setProperty(rt, jsi::PropNameID::forUtf8(rt, item.key()), toJs(rt, item.value()));
                return obj;
            }
            case nlohmann::json::value_t::binary:
                break;
            }
            throw jsi::JSError(rt, "binary JSON values can't be sent to JS");
        }
    };

} // namespace facebook::react
