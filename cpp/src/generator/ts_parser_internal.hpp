#pragma once
// ===========================================================================
// Internal to the TypeScript parser (ts_parser*.cpp); see ts_ast.hpp for the API.
// Phase E — TypeScript tokenizer + recursive-descent parser for type syntax.
// Anything that isn't a type declaration (functions, classes, plain values)
// is skipped as a balanced token run; declarations it can't parse are
// reported with their line, never half-parsed.
//
// The Parser's methods are spread over:
//   ts_parser.cpp             entry points and token-level helpers
//   ts_parser_statements.cpp  imports, exports, declarations
//   ts_parser_types.cpp       type expressions
// ===========================================================================
#include "ts_ast.hpp"

#include <cctype>
#include <cstdlib>
#include <stdexcept>
#include "generator/type_utils.hpp"

namespace ts_codegen::ts::parsing
{

    struct ParseError : std::runtime_error
    {
        using std::runtime_error::runtime_error;
    };

    inline constexpr const char *kKeywords[] = {"string", "number", "boolean", "any", "unknown", "never", "void",
                                     "object", "null", "undefined", "bigint", "symbol", "this"};

    inline bool isTypeKeyword(const std::string &s)
    {
        for (const char *k : kKeywords)
            if (s == k)
                return true;
        return false;
    }

    inline bool isStatementStart(const Token &t)
    {
        static const char *const starts[] = {"export", "import", "interface", "type", "enum", "const", "let", "var",
                                             "function", "class", "declare", "namespace", "module", "abstract", "async"};
        if (t.kind != Token::Kind::Ident)
            return false;
        for (const char *s : starts)
            if (t.text == s)
                return true;
        return false;
    }

    class Parser
    {
    public:
        Parser(std::vector<Token> tokens, TsFile &file) : toks_(std::move(tokens)), file_(file) {}

        void parseFile();

        TsTypePtr parseStandaloneType();

    private:
        std::vector<Token> toks_;
        std::size_t pos_ = 0;
        TsFile &file_;

        // --- token helpers -------------------------------------------------
        const Token &peek(std::size_t ahead = 0) const;
        bool at(Token::Kind k) const { return peek().kind == k; }
        bool isPunct(const char *p, std::size_t ahead = 0) const;
        bool isIdent(const char *s, std::size_t ahead = 0) const;
        const Token &next() { return toks_[std::min(pos_++, toks_.size() - 1)]; }
        [[noreturn]] void fail(const std::string &msg) const { throw ParseError(msg); }
        void expectPunct(const char *p);
        std::string expectIdent();
        bool acceptPunct(const char *p);
        bool acceptIdent(const char *s);

        // Skips a balanced token run up to the end of the current statement.
        void skipStatement();

        // --- statements ----------------------------------------------------
        void statement();

        void exportList();

        void importDecl();

        std::vector<TsTypeParam> typeParams();

        void interfaceDecl(TsDecl &decl);

        void aliasDecl(TsDecl &decl);

        void enumDecl(TsDecl &decl);

        // `const X = <literal> as const` — the only values types can see.
        // Returns false (statement skipped) for any other const.
        bool constDecl(TsDecl &decl);

        bool constValue(ConstValue &out);

        // --- types ---------------------------------------------------------
        TsTypePtr type();

        TsTypePtr unionType();

        TsTypePtr intersectionType();

        TsTypePtr operatorType();

        TsTypePtr postfixType();

        // Index of the token after the bracket group starting at pos_ + ahead.
        std::size_t matchingClose(std::size_t from) const;

        // ( a: A, b?: B, ...rest: C[] ) — destructured parameters get placeholder names.
        std::vector<TsProp> paramList();

        TsTypePtr returnType();

        TsTypePtr functionType();

        TsTypePtr primaryType();

        std::string qualifiedName();

        static TsTypePtr literal(Literal l);

        TsTypePtr tupleType();

        // Skips one member of an object type up to its separator.
        void skipMember();

        TsTypePtr objectType();
    };

} // namespace ts_codegen::ts::parsing
