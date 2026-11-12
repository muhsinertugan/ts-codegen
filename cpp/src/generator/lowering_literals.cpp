// ===========================================================================
// Lowering: Enum members and literal sets: enums, literal unions, keyof, typeof,
// template literals, Exclude/Extract/Uppercase ... (EnumEval evaluates
// computed enum members).
// ===========================================================================
#include "lowering_internal.hpp"

namespace ts_codegen::lowering
{

    namespace
    {
        // Constant-expression evaluator for enum initializers: numbers,
        // strings, earlier members (`A`, `E.A`), unary - + ~, and the
        // arithmetic / shift / bitwise operators flag enums use.
        class EnumEval
        {
        public:
            EnumEval(const std::vector<Token> &tokens, const std::map<std::string, Literal> &prior, const std::string &enumName)
                : t_(tokens), prior_(prior), enumName_(enumName) {}

            Literal run()
            {
                Literal v = expr(0);
                if (i_ != t_.size())
                    fail("unsupported initializer");
                return v;
            }

        private:
            const std::vector<Token> &t_;
            const std::map<std::string, Literal> &prior_;
            const std::string &enumName_;
            std::size_t i_ = 0;

            bool punct(const char *p, std::size_t ahead = 0) const
            {
                return i_ + ahead < t_.size() && t_[i_ + ahead].kind == Token::Kind::Punct && t_[i_ + ahead].text == p;
            }

            static double num(const Literal &l)
            {
                if (l.kind != Literal::Kind::Number)
                    fail("arithmetic on a string member");
                return std::strtod(l.text.c_str(), nullptr);
            }
            static Literal number(double d) { return {Literal::Kind::Number, numberText(d)}; }

            // Returns the operator at i_ and its precedence (0 = none).
            std::pair<std::string, int> peekOp() const
            {
                if (punct(">") && punct(">", 1) && punct(">", 2))
                    return {">>>", 9};
                if (punct(">") && punct(">", 1))
                    return {">>", 9};
                if (punct("<") && punct("<", 1))
                    return {"<<", 9};
                if (i_ >= t_.size() || t_[i_].kind != Token::Kind::Punct)
                    return {"", 0};
                const std::string &p = t_[i_].text;
                if (p == "*" || p == "/" || p == "%")
                    return {p, 12};
                if (p == "+" || p == "-")
                    return {p, 11};
                if (p == "&")
                    return {p, 7};
                if (p == "^")
                    return {p, 6};
                if (p == "|")
                    return {p, 5};
                return {"", 0};
            }

            Literal expr(int minPrec)
            {
                Literal lhs = unary();
                while (true)
                {
                    const auto [op, prec] = peekOp();
                    if (prec == 0 || prec <= minPrec)
                        return lhs;
                    i_ += op.size();
                    const Literal rhs = expr(prec);
                    if (op == "+" && (lhs.kind == Literal::Kind::String || rhs.kind == Literal::Kind::String))
                    {
                        lhs = {Literal::Kind::String, lhs.text + rhs.text};
                        continue;
                    }
                    const double a = num(lhs);
                    const double b = num(rhs);
                    if (op == "*")
                        lhs = number(a * b);
                    else if (op == "/")
                        lhs = number(a / b);
                    else if (op == "%")
                        lhs = number(std::fmod(a, b));
                    else if (op == "+")
                        lhs = number(a + b);
                    else if (op == "-")
                        lhs = number(a - b);
                    else if (op == "<<")
                        lhs = number(static_cast<std::int32_t>(static_cast<std::uint32_t>(toInt32(a)) << (toInt32(b) & 31)));
                    else if (op == ">>")
                        lhs = number(toInt32(a) >> (toInt32(b) & 31));
                    else if (op == ">>>")
                        lhs = number(static_cast<std::uint32_t>(toInt32(a)) >> (toInt32(b) & 31));
                    else if (op == "&")
                        lhs = number(toInt32(a) & toInt32(b));
                    else if (op == "^")
                        lhs = number(toInt32(a) ^ toInt32(b));
                    else
                        lhs = number(toInt32(a) | toInt32(b));
                }
            }

            Literal unary()
            {
                if (punct("-"))
                {
                    ++i_;
                    return number(-num(unary()));
                }
                if (punct("+"))
                {
                    ++i_;
                    return number(num(unary()));
                }
                if (punct("~"))
                {
                    ++i_;
                    return number(~toInt32(num(unary())));
                }
                return primary();
            }

            Literal primary()
            {
                if (i_ >= t_.size())
                    fail("incomplete initializer");
                const Token &tok = t_[i_++];
                switch (tok.kind)
                {
                case Token::Kind::Number:
                    return number(tok.number);
                case Token::Kind::String:
                    return {Literal::Kind::String, tok.text};
                case Token::Kind::Template:
                    if (!tok.holes.empty())
                        fail("template literal with ${...}");
                    return {Literal::Kind::String, tok.quasis[0]};
                case Token::Kind::Punct:
                    if (tok.text == "(")
                    {
                        Literal v = expr(0);
                        if (!punct(")"))
                            fail("missing ')'");
                        ++i_;
                        return v;
                    }
                    break;
                case Token::Kind::Ident:
                {
                    std::string name = tok.text;
                    if (name == enumName_ && punct(".") && i_ + 1 < t_.size())
                    {
                        name = t_[i_ + 1].text;
                        i_ += 2;
                    }
                    const auto it = prior_.find(name);
                    if (it != prior_.end())
                        return it->second;
                    fail("'" + name + "' is not an earlier member of this enum");
                }
                default:
                    break;
                }
                fail("unsupported initializer");
            }
        };

    } // namespace


    // --- literal sets ----------------------------------------------

    const std::vector<FieldSchema> &Lowerer::enumMembers(const TsFile &file, const TsDecl &decl)
    {
        const auto it = enumCache_.find(&decl);
        if (it != enumCache_.end())
            return it->second;
        std::vector<FieldSchema> members;
        std::map<std::string, Literal> prior;
        std::optional<double> last;
        std::set<std::string> cppNames;
        for (const TsEnumMember &m : decl.members)
        {
            Literal value;
            try
            {
                if (m.init.empty())
                {
                    if (!members.empty() && !last)
                        fail("has no initializer after a string member");
                    value = {Literal::Kind::Number, numberText(last ? *last + 1 : 0)};
                }
                else
                    value = EnumEval(m.init, prior, decl.name).run();
            }
            catch (const LowerError &e)
            {
                error(&file, "enum " + decl.name + ": member '" + m.name + "' " + e.what());
                continue;
            }
            if (value.kind == Literal::Kind::Number)
                last = std::strtod(value.text.c_str(), nullptr);
            else
                last.reset();
            prior[m.name] = value;
            FieldSchema f;
            f.name = m.name;
            f.cppName = cppIdentifier(m.name);
            while (!cppNames.insert(f.cppName).second)
                f.cppName += "_";
            f.wireValue = value.text;
            f.wireIsNumber = value.kind == Literal::Kind::Number;
            members.push_back(std::move(f));
        }
        return enumCache_[&decl] = std::move(members);
    }


    void Lowerer::addUnique(std::vector<Literal> &out, const Literal &l)
    {
        if (std::find(out.begin(), out.end(), l) == out.end())
            out.push_back(l);
    }


    std::optional<std::vector<Literal>> Lowerer::literalSet(const TsTypePtr &t0, const Ctx &c0, bool allowEnum)
    {
        DepthGuard guard(depth_);
        auto [t, c] = unwrap(t0, c0);
        std::vector<Literal> out;
        switch (t->kind)
        {
        case TsType::Kind::Literal:
            return std::vector<Literal>{t->literal};
        case TsType::Kind::Union:
            for (const TsTypePtr &m : t->args)
            {
                auto s = literalSet(scoped(m, c), c, allowEnum);
                if (!s)
                    return std::nullopt;
                for (const Literal &l : *s)
                    addUnique(out, l);
            }
            return out;
        case TsType::Kind::Readonly:
            return literalSet(scoped(t->args[0], c), c, allowEnum);
        case TsType::Kind::Keyword:
            if (t->name == "never") // e.g. a key dropped by `as` in a mapped type
                return out;
            return std::nullopt;
        case TsType::Kind::Intersection:
        {
            // `string & K` keeps K's string members (the usual guard in template
            // literals); literal sets intersect.
            std::optional<std::vector<Literal>> acc;
            std::optional<Literal::Kind> only;
            for (const TsTypePtr &m : t->args)
            {
                auto [mt, mc] = unwrap(scoped(m, c), c);
                if (isKeyword(mt, "string") || isKeyword(mt, "number"))
                {
                    only = isKeyword(mt, "string") ? Literal::Kind::String : Literal::Kind::Number;
                    continue;
                }
                auto s = literalSet(scoped(m, c), c, allowEnum);
                if (!s)
                    return std::nullopt;
                if (!acc)
                    acc = *s;
                else
                    acc->erase(std::remove_if(acc->begin(), acc->end(), [&](const Literal &l)
                                              { return std::find(s->begin(), s->end(), l) == s->end(); }),
                               acc->end());
            }
            if (!acc)
                return std::nullopt; // only `string & number`-like members: not a literal set
            for (const Literal &l : *acc)
                if (!only || l.kind == *only)
                    out.push_back(l);
            return out;
        }
        case TsType::Kind::Template:
            return templateSet(t, c);
        case TsType::Kind::Keyof:
        {
            auto [operand, oc] = unwrap(scoped(t->args[0], c), c);
            if (operand->kind == TsType::Kind::TypeQuery)
            {
                const auto sym = resolveName(*oc.file, operand->name, nullptr);
                if (!sym)
                    return std::nullopt;
                if (sym->decl->kind == TsDecl::Kind::Enum)
                {
                    for (const TsEnumMember &m : sym->decl->members)
                        out.push_back({Literal::Kind::String, m.name});
                    return out;
                }
                if (sym->decl->kind == TsDecl::Kind::Const && sym->decl->value.kind == ConstValue::Kind::Object)
                {
                    for (const auto &entry : sym->decl->value.entries)
                        out.push_back({Literal::Kind::String, entry.first});
                    return out;
                }
                return std::nullopt;
            }
            try
            {
                for (const ShapeProp &p : objectShape(operand, oc).props)
                    out.push_back({Literal::Kind::String, p.name});
            }
            catch (const LowerError &)
            {
                return std::nullopt;
            }
            return out;
        }
        case TsType::Kind::IndexedAccess:
            return indexedLiteralSet(t, c);
        case TsType::Kind::Ref:
        {
            std::string external;
            const auto sym = resolveRef(t, c, &external);
            if (sym)
            {
                const TsDecl &d = *sym->decl;
                if (d.kind == TsDecl::Kind::Enum)
                {
                    const auto &members = enumMembers(*sym->file, d);
                    for (const FieldSchema &m : members)
                    {
                        const Literal l{m.wireIsNumber ? Literal::Kind::Number : Literal::Kind::String, m.wireValue};
                        if (!sym->member.empty() && m.name == sym->member)
                            return std::vector<Literal>{l};
                        out.push_back(l);
                    }
                    if (!sym->member.empty())
                        return std::nullopt;
                    return allowEnum ? std::optional(out) : std::nullopt;
                }
                if (d.kind == TsDecl::Kind::Alias)
                    return literalSet(scopedIn(d.type, sym->file, bindingsFor(d, *sym->file, t->args, c)), c, allowEnum);
                return std::nullopt;
            }
            const std::string &n = t->name;
            if ((n == "Exclude" || n == "Extract") && t->args.size() == 2)
            {
                auto all = literalSet(scoped(t->args[0], c), c, true);
                auto sel = literalSet(scoped(t->args[1], c), c, true);
                if (!all || !sel)
                    return std::nullopt;
                for (const Literal &l : *all)
                {
                    const bool in = std::find(sel->begin(), sel->end(), l) != sel->end();
                    if (in == (n == "Extract"))
                        out.push_back(l);
                }
                return out;
            }
            if (n == "NonNullable" && t->args.size() == 1)
                return literalSet(scoped(t->args[0], c), c, allowEnum);
            if ((n == "Uppercase" || n == "Lowercase" || n == "Capitalize" || n == "Uncapitalize") && t->args.size() == 1)
            {
                auto s = literalSet(scoped(t->args[0], c), c, true);
                if (!s)
                    return std::nullopt;
                for (Literal l : *s)
                {
                    if (l.kind == Literal::Kind::String)
                    {
                        if (n == "Uppercase")
                            for (char &ch : l.text)
                                ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                        else if (n == "Lowercase")
                            for (char &ch : l.text)
                                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                        else if (!l.text.empty())
                            l.text[0] = static_cast<char>(n == "Capitalize" ? std::toupper(static_cast<unsigned char>(l.text[0]))
                                                                            : std::tolower(static_cast<unsigned char>(l.text[0])));
                    }
                    addUnique(out, l);
                }
                return out;
            }
            return std::nullopt;
        }
        default:
            return std::nullopt;
        }
    }


    std::optional<std::vector<Literal>> Lowerer::templateSet(const TsTypePtr &t, const Ctx &c)
    {
        std::vector<std::string> acc{t->quasis[0]};
        for (std::size_t i = 0; i < t->args.size(); ++i)
        {
            auto hole = literalSet(scoped(t->args[i], c), c, true);
            if (!hole)
                return std::nullopt;
            std::vector<std::string> next;
            for (const std::string &prefix : acc)
                for (const Literal &l : *hole)
                    next.push_back(prefix + l.text + t->quasis[i + 1]);
            if (next.size() > 1024)
                return std::nullopt;
            acc = std::move(next);
        }
        std::vector<Literal> out;
        for (const std::string &s : acc)
            addUnique(out, {Literal::Kind::String, s});
        return out;
    }


    std::optional<std::vector<Literal>> Lowerer::indexedLiteralSet(const TsTypePtr &t, const Ctx &c)
    {
        auto [obj, oc] = unwrap(scoped(t->args[0], c), c);
        if (obj->kind == TsType::Kind::TypeQuery)
        {
            const TsDecl *d = constDecl(obj, oc);
            if (d == nullptr)
                return std::nullopt;
            std::vector<Literal> out;
            const ConstValue &v = d->value;
            auto [idx, ic] = unwrap(scoped(t->args[1], c), c);
            if (v.kind == ConstValue::Kind::Array && isKeyword(idx, "number"))
            {
                for (const ConstValue &item : v.items)
                {
                    if (item.kind != ConstValue::Kind::Literal)
                        return std::nullopt;
                    addUnique(out, item.literal);
                }
                return out;
            }
            if (v.kind == ConstValue::Kind::Object)
            {
                auto keys = literalSet(idx, ic, true);
                if (!keys)
                    return std::nullopt;
                for (const Literal &k : *keys)
                    for (const auto &[name, value] : v.entries)
                        if (name == k.text)
                        {
                            if (value.kind != ConstValue::Kind::Literal)
                                return std::nullopt;
                            addUnique(out, value.literal);
                        }
                return out;
            }
            return std::nullopt;
        }
        try
        {
            return literalSet(indexedType(t, c), c, false);
        }
        catch (const LowerError &)
        {
            return std::nullopt;
        }
    }


    std::optional<Literal> Lowerer::singleLiteral(const TsTypePtr &t, const Ctx &c)
    {
        auto s = literalSet(t, c, false);
        if (s && s->size() == 1)
            return (*s)[0];
        return std::nullopt;
    }


    // --- schema synthesis --------------------------------------------

    TypeRef Lowerer::enumFromLiterals(const std::vector<Literal> &lits, const std::string &base, const std::string &origin,
                             const Ctx &c, bool exactName)
    {
        ModelSchema e;
        e.name = exactName ? base : uniqueName(base, c.owner);
        e.cppKind = CppKind::EnumClass;
        e.origin = origin;
        std::set<std::string> names;
        for (const Literal &l : lits)
        {
            if (l.kind == Literal::Kind::Boolean)
                fail("boolean literals can't be mixed with string/number literals in one union");
            FieldSchema m;
            m.name = memberNameFor(l);
            std::string unique = m.name;
            for (int i = 2; !names.insert(unique).second; ++i)
                unique = m.name + std::to_string(i);
            m.name = m.cppName = cppIdentifier(unique);
            m.wireValue = l.text;
            m.wireIsNumber = l.kind == Literal::Kind::Number;
            e.fields.push_back(std::move(m));
        }
        addSchema(c.owner, std::move(e));
        return makeNamed(exactName ? base : all_.back().name);
    }

} // namespace ts_codegen::lowering
