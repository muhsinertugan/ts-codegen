// ===========================================================================
// Phase E — TypeScript tokenizer + recursive-descent parser for type syntax.
// Anything that isn't a type declaration (functions, classes, plain values)
// is skipped as a balanced token run; declarations it can't parse are
// reported with their line, never half-parsed.
// ===========================================================================
#include "ts_ast.hpp"

#include <cctype>
#include <cstdlib>
#include <stdexcept>

#include "generator/type_utils.hpp"

namespace codegen_cli::ts
{
    namespace
    {

        // --- tokenizer ---------------------------------------------------------

        bool identStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_' || c == '$'; }
        bool identPart(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$'; }

        void appendUtf8(std::string &out, unsigned long cp)
        {
            if (cp < 0x80)
                out.push_back(static_cast<char>(cp));
            else if (cp < 0x800)
            {
                out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
            else if (cp < 0x10000)
            {
                out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
            else
            {
                out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
        }

        // Decodes one escape sequence starting after the backslash at src[i].
        void decodeEscape(const std::string &src, std::size_t &i, std::string &out)
        {
            const char c = src[i++];
            switch (c)
            {
            case 'n':
                out.push_back('\n');
                return;
            case 't':
                out.push_back('\t');
                return;
            case 'r':
                out.push_back('\r');
                return;
            case 'b':
                out.push_back('\b');
                return;
            case 'f':
                out.push_back('\f');
                return;
            case 'v':
                out.push_back('\v');
                return;
            case '0':
                out.push_back('\0');
                return;
            case '\n':
                return; // line continuation
            case 'x':
            {
                const unsigned long cp = std::strtoul(src.substr(i, 2).c_str(), nullptr, 16);
                i += 2;
                appendUtf8(out, cp);
                return;
            }
            case 'u':
            {
                unsigned long cp = 0;
                if (i < src.size() && src[i] == '{')
                {
                    const std::size_t close = src.find('}', i);
                    cp = std::strtoul(src.substr(i + 1, close - i - 1).c_str(), nullptr, 16);
                    i = close + 1;
                }
                else
                {
                    cp = std::strtoul(src.substr(i, 4).c_str(), nullptr, 16);
                    i += 4;
                    // surrogate pair
                    if (cp >= 0xD800 && cp <= 0xDBFF && src.compare(i, 2, "\\u") == 0)
                    {
                        const unsigned long lo = std::strtoul(src.substr(i + 2, 4).c_str(), nullptr, 16);
                        if (lo >= 0xDC00 && lo <= 0xDFFF)
                        {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            i += 6;
                        }
                    }
                }
                appendUtf8(out, cp);
                return;
            }
            default:
                out.push_back(c);
            }
        }

        // Skips a quoted string/template starting at src[i] (the quote) without decoding.
        void skipQuoted(const std::string &src, std::size_t &i)
        {
            const char q = src[i++];
            while (i < src.size() && src[i] != q)
            {
                if (src[i] == '\\')
                    ++i;
                else if (q == '`' && src[i] == '$' && i + 1 < src.size() && src[i + 1] == '{')
                {
                    int depth = 0;
                    for (i += 1; i < src.size(); ++i)
                    {
                        if (src[i] == '{')
                            ++depth;
                        else if (src[i] == '}' && --depth == 0)
                            break;
                        else if (src[i] == '"' || src[i] == '\'' || src[i] == '`')
                        {
                            skipQuoted(src, i);
                            --i;
                        }
                    }
                }
                ++i;
            }
            ++i;
        }

    } // namespace

    std::vector<Token> lex(const std::string &src, std::vector<std::string> &errors)
    {
        std::vector<Token> tokens;
        std::size_t i = 0;
        int line = 1;
        bool newline = true;
        std::string doc; // pending /** ... */ text, attached to the next token
        auto push = [&](Token t)
        {
            t.line = line;
            t.newlineBefore = newline;
            t.doc = std::move(doc);
            doc.clear();
            newline = false;
            tokens.push_back(std::move(t));
        };

        while (i < src.size())
        {
            const char c = src[i];
            if (c == '\n')
            {
                ++line;
                newline = true;
                ++i;
                continue;
            }
            if (std::isspace(static_cast<unsigned char>(c)))
            {
                ++i;
                continue;
            }
            if (c == '/' && i + 1 < src.size() && src[i + 1] == '/')
            {
                while (i < src.size() && src[i] != '\n')
                    ++i;
                continue;
            }
            if (c == '/' && i + 1 < src.size() && src[i + 1] == '*')
            {
                const std::size_t end = src.find("*/", i + 2);
                const std::size_t stop = end == std::string::npos ? src.size() : end + 2;
                if (src.compare(i, 3, "/**") == 0)
                    doc = src.substr(i, stop - i);
                for (std::size_t k = i; k < stop; ++k)
                    if (src[k] == '\n')
                    {
                        ++line;
                        newline = true;
                    }
                i = stop;
                continue;
            }
            if (identStart(c))
            {
                const std::size_t start = i;
                while (i < src.size() && identPart(src[i]))
                    ++i;
                push({Token::Kind::Ident, src.substr(start, i - start)});
                continue;
            }
            if (std::isdigit(static_cast<unsigned char>(c)) ||
                (c == '.' && i + 1 < src.size() && std::isdigit(static_cast<unsigned char>(src[i + 1]))))
            {
                const std::size_t start = i;
                while (i < src.size() && (identPart(src[i]) || src[i] == '.' ||
                                          ((src[i] == '+' || src[i] == '-') && (src[i - 1] == 'e' || src[i - 1] == 'E') &&
                                           !(src[start] == '0' && start + 1 < src.size() && (src[start + 1] == 'x' || src[start + 1] == 'X')))))
                    ++i;
                Token t{Token::Kind::Number, src.substr(start, i - start)};
                std::string digits;
                for (const char d : t.text)
                    if (d != '_')
                        digits.push_back(d);
                if (!digits.empty() && digits.back() == 'n')
                {
                    t.bigint = true;
                    digits.pop_back();
                }
                if (digits.size() > 2 && digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X'))
                    t.number = static_cast<double>(std::strtoull(digits.c_str() + 2, nullptr, 16));
                else if (digits.size() > 2 && digits[0] == '0' && (digits[1] == 'b' || digits[1] == 'B'))
                    t.number = static_cast<double>(std::strtoull(digits.c_str() + 2, nullptr, 2));
                else if (digits.size() > 2 && digits[0] == '0' && (digits[1] == 'o' || digits[1] == 'O'))
                    t.number = static_cast<double>(std::strtoull(digits.c_str() + 2, nullptr, 8));
                else
                    t.number = std::strtod(digits.c_str(), nullptr);
                push(std::move(t));
                continue;
            }
            if (c == '"' || c == '\'')
            {
                Token t{Token::Kind::String, ""};
                ++i;
                while (i < src.size() && src[i] != c && src[i] != '\n')
                {
                    if (src[i] == '\\')
                    {
                        ++i;
                        decodeEscape(src, i, t.text);
                    }
                    else
                        t.text.push_back(src[i++]);
                }
                if (i >= src.size() || src[i] != c)
                    errors.push_back("line " + std::to_string(line) + ": unterminated string literal");
                ++i;
                push(std::move(t));
                continue;
            }
            if (c == '`')
            {
                Token t{Token::Kind::Template, ""};
                std::string quasi;
                ++i;
                while (i < src.size() && src[i] != '`')
                {
                    if (src[i] == '\\')
                    {
                        ++i;
                        decodeEscape(src, i, quasi);
                    }
                    else if (src[i] == '$' && i + 1 < src.size() && src[i + 1] == '{')
                    {
                        t.quasis.push_back(quasi);
                        quasi.clear();
                        i += 2;
                        const std::size_t start = i;
                        int depth = 1;
                        while (i < src.size())
                        {
                            if (src[i] == '{')
                                ++depth;
                            else if (src[i] == '}' && --depth == 0)
                                break;
                            else if (src[i] == '"' || src[i] == '\'' || src[i] == '`')
                            {
                                skipQuoted(src, i);
                                continue;
                            }
                            ++i;
                        }
                        t.holes.push_back(src.substr(start, i - start));
                        ++i;
                    }
                    else
                    {
                        if (src[i] == '\n')
                            ++line;
                        quasi.push_back(src[i++]);
                    }
                }
                t.quasis.push_back(quasi);
                ++i;
                push(std::move(t));
                continue;
            }
            if (src.compare(i, 3, "...") == 0)
            {
                push({Token::Kind::Punct, "..."});
                i += 3;
                continue;
            }
            if (src.compare(i, 2, "=>") == 0)
            {
                push({Token::Kind::Punct, "=>"});
                i += 2;
                continue;
            }
            push({Token::Kind::Punct, std::string(1, c)});
            ++i;
        }
        Token end{Token::Kind::End, ""};
        end.line = line;
        end.newlineBefore = true;
        tokens.push_back(end);
        return tokens;
    }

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

    namespace
    {

        struct ParseError : std::runtime_error
        {
            using std::runtime_error::runtime_error;
        };

        const char *const kKeywords[] = {"string", "number", "boolean", "any", "unknown", "never", "void",
                                         "object", "null", "undefined", "bigint", "symbol", "this"};

        bool isTypeKeyword(const std::string &s)
        {
            for (const char *k : kKeywords)
                if (s == k)
                    return true;
            return false;
        }

        bool isStatementStart(const Token &t)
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

            void parseFile()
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

            TsTypePtr parseStandaloneType()
            {
                TsTypePtr t = type();
                if (!at(Token::Kind::End))
                    fail("unexpected '" + peek().text + "' in type");
                return t;
            }

        private:
            std::vector<Token> toks_;
            std::size_t pos_ = 0;
            TsFile &file_;

            // --- token helpers -------------------------------------------------
            const Token &peek(std::size_t ahead = 0) const
            {
                return toks_[std::min(pos_ + ahead, toks_.size() - 1)];
            }
            bool at(Token::Kind k) const { return peek().kind == k; }
            bool isPunct(const char *p, std::size_t ahead = 0) const
            {
                return peek(ahead).kind == Token::Kind::Punct && peek(ahead).text == p;
            }
            bool isIdent(const char *s, std::size_t ahead = 0) const
            {
                return peek(ahead).kind == Token::Kind::Ident && peek(ahead).text == s;
            }
            const Token &next() { return toks_[std::min(pos_++, toks_.size() - 1)]; }
            [[noreturn]] void fail(const std::string &msg) const { throw ParseError(msg); }
            void expectPunct(const char *p)
            {
                if (!isPunct(p))
                    fail(std::string("expected '") + p + "' but found '" + (at(Token::Kind::End) ? "end of file" : peek().text) + "'");
                ++pos_;
            }
            std::string expectIdent()
            {
                if (!at(Token::Kind::Ident))
                    fail("expected a name but found '" + peek().text + "'");
                return next().text;
            }
            bool acceptPunct(const char *p)
            {
                if (!isPunct(p))
                    return false;
                ++pos_;
                return true;
            }
            bool acceptIdent(const char *s)
            {
                if (!isIdent(s))
                    return false;
                ++pos_;
                return true;
            }

            // Skips a balanced token run up to the end of the current statement.
            void skipStatement()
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

            // --- statements ----------------------------------------------------
            void statement()
            {
                if (acceptPunct(";"))
                    return;
                bool exported = false;
                bool isDefault = false;
                if (acceptIdent("export"))
                {
                    exported = true;
                    if (isPunct("*"))
                    {
                        ++pos_;
                        std::string ns;
                        if (acceptIdent("as"))
                            ns = expectIdent();
                        if (!acceptIdent("from") || !at(Token::Kind::String))
                            fail("expected 'from \"module\"' after 'export *'");
                        file_.exports.push_back({"*", ns, next().text});
                        acceptPunct(";");
                        return;
                    }
                    if (isIdent("type") && isPunct("{", 1))
                        ++pos_;
                    if (isPunct("{"))
                    {
                        exportList();
                        return;
                    }
                    if (acceptIdent("default"))
                    {
                        isDefault = true;
                        if (at(Token::Kind::Ident) && !isIdent("interface") && !isIdent("class") &&
                            !isIdent("abstract") && !isIdent("enum") &&
                            (isPunct(";", 1) || peek(1).newlineBefore || peek(1).kind == Token::Kind::End))
                        {
                            file_.exports.push_back({next().text, "default", ""});
                            acceptPunct(";");
                            return;
                        }
                    }
                    if (isPunct("=") || isIdent("as"))
                    {
                        skipStatement();
                        return;
                    }
                }
                if (isIdent("import"))
                {
                    importDecl();
                    return;
                }
                if (acceptIdent("declare"))
                {
                    if (isIdent("global") || (isIdent("module") && peek(1).kind == Token::Kind::String))
                    {
                        skipStatement();
                        return;
                    }
                }
                acceptIdent("abstract");

                TsDecl decl;
                decl.line = peek().line;
                if (isIdent("interface"))
                    interfaceDecl(decl);
                else if (isIdent("type") && peek(1).kind == Token::Kind::Ident && (isPunct("=", 2) || isPunct("<", 2)))
                    aliasDecl(decl);
                else if (isIdent("enum") || (isIdent("const") && isIdent("enum", 1)))
                    enumDecl(decl);
                else if (isIdent("const") && peek(1).kind == Token::Kind::Ident && !isIdent("enum", 1))
                {
                    if (!constDecl(decl))
                        return;
                }
                else if (isIdent("class"))
                {
                    ++pos_;
                    decl.kind = TsDecl::Kind::Class;
                    decl.name = at(Token::Kind::Ident) ? peek().text : "";
                    skipStatement();
                }
                else if ((isIdent("namespace") || isIdent("module")) && peek(1).kind == Token::Kind::Ident)
                {
                    ++pos_;
                    decl.kind = TsDecl::Kind::Namespace;
                    decl.name = peek().text;
                    skipStatement();
                }
                else
                {
                    skipStatement();
                    return;
                }
                if (exported && !decl.name.empty())
                    file_.exports.push_back({decl.name, isDefault ? "default" : decl.name, ""});
                file_.decls.push_back(std::move(decl));
            }

            void exportList()
            {
                expectPunct("{");
                std::vector<std::pair<std::string, std::string>> names;
                while (!acceptPunct("}"))
                {
                    acceptIdent("type");
                    const std::string local = expectIdent();
                    std::string exported = local;
                    if (acceptIdent("as"))
                        exported = expectIdent();
                    names.emplace_back(local, exported);
                    if (!acceptPunct(","))
                    {
                        expectPunct("}");
                        break;
                    }
                }
                std::string from;
                if (acceptIdent("from"))
                {
                    if (!at(Token::Kind::String))
                        fail("expected a module path after 'from'");
                    from = next().text;
                }
                for (const auto &[local, exported] : names)
                    file_.exports.push_back({local, exported, from});
                acceptPunct(";");
            }

            void importDecl()
            {
                ++pos_; // import
                if (at(Token::Kind::String))
                {
                    ++pos_; // side-effect import
                    acceptPunct(";");
                    return;
                }
                if (isIdent("type") && !isIdent("from", 1) && !isPunct(",", 1))
                    ++pos_;
                std::vector<TsImport> imports;
                if (at(Token::Kind::Ident) && !isIdent("from"))
                {
                    imports.push_back({next().text, "default", ""});
                    acceptPunct(",");
                }
                if (acceptPunct("*"))
                {
                    if (!acceptIdent("as"))
                        fail("expected 'as' after 'import *'");
                    imports.push_back({expectIdent(), "*", ""});
                }
                else if (acceptPunct("{"))
                {
                    while (!acceptPunct("}"))
                    {
                        if (isIdent("type") && peek(1).kind == Token::Kind::Ident && !isIdent("as", 1))
                            ++pos_;
                        const std::string imported = at(Token::Kind::String) ? next().text : expectIdent();
                        std::string local = imported;
                        if (acceptIdent("as"))
                            local = expectIdent();
                        imports.push_back({local, imported, ""});
                        if (!acceptPunct(","))
                        {
                            expectPunct("}");
                            break;
                        }
                    }
                }
                if (!acceptIdent("from") || !at(Token::Kind::String))
                    fail("expected 'from \"module\"' in import");
                const std::string from = next().text;
                for (TsImport &imp : imports)
                {
                    imp.from = from;
                    file_.imports.push_back(imp);
                }
                acceptPunct(";");
            }

            std::vector<TsTypeParam> typeParams()
            {
                std::vector<TsTypeParam> params;
                if (!acceptPunct("<"))
                    return params;
                while (!acceptPunct(">"))
                {
                    acceptIdent("const");
                    if ((isIdent("in") || isIdent("out")) && peek(1).kind == Token::Kind::Ident)
                        ++pos_;
                    TsTypeParam p;
                    p.name = expectIdent();
                    if (acceptIdent("extends"))
                        (void)type(); // constraints are TS-only
                    if (acceptPunct("="))
                        p.def = type();
                    params.push_back(std::move(p));
                    if (!acceptPunct(","))
                    {
                        expectPunct(">");
                        break;
                    }
                }
                return params;
            }

            void interfaceDecl(TsDecl &decl)
            {
                ++pos_;
                decl.kind = TsDecl::Kind::Interface;
                decl.name = expectIdent();
                decl.typeParams = typeParams();
                if (acceptIdent("extends"))
                {
                    do
                        decl.extends.push_back(type());
                    while (acceptPunct(","));
                }
                if (!isPunct("{"))
                    fail("expected '{' after interface " + decl.name);
                decl.type = objectType();
            }

            void aliasDecl(TsDecl &decl)
            {
                ++pos_;
                decl.kind = TsDecl::Kind::Alias;
                decl.name = expectIdent();
                decl.typeParams = typeParams();
                expectPunct("=");
                decl.type = type();
                acceptPunct(";");
            }

            void enumDecl(TsDecl &decl)
            {
                acceptIdent("const");
                ++pos_; // enum
                decl.kind = TsDecl::Kind::Enum;
                decl.name = expectIdent();
                expectPunct("{");
                while (!acceptPunct("}"))
                {
                    TsEnumMember m;
                    if (at(Token::Kind::String) || at(Token::Kind::Ident))
                        m.name = next().text;
                    else
                        fail("unsupported enum member '" + peek().text + "'");
                    if (acceptPunct("="))
                    {
                        int depth = 0;
                        while (!at(Token::Kind::End))
                        {
                            if (depth == 0 && (isPunct(",") || isPunct("}")))
                                break;
                            if (isPunct("(") || isPunct("[") || isPunct("{"))
                                ++depth;
                            else if (isPunct(")") || isPunct("]") || isPunct("}"))
                                --depth;
                            m.init.push_back(next());
                        }
                    }
                    decl.members.push_back(std::move(m));
                    if (!acceptPunct(","))
                    {
                        expectPunct("}");
                        break;
                    }
                }
            }

            // `const X = <literal> as const` — the only values types can see.
            // Returns false (statement skipped) for any other const.
            bool constDecl(TsDecl &decl)
            {
                const std::size_t start = pos_;
                ++pos_;
                decl.kind = TsDecl::Kind::Const;
                decl.name = expectIdent();
                if (acceptPunct("=") && constValue(decl.value) && acceptIdent("as") && acceptIdent("const"))
                {
                    if (acceptIdent("satisfies"))
                        (void)type();
                    acceptPunct(";");
                    return true;
                }
                pos_ = start;
                skipStatement();
                return false;
            }

            bool constValue(ConstValue &out)
            {
                if (at(Token::Kind::String))
                {
                    out.kind = ConstValue::Kind::Literal;
                    out.literal = {Literal::Kind::String, next().text};
                    return true;
                }
                if (at(Token::Kind::Template) && peek().holes.empty())
                {
                    out.kind = ConstValue::Kind::Literal;
                    out.literal = {Literal::Kind::String, next().quasis[0]};
                    return true;
                }
                if (at(Token::Kind::Number) || (isPunct("-") && peek(1).kind == Token::Kind::Number))
                {
                    const bool neg = acceptPunct("-");
                    out.kind = ConstValue::Kind::Literal;
                    out.literal = {Literal::Kind::Number, numberText(neg ? -next().number : next().number)};
                    return true;
                }
                if (isIdent("true") || isIdent("false"))
                {
                    out.kind = ConstValue::Kind::Literal;
                    out.literal = {Literal::Kind::Boolean, next().text};
                    return true;
                }
                if (acceptPunct("["))
                {
                    out.kind = ConstValue::Kind::Array;
                    while (!acceptPunct("]"))
                    {
                        ConstValue item;
                        if (!constValue(item))
                            return false;
                        out.items.push_back(std::move(item));
                        if (!acceptPunct(","))
                        {
                            if (!acceptPunct("]"))
                                return false;
                            break;
                        }
                    }
                    return true;
                }
                if (acceptPunct("{"))
                {
                    out.kind = ConstValue::Kind::Object;
                    while (!acceptPunct("}"))
                    {
                        if (!(at(Token::Kind::Ident) || at(Token::Kind::String) || at(Token::Kind::Number)))
                            return false;
                        const Token &key = next();
                        const std::string name = key.kind == Token::Kind::Number ? numberText(key.number) : key.text;
                        if (!acceptPunct(":"))
                            return false;
                        ConstValue value;
                        if (!constValue(value))
                            return false;
                        out.entries.emplace_back(name, std::move(value));
                        if (!acceptPunct(","))
                        {
                            if (!acceptPunct("}"))
                                return false;
                            break;
                        }
                    }
                    return true;
                }
                return false;
            }

            // --- types ---------------------------------------------------------
            TsTypePtr type()
            {
                TsTypePtr t = unionType();
                if (isIdent("extends") && !peek().newlineBefore)
                {
                    ++pos_;
                    TsType c;
                    c.kind = TsType::Kind::Conditional;
                    c.args = {t, unionType()};
                    expectPunct("?");
                    c.args.push_back(type());
                    expectPunct(":");
                    c.args.push_back(type());
                    return makeType(std::move(c));
                }
                return t;
            }

            TsTypePtr unionType()
            {
                acceptPunct("|");
                std::vector<TsTypePtr> members{intersectionType()};
                while (acceptPunct("|"))
                    members.push_back(intersectionType());
                if (members.size() == 1)
                    return members[0];
                TsType u;
                u.kind = TsType::Kind::Union;
                u.args = std::move(members);
                return makeType(std::move(u));
            }

            TsTypePtr intersectionType()
            {
                acceptPunct("&");
                std::vector<TsTypePtr> members{operatorType()};
                while (acceptPunct("&"))
                    members.push_back(operatorType());
                if (members.size() == 1)
                    return members[0];
                TsType u;
                u.kind = TsType::Kind::Intersection;
                u.args = std::move(members);
                return makeType(std::move(u));
            }

            TsTypePtr operatorType()
            {
                if (isIdent("keyof") && !isPunct(":", 1))
                {
                    ++pos_;
                    TsType k;
                    k.kind = TsType::Kind::Keyof;
                    k.args = {operatorType()};
                    return makeType(std::move(k));
                }
                if (isIdent("readonly") && !isPunct(":", 1))
                {
                    ++pos_;
                    TsType k;
                    k.kind = TsType::Kind::Readonly;
                    k.args = {operatorType()};
                    return makeType(std::move(k));
                }
                if (isIdent("unique") && isIdent("symbol", 1))
                {
                    pos_ += 2;
                    TsType k;
                    k.kind = TsType::Kind::Keyword;
                    k.name = "symbol";
                    return makeType(std::move(k));
                }
                if (isIdent("infer"))
                {
                    pos_ += 2;
                    TsType k;
                    k.kind = TsType::Kind::Unsupported;
                    k.name = "infer";
                    return makeType(std::move(k));
                }
                return postfixType();
            }

            TsTypePtr postfixType()
            {
                TsTypePtr t = primaryType();
                while (isPunct("[") && !peek().newlineBefore)
                {
                    ++pos_;
                    if (acceptPunct("]"))
                    {
                        TsType a;
                        a.kind = TsType::Kind::Array;
                        a.args = {t};
                        t = makeType(std::move(a));
                        continue;
                    }
                    TsType ia;
                    ia.kind = TsType::Kind::IndexedAccess;
                    ia.args = {t, type()};
                    expectPunct("]");
                    t = makeType(std::move(ia));
                }
                return t;
            }

            // Index of the token after the bracket group starting at pos_ + ahead.
            std::size_t matchingClose(std::size_t from) const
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

            // ( a: A, b?: B, ...rest: C[] ) — destructured parameters get placeholder names.
            std::vector<TsProp> paramList()
            {
                expectPunct("(");
                std::vector<TsProp> params;
                while (!acceptPunct(")"))
                {
                    TsProp p;
                    const bool rest = acceptPunct("...");
                    if (isPunct("{") || isPunct("["))
                    {
                        pos_ = matchingClose(pos_);
                        p.name = "arg" + std::to_string(params.size());
                    }
                    else
                        p.name = expectIdent();
                    if (acceptPunct("?"))
                        p.optional = true;
                    if (acceptPunct(":"))
                        p.type = type();
                    else
                    {
                        TsType any;
                        any.kind = TsType::Kind::Keyword;
                        any.name = "any";
                        p.type = makeType(std::move(any));
                    }
                    if (rest)
                        p.name = "..." + p.name;
                    params.push_back(std::move(p));
                    if (!acceptPunct(","))
                    {
                        expectPunct(")");
                        break;
                    }
                }
                return params;
            }

            TsTypePtr returnType()
            {
                if ((isIdent("asserts") || at(Token::Kind::Ident)) && isIdent("is", 1))
                    pos_ += 2;
                return type();
            }

            TsTypePtr functionType()
            {
                // [new] [<T>] ( params ) => R
                TsType f;
                f.kind = TsType::Kind::Function;
                f.name = "function type";
                acceptIdent("abstract");
                if (acceptIdent("new"))
                    f.name = "constructor type";
                if (isPunct("<"))
                {
                    pos_ = matchingClose(pos_);
                    f.name = "generic function type";
                }
                if (!isPunct("("))
                    fail("expected '(' in function type");
                f.props = paramList();
                expectPunct("=>");
                f.args = {returnType()};
                return makeType(std::move(f));
            }

            TsTypePtr primaryType()
            {
                const Token &t = peek();
                if (isPunct("("))
                {
                    const std::size_t after = matchingClose(pos_);
                    if (after < toks_.size() && toks_[after].kind == Token::Kind::Punct && toks_[after].text == "=>")
                        return functionType();
                    ++pos_;
                    TsTypePtr inner = type();
                    expectPunct(")");
                    return inner;
                }
                if (isPunct("<") || isIdent("new") || (isIdent("abstract") && isIdent("new", 1)))
                    return functionType();
                if (isPunct("{"))
                    return objectType();
                if (isPunct("["))
                    return tupleType();
                if (t.kind == Token::Kind::String)
                {
                    ++pos_;
                    return literal({Literal::Kind::String, t.text});
                }
                if (t.kind == Token::Kind::Number || (isPunct("-") && peek(1).kind == Token::Kind::Number))
                {
                    const bool neg = acceptPunct("-");
                    const Token &n = next();
                    if (n.bigint)
                    {
                        TsType k;
                        k.kind = TsType::Kind::Keyword;
                        k.name = "bigint";
                        return makeType(std::move(k));
                    }
                    return literal({Literal::Kind::Number, numberText(neg ? -n.number : n.number)});
                }
                if (t.kind == Token::Kind::Template)
                {
                    ++pos_;
                    TsType tl;
                    tl.kind = TsType::Kind::Template;
                    tl.quasis = t.quasis;
                    for (const std::string &hole : t.holes)
                    {
                        std::vector<std::string> errors;
                        Parser sub(lex(hole, errors), file_);
                        tl.args.push_back(sub.parseStandaloneType());
                    }
                    return makeType(std::move(tl));
                }
                if (t.kind == Token::Kind::Ident)
                {
                    if (t.text == "true" || t.text == "false")
                    {
                        ++pos_;
                        return literal({Literal::Kind::Boolean, t.text});
                    }
                    if (t.text == "typeof")
                    {
                        ++pos_;
                        if (isIdent("import"))
                            fail("'typeof import(...)' is not supported");
                        TsType q;
                        q.kind = TsType::Kind::TypeQuery;
                        q.name = qualifiedName();
                        if (isPunct("<") && !peek().newlineBefore)
                            pos_ = matchingClose(pos_);
                        return makeType(std::move(q));
                    }
                    if (t.text == "import" && isPunct("(", 1))
                        fail("import(\"...\") types are not supported; use an import statement");
                    if (isTypeKeyword(t.text) && !isPunct(".", 1))
                    {
                        ++pos_;
                        TsType k;
                        k.kind = TsType::Kind::Keyword;
                        k.name = t.text;
                        return makeType(std::move(k));
                    }
                    TsType r;
                    r.kind = TsType::Kind::Ref;
                    r.name = qualifiedName();
                    if (isPunct("<") && !peek().newlineBefore)
                    {
                        ++pos_;
                        while (!acceptPunct(">"))
                        {
                            r.args.push_back(type());
                            if (!acceptPunct(","))
                            {
                                expectPunct(">");
                                break;
                            }
                        }
                    }
                    return makeType(std::move(r));
                }
                fail("unexpected '" + (t.kind == Token::Kind::End ? std::string("end of file") : t.text) + "' in type");
            }

            std::string qualifiedName()
            {
                std::string name = expectIdent();
                while (isPunct(".") && peek(1).kind == Token::Kind::Ident)
                {
                    ++pos_;
                    name += "." + next().text;
                }
                return name;
            }

            static TsTypePtr literal(Literal l)
            {
                TsType t;
                t.kind = TsType::Kind::Literal;
                t.literal = std::move(l);
                return makeType(std::move(t));
            }

            TsTypePtr tupleType()
            {
                expectPunct("[");
                TsType t;
                t.kind = TsType::Kind::Tuple;
                while (!acceptPunct("]"))
                {
                    int flag = acceptPunct("...") ? 2 : 0;
                    // named member: `x: T` / `x?: T`
                    if (at(Token::Kind::Ident) && (isPunct(":", 1) || (isPunct("?", 1) && isPunct(":", 2))))
                    {
                        ++pos_;
                        if (acceptPunct("?"))
                            flag = 1;
                        expectPunct(":");
                    }
                    t.args.push_back(type());
                    if (acceptPunct("?"))
                        flag = 1;
                    t.tupleFlags.push_back(flag);
                    if (!acceptPunct(","))
                    {
                        expectPunct("]");
                        break;
                    }
                }
                return makeType(std::move(t));
            }

            // Skips one member of an object type up to its separator.
            void skipMember()
            {
                int depth = 0;
                while (!at(Token::Kind::End))
                {
                    if (depth == 0 && (isPunct(";") || isPunct(",") || isPunct("}")))
                        return;
                    if (isPunct("(") || isPunct("[") || isPunct("{") || isPunct("<"))
                        ++depth;
                    else if (isPunct(")") || isPunct("]") || isPunct("}") || isPunct(">"))
                        --depth;
                    ++pos_;
                    if (depth == 0 && peek().newlineBefore && !isPunct("|") && !isPunct("&"))
                        return;
                }
            }

            TsTypePtr objectType()
            {
                expectPunct("{");
                TsType o;
                o.kind = TsType::Kind::Object;

                // mapped type: { [readonly] [K in Keys (as X)]?: V }
                std::size_t look = 0;
                if (isPunct("+", look) || isPunct("-", look))
                    ++look;
                if (isIdent("readonly", look))
                    ++look;
                if (isPunct("[", look) && peek(look + 1).kind == Token::Kind::Ident && isIdent("in", look + 2))
                {
                    pos_ += look + 1;
                    TsType m;
                    m.kind = TsType::Kind::Mapped;
                    m.name = expectIdent();
                    ++pos_; // in
                    TsTypePtr keys = type();
                    if (acceptIdent("as"))
                    {
                        m.mappedHasAs = true;
                        (void)type();
                    }
                    expectPunct("]");
                    if (acceptPunct("-"))
                    {
                        expectPunct("?");
                        m.mappedOptional = -1;
                    }
                    else if (acceptPunct("+") || isPunct("?"))
                    {
                        expectPunct("?");
                        m.mappedOptional = 1;
                    }
                    expectPunct(":");
                    m.args = {keys, type()};
                    acceptPunct(";");
                    acceptPunct(",");
                    expectPunct("}");
                    return makeType(std::move(m));
                }

                while (!acceptPunct("}"))
                {
                    if (acceptPunct(";") || acceptPunct(","))
                        continue;
                    if (at(Token::Kind::End))
                        fail("unterminated object type");
                    const std::size_t memberStart = pos_;
                    const std::string memberDoc = peek().doc;
                    if (isIdent("readonly") && !isPunct(":", 1) && !isPunct("?", 1) && !isPunct("(", 1))
                        ++pos_;
                    if (isPunct("["))
                    {
                        // index signature: [key: K]: V
                        if (peek(1).kind == Token::Kind::Ident && isPunct(":", 2))
                        {
                            pos_ += 3;
                            TsTypePtr key = type();
                            expectPunct("]");
                            acceptPunct("?");
                            expectPunct(":");
                            if (o.indexKey)
                                o.unsupportedMembers.push_back("a second index signature");
                            o.indexKey = key;
                            o.indexValue = type();
                            continue;
                        }
                        skipMember();
                        o.unsupportedMembers.push_back("computed property name");
                        continue;
                    }
                    if (isPunct("(") || isPunct("<"))
                    {
                        skipMember();
                        o.unsupportedMembers.push_back("call signature");
                        continue;
                    }
                    if (isIdent("new") && (isPunct("(", 1) || isPunct("<", 1)))
                    {
                        skipMember();
                        o.unsupportedMembers.push_back("construct signature");
                        continue;
                    }
                    if ((isIdent("get") || isIdent("set")) && (peek(1).kind == Token::Kind::Ident || peek(1).kind == Token::Kind::String))
                    {
                        const std::string what = peek().text + " " + peek(1).text;
                        skipMember();
                        o.unsupportedMembers.push_back("accessor '" + what + "'");
                        continue;
                    }
                    TsProp p;
                    const Token &nameTok = peek();
                    if (nameTok.kind == Token::Kind::Ident || nameTok.kind == Token::Kind::String)
                        p.name = next().text;
                    else if (nameTok.kind == Token::Kind::Number)
                        p.name = numberText(next().number);
                    else
                        fail("unexpected '" + nameTok.text + "' in object type");
                    if (acceptPunct("?"))
                        p.optional = true;
                    p.doc = memberDoc;
                    if (isPunct("(") || isPunct("<"))
                    {
                        // method: kept for TurboModule specs; a data model rejects it
                        TsType f;
                        f.kind = TsType::Kind::Function;
                        f.name = "method";
                        if (isPunct("<"))
                        {
                            pos_ = matchingClose(pos_);
                            f.name = "generic method";
                        }
                        f.props = paramList();
                        if (acceptPunct(":"))
                            f.args = {returnType()};
                        p.type = makeType(std::move(f));
                        o.methods.push_back(p);
                        o.unsupportedMembers.push_back("method '" + p.name + "()'");
                        continue;
                    }
                    if (!acceptPunct(":"))
                    {
                        pos_ = memberStart;
                        skipMember();
                        o.unsupportedMembers.push_back("property '" + p.name + "' without a type");
                        continue;
                    }
                    p.type = type();
                    o.props.push_back(std::move(p));
                }
                return makeType(std::move(o));
            }
        };

    } // namespace

    TsFile parseFile(std::string path, const std::string &source)
    {
        TsFile file;
        file.path = std::move(path);
        std::vector<Token> tokens = lex(source, file.errors);
        Parser parser(std::move(tokens), file);
        parser.parseFile();
        return file;
    }

} // namespace codegen_cli::ts
