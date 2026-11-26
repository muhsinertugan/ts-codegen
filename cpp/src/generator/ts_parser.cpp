// ===========================================================================
// TypeScript parser: makeType, typeText, parseFile, and the parser's token-level helpers.
// ===========================================================================
#include "ts_parser_internal.hpp"

namespace ts_codegen::ts
{

    TsTypePtr makeType(TsType t)
    {
        return std::make_shared<const TsType>(std::move(t));
    }

    std::string typeText(const TsTypePtr &t)
    {
        if (!t)
            return "?";
        auto list = [](const std::vector<TsTypePtr> &v, const std::string &sep)
        {
            std::string out;
            for (std::size_t i = 0; i < v.size(); ++i)
                out += (i == 0 ? "" : sep) + typeText(v[i]);
            return out;
        };
        switch (t->kind)
        {
        case TsType::Kind::Keyword:
            return t->name;
        case TsType::Kind::Literal:
            if (t->literal.kind == Literal::Kind::String)
                return cppStringLiteral(t->literal.text);
            return t->literal.text;
        case TsType::Kind::Ref:
            return t->name + (t->args.empty() ? "" : "<" + list(t->args, ", ") + ">");
        case TsType::Kind::Array:
        {
            const TsTypePtr &e = t->args[0];
            const bool paren = e->kind == TsType::Kind::Union || e->kind == TsType::Kind::Intersection ||
                               e->kind == TsType::Kind::Function;
            return (paren ? "(" + typeText(e) + ")" : typeText(e)) + "[]";
        }
        case TsType::Kind::Tuple:
        {
            std::string out = "[";
            for (std::size_t i = 0; i < t->args.size(); ++i)
                out += (i == 0 ? "" : ", ") + std::string(t->tupleFlags[i] == 2 ? "..." : "") + typeText(t->args[i]) +
                       (t->tupleFlags[i] == 1 ? "?" : "");
            return out + "]";
        }
        case TsType::Kind::Union:
            return list(t->args, " | ");
        case TsType::Kind::Intersection:
            return list(t->args, " & ");
        case TsType::Kind::Object:
        {
            std::string out = "{ ";
            for (const TsProp &p : t->props)
                out += p.name + (p.optional ? "?: " : ": ") + typeText(p.type) + "; ";
            if (t->indexKey)
                out += "[key: " + typeText(t->indexKey) + "]: " + typeText(t->indexValue) + "; ";
            for (const std::string &m : t->unsupportedMembers)
                out += m + "; ";
            return out + "}";
        }
        case TsType::Kind::Function:
            return t->name.empty() ? "(...) => ..." : t->name;
        case TsType::Kind::Keyof:
            return "keyof " + typeText(t->args[0]);
        case TsType::Kind::Readonly:
            return "readonly " + typeText(t->args[0]);
        case TsType::Kind::IndexedAccess:
            return typeText(t->args[0]) + "[" + typeText(t->args[1]) + "]";
        case TsType::Kind::TypeQuery:
            return "typeof " + t->name;
        case TsType::Kind::Template:
        {
            std::string out = "`";
            for (std::size_t i = 0; i < t->quasis.size(); ++i)
            {
                out += t->quasis[i];
                if (i < t->args.size())
                    out += "${" + typeText(t->args[i]) + "}";
            }
            return out + "`";
        }
        case TsType::Kind::Conditional:
            return typeText(t->args[0]) + " extends " + typeText(t->args[1]) + " ? ... : ...";
        case TsType::Kind::Mapped:
            return "{ [" + t->name + " in " + typeText(t->args[0]) + "]" + (t->mappedOptional > 0 ? "?" : t->mappedOptional < 0 ? "-?" : "") +
                   ": " + typeText(t->args[1]) + " }";
        case TsType::Kind::Scoped:
            return typeText(t->args[0]);
        case TsType::Kind::ParamRef:
            return t->name;
        case TsType::Kind::Unsupported:
            return t->name;
        }
        return "?";
    }

    TsFile parseFile(std::string path, const std::string &source)
    {
        TsFile file;
        file.path = std::move(path);
        std::vector<Token> tokens = lex(source, file.errors);
        parsing::Parser parser(std::move(tokens), file);
        parser.parseFile();
        return file;
    }

} // namespace ts_codegen::ts

namespace ts_codegen::ts::parsing
{


    void Parser::parseFile()
    {
        while (!at(Token::Kind::End))
        {
            const std::size_t start = pos_;
            try
            {
                statement();
            }
            catch (const ParseError &e)
            {
                file_.errors.push_back("line " + std::to_string(toks_[start].line) + ": " + e.what());
                pos_ = start;
                skipStatement();
            }
            if (pos_ == start)
                ++pos_; // never loop on the same token
        }
    }


    TsTypePtr Parser::parseStandaloneType()
    {
        TsTypePtr t = type();
        if (!at(Token::Kind::End))
            fail("unexpected '" + peek().text + "' in type");
        return t;
    }


    // --- token helpers -------------------------------------------------
    const Token &Parser::peek(std::size_t ahead) const
    {
        return toks_[std::min(pos_ + ahead, toks_.size() - 1)];
    }

    bool Parser::isPunct(const char *p, std::size_t ahead) const
    {
        return peek(ahead).kind == Token::Kind::Punct && peek(ahead).text == p;
    }

    bool Parser::isIdent(const char *s, std::size_t ahead) const
    {
        return peek(ahead).kind == Token::Kind::Ident && peek(ahead).text == s;
    }

    void Parser::expectPunct(const char *p)
    {
        if (!isPunct(p))
            fail(std::string("expected '") + p + "' but found '" + (at(Token::Kind::End) ? "end of file" : peek().text) + "'");
        ++pos_;
    }

    std::string Parser::expectIdent()
    {
        if (!at(Token::Kind::Ident))
            fail("expected a name but found '" + peek().text + "'");
        return next().text;
    }

    bool Parser::acceptPunct(const char *p)
    {
        if (!isPunct(p))
            return false;
        ++pos_;
        return true;
    }

    bool Parser::acceptIdent(const char *s)
    {
        if (!isIdent(s))
            return false;
        ++pos_;
        return true;
    }


    // Skips a balanced token run up to the end of the current statement.
    void Parser::skipStatement()
    {
        const std::size_t start = pos_;
        int depth = 0;
        while (!at(Token::Kind::End))
        {
            const Token &t = peek();
            if (depth == 0 && pos_ > start && t.newlineBefore && isStatementStart(t))
                return;
            if (t.kind == Token::Kind::Punct)
            {
                if (t.text == "(" || t.text == "[" || t.text == "{")
                    ++depth;
                else if (t.text == ")" || t.text == "]" || t.text == "}")
                {
                    if (depth == 0)
                        return;
                    --depth;
                    if (depth == 0 && t.text == "}")
                    {
                        ++pos_;
                        if (peek().newlineBefore || isPunct(";"))
                        {
                            acceptPunct(";");
                            return;
                        }
                        continue;
                    }
                }
                else if (t.text == ";" && depth == 0)
                {
                    ++pos_;
                    return;
                }
            }
            ++pos_;
        }
    }


    // Index of the token after the bracket group starting at pos_ + ahead.
    std::size_t Parser::matchingClose(std::size_t from) const
    {
        int depth = 0;
        for (std::size_t i = from; i < toks_.size(); ++i)
        {
            const Token &t = toks_[i];
            if (t.kind != Token::Kind::Punct)
                continue;
            if (t.text == "(" || t.text == "[" || t.text == "{" || t.text == "<")
                ++depth;
            else if (t.text == ")" || t.text == "]" || t.text == "}" || t.text == ">")
            {
                if (--depth == 0)
                    return i + 1;
            }
        }
        return toks_.size() - 1;
    }

} // namespace ts_codegen::ts::parsing
