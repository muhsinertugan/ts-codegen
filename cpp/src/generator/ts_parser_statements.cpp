// ===========================================================================
// TypeScript parser: Statements: imports, exports and the declarations it reads (interface,
// type alias, enum, const); anything else is skipped.
// ===========================================================================
#include "ts_parser_internal.hpp"

namespace ts_codegen::ts::parsing
{


    // --- statements ----------------------------------------------------
    void Parser::statement()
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


    void Parser::exportList()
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


    void Parser::importDecl()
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


    std::vector<TsTypeParam> Parser::typeParams()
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


    void Parser::interfaceDecl(TsDecl &decl)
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


    void Parser::aliasDecl(TsDecl &decl)
    {
        ++pos_;
        decl.kind = TsDecl::Kind::Alias;
        decl.name = expectIdent();
        decl.typeParams = typeParams();
        expectPunct("=");
        decl.type = type();
        acceptPunct(";");
    }


    void Parser::enumDecl(TsDecl &decl)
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
    bool Parser::constDecl(TsDecl &decl)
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


    bool Parser::constValue(ConstValue &out)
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

} // namespace ts_codegen::ts::parsing
