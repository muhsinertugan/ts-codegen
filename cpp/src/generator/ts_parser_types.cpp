// ===========================================================================
// TypeScript parser: Type expressions: unions, intersections, keyof/typeof/readonly, arrays and
// indexed access, function types, literals, tuples, object types.
// ===========================================================================
#include "ts_parser_internal.hpp"

namespace ts_codegen::ts::parsing
{


    // --- types ---------------------------------------------------------
    TsTypePtr Parser::type()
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


    TsTypePtr Parser::unionType()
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


    TsTypePtr Parser::intersectionType()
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


    TsTypePtr Parser::operatorType()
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


    TsTypePtr Parser::postfixType()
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


    // ( a: A, b?: B, ...rest: C[] ) — destructured parameters get placeholder names.
    std::vector<TsProp> Parser::paramList()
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


    TsTypePtr Parser::returnType()
    {
        if ((isIdent("asserts") || at(Token::Kind::Ident)) && isIdent("is", 1))
            pos_ += 2;
        return type();
    }


    TsTypePtr Parser::functionType()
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


    TsTypePtr Parser::primaryType()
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


    std::string Parser::qualifiedName()
    {
        std::string name = expectIdent();
        while (isPunct(".") && peek(1).kind == Token::Kind::Ident)
        {
            ++pos_;
            name += "." + next().text;
        }
        return name;
    }


    TsTypePtr Parser::literal(Literal l)
    {
        TsType t;
        t.kind = TsType::Kind::Literal;
        t.literal = std::move(l);
        return makeType(std::move(t));
    }


    TsTypePtr Parser::tupleType()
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
    void Parser::skipMember()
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


    TsTypePtr Parser::objectType()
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
            TsTypePtr remap;
            if (acceptIdent("as"))
            {
                m.mappedHasAs = true;
                remap = type();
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
            if (remap)
                m.args.push_back(remap);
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

} // namespace ts_codegen::ts::parsing
