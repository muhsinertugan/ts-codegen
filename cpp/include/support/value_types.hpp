#pragma once
// ===========================================================================
// Phase E — small value types the generated models use (no JSON, no RN):
//   Box<T>      a heap-allocated T with value semantics (copying a Box copies
//               the T). Breaks recursive by-value cycles that C++ can't lay
//               out, e.g. `interface Node { parent?: Node }`.
//   Tuple<...>  a std::tuple for TS tuples ([number, number]); a distinct type
//               so it can get its own JSON / JSI conversions (RN's
//               Bridging<std::tuple> can only convert to JS, not from it).
// ===========================================================================
#include <cstddef>
#include <memory>
#include <tuple>
#include <utility>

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
