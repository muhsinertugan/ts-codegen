#pragma once
// ===========================================================================
// Schema types shared by the parser and the emitters.
//
// A field's type is a recursive `TypeRef` (not a flat name + flags),
// so anything TypeScript can nest — `Record<string, Item[]>[]`,
// `(A | B)[]`, `[number, number][]`, `Page<Product>` — has an exact C++
// counterpart. The parser lowers every TS construct it understands (utility
// types, unions, literals, generics, ...) into this small vocabulary:
//
//   Primitive  string | number | boolean      -> std::string | double | bool
//   Named      enum / struct / alias / template instantiation
//   TypeParam  T inside a generic struct      -> template parameter
//   Array      T[]                            -> std::vector<T>
//   Map        Record<K, V> / { [k: K]: V }   -> std::unordered_map / std::map
//   Optional   x?: T, T | null                -> std::optional<T>
//   Variant    A | B (non-literal union)      -> std::variant<A, B>
//   Tuple      [A, B]                         -> models::support::Tuple<A, B>
//   Box        recursive member               -> models::support::Box<T>
//   Json       any / unknown / object         -> nlohmann::json
// ===========================================================================
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ts_codegen
{

    // A TS literal type ("circle", 42, true) — an enum member's or a
    // constant field's value on the wire.
    struct Literal
    {
        enum class Kind
        {
            String,
            Number,
            Boolean
        };
        Kind kind = Kind::String;
        std::string text; // decoded string | normalized number text | "true"/"false"

        bool operator==(const Literal &o) const { return kind == o.kind && text == o.text; }
        bool operator!=(const Literal &o) const { return !(*this == o); }
    };

    struct TypeRef
    {
        enum class Kind
        {
            Primitive, // name: "string" | "number" | "boolean" | "int32" | "int64" (integer brands of number)
            Named,     // name: enum/struct/alias name; args: template arguments
            TypeParam, // name: the parameter (inside a generic struct)
            Array,     // args: [element]
            Map,       // args: [key, value]; key is Primitive string/number or a Named enum
            Optional,  // args: [inner]
            Variant,   // args: alternatives; name: discriminant property ("" = by JS/JSON kind)
            Tuple,     // args: elements
            // Tuple elements only (TS `[A, B?]`, `[A, ...B[]]`): may be absent at the
            // end of the array / the rest of the array. C++ support::Opt<T> / support::Rest<T>.
            OptionalElement, // args: [element type]
            RestElement,     // args: [element type]
            Box,       // args: [inner] — indirection that breaks a recursive by-value cycle
            Json       // any / unknown / object
        };
        Kind kind = Kind::Primitive;
        std::string name;
        std::vector<TypeRef> args;
        std::string label; // Variant: name used in error messages (alias or context name)
    };

    inline TypeRef makePrimitive(std::string name) { return {TypeRef::Kind::Primitive, std::move(name), {}, {}}; }
    inline TypeRef makeNamed(std::string name, std::vector<TypeRef> args = {})
    {
        return {TypeRef::Kind::Named, std::move(name), std::move(args), {}};
    }
    inline TypeRef makeWrapper(TypeRef::Kind kind, TypeRef inner) { return {kind, "", {std::move(inner)}, {}}; }
    inline TypeRef makeMap(TypeRef key, TypeRef value)
    {
        return {TypeRef::Kind::Map, "", {std::move(key), std::move(value)}, {}};
    }

    struct FieldSchema
    {
        std::string name;    // TS property name: the JSON / JS key (enums: the TS member name)
        std::string cppName; // C++ identifier (sanitized: `class` -> `class_`, `content-type` -> `content_type`)
        TypeRef type;        // complete C++ type, std::optional already applied
        // x?: T — the key may be absent: omitted when empty. A required
        // `x: T | null` is also std::optional, but is written as null.
        bool optional = false;
        // `kind: "circle"` — a single-literal type isn't stored in the struct;
        // it is always this value on the wire (and checked on the way in).
        std::optional<Literal> constant;

        // Enum members only: the value TS puts on the wire (`Free = "free"` ->
        // "free"; numeric members incl. TS auto-increment -> "0", "1", "5").
        std::string wireValue{};
        bool wireIsNumber = false;
    };

    enum class CppKind
    {
        Struct,
        EnumClass,
        Alias // using Name = <aliasOf>;
    };

    struct ModelSchema
    {
        std::string name;
        CppKind cppKind = CppKind::Struct;
        std::vector<FieldSchema> fields; // struct fields, or enum members
        // Generic interfaces / object aliases become class templates.
        std::vector<std::string> typeParams;
        std::vector<std::optional<TypeRef>> typeParamDefaults;
        TypeRef aliasOf;    // CppKind::Alias only
        std::string origin; // where a synthesized type came from, e.g. "Partial<User>"
    };

    // --- TurboModule specs -----------------------------------------------------
    // A typed spec file (`export interface Spec extends TurboModule { ... }`)
    // whose methods use the model types directly. The generator derives from
    // it the loose spec React Native's codegen can read, a typed TS wrapper,
    // and a C++ base class whose methods take/return the model types.

    struct ParamSchema
    {
        std::string name;
        bool optional = false;  // `x?: T` / `T | null`: std::optional<...> in C++
        bool callback = false;  // `(a: A) => void`: AsyncCallback<A> in C++
        TypeRef type;           // the value type (callbacks: unused)
        std::vector<TypeRef> callbackArgs;
        std::vector<std::string> callbackArgNames;
    };

    struct MethodSchema
    {
        std::string name;
        std::vector<ParamSchema> params;
        std::optional<TypeRef> returns; // nullopt: void (with `promise`: Promise<void>)
        bool promise = false;           // Promise<T>: AsyncPromise<T> in C++
        // `name?(...)`: the native module may leave it out; every typed side gets a
        // default body (no-op, an empty value, or a promise rejected as not implemented).
        bool optional = false;
        // `/** @passthrough */`: React Native's own types in the loose spec, so the
        // method keeps its existing native signature (no Kotlin/Swift adapter).
        bool passthrough = false;
    };

    // `readonly onScore: CodegenTypes.EventEmitter<Score>`: native code sends
    // values, JS subscribes (`Module.onScore(listener)`).
    struct EventSchema
    {
        std::string name;               // onScore
        std::optional<TypeRef> payload; // nullopt: EventEmitter<void>
    };

    struct ModuleSchema
    {
        std::string name; // the TurboModule name = spec file name (NativeTypeConf)
        std::vector<MethodSchema> methods;
        std::vector<EventSchema> events;
    };

} // namespace ts_codegen
