#pragma once
// ===========================================================================
// Internal to the lowering pass (lowering*.cpp); see lowering.hpp for the API.
//
// Vocabulary:
//   scoped(t)    a TS type paired with the file (and generic bindings) its
//                names resolve in — needed because `Partial<Imported>` pulls
//                properties written in another file into this one.
//   shape        the property list of anything object-like (interface,
//                object literal, A & B, Partial<T>, Pick<T, K>, mapped types)
//   literal set  the values of anything literal-like ("a" | "b", keyof T,
//                (typeof X)[keyof typeof X], `${A}-${B}`, Exclude<U, E>)
// Unions of literals become enums; other unions become std::variant,
// dispatched on the JSON/JS kind of the value or a literal discriminant.
//
// The Lowerer's methods are spread over these files by topic:
//   lowering.cpp           lowerProgram, Lowerer::run, schema bookkeeping
//   lowering_resolve.cpp   imports, exports, names, scoping, generic bindings
//   lowering_literals.cpp  enum members and literal sets (EnumEval)
//   lowering_shapes.cpp    object shapes and their fields
//   lowering_types.cpp     TS type -> TypeRef, unions and variants
//   lowering_modules.cpp   TurboModule specs
//   lowering_decls.cpp     interfaces, type aliases, enums
//   lowering_order.cpp     recursion boxing, emit order, includes
// ===========================================================================
#include "lowering.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include "generator/type_utils.hpp"

namespace ts_codegen::lowering
{
    using namespace ts;

    struct LowerError : std::runtime_error
    {
        using std::runtime_error::runtime_error;
    };

    [[noreturn]] inline void fail(const std::string &message) { throw LowerError(message); }

    struct Ctx
    {
        const TsFile *file = nullptr;  // where names resolve
        const TsFile *owner = nullptr; // file receiving synthesized schemas
        std::shared_ptr<const Bindings> bindings;
        std::string name;  // base name for synthesized types
        std::string where; // error location ("Order.lines")

        Ctx child(const std::string &suffix) const
        {
            Ctx c = *this;
            c.name += suffix;
            return c;
        }
    };

    struct Sym
    {
        const TsFile *file = nullptr;
        const TsDecl *decl = nullptr;
        std::string member; // `Enum.Member`
    };

    struct ShapeProp
    {
        std::string name;
        bool optional = false;
        TsTypePtr type; // scoped
    };

    struct Shape
    {
        std::vector<ShapeProp> props;
    };

    struct PendingVariant
    {
        TypeRef type;
        std::string where;
        const TsFile *owner;
    };

    inline TsTypePtr node(TsType::Kind kind, std::string name = "", std::vector<TsTypePtr> args = {})
    {
        TsType t;
        t.kind = kind;
        t.name = std::move(name);
        t.args = std::move(args);
        return makeType(std::move(t));
    }

    inline TsTypePtr literalNode(const Literal &l)
    {
        TsType t;
        t.kind = TsType::Kind::Literal;
        t.literal = l;
        return makeType(std::move(t));
    }

    inline bool isKeyword(const TsTypePtr &t, const char *name)
    {
        return t->kind == TsType::Kind::Keyword && t->name == name;
    }

    // Types that look like data but don't survive JSON / JSI, with the fix.
    inline const char *unsupportedBuiltin(const std::string &name)
    {
        static const std::map<std::string, const char *> reasons = {
            {"Date", "a Date isn't a JSON/JSI value (it arrives as a string or an object); use an ISO-8601 string or epoch milliseconds (number)"},
            {"Map", "a JS Map doesn't survive JSON or JSI (it becomes {}); use Record<K, V>"},
            {"ReadonlyMap", "a JS Map doesn't survive JSON or JSI (it becomes {}); use Record<K, V>"},
            {"WeakMap", "a WeakMap isn't data; use Record<K, V>"},
            {"Set", "a JS Set doesn't survive JSON or JSI (it becomes {}); use T[]"},
            {"ReadonlySet", "a JS Set doesn't survive JSON or JSI (it becomes {}); use T[]"},
            {"WeakSet", "a WeakSet isn't data; use T[]"},
            {"Promise", "a Promise isn't data; model the resolved value T (the TurboModule method returns Promise<T>)"},
            {"Function", "functions can't be serialized — data models only (callbacks belong in the TurboModule spec)"},
            {"RegExp", "a RegExp isn't a JSON/JSI value; use its source string"},
            {"Error", "an Error isn't a JSON/JSI value; model { message: string; code?: string } instead"},
            {"Symbol", "symbols can't be serialized"},
            {"ArrayBuffer", "binary buffers aren't supported yet; use number[] or a base64 string"},
            {"SharedArrayBuffer", "binary buffers aren't supported; use number[] or a base64 string"},
            {"DataView", "binary buffers aren't supported; use number[] or a base64 string"},
            {"Uint8Array", "typed arrays aren't supported yet; use number[] or a base64 string"},
            {"Int8Array", "typed arrays aren't supported yet; use number[]"},
            {"Uint16Array", "typed arrays aren't supported yet; use number[]"},
            {"Int16Array", "typed arrays aren't supported yet; use number[]"},
            {"Uint32Array", "typed arrays aren't supported yet; use number[]"},
            {"Int32Array", "typed arrays aren't supported yet; use number[]"},
            {"Float32Array", "typed arrays aren't supported yet; use number[]"},
            {"Float64Array", "typed arrays aren't supported yet; use number[]"},
            {"ReturnType", "function-derived types aren't supported; write the type out"},
            {"Parameters", "function-derived types aren't supported; write the type out"},
            {"ConstructorParameters", "function-derived types aren't supported; write the type out"},
            {"InstanceType", "class-derived types aren't supported; write the type out"},
            {"Awaited", "Awaited<T> isn't supported; use T"},
            {"ThisType", "ThisType isn't data"},
            {"NoInfer", "NoInfer<T> isn't supported; use T"},
            {"PropertyKey", "PropertyKey includes symbol; use string or number"}};
        const auto it = reasons.find(name);
        return it == reasons.end() ? nullptr : it->second;
    }

    // Enum member / synthesized enum member name for a literal value.
    inline std::string memberNameFor(const Literal &l)
    {
        if (l.kind != Literal::Kind::Number)
            return pascalCase(l.text);
        std::string out = "V";
        for (const char c : l.text)
            out += c == '-' ? std::string("Minus") : c == '.' ? std::string("_") : c == '+' ? std::string() : std::string(1, c);
        return out;
    }

    // JS ToInt32 for bitwise operators in enum initializers.
    inline std::int32_t toInt32(double d)
    {
        if (!std::isfinite(d))
            return 0;
        const double m = std::fmod(std::trunc(d), 4294967296.0);
        const std::uint32_t u = static_cast<std::uint32_t>(m < 0 ? m + 4294967296.0 : m);
        return static_cast<std::int32_t>(u);
    }

    class Lowerer
    {
    public:
        Lowerer(const std::vector<const TsFile *> &files, const ModuleResolver &resolve)
            : files_(files), resolveModule_(resolve) {}

        std::vector<LoweredFile> run();

    private:
        std::vector<const TsFile *> files_;
        ModuleResolver resolveModule_;

        std::deque<ModelSchema> all_;                              // stable addresses
        std::map<std::string, std::pair<const TsFile *, ModelSchema *>> byName_;
        std::map<const TsFile *, std::vector<ModelSchema *>> perFile_;
        std::map<std::string, const TsFile *> taken_; // every C++ type name in use
        std::map<const TsFile *, std::vector<std::string>> errors_;
        std::map<const TsDecl *, std::vector<FieldSchema>> enumCache_;
        std::set<std::string> aliasStack_; // non-object aliases being lowered (recursion guard)
        std::vector<PendingVariant> pendingVariants_;
        std::map<const TsFile *, std::vector<ModuleSchema>> modules_;
        int depth_ = 0;
        std::map<const TsDecl *, TsTypePtr> dataBodies_;
        // Lowering the same TS node again (Pick/Omit/Partial re-reading a
        // property, a type used twice) reuses the first result instead of
        // synthesizing a duplicate type. Holds the node and bindings so
        // their addresses can't be reused by later temporaries.
        struct Lowered
        {
            TsTypePtr node;
            std::shared_ptr<const Bindings> bindings;
            TypeRef type;
        };
        std::map<std::pair<const TsType *, const Bindings *>, Lowered> lowered_;

        struct DepthGuard
        {
            int &d;
            explicit DepthGuard(int &depth) : d(depth)
            {
                if (++d > 64)
                {
                    --d;
                    fail("type is too deeply nested or recursive to evaluate");
                }
            }
            ~DepthGuard() { --d; }
        };

        void error(const TsFile *f, const std::string &message) { errors_[f].push_back(message); }

        const ModelSchema *lookup(const std::string &name) const;
        SchemaLookup lookupFn() const;

        void addSchema(const TsFile *owner, ModelSchema s);

        std::string uniqueName(const std::string &base, const TsFile *owner);

        void registerDeclNames();

        // --- name resolution -------------------------------------------

        const TsFile *module(const TsFile &from, const std::string &spec, std::string *external = nullptr) const;

        std::optional<Sym> resolveExport(const TsFile &file, const std::string &name, int depth) const;

        // `Name`, `Enum.Member`, `ns.Name`, `ns.Enum.Member`.
        std::optional<Sym> resolveName(const TsFile &file, const std::string &qualified, std::string *external) const;

        std::optional<Sym> resolveRef(const TsTypePtr &ref, const Ctx &c, std::string *external = nullptr) const;

        // --- scoping -----------------------------------------------------

        static TsTypePtr scoped(const TsTypePtr &t, const Ctx &c);

        static TsTypePtr scopedIn(const TsTypePtr &t, const TsFile *file, std::shared_ptr<const Bindings> bindings);

        // Strips Scoped wrappers and resolves bound type parameters.
        static std::pair<TsTypePtr, Ctx> unwrap(TsTypePtr t, Ctx c);

        std::shared_ptr<const Bindings> bindingsFor(const TsDecl &decl, const TsFile &declFile,
                                                    const std::vector<TsTypePtr> &args, const Ctx &caller);

        // --- literal sets ----------------------------------------------

        const std::vector<FieldSchema> &enumMembers(const TsFile &file, const TsDecl &decl);

        static void addUnique(std::vector<Literal> &out, const Literal &l);

        std::optional<std::vector<Literal>> literalSet(const TsTypePtr &t0, const Ctx &c0, bool allowEnum);

        std::optional<std::vector<Literal>> templateSet(const TsTypePtr &t, const Ctx &c);

        const TsDecl *constDecl(const TsTypePtr &query, const Ctx &c, const TsFile **file = nullptr) const;

        std::optional<std::vector<Literal>> indexedLiteralSet(const TsTypePtr &t, const Ctx &c);

        std::optional<Literal> singleLiteral(const TsTypePtr &t, const Ctx &c);

        // --- object shapes -----------------------------------------------

        static void mergeInto(Shape &base, const Shape &extra, bool override);

        Shape interfaceShape(const TsDecl &decl, const TsFile *file, std::shared_ptr<const Bindings> bindings);

        // An interface body without its methods/signatures (lowerDecl reports
        // those), so the data properties still lower — and report their own errors.
        TsTypePtr dataBody(const TsDecl &decl);

        Shape objectShape(const TsTypePtr &t0, const Ctx &c0);

        Shape mappedShape(const TsTypePtr &t, const Ctx &c);

        // T["a"], T["a" | "b"], T[number] -> the (scoped) property / element type.
        TsTypePtr indexedType(const TsTypePtr &t, const Ctx &c);

        bool isObjectLike(const TsTypePtr &t, const Ctx &c);

        static std::string unsupportedMembersMessage(const TsTypePtr &t);

        // --- schema synthesis --------------------------------------------

        TypeRef enumFromLiterals(const std::vector<Literal> &lits, const std::string &base, const std::string &origin,
                                 const Ctx &c, bool exactName = false);

        std::vector<FieldSchema> lowerFields(const Shape &shape, const std::string &owner, const Ctx &c);

        // Does the top-level union of `t` contain null / undefined?
        void topNullish(const TsTypePtr &t0, const Ctx &c0, bool &hasNull, bool &hasUndefined);

        FieldSchema lowerField(const ShapeProp &p, const std::string &owner, const Ctx &c);

        TypeRef synthStruct(const Shape &shape, const std::string &base, const std::string &origin, const Ctx &c);

        TypeRef lowerKey(const TsTypePtr &t0, const Ctx &c0);

        TypeRef lowerType(const TsTypePtr &t0, const Ctx &c0);

        TypeRef lowerUncached(const TsTypePtr &t, const Ctx &c);

        static TypeRef lowerKeyword(const std::string &k);

        TypeRef lowerRef(const TsTypePtr &t, const Ctx &c);

        static bool isTemplateAlias(const TsDecl &d);

        TypeRef namedInstance(const TsDecl &d, const TsFile &declFile, const std::vector<TsTypePtr> &args, const Ctx &c);

        // --- unions --------------------------------------------------------

        void collectUnion(const TsTypePtr &t0, const Ctx &c0, bool deep, std::vector<TsTypePtr> &out,
                          bool &hasNull, bool &hasUndefined);

        bool isNamedAliasRef(const TsTypePtr &t, const Ctx &c);

        TypeRef lowerUnion(const TsTypePtr &t, const Ctx &c);

        // Run once everything is lowered: every alternative's schema exists now.
        void checkVariants();

        // --- TurboModule specs --------------------------------------------

        static bool extendsTurboModule(const TsDecl &d);

        static std::string fileStem(const std::string &path);

        // The non-null part of `T | null | undefined` (nullptr if there's
        // more than one), and whether null/undefined was in it.
        TsTypePtr withoutNullish(const TsTypePtr &t, const Ctx &c, bool &nullable);

        void lowerModule(const TsFile &file, const TsDecl &d);

        MethodSchema lowerMethod(const TsProp &member, const Ctx &c);
        EventSchema lowerEvent(const TsProp &member, const Ctx &c);

        // RN's generated spec converts each value with asString()/asObject()...
        // so every value must be exactly one JS kind.
        void checkModules();

        // --- declarations ------------------------------------------------

        void lowerDecl(const TsFile &file, const TsDecl &d);

        template <typename ShapeFn>
        void lowerStructDecl(const TsFile &file, const TsDecl &d, ShapeFn shapeOf);

        void lowerAliasDecl(const TsFile &file, const TsDecl &d, Ctx c);

        void addAlias(const TsFile &file, const std::string &name, TypeRef target);

        // --- recursion & ordering ----------------------------------------

        // Named types `t` needs to be complete (by-value positions);
        // std::vector allows an incomplete element type, Box breaks the need.
        void completeDeps(const TypeRef &t, bool complete, std::set<std::string> &out) const;

        // Struct -> struct edges in this file, looking through aliases.
        std::map<std::string, std::set<std::string>> structGraph(const TsFile *f) const;

        static std::vector<std::set<std::string>> sccs(const std::map<std::string, std::set<std::string>> &g);

        void boxIn(TypeRef &t, bool complete, const std::set<std::string> &cycle) const;

        // A struct that (through other members) contains itself by value
        // can't exist in C++; those members become support::Box<T>.
        void boxRecursiveMembers(const TsFile *f);

        // enums, then aliases (each after the aliases it names), then
        // structs (each after the structs it holds by value).
        std::vector<ModelSchema> ordered(const TsFile *f) const;

        std::vector<std::string> includesOf(const TsFile *f, const std::vector<ModelSchema> &schemas,
                                            const std::vector<ModuleSchema> &modules) const;

        static void checkIncludeCycles(std::vector<LoweredFile> &files);
    };

} // namespace ts_codegen::lowering
