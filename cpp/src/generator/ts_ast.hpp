#pragma once
// ===========================================================================
// Internal TypeScript front end: tokens, a type-level AST, and the
// declarations of one .ts file. Hand-written (no TypeScript compiler API):
// a tokenizer plus a recursive-descent parser for the *type* syntax of TS —
// values (function bodies, initializers) are skipped, except `as const`
// literals, which types can query with `typeof`.
// ===========================================================================
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "generator/schema.hpp"

namespace ts_codegen::ts
{

    struct Token
    {
        enum class Kind
        {
            Ident,
            String,   // text: decoded value
            Number,   // text: source text; number: value
            Template, // quasis/holes: `a${X}b` -> quasis {"a","b"}, holes {"X"}
            Punct,
            End
        };
        Token() = default;
        Token(Kind k, std::string t) : kind(k), text(std::move(t)) {}

        Kind kind = Kind::End;
        std::string text;
        double number = 0;
        bool bigint = false;
        std::vector<std::string> quasis;
        std::vector<std::string> holes;
        int line = 1;
        bool newlineBefore = false;
        std::string doc; // the /** ... */ comment right before this token, if any
    };

    std::vector<Token> lex(const std::string &source, std::vector<std::string> &errors);

    struct TsFile;
    struct TsType;
    using TsTypePtr = std::shared_ptr<const TsType>;
    // Type-parameter name -> argument, for a generic declaration being expanded.
    using Bindings = std::map<std::string, TsTypePtr>;

    struct TsProp
    {
        std::string name;
        bool optional = false;
        TsTypePtr type;
        std::string doc; // its /** ... */ comment (TurboModule spec tags like @passthrough)
    };

    struct TsType
    {
        enum class Kind
        {
            Keyword,       // name: string number boolean any unknown never void object null undefined bigint symbol this
            Literal,       // literal
            Ref,           // name (maybe qualified "A.B"), args: type arguments
            Array,         // args: [element]
            Tuple,         // args: elements, tupleFlags
            Union,         // args: members
            Intersection,  // args: members
            Object,        // props, index signature, unsupportedMembers
            Function,      // (...) => R: props = parameters, args = [return type]; name says which kind
            Keyof,         // args: [operand]
            Readonly,      // args: [operand]  (readonly T[])
            IndexedAccess, // args: [object, index]
            TypeQuery,     // name: `typeof name`
            Template,      // quasis + args (holes)
            Conditional,   // T extends U ? X : Y
            Mapped,        // name: key parameter; args: [keys, value, (as-type)]; mappedOptional, mappedHasAs
            Scoped,        // args: [inner]; resolve names in `scope` with `bindings` (generic substitution)
            ParamRef,      // name: a type parameter of the generic struct being emitted (-> template param)
            Unsupported    // name: description
        };
        Kind kind = Kind::Keyword;
        std::string name;
        Literal literal;
        std::vector<TsTypePtr> args;
        std::vector<int> tupleFlags; // 0 required, 1 optional (x?), 2 rest (...x)
        std::vector<std::string> quasis;
        std::vector<TsProp> props;
        TsTypePtr indexKey;
        TsTypePtr indexValue;
        std::vector<std::string> unsupportedMembers;
        std::vector<TsProp> methods; // Object: `name(params): R` members (type is a Function)
        int mappedOptional = 0; // +1 `?` / `+?`, -1 `-?`, 0 unchanged
        bool mappedHasAs = false;
        const TsFile *scope = nullptr;
        std::shared_ptr<const Bindings> bindings;
    };

    TsTypePtr makeType(TsType t);
    // Printable form for error messages ("Record<string, number>").
    std::string typeText(const TsTypePtr &t);

    struct ConstValue
    {
        enum class Kind
        {
            Literal,
            Object,
            Array,
            Other
        };
        Kind kind = Kind::Other;
        Literal literal;
        std::vector<std::pair<std::string, ConstValue>> entries;
        std::vector<ConstValue> items;
    };

    struct TsTypeParam
    {
        std::string name;
        TsTypePtr def; // `= Default`, or null
    };

    struct TsEnumMember
    {
        std::string name;
        std::vector<Token> init; // initializer tokens (empty = none)
    };

    struct TsDecl
    {
        enum class Kind
        {
            Interface,
            Alias,
            Enum,
            Const, // `const X = ... as const`
            Class,
            Namespace
        };
        Kind kind = Kind::Interface;
        std::string name;
        int line = 0;
        std::vector<TsTypeParam> typeParams;
        std::vector<TsTypePtr> extends; // interface
        TsTypePtr type;                 // interface body (Object) / alias target
        std::vector<TsEnumMember> members;
        ConstValue value;
    };

    struct TsImport
    {
        std::string local;
        std::string imported; // exported name, "default", or "*" (namespace import)
        std::string from;
    };

    struct TsExport
    {
        std::string local;    // local name, or "*" for `export * from`
        std::string exported; // exported name ("" for `export * from`)
        std::string from;     // "" for a local export
    };

    struct TsFile
    {
        std::string path;
        std::vector<TsDecl> decls;
        std::vector<TsImport> imports;
        std::vector<TsExport> exports;
        std::vector<std::string> errors;

        const TsDecl *find(const std::string &name) const
        {
            for (const TsDecl &d : decls)
                if (d.name == name)
                    return &d;
            return nullptr;
        }
    };

    TsFile parseFile(std::string path, const std::string &source);

} // namespace ts_codegen::ts
