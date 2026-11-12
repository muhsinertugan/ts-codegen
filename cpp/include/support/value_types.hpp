#pragma once
// ===========================================================================
// Small value types the generated models use (no JSON, no RN):
//   Box<T>      a heap-allocated T with value semantics (copying a Box copies
//               the T). Breaks recursive by-value cycles that C++ can't lay
//               out, e.g. `interface Node { parent?: Node }`.
//   Tuple<...>  a std::tuple for TS tuples ([number, number]); a distinct type
//               so it can get its own JSON / JSI conversions (RN's
//               Bridging<std::tuple> can only convert to JS, not from it).
//   Opt<T>      a tuple element that may be missing at the end (`[A, B?]`):
//               a std::optional, omitted from the array when empty.
//   Rest<T>     the rest of a tuple (`[A, ...B[]]`): a std::vector whose
//               elements continue the array.
//   Int32, Int64  integer brands of number (`number & { __brand: "int32" }`):
//               an integer that converts to and from std::int32_t / int64_t;
//               its own type so JSON / JSI reject 1.5 or 2^40 instead of
//               truncating them, as plain int conversions would.
// ===========================================================================
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace models::support
{

    template <typename T>
    class Box
    {
    public:
        Box() : ptr_(std::make_unique<T>()) {}
        Box(T value) : ptr_(std::make_unique<T>(std::move(value))) {} // implicit: `node.next = child;`
        Box(const Box &other) : ptr_(std::make_unique<T>(*other)) {}
        Box(Box &&other) noexcept = default; // a moved-from Box may only be assigned to or destroyed
        Box &operator=(const Box &other)
        {
            if (this != &other)
                ptr_ = std::make_unique<T>(*other);
            return *this;
        }
        Box &operator=(Box &&other) noexcept = default;
        ~Box() = default;

        T &operator*() { return *ptr_; }
        const T &operator*() const { return *ptr_; }
        T *operator->() { return ptr_.get(); }
        const T *operator->() const { return ptr_.get(); }

    private:
        std::unique_ptr<T> ptr_;
    };

    template <typename T>
    bool operator==(const Box<T> &a, const Box<T> &b)
    {
        return *a == *b;
    }

    template <typename T>
    bool operator!=(const Box<T> &a, const Box<T> &b)
    {
        return !(a == b);
    }

    template <typename I>
    class Int
    {
    public:
        using value_type = I;
        // The range a JS number holds exactly: int64 is limited to +-(2^53 - 1).
        static constexpr double min = std::is_same_v<I, std::int64_t> ? -9007199254740991.0 : double(std::numeric_limits<I>::min());
        static constexpr double max = std::is_same_v<I, std::int64_t> ? 9007199254740991.0 : double(std::numeric_limits<I>::max());

        constexpr Int(I value = 0) noexcept : value_(value) {}
        constexpr operator I() const noexcept { return value_; }
        constexpr I value() const noexcept { return value_; }

        Int &operator+=(I x) noexcept { value_ += x; return *this; }
        Int &operator-=(I x) noexcept { value_ -= x; return *this; }
        Int &operator++() noexcept { ++value_; return *this; }
        Int &operator--() noexcept { --value_; return *this; }

        // Whether a JS number is an integer this type holds.
        static bool fits(double d) noexcept { return d >= min && d <= max && d == static_cast<double>(static_cast<I>(d)); }

    private:
        I value_;
    };

    using Int32 = Int<std::int32_t>;
    using Int64 = Int<std::int64_t>;

    template <typename T>
    struct Opt : std::optional<T>
    {
        using std::optional<T>::optional;
        Opt() = default;
    };

    template <typename T>
    bool operator==(const Opt<T> &a, const Opt<T> &b)
    {
        return static_cast<const std::optional<T> &>(a) == static_cast<const std::optional<T> &>(b);
    }

    template <typename T>
    bool operator!=(const Opt<T> &a, const Opt<T> &b)
    {
        return !(a == b);
    }

    template <typename T>
    struct Rest : std::vector<T>
    {
        using std::vector<T>::vector;
        Rest() = default;
        Rest(std::vector<T> v) : std::vector<T>(std::move(v)) {}
    };

    template <typename T>
    bool operator==(const Rest<T> &a, const Rest<T> &b)
    {
        return static_cast<const std::vector<T> &>(a) == static_cast<const std::vector<T> &>(b);
    }

    template <typename T>
    bool operator!=(const Rest<T> &a, const Rest<T> &b)
    {
        return !(a == b);
    }

    template <typename T>
    struct IsOpt : std::false_type
    {
    };
    template <typename T>
    struct IsOpt<Opt<T>> : std::true_type
    {
    };
    template <typename T>
    struct IsRest : std::false_type
    {
    };
    template <typename T>
    struct IsRest<Rest<T>> : std::true_type
    {
    };

    // Length bounds of a tuple's array: required elements, and whether it has a rest.
    template <typename... Ts>
    struct TupleShape
    {
        static constexpr std::size_t size = sizeof...(Ts);
        static constexpr std::size_t required = (std::size_t(0) + ... + std::size_t(!IsOpt<Ts>::value && !IsRest<Ts>::value));
        static constexpr bool hasRest = (false || ... || IsRest<Ts>::value);
        static constexpr bool fixed = required == size;
    };

    template <typename... Ts>
    struct Tuple : std::tuple<Ts...>
    {
        using std::tuple<Ts...>::tuple;
        Tuple() = default;
        Tuple(const std::tuple<Ts...> &t) : std::tuple<Ts...>(t) {}
        Tuple(std::tuple<Ts...> &&t) : std::tuple<Ts...>(std::move(t)) {}
    };

} // namespace models::support

// Structured bindings / std::get work on Tuple like on std::tuple.
template <typename... Ts>
struct std::tuple_size<models::support::Tuple<Ts...>> : std::tuple_size<std::tuple<Ts...>>
{
};

template <std::size_t I, typename... Ts>
struct std::tuple_element<I, models::support::Tuple<Ts...>> : std::tuple_element<I, std::tuple<Ts...>>
{
};
